/* SysMate's Linux monitoring: what /proc, /sys and the C library report cheaply. Linux has no list of other programs'
   top-level windows to give - Wayland keeps each client's windows to itself - so the window list is empty and its
   actions say so. Every string and record it returns lives in the arena its caller gives; the one monitor is a static of
   this file. */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "native_internal.h"

#include <SDL3/SDL_video.h>

#include "libdesktop/sys/launch.h"
#include "libdesktop/sys/system.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/inet_diag.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sock_diag.h>
#include <linux/tcp.h>
#include <netinet/in.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include <math.h>

enum
{
	SM_MAX_DISKS = 32,
	SM_MAX_ENGINES = 128,
	SM_PATH_BYTES = 512
};

typedef struct sm_span
{
	uint64_t start;
	uint64_t end;
} sm_span;

typedef struct sm_cpu_times
{
	uint64_t busy;
	uint64_t total;
} sm_cpu_times;

typedef struct sm_disk_busy
{
	char name[32];
	uint64_t busy_ms;
	uint64_t read_bytes;
	uint64_t written_bytes;
} sm_disk_busy;

typedef struct sm_pid_value
{
	uint32_t pid;
	uint64_t value;
} sm_pid_value;

static struct
{
	sm_hardware hardware;
	const dd_allocator* alloc;
	dd_arena strings; /* the hardware's text */
	bool initialized;
	bool has_cpu;
	double cpu_percent; /* the shares and rate last measured, which a sample too soon to measure repeats */
	double disk_percent;
	double disk_read_rate;
	double disk_written_rate;
	double received_rate;
	double sent_rate;
	sm_cpu_times cpu;
	sm_cpu_times cores[SM_MAX_CORES];
	uint32_t core_count;
	uint8_t core_percent[SM_MAX_CORES];
	struct timespec cpu_at; /* when cpu was read */
	sm_disk_busy disks[SM_MAX_DISKS];
	size_t disk_count;
	bool has_network;
	uint64_t received_bytes;
	uint64_t sent_bytes;
	struct timespec sampled;
	char gpu_busy[SM_PATH_BYTES];
	bool tcp_readable;
} monitor;

/* ---- Reading ---------------------------------------------------------------------------------------------------------- */

static dd_status file_error(const int reason)
{
	switch (reason)
	{
	case EACCES:
	case EPERM: return DD_ACCESS_DENIED;
	case ENOENT:
	case ESRCH: return DD_NOT_FOUND;
	default: return DD_IO;
	}
}

/* A whole file of /proc or /sys, which give no size: read until it ends, into arena. */
static dd_status read_file_status(dd_arena* arena, const char* path, dd_string* out)
{
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
	{
		return file_error(errno);
	}
	uint8_t* data = NULL;
	size_t length = 0;
	size_t capacity = 0;
	for (;;)
	{
		if (length == capacity)
		{
			const size_t next = capacity == 0 ? 4096 : capacity * 2;
			uint8_t* grown = dd_arena_grow(arena, data, capacity, next, 1);
			if (grown == NULL)
			{
				close(fd);
				return DD_NO_MEMORY;
			}
			data = grown;
			capacity = next;
		}
		const ssize_t count = read(fd, data + length, capacity - length);
		if (count < 0 && errno == EINTR)
		{
			continue;
		}
		if (count < 0)
		{
			const dd_status status = file_error(errno);
			close(fd);
			return status;
		}
		if (count == 0)
		{
			break;
		}
		length += (size_t)count;
	}
	close(fd);
	*out = dd_string_make(data, length);
	return DD_OK;
}

static bool read_file(dd_arena* arena, const char* path, dd_string* out)
{
	return read_file_status(arena, path, out) == DD_OK;
}

static dd_string read_link(dd_arena* arena, const char* path)
{
	char target[SM_PATH_BYTES * 4];
	const ssize_t length = readlink(path, target, sizeof target);
	/* A link that fills the buffer may have been cut short: that is no path at all, rather than a wrong one. */
	if (length <= 0 || (size_t)length >= sizeof target)
	{
		return dd_string_make(NULL, 0);
	}
	return dd_arena_string(arena, dd_string_make((const uint8_t*)target, (size_t)length));
}

static bool is_space(const uint8_t c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static dd_string trim(dd_string text)
{
	size_t first = 0;
	size_t last = text.len;
	while (first < last && is_space(text.p[first]))
	{
		++first;
	}
	while (last > first && is_space(text.p[last - 1]))
	{
		--last;
	}
	return dd_string_make(text.p + first, last - first);
}

/* The next line of text from *pos, without its end. False at the end of the text. */
static bool next_line(const dd_string text, size_t* pos, dd_string* line)
{
	if (*pos >= text.len)
	{
		return false;
	}
	size_t end = *pos;
	while (end < text.len && text.p[end] != '\n')
	{
		++end;
	}
	*line = dd_string_make(text.p + *pos, end - *pos);
	*pos = end + 1;
	return true;
}

/* The next word from *pos, where spaces and tabs part them. False at the end. */
static bool next_word(const dd_string text, size_t* pos, dd_string* word)
{
	size_t start = *pos;
	while (start < text.len && (text.p[start] == ' ' || text.p[start] == '\t'))
	{
		++start;
	}
	if (start >= text.len)
	{
		return false;
	}
	size_t end = start;
	while (end < text.len && text.p[end] != ' ' && text.p[end] != '\t')
	{
		++end;
	}
	*word = dd_string_make(text.p + start, end - start);
	*pos = end;
	return true;
}

static int digit_value(const uint8_t c)
{
	if (c >= '0' && c <= '9')
	{
		return c - '0';
	}
	if (c >= 'a' && c <= 'f')
	{
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F')
	{
		return c - 'A' + 10;
	}
	return -1;
}

/* A whole text of digits in the base, or false: no sign, no space, no overflow. */
static bool parse_u64(const dd_string text, const uint32_t base, uint64_t* out)
{
	if (text.len == 0)
	{
		return false;
	}
	uint64_t value = 0;
	for (size_t i = 0; i < text.len; ++i)
	{
		const int digit = digit_value(text.p[i]);
		if (digit < 0 || (uint32_t)digit >= base)
		{
			return false;
		}
		if (value > (UINT64_MAX - (uint64_t)digit) / base)
		{
			return false;
		}
		value = value * base + (uint64_t)digit;
	}
	*out = value;
	return true;
}

static void parse_u64_or_zero(const dd_string text, const uint32_t base, uint64_t* out)
{
	if (!parse_u64(text, base, out))
	{
		*out = 0;
	}
}

static bool starts_with(const dd_string text, const dd_string prefix)
{
	return text.len >= prefix.len && (prefix.len == 0 || memcmp(text.p, prefix.p, prefix.len) == 0);
}

/* The value of a "name: value" or "name = value" line, as /proc/cpuinfo, /proc/meminfo and os-release write them. */
static bool field(const dd_string text, const char* name, const uint8_t separator, dd_string* value)
{
	const dd_string wanted = dd_string_cstr(name);
	size_t pos = 0;
	dd_string line;
	while (next_line(text, &pos, &line))
	{
		size_t at = 0;
		while (at < line.len && line.p[at] != separator)
		{
			++at;
		}
		if (at == line.len)
		{
			continue;
		}
		if (!dd_string_eq(trim(dd_string_make(line.p, at)), wanted))
		{
			continue;
		}
		*value = trim(dd_string_make(line.p + at + 1, line.len - at - 1));
		return true;
	}
	return false;
}

/* /proc/meminfo's kB, in bytes. */
static uint64_t meminfo_bytes(const dd_string meminfo, const char* name)
{
	dd_string value;
	if (!field(meminfo, name, ':', &value))
	{
		return 0;
	}
	size_t pos = 0;
	dd_string word;
	uint64_t kib = 0;
	if (!next_word(value, &pos, &word) || !parse_u64(word, 10, &kib))
	{
		return 0;
	}
	return kib * 1024;
}

static dd_string base_name(const dd_string path)
{
	size_t start = path.len;
	while (start > 0 && path.p[start - 1] != '/')
	{
		--start;
	}
	return dd_string_make(path.p + start, path.len - start);
}

/* A decimal number that is the whole text, for the values /proc writes with a point. */
static bool parse_decimal(const dd_string text, double* out)
{
	double value = 0.0;
	if (text.len == 0 || sm_number_prefix(text, &value) != text.len)
	{
		return false;
	}
	*out = value;
	return true;
}

/* ---- Processes ------------------------------------------------------------------------------------------------------- */

/* /proc lists its processes nearly in order already, so an insertion sort takes about one pass. */
static void sort_pid_values(sm_pid_value* items, const size_t count)
{
	for (size_t i = 1; i < count; ++i)
	{
		const sm_pid_value item = items[i];
		size_t j = i;
		while (j > 0 && items[j - 1].pid > item.pid)
		{
			items[j] = items[j - 1];
			--j;
		}
		items[j] = item;
	}
}

/* Every process id, in order, in arena. A list the arena cannot hold whole is DD_NO_MEMORY, never a shorter list. */
static dd_status process_ids(dd_arena* arena, sm_list* pids)
{
	sm_list_init(pids, sizeof(sm_pid_value), _Alignof(sm_pid_value));
	DIR* const proc = opendir("/proc");
	if (proc == NULL)
	{
		return file_error(errno);
	}
	dd_status status = DD_OK;
	const struct dirent* entry;
	while ((entry = readdir(proc)) != NULL)
	{
		const dd_string name = dd_string_cstr(entry->d_name);
		uint64_t pid = 0;
		if (!parse_u64(name, 10, &pid) || pid == 0 || pid > UINT32_MAX)
		{
			continue;
		}
		sm_pid_value* slot = sm_list_push(arena, pids);
		if (slot == NULL)
		{
			status = DD_NO_MEMORY;
			break;
		}
		slot->pid = (uint32_t)pid;
	}
	closedir(proc);
	if (status != DD_OK)
	{
		return status;
	}
	sort_pid_values((sm_pid_value*)pids->items, pids->count);
	return DD_OK;
}

typedef struct sm_process_stat
{
	dd_string name;
	uint32_t parent_pid;
	uint64_t start_time;
	uint64_t resident_pages;
	uint64_t cpu_ticks;
	bool has_cpu;
} sm_process_stat;

/* /proc/<pid>/stat: the name in parentheses, which may hold either, then the fields after it, the process state first. */
static bool read_stat(dd_arena* arena, const uint32_t pid, sm_process_stat* stat)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/stat", pid);
	dd_string text;
	if (!read_file(arena, path, &text))
	{
		return false;
	}
	size_t open_paren = 0;
	while (open_paren < text.len && text.p[open_paren] != '(')
	{
		++open_paren;
	}
	size_t close_paren = text.len;
	while (close_paren > 0 && text.p[close_paren - 1] != ')')
	{
		--close_paren;
	}
	if (open_paren == text.len || close_paren == 0 || close_paren - 1 < open_paren)
	{
		return false;
	}
	close_paren -= 1;

	/* Field 4 is the parent's PID, 14 and 15 are CPU ticks, 22 the start time and 24 the resident set in pages. */
	dd_string rest = dd_string_make(text.p + close_paren + 1, text.len - close_paren - 1);
	size_t pos = 0;
	dd_string word;
	size_t index = 0;
	uint64_t parent = 0;
	uint64_t start_time = 0;
	uint64_t resident = 0;
	uint64_t user = 0;
	uint64_t system = 0;
	bool has_user = false;
	bool has_system = false;
	while (next_word(rest, &pos, &word))
	{
		if (index == 1)
		{
			parse_u64_or_zero(word, 10, &parent);
		}
		else if (index == 11)
		{
			has_user = parse_u64(word, 10, &user);
		}
		else if (index == 12)
		{
			has_system = parse_u64(word, 10, &system);
		}
		else if (index == 19)
		{
			parse_u64_or_zero(word, 10, &start_time);
		}
		else if (index == 21)
		{
			parse_u64_or_zero(word, 10, &resident);
		}
		++index;
		if (index == 22)
		{
			break;
		}
	}
	if (index < 22)
	{
		return false;
	}
	stat->name = dd_string_make(text.p + open_paren + 1, close_paren - open_paren - 1);
	stat->parent_pid = parent <= UINT32_MAX ? (uint32_t)parent : 0;
	stat->start_time = start_time;
	stat->resident_pages = resident;
	stat->cpu_ticks = user + system;
	stat->has_cpu = has_user && has_system;
	return true;
}

/* The program's file name where its executable can be read, as Windows lists one, else the kernel's short name for it.
   That keeps 15 bytes, so a name of that length is the command line's first word where that begins with it, as it does
   unless the program rewrote its arguments. */
static dd_string process_name(dd_arena* arena, const uint32_t pid, const dd_string path, const dd_string short_name)
{
	if (path.len != 0)
	{
		return base_name(path);
	}
	const size_t kernel_name_length = 15;
	if (short_name.len != kernel_name_length)
	{
		return short_name;
	}
	char command_path[64];
	snprintf(command_path, sizeof command_path, "/proc/%" PRIu32 "/cmdline", pid);
	dd_string command_line;
	if (!read_file(arena, command_path, &command_line))
	{
		return short_name;
	}
	size_t first = 0;
	while (first < command_line.len && command_line.p[first] != '\0')
	{
		++first;
	}
	const dd_string program = base_name(dd_string_make(command_line.p, first));
	return starts_with(program, short_name) ? program : short_name;
}

static dd_string executable_path(dd_arena* arena, const uint32_t pid)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/exe", pid);
	return read_link(arena, path);
}

/* One line of /proc/stat: cpu user nice system idle iowait irq softirq steal. Guest time is in user already. */
static bool cpu_line(const dd_string line, size_t at, sm_cpu_times* times)
{
	uint64_t values[8] = {0};
	size_t count = 0;
	dd_string word;
	while (count < 8 && next_word(line, &at, &word))
	{
		parse_u64_or_zero(word, 10, &values[count]);
		++count;
	}
	if (count < 8)
	{
		return false;
	}
	times->busy = 0;
	times->total = 0;
	for (size_t i = 0; i < 8; ++i)
	{
		times->total += values[i];
		if (i != 3 && i != 4)
		{
			times->busy += values[i];
		}
	}
	return true;
}

/* The processors' times together, then each online one's, up to SM_MAX_CORES. */
static bool read_cpu_times(dd_arena* arena, sm_cpu_times* times, sm_cpu_times* cores, uint32_t* core_count)
{
	dd_string stat;
	dd_string line;
	dd_string word;
	size_t pos = 0;
	size_t at = 0;
	*core_count = 0;
	if (!read_file(arena, "/proc/stat", &stat) || !next_line(stat, &pos, &line) || !next_word(line, &at, &word) ||
	    !dd_string_eq(word, dd_string_cstr("cpu")) || !cpu_line(line, at, times))
	{
		return false;
	}
	while (*core_count < SM_MAX_CORES && next_line(stat, &pos, &line))
	{
		at = 0;
		if (!next_word(line, &at, &word) || !starts_with(word, dd_string_cstr("cpu")) ||
		    !cpu_line(line, at, &cores[*core_count]))
		{
			break;
		}
		++*core_count;
	}
	return true;
}

static double busy_share(const sm_cpu_times* now, const sm_cpu_times* before)
{
	return now->total > before->total && now->busy > before->busy
	           ? (double)(now->busy - before->busy) * 100.0 / (double)(now->total - before->total)
	           : 0.0;
}

static bool whole_disk(const dd_string name)
{
	static const char* const excluded[] = {"loop", "ram", "zram", "dm-", "md", "sr"};
	for (size_t i = 0; i < sizeof excluded / sizeof excluded[0]; ++i)
	{
		if (starts_with(name, dd_string_cstr(excluded[i])))
		{
			return false;
		}
	}
	char path[96];
	snprintf(path, sizeof path, "/sys/block/%.*s", (int)name.len, (const char*)name.p);
	return access(path, F_OK) == 0;
}

/* Whole disks - those /sys/block lists - but not the loop, RAM and mapper devices made of others. */
static size_t read_disk_busy(dd_arena* arena, sm_disk_busy* disks)
{
	size_t count = 0;
	dd_string stats;
	if (!read_file(arena, "/proc/diskstats", &stats))
	{
		return 0;
	}
	dd_string line;
	size_t pos = 0;
	while (next_line(stats, &pos, &line) && count < SM_MAX_DISKS)
	{
		dd_string words[13];
		size_t at = 0;
		size_t found = 0;
		dd_string word;
		while (found < 13 && next_word(line, &at, &word))
		{
			words[found++] = word;
		}
		if (found < 13 || !whole_disk(words[2]))
		{
			continue;
		}
		uint64_t busy = 0;
		if (!parse_u64(words[12], 10, &busy))
		{
			continue;
		}
		size_t length = words[2].len < sizeof disks[count].name - 1 ? words[2].len : sizeof disks[count].name - 1;
		memcpy(disks[count].name, words[2].p, length);
		disks[count].name[length] = '\0';
		disks[count].busy_ms = busy;
		/* Sectors are 512 bytes here, whatever the disk's are. */
		parse_u64_or_zero(words[5], 10, &disks[count].read_bytes);
		parse_u64_or_zero(words[9], 10, &disks[count].written_bytes);
		disks[count].read_bytes *= 512;
		disks[count].written_bytes *= 512;
		++count;
	}
	return count;
}

/* Bytes received and sent by every interface but the loopback. */
static bool read_network_bytes(dd_arena* arena, uint64_t* received_total, uint64_t* sent_total)
{
	dd_string dev;
	if (!read_file(arena, "/proc/net/dev", &dev))
	{
		return false;
	}
	*received_total = 0;
	*sent_total = 0;
	dd_string line;
	size_t pos = 0;
	while (next_line(dev, &pos, &line))
	{
		size_t colon = 0;
		while (colon < line.len && line.p[colon] != ':')
		{
			++colon;
		}
		if (colon == line.len)
		{
			continue;
		}
		if (dd_string_eq(trim(dd_string_make(line.p, colon)), dd_string_cstr("lo")))
		{
			continue;
		}
		dd_string rest = dd_string_make(line.p + colon + 1, line.len - colon - 1);
		size_t at = 0;
		dd_string words[9];
		size_t found = 0;
		dd_string word;
		while (found < 9 && next_word(rest, &at, &word))
		{
			words[found++] = word;
		}
		if (found < 9)
		{
			continue;
		}
		uint64_t received = 0;
		uint64_t sent = 0;
		parse_u64_or_zero(words[0], 10, &received);
		parse_u64_or_zero(words[8], 10, &sent);
		*received_total += received;
		*sent_total += sent;
	}
	return true;
}

static bool root_disk_space(uint64_t* total, uint64_t* free_bytes)
{
	struct statvfs root;
	memset(&root, 0, sizeof root);
	if (statvfs("/", &root) != 0)
	{
		return false;
	}
	*total = (uint64_t)root.f_blocks * root.f_frsize;
	*free_bytes = (uint64_t)root.f_bfree * root.f_frsize;
	return true;
}

/* A GPU's name where its driver reports one - NVIDIA's in /proc - else its driver and PCI id. */
static dd_string gpu_name(dd_arena* arena, dd_arena* scratch)
{
	DIR* const gpus = opendir("/proc/driver/nvidia/gpus");
	if (gpus != NULL)
	{
		dd_string name = dd_string_make(NULL, 0);
		const struct dirent* entry;
		while (name.len == 0 && (entry = readdir(gpus)) != NULL)
		{
			if (entry->d_name[0] == '.')
			{
				continue;
			}
			char path[SM_PATH_BYTES];
			snprintf(path, sizeof path, "/proc/driver/nvidia/gpus/%s/information", entry->d_name);
			const dd_arena_mark mark = dd_arena_save(scratch);
			dd_string information;
			dd_string model;
			if (read_file(scratch, path, &information) && field(information, "Model", ':', &model))
			{
				name = dd_arena_string(arena, model);
			}
			dd_arena_restore(scratch, mark);
		}
		closedir(gpus);
		if (name.len != 0)
		{
			return name;
		}
	}
	for (int card = 0; card < 8; ++card)
	{
		char path[96];
		snprintf(path, sizeof path, "/sys/class/drm/card%d/device/uevent", card);
		const dd_arena_mark mark = dd_arena_save(scratch);
		dd_string uevent;
		dd_string driver;
		dd_string pci;
		dd_string of_name;
		bool found = read_file(scratch, path, &uevent);
		found = found && field(uevent, "DRIVER", '=', &driver);
		const bool has_pci = found && field(uevent, "PCI_ID", '=', &pci);
		const bool has_of_name = found && field(uevent, "OF_NAME", '=', &of_name);
		/* A virtual device, such as WSL's, has neither a PCI id nor a device-tree node. */
		if (found && (has_pci || has_of_name))
		{
			dd_string result;
			if (has_pci)
			{
				const dd_string pci_copy = dd_arena_string(scratch, pci);
				char text[SM_PATH_BYTES];
				const int length = snprintf(text, sizeof text, "%.*s (%.*s)", (int)driver.len, (const char*)driver.p,
				                            (int)pci_copy.len, (const char*)pci_copy.p);
				result = length > 0 && (size_t)length < sizeof text
				             ? dd_arena_string(arena, dd_string_make((const uint8_t*)text, (size_t)length))
				             : dd_string_make(NULL, 0);
			}
			else
			{
				result = dd_arena_string(arena, driver);
			}
			dd_arena_restore(scratch, mark);
			return result;
		}
		dd_arena_restore(scratch, mark);
	}
	return dd_string_make(NULL, 0);
}

/* amdgpu reports how busy its engines are; other drivers keep it to their own tools. */
static void find_gpu_busy_path(void)
{
	monitor.gpu_busy[0] = '\0';
	for (int card = 0; card < 8; ++card)
	{
		char path[SM_PATH_BYTES];
		snprintf(path, sizeof path, "/sys/class/drm/card%d/device/gpu_busy_percent", card);
		if (access(path, R_OK) == 0)
		{
			snprintf(monitor.gpu_busy, sizeof monitor.gpu_busy, "%s", path);
			return;
		}
	}
}

/* One of amdgpu's memory files, beside its gpu_busy_percent; zero without them. */
static uint64_t gpu_memory(dd_arena* scratch, const char* name)
{
	const char* end = strrchr(monitor.gpu_busy, '/');
	char path[SM_PATH_BYTES + 32];
	dd_string text;
	uint64_t bytes = 0;
	if (end == NULL)
	{
		return 0;
	}
	snprintf(path, sizeof path, "%.*s/%s", (int)(end - monitor.gpu_busy), monitor.gpu_busy, name);
	return read_file(scratch, path, &text) && parse_u64(trim(text), 10, &bytes) ? bytes : 0;
}

static void read_gpu_temperature(dd_arena* scratch, sm_sample* out)
{
	DIR* cards = opendir("/sys/class/drm");
	if (cards == NULL)
	{
		return;
	}
	const struct dirent* card;
	while ((card = readdir(cards)) != NULL)
	{
		uint64_t index;
		if (strncmp(card->d_name, "card", 4) != 0 || !parse_u64(dd_string_cstr(card->d_name + 4), 10, &index))
		{
			continue;
		}
		char path[SM_PATH_BYTES];
		snprintf(path, sizeof path, "/sys/class/drm/card%" PRIu64 "/device/hwmon", index);
		DIR* sensors = opendir(path);
		if (sensors == NULL)
		{
			continue;
		}
		const struct dirent* sensor;
		while ((sensor = readdir(sensors)) != NULL)
		{
			if (strncmp(sensor->d_name, "hwmon", 5) != 0)
			{
				continue;
			}
			snprintf(path, sizeof path, "/sys/class/drm/card%" PRIu64 "/device/hwmon/%s/temp1_input", index,
			         sensor->d_name);
			dd_string text;
			uint64_t milli;
			if (read_file(scratch, path, &text) && parse_u64(trim(text), 10, &milli))
			{
				sm_record_gpu_temperature(out, (double)milli / 1000.0);
			}
		}
		closedir(sensors);
	}
	closedir(cards);
}

static const char* tcp_state_name(const uint64_t state)
{
	switch (state)
	{
	case 0x01: return "ESTABLISHED";
	case 0x02: return "SYN_SENT";
	case 0x03: return "SYN_RCVD";
	case 0x04: return "FIN_WAIT1";
	case 0x05: return "FIN_WAIT2";
	case 0x06: return "TIME_WAIT";
	case 0x07: return "CLOSED";
	case 0x08: return "CLOSE_WAIT";
	case 0x09: return "LAST_ACK";
	case 0x0A: return "LISTENING";
	case 0x0B: return "CLOSING";
	case 0x0C: return "SYN_RCVD";
	default: return "?";
	}
}

/* "0100007F:0016" as /proc/net/tcp writes an address: the address's words as the kernel holds them, each in hexadecimal,
   then the port. */
static bool format_address(dd_arena* arena, const dd_string text, const bool ipv6, bool* unspecified, dd_string* out)
{
	size_t colon = 0;
	while (colon < text.len && text.p[colon] != ':')
	{
		++colon;
	}
	if (colon == text.len)
	{
		return false;
	}
	const dd_string hex = dd_string_make(text.p, colon);
	uint64_t port = 0;
	if (!parse_u64(dd_string_make(text.p + colon + 1, text.len - colon - 1), 16, &port))
	{
		return false;
	}
	if (hex.len != (size_t)(ipv6 ? 32 : 8))
	{
		return false;
	}

	uint32_t words[4] = {0, 0, 0, 0};
	for (size_t i = 0; i < hex.len / 8; ++i)
	{
		uint64_t word = 0;
		if (!parse_u64(dd_string_make(hex.p + i * 8, 8), 16, &word))
		{
			return false;
		}
		words[i] = (uint32_t)word;
	}
	*unspecified = words[0] == 0 && words[1] == 0 && words[2] == 0 && words[3] == 0 && port == 0;

	char ip[INET6_ADDRSTRLEN];
	char address_text[INET6_ADDRSTRLEN + 16];
	int length = 0;
	if (ipv6)
	{
		struct in6_addr address;
		memcpy(&address, words, sizeof address);
		if (inet_ntop(AF_INET6, &address, ip, sizeof ip) == NULL)
		{
			return false;
		}
		length = snprintf(address_text, sizeof address_text, "[%s]:%" PRIu64, ip, port);
	}
	else
	{
		struct in_addr address;
		memcpy(&address, words, sizeof address);
		if (inet_ntop(AF_INET, &address, ip, sizeof ip) == NULL)
		{
			return false;
		}
		length = snprintf(address_text, sizeof address_text, "%s:%" PRIu64, ip, port);
	}
	if (length < 0 || (size_t)length >= sizeof address_text)
	{
		return false;
	}
	*out = dd_arena_string(arena, dd_string_make((const uint8_t*)address_text, (size_t)length));
	return out->p != NULL;
}

static int compare_owner(const void* left, const void* right)
{
	const sm_pid_value* a = left;
	const sm_pid_value* b = right;
	if (a->value != b->value)
	{
		return a->value < b->value ? -1 : 1;
	}
	return a->pid < b->pid ? -1 : a->pid > b->pid ? 1 : 0;
}

/* Shared sockets keep the first (lowest PID) owner, as in the process list. */
static uint32_t socket_owner(const sm_list* owners, const uint64_t inode)
{
	const sm_pid_value* items = (const sm_pid_value*)owners->items;
	size_t low = 0;
	size_t high = owners->count;
	while (low < high)
	{
		const size_t mid = low + (high - low) / 2;
		if (items[mid].value < inode)
		{
			low = mid + 1;
		}
		else
		{
			high = mid;
		}
	}
	return low < owners->count && items[low].value == inode ? items[low].pid : 0;
}

/* The process holding each socket, by inode, among those whose descriptors this user can read. */
static void socket_owners(dd_arena* arena, const sm_list* pids, sm_list* owners)
{
	sm_list_init(owners, sizeof(sm_pid_value), _Alignof(sm_pid_value));
	for (size_t i = 0; i < pids->count; ++i)
	{
		const uint32_t pid = ((const sm_pid_value*)pids->items)[i].pid;
		char folder[64];
		snprintf(folder, sizeof folder, "/proc/%" PRIu32 "/fd", pid);
		DIR* const descriptors = opendir(folder);
		if (descriptors == NULL)
		{
			continue;
		}
		const struct dirent* entry;
		while ((entry = readdir(descriptors)) != NULL)
		{
			if (entry->d_name[0] == '.')
			{
				continue;
			}
			struct stat info;
			if (fstatat(dirfd(descriptors), entry->d_name, &info, 0) != 0 || !S_ISSOCK(info.st_mode))
			{
				continue;
			}
			sm_pid_value* slot = sm_list_push(arena, owners);
			if (slot == NULL)
			{
				closedir(descriptors);
				return;
			}
			slot->pid = pid;
			slot->value = (uint64_t)info.st_ino;
		}
		closedir(descriptors);
	}
	if (owners->count > 1)
	{
		qsort(owners->items, owners->count, sizeof(sm_pid_value), compare_owner);
	}
}

/* ---- The performance monitor ---------------------------------------------------------------------------------------- */

static void collect_hardware(dd_arena* scratch)
{
	dd_string cpuinfo;
	if (read_file(scratch, "/proc/cpuinfo", &cpuinfo))
	{
		/* x86 names the processor's model; Arm boards often name only the machine. */
		const char* const names[] = {"model name", "Model", "Hardware"};
		for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
		{
			dd_string value;
			if (field(cpuinfo, names[i], ':', &value) && value.len != 0)
			{
				monitor.hardware.cpu_name = dd_arena_string(&monitor.strings, value);
				break;
			}
		}
		dd_string mhz;
		double speed = 0.0;
		if (field(cpuinfo, "cpu MHz", ':', &mhz) && parse_decimal(mhz, &speed))
		{
			monitor.hardware.cpu_mhz = (uint32_t)lround(speed);
		}
	}

	/* The rated speed where cpufreq knows it, as Windows reports, rather than the moment's. */
	const char* const frequency_paths[] = {"/sys/devices/system/cpu/cpu0/cpufreq/base_frequency",
	                                       "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"};
	for (size_t i = 0; i < sizeof frequency_paths / sizeof frequency_paths[0]; ++i)
	{
		dd_string text;
		uint64_t khz = 0;
		if (read_file(scratch, frequency_paths[i], &text) && parse_u64(trim(text), 10, &khz) && khz > 0)
		{
			monitor.hardware.cpu_mhz = (uint32_t)(khz / 1000);
			break;
		}
	}

	const long cores = sysconf(_SC_NPROCESSORS_ONLN);
	monitor.hardware.logical_cores = cores > 0 ? (uint32_t)cores : 0;
	monitor.hardware.gpu_name = gpu_name(&monitor.strings, scratch);
	monitor.hardware.system_drive = '/';
	uint64_t total = 0;
	uint64_t free_bytes = 0;
	if (root_disk_space(&total, &free_bytes))
	{
		monitor.hardware.disk_total_bytes = total;
		monitor.hardware.disk_free_bytes = free_bytes;
	}
}

bool sm_monitor_initialize(const dd_allocator* alloc)
{
	dd_arena* const arena = &monitor.strings;
	if (monitor.initialized)
	{
		return true;
	}
	monitor.alloc = alloc;
	dd_arena_init_growable(arena, alloc, 0);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, monitor.alloc, 0);
	collect_hardware(&scratch);
	find_gpu_busy_path();
	monitor.has_cpu = read_cpu_times(&scratch, &monitor.cpu, monitor.cores, &monitor.core_count);
	monitor.disk_count = read_disk_busy(&scratch, monitor.disks);
	monitor.has_network = read_network_bytes(&scratch, &monitor.received_bytes, &monitor.sent_bytes);
	clock_gettime(CLOCK_MONOTONIC, &monitor.sampled);
	monitor.cpu_at = monitor.sampled;
	dd_arena_free(&scratch);
	monitor.initialized = true;
	return monitor.has_cpu;
}

const sm_hardware* sm_monitor_hardware(void)
{
	return &monitor.hardware;
}

/* Nothing is held open between samples here: only the hardware's text is given back. */
void sm_monitor_shutdown(void)
{
	dd_arena_free(&monitor.strings);
	memset(&monitor, 0, sizeof monitor);
}

/* The nanoseconds from then to now, zero where the clock went back. */
static uint64_t elapsed_between(const struct timespec then, const struct timespec now)
{
	const int64_t total = ((int64_t)now.tv_sec - (int64_t)then.tv_sec) * INT64_C(1000000000) +
	                      ((int64_t)now.tv_nsec - (int64_t)then.tv_nsec);
	return total > 0 ? (uint64_t)total : 0;
}

void sm_monitor_sample(sm_sample* out)
{
	memset(out, 0, sizeof *out);
	if (!monitor.initialized)
	{
		sm_monitor_initialize(monitor.alloc);
	}
	dd_arena scratch;
	dd_arena_init_growable(&scratch, monitor.alloc, 0);

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	const uint64_t elapsed_ns = elapsed_between(monitor.sampled, now);
	/* The rates measure from the baseline, which only moves when they are taken: a sample closer than SM_MIN_RATE_NS to it
	   leaves the baseline, so the first sample after start-up and a fast refresh never measure a moment. */
	const bool long_enough = elapsed_ns >= SM_MIN_RATE_NS;
	const bool rebase = long_enough || !monitor.has_network;

	sm_cpu_times times;
	sm_cpu_times cores[SM_MAX_CORES];
	uint32_t core_count = 0;
	if (read_cpu_times(&scratch, &times, cores, &core_count))
	{
		/* CPU time is a share of the ticks over an interval of at least SM_MIN_RATE_NS, from the reading that last set
		   the baseline: a sample closer than that to it leaves the baseline, so it never measures a moment. */
		const bool cpu_long_enough = monitor.has_cpu && elapsed_between(monitor.cpu_at, now) >= SM_MIN_RATE_NS;
		if (cpu_long_enough && times.total > monitor.cpu.total)
		{
			monitor.cpu_percent = busy_share(&times, &monitor.cpu);
			for (uint32_t i = 0; i < core_count; ++i)
			{
				/* A processor brought on or taken off line moves the others: they start again. */
				monitor.core_percent[i] = core_count == monitor.core_count
				                              ? sm_whole_percent(busy_share(&cores[i], &monitor.cores[i]))
				                              : 0;
			}
		}
		out->cpu_percent = monitor.cpu_percent;
		out->core_count = core_count;
		memcpy(out->core_percent, monitor.core_percent, core_count);
		if (!monitor.has_cpu || cpu_long_enough)
		{
			monitor.cpu = times;
			memcpy(monitor.cores, cores, core_count * sizeof cores[0]);
			monitor.core_count = core_count;
			monitor.cpu_at = now;
			monitor.has_cpu = true;
		}
	}

	/* The busiest disk's share of the time it was doing I/O. */
	sm_disk_busy disks[SM_MAX_DISKS];
	const size_t disk_count = read_disk_busy(&scratch, disks);
	if (long_enough)
	{
		uint64_t read_bytes = 0;
		uint64_t written_bytes = 0;
		for (size_t i = 0; i < disk_count; ++i)
		{
			for (size_t j = 0; j < monitor.disk_count; ++j)
			{
				if (strcmp(disks[i].name, monitor.disks[j].name) != 0 || disks[i].busy_ms < monitor.disks[j].busy_ms)
				{
					continue;
				}
				const double busy_ns_per_second = sm_counter_rate((disks[i].busy_ms - monitor.disks[j].busy_ms) *
				                                                      UINT64_C(1000000),
				                                                  elapsed_ns);
				const double percent = busy_ns_per_second / 1e9 * 100.0;
				if (disks[i].read_bytes >= monitor.disks[j].read_bytes &&
				    disks[i].written_bytes >= monitor.disks[j].written_bytes)
				{
					read_bytes += disks[i].read_bytes - monitor.disks[j].read_bytes;
					written_bytes += disks[i].written_bytes - monitor.disks[j].written_bytes;
				}
				if (percent > out->disk_percent)
				{
					out->disk_percent = percent;
				}
			}
		}
		monitor.disk_percent = out->disk_percent;
		monitor.disk_read_rate = sm_counter_rate(read_bytes, elapsed_ns);
		monitor.disk_written_rate = sm_counter_rate(written_bytes, elapsed_ns);
	}
	else
	{
		out->disk_percent = monitor.disk_percent;
	}

	out->has_disk_rates = disk_count != 0;
	out->disk_read_per_second = monitor.disk_read_rate;
	out->disk_written_per_second = monitor.disk_written_rate;

	uint64_t received = 0;
	uint64_t sent = 0;
	if (read_network_bytes(&scratch, &received, &sent))
	{
		if (long_enough)
		{
			const bool measured = monitor.has_network && received >= monitor.received_bytes &&
			                      sent >= monitor.sent_bytes;
			monitor.received_rate = measured ? sm_counter_rate(received - monitor.received_bytes, elapsed_ns) : 0.0;
			monitor.sent_rate = measured ? sm_counter_rate(sent - monitor.sent_bytes, elapsed_ns) : 0.0;
		}
		out->network_received_per_second = monitor.received_rate;
		out->network_sent_per_second = monitor.sent_rate;
		out->network_bytes_per_second = monitor.received_rate + monitor.sent_rate;
		if (rebase)
		{
			monitor.received_bytes = received;
			monitor.sent_bytes = sent;
			monitor.has_network = true;
		}
	}
	else
	{
		/* No baseline across a failed read: the next good one starts a new interval rather than measuring the
		   counters' whole total as one. */
		monitor.has_network = false;
		monitor.received_rate = 0.0;
		monitor.sent_rate = 0.0;
	}
	if (rebase)
	{
		memcpy(monitor.disks, disks, sizeof disks[0] * disk_count);
		monitor.disk_count = disk_count;
		monitor.sampled = now;
	}

	read_gpu_temperature(&scratch, out);
	if (monitor.gpu_busy[0] != '\0')
	{
		dd_string text;
		uint64_t busy = 0;
		if (read_file(&scratch, monitor.gpu_busy, &text) && parse_u64(trim(text), 10, &busy))
		{
			out->gpu_available = true;
			out->gpu_percent = busy > 100 ? 100.0 : (double)busy;
		}
		out->gpu_memory_used = gpu_memory(&scratch, "mem_info_vram_used");
		out->gpu_memory_total = gpu_memory(&scratch, "mem_info_vram_total");
	}

	/* The kernel's open file descriptions are its handles: file-nr is allocated, unused, maximum. */
	dd_string files;
	if (read_file(&scratch, "/proc/sys/fs/file-nr", &files))
	{
		size_t pos = 0;
		dd_string word;
		uint64_t handles = 0;
		if (next_word(trim(files), &pos, &word) && parse_u64(word, 10, &handles))
		{
			out->handle_count = handles;
		}
	}

	dd_string meminfo;
	if (read_file(&scratch, "/proc/meminfo", &meminfo))
	{
		out->memory_total_bytes = meminfo_bytes(meminfo, "MemTotal");
		out->memory_available_bytes = meminfo_bytes(meminfo, "MemAvailable");
		if (out->memory_total_bytes > 0)
		{
			const uint64_t available = out->memory_available_bytes < out->memory_total_bytes
			                               ? out->memory_available_bytes
			                               : out->memory_total_bytes;
			out->memory_load = (uint32_t)((out->memory_total_bytes - available) * 100 / out->memory_total_bytes);
		}
	}

	uint64_t total = 0;
	uint64_t free_bytes = 0;
	if (root_disk_space(&total, &free_bytes))
	{
		out->disk_total_bytes = total;
		out->disk_free_bytes = free_bytes;
		monitor.hardware.disk_total_bytes = total;
		monitor.hardware.disk_free_bytes = free_bytes;
	}
	dd_arena_free(&scratch);
}

/* ---- Snapshots -------------------------------------------------------------------------------------------------------- */

static dd_string after_prefix(dd_string line, dd_string prefix)
{
	return starts_with(line, prefix) ? trim(dd_string_make(line.p + prefix.len, line.len - prefix.len))
	                                 : dd_string_make(NULL, 0);
}

static void read_process_io(dd_arena* scratch, sm_process* p)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/io", p->pid);
	dd_string text;
	if (!read_file(scratch, path, &text))
	{
		return;
	}
	uint64_t read_bytes = 0;
	uint64_t write_bytes = 0;
	bool has_read = false;
	bool has_write = false;
	dd_string line;
	size_t pos = 0;
	while (next_line(text, &pos, &line))
	{
		const dd_string read = after_prefix(line, dd_string_cstr("read_bytes:"));
		const dd_string write = after_prefix(line, dd_string_cstr("write_bytes:"));
		has_read = has_read || (read.len != 0 && parse_u64(read, 10, &read_bytes));
		has_write = has_write || (write.len != 0 && parse_u64(write, 10, &write_bytes));
	}
	if (has_read && has_write)
	{
		p->counters |= SM_PROCESS_HAS_IO;
		p->io_bytes = read_bytes + write_bytes;
	}
}

static bool read_drm_times(dd_arena* arena, sm_list* times, dd_string text, unsigned int node)
{
	uint64_t client = 0;
	dd_string device = {0};
	dd_string line;
	size_t pos = 0;
	bool has_client = false;
	while (next_line(text, &pos, &line))
	{
		const dd_string id = after_prefix(line, dd_string_cstr("drm-client-id:"));
		if (id.len != 0)
		{
			has_client = parse_u64(id, 10, &client);
		}
		const dd_string pdev = after_prefix(line, dd_string_cstr("drm-pdev:"));
		if (pdev.len != 0)
		{
			device = pdev;
		}
	}
	if (!has_client)
	{
		return true;
	}
	char fallback[32];
	if (device.len == 0)
	{
		snprintf(fallback, sizeof fallback, "%u", node);
		device = dd_string_cstr(fallback);
	}
	const dd_string prefix = dd_string_cstr("drm-engine-");
	pos = 0;
	while (next_line(text, &pos, &line))
	{
		if (!starts_with(line, prefix))
		{
			continue;
		}
		size_t colon = prefix.len;
		while (colon < line.len && line.p[colon] != ':')
		{
			++colon;
		}
		if (colon == prefix.len || colon == line.len)
		{
			continue;
		}
		const dd_string rest = trim(dd_string_make(line.p + colon + 1, line.len - colon - 1));
		size_t at = 0;
		dd_string amount;
		dd_string units;
		uint64_t ns;
		if (!next_word(rest, &at, &amount) || !parse_u64(amount, 10, &ns) || !next_word(rest, &at, &units) ||
		    !dd_string_eq(units, dd_string_cstr("ns")))
		{
			continue;
		}
		const dd_string name = dd_string_make(line.p + prefix.len, colon - prefix.len);
		char key[128];
		if (device.len > 32 || name.len > 80)
		{
			continue;
		}
		snprintf(key, sizeof key, "%.*s/%.*s", (int)device.len, (const char*)device.p, (int)name.len,
		         (const char*)name.p);
		sm_gpu_time* time = sm_list_push(arena, times);
		if (time == NULL)
		{
			return false;
		}
		*time = (sm_gpu_time){sm_identity(dd_string_cstr(key)), client, ns};
	}
	return true;
}

typedef struct sm_tcp_socket
{
	uint64_t inode;
	sm_socket_bytes sample;
} sm_tcp_socket;

static int compare_socket_inode(const void* left, const void* right)
{
	const uint64_t a = ((const sm_tcp_socket*)left)->inode;
	const uint64_t b = ((const sm_tcp_socket*)right)->inode;
	return a < b ? -1 : a > b ? 1 : 0;
}

static int compare_socket_id(const void* left, const void* right)
{
	const uint64_t a = ((const sm_socket_bytes*)left)->id;
	const uint64_t b = ((const sm_socket_bytes*)right)->id;
	return a < b ? -1 : a > b ? 1 : 0;
}

static bool append_socket(dd_arena* arena, sm_list* sockets, const uint8_t* data, size_t size)
{
	struct inet_diag_msg msg;
	if (size < sizeof msg)
	{
		return false;
	}
	memcpy(&msg, data, sizeof msg);
	if (msg.idiag_inode == 0 || msg.idiag_state == 10) /* TCP_LISTEN: the accepted sockets carry the traffic */
	{
		return true;
	}
	for (size_t at = sizeof msg; size - at >= sizeof(struct rtattr);)
	{
		struct rtattr a;
		memcpy(&a, data + at, sizeof a);
		if (a.rta_len < sizeof a || a.rta_len > size - at)
		{
			return false;
		}
		if (a.rta_type == INET_DIAG_INFO)
		{
			struct tcp_info info = {0};
			const size_t len = a.rta_len - sizeof a;
			/* A kernel whose tcp_info predates the byte counters gives this socket none. */
			if (len < offsetof(struct tcp_info, tcpi_bytes_received) + sizeof info.tcpi_bytes_received)
			{
				return true;
			}
			memcpy(&info, data + at + sizeof a, len < sizeof info ? len : sizeof info);
			sm_tcp_socket* socket = sm_list_push(arena, sockets);
			if (socket == NULL)
			{
				return false;
			}
			const uint64_t id = ((uint64_t)msg.id.idiag_cookie[1] << 32) | msg.id.idiag_cookie[0];
			*socket = (sm_tcp_socket){msg.idiag_inode, {id, info.tcpi_bytes_acked + info.tcpi_bytes_received}};
			return true;
		}
		const size_t aligned = ((size_t)a.rta_len + 3) & ~(size_t)3;
		if (aligned > size - at)
		{
			break;
		}
		at += aligned;
	}
	/* No tcp_info: a TIME_WAIT or SYN_RECV socket, which the kernel describes without one and which moves nothing this
	   sample. It is skipped, not taken as a malformed message, which would fail the whole dump. */
	return true;
}

static bool dump_tcp_sockets(int fd, uint8_t family, dd_slice_u8 buffer, dd_arena* arena, sm_list* sockets)
{
	struct
	{
		struct nlmsghdr head;
		struct inet_diag_req_v2 query;
	} request = {0};
	request.head.nlmsg_len = sizeof request;
	request.head.nlmsg_type = SOCK_DIAG_BY_FAMILY;
	request.head.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	request.query.sdiag_family = family;
	request.query.sdiag_protocol = IPPROTO_TCP;
	request.query.idiag_ext = 1 << (INET_DIAG_INFO - 1);
	request.query.idiag_states = UINT32_MAX;
	const struct sockaddr_nl kernel = {.nl_family = AF_NETLINK};
	if (sendto(fd, &request, sizeof request, 0, (const struct sockaddr*)&kernel, sizeof kernel) !=
	    (ssize_t)sizeof request)
	{
		return false;
	}
	for (;;)
	{
		struct sockaddr_nl sender = {0};
		socklen_t sender_size = sizeof sender;
		const ssize_t read = recvfrom(fd, buffer.p, buffer.len, MSG_TRUNC, (struct sockaddr*)&sender, &sender_size);
		if (read <= 0 || (size_t)read > buffer.len || sender_size != sizeof sender || sender.nl_pid != 0)
		{
			return false;
		}
		const size_t size = (size_t)read;
		size_t at = 0;
		while (size - at >= sizeof(struct nlmsghdr))
		{
			struct nlmsghdr h;
			memcpy(&h, buffer.p + at, sizeof h);
			if (h.nlmsg_len < sizeof h || h.nlmsg_len > size - at || (h.nlmsg_flags & NLM_F_DUMP_INTR) != 0)
			{
				return false;
			}
			const size_t len = h.nlmsg_len - sizeof h;
			const uint8_t* data = buffer.p + at + sizeof h;
			if (h.nlmsg_type == NLMSG_DONE)
			{
				int error = 0;
				if (len >= sizeof error)
				{
					memcpy(&error, data, sizeof error);
				}
				return error == 0;
			}
			if (h.nlmsg_type != SOCK_DIAG_BY_FAMILY || !append_socket(arena, sockets, data, len))
			{
				return false;
			}
			const size_t aligned = ((size_t)h.nlmsg_len + 3) & ~(size_t)3;
			if (aligned > size - at)
			{
				break;
			}
			at += aligned;
		}
	}
}

static bool read_tcp_sockets(dd_arena* arena, sm_list* sockets)
{
	sm_list_init(sockets, sizeof(sm_tcp_socket), _Alignof(sm_tcp_socket));
	const int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_SOCK_DIAG);
	if (fd < 0)
	{
		return false;
	}
	const struct timeval timeout = {.tv_usec = 100000};
	dd_slice_u8 buffer = dd_arena_bytes(arena, 32 * 1024);
	const bool okay = buffer.p != NULL && setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0 &&
	                  dump_tcp_sockets(fd, AF_INET, buffer, arena, sockets) &&
	                  dump_tcp_sockets(fd, AF_INET6, buffer, arena, sockets);
	close(fd);
	if (okay && sockets->count > 1)
	{
		qsort(sockets->items, sockets->count, sizeof(sm_tcp_socket), compare_socket_inode);
	}
	return okay;
}

dd_status sm_process_network_status(dd_error* error)
{
	if (!monitor.tcp_readable)
	{
		return dd_fail(error, DD_IO, dd_string_cstr("Reading Linux TCP socket counters failed."));
	}
	if (error != NULL)
	{
		*error = (dd_error){0};
	}
	return DD_OK;
}

static bool same_network_namespace(uint32_t pid, const struct stat* own)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/ns/net", pid);
	struct stat other;
	return stat(path, &other) == 0 && other.st_dev == own->st_dev && other.st_ino == own->st_ino;
}

static bool read_process_fds(dd_arena* arena, dd_arena* scratch, sm_process* p, bool gpu, const sm_list* tcp)
{
	char fds[64];
	snprintf(fds, sizeof fds, "/proc/%" PRIu32 "/fd", p->pid);
	DIR* const dir = opendir(fds);
	if (dir == NULL)
	{
		return true;
	}
	sm_list times;
	sm_list_init(&times, sizeof(sm_gpu_time), _Alignof(sm_gpu_time));
	sm_list sockets;
	sm_list_init(&sockets, sizeof(sm_socket_bytes), _Alignof(sm_socket_bytes));
	bool complete = true;
	bool network_complete = tcp != NULL;
	while (complete)
	{
		errno = 0;
		const struct dirent* entry = readdir(dir);
		if (entry == NULL)
		{
			network_complete = network_complete && errno == 0;
			break;
		}
		struct stat info;
		if (entry->d_name[0] == '.')
		{
			continue;
		}
		if (fstatat(dirfd(dir), entry->d_name, &info, 0) != 0)
		{
			network_complete = network_complete && errno == ENOENT;
			continue;
		}
		if (tcp != NULL && tcp->count != 0 && S_ISSOCK(info.st_mode))
		{
			const sm_tcp_socket key = {.inode = (uint64_t)info.st_ino};
			const sm_tcp_socket* socket = bsearch(&key, tcp->items, tcp->count, sizeof key, compare_socket_inode);
			if (socket != NULL)
			{
				sm_socket_bytes* sample = sm_list_push(arena, &sockets);
				complete = sample != NULL;
				if (!complete)
				{
					break;
				}
				*sample = socket->sample;
			}
		}
		if (!gpu || !S_ISCHR(info.st_mode) || major(info.st_rdev) != 226)
		{
			continue;
		}
		char path[128];
		const int n = snprintf(path, sizeof path, "/proc/%" PRIu32 "/fdinfo/%s", p->pid, entry->d_name);
		if (n < 0 || (size_t)n >= sizeof path)
		{
			continue;
		}
		const dd_arena_mark mark = dd_arena_save(scratch);
		dd_string text;
		if (read_file(scratch, path, &text))
		{
			complete = read_drm_times(arena, &times, text, minor(info.st_rdev));
		}
		dd_arena_restore(scratch, mark);
	}
	closedir(dir);
	if (times.count > 1)
	{
		sm_gpu_time* sorted = (sm_gpu_time*)times.items;
		qsort(sorted, times.count, sizeof *sorted, sm_gpu_time_compare);
		size_t used = 1;
		for (size_t i = 1; i < times.count; ++i)
		{
			sm_gpu_time* previous = &sorted[used - 1];
			if (sm_gpu_time_compare(previous, &sorted[i]) != 0)
			{
				sorted[used++] = sorted[i];
			}
			else if (sorted[i].busy_ns > previous->busy_ns)
			{
				previous->busy_ns = sorted[i].busy_ns;
			}
		}
		times.count = used;
	}
	p->gpu_times = (const sm_gpu_time*)times.items;
	p->gpu_time_count = times.count;
	if (network_complete)
	{
		sm_socket_bytes* sorted = (sm_socket_bytes*)sockets.items;
		size_t used = sockets.count;
		if (used > 1)
		{
			qsort(sorted, used, sizeof *sorted, compare_socket_id);
			used = 1;
			for (size_t i = 1; i < sockets.count; ++i)
			{
				if (sorted[i].id != sorted[used - 1].id)
				{
					sorted[used++] = sorted[i];
				}
			}
		}
		p->counters |= SM_PROCESS_HAS_NETWORK;
		p->sockets = sorted;
		p->socket_count = used;
	}
	return complete;
}

/* Every process. A light listing has the usage /proc gives cheaply: no path, GPU time or traffic. */
static dd_status snapshot(dd_arena* arena, const bool usage, const bool light, sm_process_slice* out)
{
	sm_list result;
	sm_list pids;
	sm_list_init(&result, sizeof(sm_process), _Alignof(sm_process));
	out->p = NULL;
	out->len = 0;
	dd_arena scratch;
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	const long page_size = sysconf(_SC_PAGESIZE);
	const long ticks = usage ? sysconf(_SC_CLK_TCK) : 0;
	dd_status status = process_ids(&scratch, &pids);
	const bool has_drm = usage && !light && access("/sys/class/drm", F_OK) == 0;
	sm_list sockets;
	struct stat own_net;
	const bool has_network = usage && !light && stat("/proc/self/ns/net", &own_net) == 0 &&
	                         read_tcp_sockets(&scratch, &sockets);
	if (usage && !light)
	{
		monitor.tcp_readable = has_network;
	}
	for (size_t i = 0; status == DD_OK && i < pids.count; ++i)
	{
		const uint32_t pid = ((const sm_pid_value*)pids.items)[i].pid;
		const dd_arena_mark mark = dd_arena_save(&scratch);
		sm_process_stat stat;
		if (read_stat(&scratch, pid, &stat))
		{
			sm_process process;
			memset(&process, 0, sizeof process);
			process.pid = pid;
			process.parent_pid = stat.parent_pid;
			process.created = stat.start_time;
			if (!light)
			{
				process.path = executable_path(arena, pid);
			}
			process.name = dd_arena_string(arena, process_name(&scratch, pid, process.path, stat.name));
			process.working_set = page_size > 0 ? stat.resident_pages * (uint64_t)page_size : 0;
			process.memory_bytes = process.working_set;
			if (page_size > 0)
			{
				process.counters |= SM_PROCESS_HAS_MEMORY | SM_PROCESS_HAS_WORKING_SET;
			}
			if (usage)
			{
				if (stat.has_cpu && ticks > 0)
				{
					const uint64_t hz = (uint64_t)ticks;
					process.cpu_ns = stat.cpu_ticks / hz * UINT64_C(1000000000) +
					                 stat.cpu_ticks % hz * UINT64_C(1000000000) / hz;
					process.counters |= SM_PROCESS_HAS_CPU;
				}
				read_process_io(&scratch, &process);
				const sm_list* tcp = has_network && same_network_namespace(pid, &own_net) ? &sockets : NULL;
				if ((has_drm || tcp != NULL) && !read_process_fds(arena, &scratch, &process, has_drm, tcp))
				{
					status = DD_NO_MEMORY;
				}
			}
			sm_process* slot = sm_list_push(arena, &result);
			if (slot == NULL)
			{
				status = DD_NO_MEMORY;
			}
			else
			{
				*slot = process;
			}
		}
		dd_arena_restore(&scratch, mark);
	}
	dd_arena_free(&scratch);
	if (status != DD_OK)
	{
		return status;
	}
	out->p = (sm_process*)result.items;
	out->len = result.count;
	return DD_OK;
}

dd_status sm_snapshot_processes(dd_arena* arena, const bool usage, sm_process_slice* out)
{
	return snapshot(arena, usage, false, out);
}

dd_status sm_snapshot_loads(dd_arena* arena, sm_process_slice* out)
{
	return snapshot(arena, true, true, out);
}

dd_status sm_snapshot_modules(const uint32_t pid, dd_arena* arena, sm_module_slice* out)
{
	/* Each file mapped into the process, from the lowest address it is mapped at to the highest, in the order the map
	   first reaches it: the executable, then the libraries. */
	sm_list result;
	sm_list spans;
	sm_list_init(&result, sizeof(sm_module), _Alignof(sm_module));
	out->p = NULL;
	out->len = 0;
	dd_arena scratch;
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	char path[64];
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/maps", pid);
	dd_string maps;
	dd_status status = read_file_status(&scratch, path, &maps);
	if (status != DD_OK)
	{
		dd_arena_free(&scratch);
		return status;
	}
	sm_list_init(&spans, sizeof(sm_span), _Alignof(sm_span));
	dd_string line;
	size_t pos = 0;
	while (next_line(maps, &pos, &line))
	{
		size_t at = 0;
		dd_string words[6];
		size_t found = 0;
		dd_string word;
		while (found < 6 && next_word(line, &at, &word))
		{
			words[found++] = word;
		}
		if (found < 6 || words[5].p[0] != '/')
		{
			continue;
		}
		/* A path holding spaces is split into words; it runs from the sixth to the end of the line. */
		const dd_string file = dd_string_make(words[5].p, (size_t)(line.p + line.len - words[5].p));
		size_t dash = 0;
		while (dash < words[0].len && words[0].p[dash] != '-')
		{
			++dash;
		}
		if (dash == words[0].len)
		{
			continue;
		}
		uint64_t start = 0;
		uint64_t end = 0;
		if (!parse_u64(dd_string_make(words[0].p, dash), 16, &start) ||
		    !parse_u64(dd_string_make(words[0].p + dash + 1, words[0].len - dash - 1), 16, &end) || end < start)
		{
			continue;
		}

		size_t index = 0;
		while (index < result.count && !dd_string_eq(((const sm_module*)result.items)[index].path, file))
		{
			++index;
		}
		if (index == result.count)
		{
			sm_module* module = sm_list_push(arena, &result);
			sm_span* span = sm_list_push(&scratch, &spans);
			if (module == NULL || span == NULL)
			{
				status = DD_NO_MEMORY;
				break;
			}
			module->path = dd_arena_string(arena, file);
			const dd_string name = base_name(file);
			module->name = dd_arena_string(arena, name);
			if (module->path.len == 0 || module->name.len != name.len)
			{
				status = DD_NO_MEMORY;
				break;
			}
			span->start = start;
			span->end = end;
		}
		else
		{
			sm_span* span = (sm_span*)spans.items + index;
			if (start < span->start)
			{
				span->start = start;
			}
			if (end > span->end)
			{
				span->end = end;
			}
		}
	}
	if (status != DD_OK)
	{
		dd_arena_free(&scratch);
		return status;
	}
	for (size_t i = 0; i < result.count; ++i)
	{
		const sm_span* span = (const sm_span*)spans.items + i;
		((sm_module*)result.items)[i].size = span->end - span->start;
	}
	dd_arena_free(&scratch);
	out->p = (sm_module*)result.items;
	out->len = result.count;
	return DD_OK;
}

dd_status sm_snapshot_network(dd_arena* arena, sm_connection_slice* out)
{
	static const struct
	{
		const char* path;
		const char* protocol;
		bool ipv6;
		bool tcp;
	} tables[] = {{"/proc/net/tcp", "TCP", false, true},
	              {"/proc/net/tcp6", "TCPv6", true, true},
	              {"/proc/net/udp", "UDP", false, false},
	              {"/proc/net/udp6", "UDPv6", true, false}};

	sm_list result;
	sm_list pids;
	sm_list owners;
	sm_list_init(&result, sizeof(sm_connection), _Alignof(sm_connection));
	out->p = NULL;
	out->len = 0;

	dd_arena scratch;
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	const dd_status listed = process_ids(&scratch, &pids);
	if (listed != DD_OK)
	{
		dd_arena_free(&scratch);
		return listed;
	}
	socket_owners(&scratch, &pids, &owners);
	if (scratch.failed)
	{
		dd_arena_free(&scratch);
		return DD_NO_MEMORY;
	}

	bool any_table = false;
	for (size_t t = 0; t < sizeof tables / sizeof tables[0]; ++t)
	{
		dd_string text;
		const dd_status status = read_file_status(&scratch, tables[t].path, &text);
		if (status == DD_NOT_FOUND)
		{
			continue;
		}
		if (status != DD_OK)
		{
			dd_arena_free(&scratch);
			return status;
		}
		any_table = true;
		dd_string line;
		size_t pos = 0;
		bool header = true;
		while (next_line(text, &pos, &line))
		{
			if (header)
			{
				header = false;
				continue;
			}
			size_t at = 0;
			dd_string words[10];
			size_t found = 0;
			dd_string word;
			while (found < 10 && next_word(line, &at, &word))
			{
				words[found++] = word;
			}
			if (found < 10)
			{
				continue;
			}
			bool local_unspecified = false;
			bool remote_unspecified = false;
			dd_string local;
			dd_string remote;
			if (!format_address(arena, words[1], tables[t].ipv6, &local_unspecified, &local))
			{
				continue;
			}
			if (!format_address(arena, words[2], tables[t].ipv6, &remote_unspecified, &remote))
			{
				continue;
			}
			uint64_t state = 0;
			uint64_t inode = 0;
			parse_u64_or_zero(words[3], 16, &state);
			parse_u64_or_zero(words[9], 10, &inode);
			const uint32_t pid = inode == 0 ? 0 : socket_owner(&owners, inode);

			sm_connection connection;
			memset(&connection, 0, sizeof connection);
			connection.protocol = sm_text(arena, tables[t].protocol);
			connection.local_address = local;
			/* As Windows lists UDP, a socket with no peer has none to show. */
			connection.remote_address = !tables[t].tcp && remote_unspecified ? dd_string_cstr("*:*") : remote;
			if (tables[t].tcp)
			{
				connection.state = sm_text(arena, tcp_state_name(state));
			}
			connection.pid = pid;
			if (pid != 0)
			{
				const dd_arena_mark mark = dd_arena_save(&scratch);
				sm_process_stat stat;
				const bool has_stat = read_stat(&scratch, pid, &stat);
				const dd_string path = executable_path(&scratch, pid);
				connection.process_name = dd_arena_string(arena,
				                                          process_name(&scratch, pid, path,
				                                                       has_stat ? stat.name : dd_string_make(NULL, 0)));
				dd_arena_restore(&scratch, mark);
			}
			sm_connection* slot = sm_list_push(arena, &result);
			if (slot != NULL)
			{
				*slot = connection;
			}
		}
	}
	dd_arena_free(&scratch);
	out->p = (sm_connection*)result.items;
	out->len = result.count;
	return any_table ? DD_OK : DD_IO;
}

bool sm_lists_windows(void)
{
	return false;
}

void sm_window_keep_on_top(void* window)
{
	(void)SDL_SetWindowAlwaysOnTop((SDL_Window*)window, true);
}

bool sm_can_close_windows(void)
{
	return false;
}

bool sm_can_find_windows(void)
{
	return false;
}

uint64_t sm_finder_track(sm_window* out, dd_slice_u8 text)
{
	(void)text;
	memset(out, 0, sizeof *out);
	return 0;
}

void sm_finder_stop(void)
{
}

dd_status sm_snapshot_windows(dd_arena* arena, sm_window_slice* out)
{
	(void)arena;
	out->p = NULL;
	out->len = 0;
	return DD_OK;
}

dd_string sm_file_browser_name(void)
{
	return dd_string_cstr("File Manager");
}

/* Null when signal was sent to the listed process; denied and failed are what to say when it was not. */
static const char* signal_process(const sm_process* process, const int signal, const dd_allocator* alloc,
                                  const char* denied, const char* failed)
{
	const pid_t pid = (pid_t)process->pid;
	/* A pidfd holds the process itself, as a Windows handle does, so the start time read once it is open names the
	   process that is signalled, not one that has taken over its id. Kernels before 5.3 have none. */
	const int pidfd = (int)syscall(SYS_pidfd_open, pid, 0);
	if (pidfd < 0 && errno != ENOSYS)
	{
		return errno == ESRCH ? "The process has already exited." : "Could not open the process. Access may be denied.";
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, alloc, 0);
	sm_process_stat stat;
	const bool same = read_stat(&scratch, process->pid, &stat) && stat.start_time == process->created;
	dd_arena_free(&scratch);
	if (!same)
	{
		if (pidfd >= 0)
		{
			close(pidfd);
		}
		return "The process has exited since the list was refreshed.";
	}

	const int result = pidfd >= 0 ? (int)syscall(SYS_pidfd_send_signal, pidfd, signal, NULL, 0) : kill(pid, signal);
	const int reason = errno;
	if (pidfd >= 0)
	{
		close(pidfd);
	}
	if (result == 0)
	{
		return NULL;
	}
	return reason == EPERM ? denied : failed;
}

const char* sm_terminate_process(const sm_process* process, const dd_allocator* alloc)
{
	return signal_process(process, SIGKILL, alloc, "Could not terminate the process. Access is denied.",
	                      "Failed to terminate the process.");
}

const char* sm_suspend_process(const sm_process* process, const bool suspend, const dd_allocator* alloc)
{
	if ((pid_t)process->pid == getpid())
	{
		return "SysMate cannot suspend itself.";
	}
	return suspend ? signal_process(process, SIGSTOP, alloc, "Could not suspend the process. Access is denied.",
	                                "The process could not be suspended.")
	               : signal_process(process, SIGCONT, alloc, "Could not resume the process. Access is denied.",
	                                "The process could not be resumed.");
}

const char* sm_set_process_priority(const sm_process* process, const sm_priority priority, const dd_allocator* alloc)
{
	int nice_value;
	if (!sm_priority_to_nice(priority, &nice_value))
	{
		return "That priority cannot be set.";
	}
	/* Signal 0 sends nothing: it checks that this is still the listed process. */
	const char* gone = signal_process(process, 0, alloc, NULL, NULL);
	if (gone != NULL)
	{
		return gone;
	}
	if (setpriority(PRIO_PROCESS, (id_t)process->pid, nice_value) != 0)
	{
		return errno == EACCES || errno == EPERM ? "Could not change the priority. Access is denied."
		                                         : "The priority could not be changed.";
	}
	return NULL;
}

/* When the system started, in seconds of UTC, from /proc/stat; 0 when it does not say. */
static uint64_t boot_seconds(dd_arena* scratch)
{
	dd_string text;
	dd_string line;
	size_t pos = 0;
	uint64_t seconds = 0;
	if (read_file(scratch, "/proc/stat", &text))
	{
		while (next_line(text, &pos, &line))
		{
			if (line.len > 6 && memcmp(line.p, "btime ", 6) == 0)
			{
				(void)parse_u64(trim(dd_string_make(line.p + 6, line.len - 6)), 10, &seconds);
				break;
			}
		}
	}
	return seconds;
}

/* The process's state and its threads: the fields of its stat file that a listing has no use for. */
static void read_state(const uint32_t pid, dd_arena* scratch, sm_process_details* out)
{
	char path[64];
	dd_string text;
	dd_string word;
	size_t start;
	size_t pos = 0;
	size_t index = 0;
	uint64_t threads;
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/stat", pid);
	if (!read_file(scratch, path, &text))
	{
		return;
	}
	for (start = text.len; start > 0 && text.p[start - 1] != ')'; --start)
	{
	}
	const dd_string rest = dd_string_make(text.p + start, text.len - start);
	while (index <= 17 && next_word(rest, &pos, &word))
	{
		if (index == 0)
		{
			out->suspended = word.len != 0 && word.p[0] == 'T';
			out->has |= SM_DETAIL_SUSPENDED;
		}
		else if (index == 17 && parse_u64(word, 10, &threads))
		{
			out->threads = (uint32_t)threads;
			out->has |= SM_DETAIL_THREADS;
		}
		++index;
	}
}

bool sm_read_process_details(const sm_process* process, dd_arena* arena, sm_process_details* out)
{
	dd_arena scratch;
	sm_process_stat stat;
	char path[64];
	dd_string text;
	memset(out, 0, sizeof *out);
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	if (!read_stat(&scratch, process->pid, &stat) || stat.start_time != process->created)
	{
		dd_arena_free(&scratch);
		return false;
	}
	read_state(process->pid, &scratch, out);
	const uint64_t boot = boot_seconds(&scratch);
	const long ticks = sysconf(_SC_CLK_TCK);
	if (boot != 0 && ticks > 0)
	{
		out->started = sm_local_time_text((int64_t)(boot + stat.start_time / (uint64_t)ticks), arena);
	}
	errno = 0;
	const int nice_value = getpriority(PRIO_PROCESS, (id_t)process->pid);
	if (errno == 0)
	{
		out->priority = (uint32_t)sm_priority_of_nice(nice_value);
	}
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/fd", process->pid);
	DIR* files = opendir(path);
	if (files != NULL)
	{
		const struct dirent* entry;
		while ((entry = readdir(files)) != NULL)
		{
			out->handles += entry->d_name[0] != '.' ? 1u : 0u;
		}
		closedir(files);
		out->has |= SM_DETAIL_HANDLES;
	}
	snprintf(path, sizeof path, "/proc/%" PRIu32 "/cmdline", process->pid);
	if (read_file(&scratch, path, &text))
	{
		out->command_line = sm_join_arguments(text, arena);
	}
	dd_arena_free(&scratch);
	return true;
}

void sm_read_process_identity(const sm_process* process, const dd_allocator* alloc, sm_process_identity* out)
{
	char path[64];
	char buffer[4096];
	struct stat status;
	struct passwd record;
	struct passwd* found = NULL;
	(void)alloc;
	memset(out, 0, sizeof *out);
	snprintf(path, sizeof path, "/proc/%" PRIu32, process->pid);
	if (stat(path, &status) == 0 && getpwuid_r(status.st_uid, &record, buffer, sizeof buffer, &found) == 0 &&
	    found != NULL)
	{
		snprintf(out->user, sizeof out->user, "%s", record.pw_name);
	}
}

const char* sm_show_window_process(const sm_window* window, const dd_allocator* alloc)
{
	(void)alloc;
	(void)window;
	return "Other programs' windows are not listed on Linux.";
}

const char* sm_close_window(const sm_window* window, const dd_allocator* alloc)
{
	(void)alloc;
	(void)window;
	return "Other programs' windows are not listed on Linux.";
}

dd_status sm_system_summary(const sm_hardware* hardware, dd_arena* arena, sm_summary* out)
{
	sm_list rows;
	sm_list_init(&rows, sizeof(sm_summary_row), _Alignof(sm_summary_row));
	out->p = NULL;
	out->len = 0;
	dd_arena scratch;
	dd_arena_init_growable(&scratch, arena->alloc, 0);

	struct utsname system;
	memset(&system, 0, sizeof system);
	const bool named = uname(&system) == 0;
	if (named)
	{
		sm_summary_add(arena, &rows, "Computer Name", sm_text(arena, system.nodename));
	}

	dd_string user = dd_string_make(NULL, 0);
	uint8_t user_buf[256];
	dd_error env_err = {0};
	const struct passwd* account = getpwuid(geteuid());
	if (account != NULL)
	{
		user = dd_string_cstr(account->pw_name);
	}
	else if (sys_env_get(dd_string_cstr("USER"), dd_slice_u8_make(user_buf, sizeof user_buf), &user, NULL, &env_err) !=
	         DD_OK)
	{
		user = dd_string_make(NULL, 0);
	}
	if (user.len != 0)
	{
		sm_summary_add(arena, &rows, "User Name", dd_arena_string(arena, user));
	}

	dd_string os = dd_string_make(NULL, 0);
	dd_string release;
	if (read_file(&scratch, "/etc/os-release", &release))
	{
		dd_string pretty;
		if (field(release, "PRETTY_NAME", '=', &pretty))
		{
			if (pretty.len >= 2 && (pretty.p[0] == '"' || pretty.p[0] == '\'') &&
			    pretty.p[pretty.len - 1] == pretty.p[0])
			{
				pretty = dd_string_make(pretty.p + 1, pretty.len - 2);
			}
			os = dd_arena_string(arena, pretty);
		}
	}
	if (named)
	{
		char kernel[160];
		snprintf(kernel, sizeof kernel, "%s %s", system.sysname, system.release);
		if (os.len == 0)
		{
			os = sm_text(arena, kernel);
		}
		else
		{
			char combined[320];
			snprintf(combined, sizeof combined, "%.*s (%s)", (int)os.len, (const char*)os.p, kernel);
			os = sm_text(arena, combined);
		}
	}
	if (os.len != 0)
	{
		sm_summary_add(arena, &rows, "OS Version", os);
	}

	if (named)
	{
		const char* architecture = system.machine;
		if (strcmp(system.machine, "x86_64") == 0)
		{
			architecture = "x64";
		}
		else if (strcmp(system.machine, "aarch64") == 0)
		{
			architecture = "ARM64";
		}
		else if (strlen(system.machine) == 4 && system.machine[0] == 'i')
		{
			architecture = "x86";
		}
		sm_summary_add(arena, &rows, "Architecture", sm_text(arena, architecture));
	}
	if (hardware->cpu_name.len != 0)
	{
		sm_summary_add(arena, &rows, "Processor", hardware->cpu_name);
	}
	sm_summary_add(arena, &rows, "Logical Cores", sm_format_uint(arena, hardware->logical_cores));
	if (hardware->cpu_mhz > 0)
	{
		char speed[48];
		snprintf(speed, sizeof speed, "%.2f GHz", hardware->cpu_mhz / 1000.0);
		sm_summary_add(arena, &rows, "CPU Speed", sm_text(arena, speed));
	}
	if (hardware->gpu_name.len != 0)
	{
		sm_summary_add(arena, &rows, "Graphics", hardware->gpu_name);
	}

	dd_string meminfo;
	if (read_file(&scratch, "/proc/meminfo", &meminfo))
	{
		const uint64_t total = meminfo_bytes(meminfo, "MemTotal");
		const uint64_t available = meminfo_bytes(meminfo, "MemAvailable");
		if (total > 0)
		{
			sm_summary_add(arena, &rows, "Total RAM", sm_format_bytes(arena, total));
			sm_summary_add(arena, &rows, "Available RAM", sm_format_bytes(arena, available));
			char load[32];
			snprintf(load, sizeof load, "%" PRIu64 "%%",
			         (total - (available < total ? available : total)) * 100 / total);
			sm_summary_add(arena, &rows, "Memory Load", sm_text(arena, load));
		}
	}
	sm_summary_add_disk(arena, &rows, hardware);

	dd_string uptime;
	if (read_file(&scratch, "/proc/uptime", &uptime))
	{
		size_t pos = 0;
		dd_string word;
		double seconds = 0.0;
		if (next_word(uptime, &pos, &word) && parse_decimal(word, &seconds))
		{
			const uint64_t total = (uint64_t)seconds;
			char text[64];
			snprintf(text, sizeof text, "%" PRIu64 " hours, %" PRIu64 " minutes", total / 3600, total % 3600 / 60);
			sm_summary_add(arena, &rows, "System Uptime", sm_text(arena, text));
		}
	}

	dd_arena_free(&scratch);
	out->p = (sm_summary_row*)rows.items;
	out->len = rows.count;
	return DD_OK;
}

bool sm_lighting_initialize(const dd_allocator* alloc)
{
	(void)alloc;
	return true;
}

bool sm_lighting_supported(void)
{
	return false;
}

dd_status sm_lighting_snapshot(dd_arena* arena, sm_lighting_slice* out)
{
	(void)arena;
	out->p = NULL;
	out->len = 0;
	return DD_OK;
}

bool sm_lighting_poll(void)
{
	return false;
}

void sm_lighting_rescan(void)
{
}

void sm_lighting_stop(void)
{
}

const char* sm_lighting_apply(sm_lighting_device* device, const sm_lighting_state* state)
{
	(void)device;
	(void)state;
	return "USB HID RGB lighting control is supported on Windows alone.";
}
