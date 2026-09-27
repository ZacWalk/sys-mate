/* SysMate's macOS monitoring: sysctl (the routing table's interface records among them), Mach host statistics, IOKit and
   libproc. Everything it opens goes through libdesktop's sys layer. Every string and record it returns lives in the arena
   its caller gives; the one monitor is a static of this file. Built on macOS only, where it cannot be run from the other
   systems. Other programs' windows are Windows's alone: none are listed here. */

#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif

#include "native_internal.h"

#include <SDL3/SDL_video.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/mach_time.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <netinet/tcp_fsm.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/proc_info.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

enum
{
	SM_MAX_REGIONS = 16384,
	SM_MAX_INTERFACES = 64
};

/* One interface's cumulative bytes, as the system's interface records give them, kept apart from the others. */
typedef struct sm_interface_bytes
{
	uint32_t index;
	uint64_t received;
	uint64_t sent;
} sm_interface_bytes;

static struct
{
	sm_hardware hardware;
	const dd_allocator* alloc;
	dd_arena strings; /* the hardware's text */
	bool initialized;
	uint64_t prev_cpu_active;
	uint64_t prev_cpu_total;
	uint64_t prev_cpu_ns; /* monotonic, when prev_cpu_* was read */
	bool has_cpu_prev;
	double cpu_percent; /* the share and rate last measured, which a sample too soon to measure repeats */
	double received_rate;
	double sent_rate;
	uint32_t prev_cores[SM_MAX_CORES][CPU_STATE_MAX];
	uint32_t core_count;
	uint8_t core_percent[SM_MAX_CORES];
	sm_interface_bytes prev_net[SM_MAX_INTERFACES];
	size_t prev_net_count;
	uint64_t prev_net_ns; /* monotonic, when prev_net was read */
	bool has_net_prev;
} monitor;

static dd_string sysctl_text(dd_arena* arena, const char* name)
{
	size_t size = 0;
	if (sysctlbyname(name, NULL, &size, NULL, 0) != 0 || size == 0)
	{
		return dd_string_make(NULL, 0);
	}
	const dd_slice_u8 buffer = dd_arena_bytes(arena, size);
	if (buffer.p == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	if (sysctlbyname(name, buffer.p, &size, NULL, 0) != 0)
	{
		return dd_string_make(NULL, 0);
	}
	size_t length = size;
	while (length > 0 && buffer.p[length - 1] == '\0')
	{
		--length;
	}
	return dd_string_make(buffer.p, length);
}

static uint64_t sysctl_u64(const char* name)
{
	uint64_t value = 0;
	size_t size = sizeof value;
	if (sysctlbyname(name, &value, &size, NULL, 0) != 0)
	{
		return 0;
	}
	if (size == sizeof(uint32_t))
	{
		uint32_t narrow = 0;
		memcpy(&narrow, &value, sizeof narrow);
		return narrow;
	}
	return value;
}

/* A CFString as UTF-8 in arena. */
static dd_string cfstring_text(dd_arena* arena, const CFStringRef text)
{
	if (text == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	const char* direct = CFStringGetCStringPtr(text, kCFStringEncodingUTF8);
	if (direct != NULL)
	{
		return dd_arena_string(arena, dd_string_cstr(direct));
	}
	const CFIndex length = CFStringGetLength(text);
	const CFIndex capacity = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
	const dd_slice_u8 buffer = dd_arena_bytes(arena, (size_t)capacity);
	if (buffer.p == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	if (!CFStringGetCString(text, (char*)buffer.p, capacity, kCFStringEncodingUTF8))
	{
		return dd_string_make(NULL, 0);
	}
	return dd_arena_string(arena, dd_string_cstr((const char*)buffer.p));
}

static dd_string detect_gpu_name(dd_arena* arena)
{
	io_iterator_t iterator = IO_OBJECT_NULL;
	const CFMutableDictionaryRef match = IOServiceMatching("IOPCIDevice");
	if (match != NULL && IOServiceGetMatchingServices(kIOMainPortDefault, match, &iterator) == KERN_SUCCESS)
	{
		io_registry_entry_t device = IO_OBJECT_NULL;
		while ((device = IOIteratorNext(iterator)) != IO_OBJECT_NULL)
		{
			const CFTypeRef model = IORegistryEntryCreateCFProperty(device, CFSTR("model"), kCFAllocatorDefault, 0);
			if (model != NULL)
			{
				dd_string name = dd_string_make(NULL, 0);
				if (CFGetTypeID(model) == CFDataGetTypeID())
				{
					const CFDataRef data = (CFDataRef)model;
					const CFIndex length = CFDataGetLength(data);
					size_t count = (size_t)length;
					const uint8_t* bytes = CFDataGetBytePtr(data);
					while (count > 0 && bytes[count - 1] == '\0')
					{
						--count;
					}
					name = dd_arena_string(arena, dd_string_make(bytes, count));
				}
				else if (CFGetTypeID(model) == CFStringGetTypeID())
				{
					name = cfstring_text(arena, (CFStringRef)model);
				}
				CFRelease(model);
				if (name.len != 0)
				{
					IOObjectRelease(device);
					IOObjectRelease(iterator);
					return name;
				}
			}
			IOObjectRelease(device);
		}
		IOObjectRelease(iterator);
	}

	/* Apple Silicon GPUs are AGXAccelerator / IOAccelerator nodes rather than PCI devices. */
	io_iterator_t accelerators = IO_OBJECT_NULL;
	const CFMutableDictionaryRef accelerator_match = IOServiceMatching("IOAccelerator");
	if (accelerator_match != NULL &&
	    IOServiceGetMatchingServices(kIOMainPortDefault, accelerator_match, &accelerators) == KERN_SUCCESS)
	{
		io_registry_entry_t device = IO_OBJECT_NULL;
		while ((device = IOIteratorNext(accelerators)) != IO_OBJECT_NULL)
		{
			const CFTypeRef model = IORegistryEntryCreateCFProperty(device, CFSTR("model"), kCFAllocatorDefault, 0);
			if (model != NULL && CFGetTypeID(model) == CFStringGetTypeID())
			{
				const dd_string name = cfstring_text(arena, (CFStringRef)model);
				CFRelease(model);
				IOObjectRelease(device);
				IOObjectRelease(accelerators);
				if (name.len != 0)
				{
					return name;
				}
				return dd_string_make(NULL, 0);
			}
			if (model != NULL)
			{
				CFRelease(model);
			}
			IOObjectRelease(device);
		}
		IOObjectRelease(accelerators);
	}
	return dd_string_make(NULL, 0);
}

static bool root_disk_space(uint64_t* total, uint64_t* free_bytes)
{
	struct statvfs stat;
	memset(&stat, 0, sizeof stat);
	if (statvfs("/", &stat) != 0)
	{
		return false;
	}
	const uint64_t block = stat.f_frsize != 0 ? (uint64_t)stat.f_frsize : (uint64_t)stat.f_bsize;
	*total = (uint64_t)stat.f_blocks * block;
	*free_bytes = (uint64_t)stat.f_bavail * block;
	return true;
}

static bool read_cpu_ticks(uint64_t* active, uint64_t* total)
{
	host_cpu_load_info_data_t info;
	memset(&info, 0, sizeof info);
	mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
	if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, (host_info_t)&info, &count) != KERN_SUCCESS)
	{
		return false;
	}
	const uint64_t user = info.cpu_ticks[CPU_STATE_USER];
	const uint64_t system_ticks = info.cpu_ticks[CPU_STATE_SYSTEM];
	const uint64_t nice = info.cpu_ticks[CPU_STATE_NICE];
	const uint64_t idle = info.cpu_ticks[CPU_STATE_IDLE];
	*active = user + system_ticks + nice;
	*total = *active + idle;
	return true;
}

/* Each logical processor's share of the ticks since the last reading, which this one replaces. The kernel's counts are
   32 bits and wrap. */
static void measure_cores(void)
{
	natural_t count = 0;
	processor_info_array_t info = NULL;
	mach_msg_type_number_t info_count = 0;
	if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &count, &info, &info_count) != KERN_SUCCESS)
	{
		monitor.core_count = 0;
		return;
	}
	const processor_cpu_load_info_t loads = (processor_cpu_load_info_t)(void*)info;
	const uint32_t cores = count < SM_MAX_CORES ? (uint32_t)count : SM_MAX_CORES;
	for (uint32_t i = 0; i < cores; ++i)
	{
		uint64_t total = 0;
		uint64_t idle = 0;
		for (int state = 0; state < CPU_STATE_MAX; ++state)
		{
			const uint32_t ticks = loads[i].cpu_ticks[state] - monitor.prev_cores[i][state];
			monitor.prev_cores[i][state] = loads[i].cpu_ticks[state];
			total += ticks;
			idle += state == CPU_STATE_IDLE ? ticks : 0;
		}
		monitor.core_percent[i] = cores == monitor.core_count && total != 0
		                              ? sm_whole_percent((double)(total - idle) * 100.0 / (double)total)
		                              : 0;
	}
	monitor.core_count = cores;
	vm_deallocate(mach_task_self(), (vm_address_t)info, info_count * sizeof(integer_t));
}

static uint64_t monotonic_ns(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

/* Every interface but loopback, as the system's 64-bit interface records give its bytes, in scratch. The kernel wraps
   these at 4 GiB for a program it does not sign, so each interface is kept apart and read by its own wrap. False when
   the records cannot be read, or there are more interfaces than out holds. */
static bool read_interface_bytes(dd_arena* scratch, sm_interface_bytes* out, size_t* count)
{
	int mib[6] = {CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0};
	size_t size = 0;
	size_t offset = 0;
	dd_slice_u8 buffer;
	*count = 0;
	if (sysctl(mib, 6, NULL, &size, NULL, 0) != 0 || size == 0)
	{
		return false;
	}
	buffer = dd_arena_bytes(scratch, size);
	if (buffer.p == NULL || sysctl(mib, 6, buffer.p, &size, NULL, 0) != 0)
	{
		return false;
	}
	while (offset < size)
	{
		uint16_t length = 0;
		if (size - offset < sizeof length)
		{
			return false;
		}
		memcpy(&length, buffer.p + offset, sizeof length);
		if (length == 0 || length > size - offset)
		{
			return false;
		}
		if (length >= sizeof(struct if_msghdr2) &&
		    buffer.p[offset + offsetof(struct if_msghdr2, ifm_type)] == RTM_IFINFO2)
		{
			struct if_msghdr2 record;
			memcpy(&record, buffer.p + offset, sizeof record);
			if ((record.ifm_flags & IFF_LOOPBACK) == 0)
			{
				if (*count == SM_MAX_INTERFACES)
				{
					return false;
				}
				out[*count].index = record.ifm_index;
				out[*count].received = record.ifm_data.ifi_ibytes;
				out[*count].sent = record.ifm_data.ifi_obytes;
				++*count;
			}
		}
		offset += length;
	}
	return true;
}

/* The bytes the interfaces moved since the baseline, each interface counted against its own earlier reading. */
static sm_interface_bytes interface_delta(const sm_interface_bytes* current, const size_t count,
                                          const sm_interface_bytes* before, const size_t before_count)
{
	sm_interface_bytes total = {0};
	for (size_t i = 0; i < count; ++i)
	{
		for (size_t j = 0; j < before_count; ++j)
		{
			if (before[j].index == current[i].index)
			{
				total.received += sm_counter_delta(current[i].received, before[j].received);
				total.sent += sm_counter_delta(current[i].sent, before[j].sent);
				break;
			}
		}
	}
	return total;
}

static uint64_t process_created_stamp(const struct proc_bsdinfo* bsd)
{
	return (uint64_t)bsd->pbi_start_tvsec * UINT64_C(1000000) + (uint64_t)bsd->pbi_start_tvusec;
}

static dd_string process_path_for(dd_arena* arena, const pid_t pid)
{
	char path[PROC_PIDPATHINFO_MAXSIZE];
	memset(path, 0, sizeof path);
	const int length = proc_pidpath(pid, path, sizeof path);
	if (length <= 0)
	{
		return dd_string_make(NULL, 0);
	}
	return dd_arena_string(arena, dd_string_make((const uint8_t*)path, (size_t)length));
}

static dd_string format_socket_address(dd_arena* arena, const int family, const void* address, const uint16_t port)
{
	char text[INET6_ADDRSTRLEN];
	memset(text, 0, sizeof text);
	if (inet_ntop(family, address, text, sizeof text) == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	char result[INET6_ADDRSTRLEN + 16];
	const int length = family == AF_INET6 ? snprintf(result, sizeof result, "[%s]:%" PRIu32, text, (uint32_t)port)
	                                      : snprintf(result, sizeof result, "%s:%" PRIu32, text, (uint32_t)port);
	if (length < 0 || (size_t)length >= sizeof result)
	{
		return dd_string_make(NULL, 0);
	}
	return dd_arena_string(arena, dd_string_make((const uint8_t*)result, (size_t)length));
}

static const char* tcp_state_name(const int state)
{
	switch (state)
	{
	case TSI_S_CLOSED: return "Closed";
	case TSI_S_LISTEN: return "Listen";
	case TSI_S_SYN_SENT: return "SYN Sent";
	case TSI_S_SYN_RECEIVED: return "SYN Received";
	case TSI_S_ESTABLISHED: return "Established";
	case TSI_S__CLOSE_WAIT: return "Close Wait";
	case TSI_S_FIN_WAIT_1: return "FIN Wait 1";
	case TSI_S_CLOSING: return "Closing";
	case TSI_S_LAST_ACK: return "Last ACK";
	case TSI_S_FIN_WAIT_2: return "FIN Wait 2";
	case TSI_S_TIME_WAIT: return "Time Wait";
	default: return "Unknown";
	}
}

/* Every process id, in the arena: the list from proc_listallpids, which may change between its two calls. */
static bool list_all_pids(dd_arena* arena, pid_t** pids, size_t* count)
{
	/* proc_listallpids returns a PID count, but takes the buffer size in bytes. */
	const int estimate = proc_listallpids(NULL, 0);
	if (estimate <= 0)
	{
		return false;
	}
	const size_t capacity = (size_t)estimate + 64;
	if (capacity > INT32_MAX / sizeof(pid_t))
	{
		return false;
	}
	pid_t* buffer = dd_arena_array(arena, capacity, sizeof(pid_t), _Alignof(pid_t));
	if (buffer == NULL)
	{
		return false;
	}
	const int actual = proc_listallpids(buffer, (int)(capacity * sizeof(pid_t)));
	if (actual <= 0 || (size_t)actual >= capacity)
	{
		return false;
	}
	*pids = buffer;
	*count = (size_t)actual;
	return true;
}

static void system_monitor_read_disk(void)
{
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
	monitor.hardware.cpu_name = sysctl_text(arena, "machdep.cpu.brand_string");
	if (monitor.hardware.cpu_name.len == 0)
	{
		monitor.hardware.cpu_name = sysctl_text(arena, "hw.model");
	}
	monitor.hardware.logical_cores = (uint32_t)sysctl_u64("hw.logicalcpu");
	const uint64_t frequency_hz = sysctl_u64("hw.cpufrequency_max");
	monitor.hardware.cpu_mhz = (uint32_t)(frequency_hz / UINT64_C(1000000));
	monitor.hardware.gpu_name = detect_gpu_name(arena);
	monitor.hardware.system_drive = '/';
	system_monitor_read_disk();

	monitor.has_cpu_prev = read_cpu_ticks(&monitor.prev_cpu_active, &monitor.prev_cpu_total);
	measure_cores();
	monitor.prev_cpu_ns = monotonic_ns();
	dd_arena scratch;
	dd_arena_init_growable(&scratch, alloc, 0);
	monitor.has_net_prev = read_interface_bytes(&scratch, monitor.prev_net, &monitor.prev_net_count);
	dd_arena_free(&scratch);
	monitor.prev_net_ns = monotonic_ns();
	monitor.initialized = true;
	return true;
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

void sm_monitor_sample(sm_sample* out)
{
	memset(out, 0, sizeof *out);
	uint64_t active = 0;
	uint64_t total = 0;
	const uint64_t now_ns = monotonic_ns();
	if (read_cpu_ticks(&active, &total))
	{
		/* As the network's rates: CPU time is a share of the ticks over an interval of at least SM_MIN_RATE_NS, and a
		   closer reading leaves the baseline. */
		const bool cpu_long_enough = monitor.has_cpu_prev && now_ns - monitor.prev_cpu_ns >= SM_MIN_RATE_NS;
		if (cpu_long_enough && total > monitor.prev_cpu_total)
		{
			const double delta_active = (double)(active - monitor.prev_cpu_active);
			const double delta_total = (double)(total - monitor.prev_cpu_total);
			const double percent = delta_active * 100.0 / delta_total;
			monitor.cpu_percent = percent < 0.0 ? 0.0 : percent > 100.0 ? 100.0 : percent;
		}
		out->cpu_percent = monitor.cpu_percent;
		if (!monitor.has_cpu_prev || cpu_long_enough)
		{
			measure_cores();
			monitor.prev_cpu_active = active;
			monitor.prev_cpu_total = total;
			monitor.prev_cpu_ns = now_ns;
			monitor.has_cpu_prev = true;
		}
		out->core_count = monitor.core_count;
		memcpy(out->core_percent, monitor.core_percent, monitor.core_count);
	}

	out->memory_total_bytes = sysctl_u64("hw.memsize");
	vm_size_t page_size = 0;
	host_page_size(mach_host_self(), &page_size);
	vm_statistics64_data_t vm;
	memset(&vm, 0, sizeof vm);
	mach_msg_type_number_t vm_count = HOST_VM_INFO64_COUNT;
	if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vm, &vm_count) == KERN_SUCCESS)
	{
		const uint64_t available_pages = (uint64_t)vm.free_count + (uint64_t)vm.inactive_count +
		                                 (uint64_t)vm.speculative_count + (uint64_t)vm.purgeable_count;
		const uint64_t available = available_pages * (uint64_t)page_size;
		out->memory_available_bytes = available < out->memory_total_bytes ? available : out->memory_total_bytes;
		if (out->memory_total_bytes > 0)
		{
			const uint64_t used = out->memory_total_bytes - out->memory_available_bytes;
			const double load = (double)used * 100.0 / (double)out->memory_total_bytes;
			out->memory_load = (uint32_t)(load < 0.0 ? 0.0 : load > 100.0 ? 100.0 : load);
		}
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, monitor.alloc, 0);
	sm_interface_bytes current[SM_MAX_INTERFACES];
	size_t current_count = 0;
	if (read_interface_bytes(&scratch, current, &current_count))
	{
		/* The first reading, and one after a failed read, only sets the baseline. A reading closer than SM_MIN_RATE_NS
		   to the baseline keeps the baseline too, so the next measures over a longer interval. */
		if (!monitor.has_net_prev || now_ns - monitor.prev_net_ns >= SM_MIN_RATE_NS)
		{
			if (monitor.has_net_prev)
			{
				const sm_interface_bytes delta = interface_delta(current, current_count, monitor.prev_net,
				                                                 monitor.prev_net_count);
				const uint64_t elapsed_ns = now_ns - monitor.prev_net_ns;
				monitor.received_rate = sm_counter_rate(delta.received, elapsed_ns);
				monitor.sent_rate = sm_counter_rate(delta.sent, elapsed_ns);
			}
			memcpy(monitor.prev_net, current, current_count * sizeof current[0]);
			monitor.prev_net_count = current_count;
			monitor.prev_net_ns = now_ns;
			monitor.has_net_prev = true;
		}
		out->network_received_per_second = monitor.received_rate;
		out->network_sent_per_second = monitor.sent_rate;
		out->network_bytes_per_second = monitor.received_rate + monitor.sent_rate;
	}
	else
	{
		/* No baseline across a failed read: the next good one starts a new interval rather than measuring the
		   counters' whole total as one. */
		monitor.has_net_prev = false;
		monitor.received_rate = 0.0;
		monitor.sent_rate = 0.0;
	}
	dd_arena_free(&scratch);

	out->handle_count = sysctl_u64("kern.num_files");
	uint64_t disk_total = 0;
	uint64_t disk_free = 0;
	if (root_disk_space(&disk_total, &disk_free))
	{
		out->disk_total_bytes = disk_total;
		out->disk_free_bytes = disk_free;
		monitor.hardware.disk_total_bytes = disk_total;
		monitor.hardware.disk_free_bytes = disk_free;
	}
}

static void read_process_usage(sm_process* p, const mach_timebase_info_data_t* timebase)
{
	struct rusage_info_v2 info;
	if (proc_pid_rusage((int)p->pid, RUSAGE_INFO_V2, (rusage_info_t*)&info) == 0)
	{
		p->counters |= SM_PROCESS_HAS_IO;
		p->io_bytes = info.ri_diskio_bytesread + info.ri_diskio_byteswritten;
		if (timebase->denom != 0)
		{
			/* xnu fills ri_user_time and ri_system_time from the task's Mach absolute time: ticks, which are
			   nanoseconds on Intel (1/1) and 125/3 ns on Apple Silicon's 24 MHz timebase. */
			const uint64_t ticks = info.ri_user_time + info.ri_system_time;
			p->cpu_ns = ticks / timebase->denom * timebase->numer +
			            ticks % timebase->denom * timebase->numer / timebase->denom;
			p->counters |= SM_PROCESS_HAS_CPU;
		}
	}
}

dd_status sm_process_network_status(dd_error* error)
{
	return dd_fail(error, DD_UNSUPPORTED, dd_string_cstr("macOS does not expose per-process network traffic."));
}

/* The listing with usage reads nothing per process that a sample each second could not afford. */
dd_status sm_snapshot_loads(dd_arena* arena, sm_process_slice* out)
{
	return sm_snapshot_processes(arena, true, out);
}

dd_status sm_snapshot_processes(dd_arena* arena, const bool usage, sm_process_slice* out)
{
	sm_list result;
	sm_list_init(&result, sizeof(sm_process), _Alignof(sm_process));
	out->p = NULL;
	out->len = 0;
	dd_arena scratch;
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	pid_t* pids = NULL;
	size_t count = 0;
	dd_status status = DD_IO;
	mach_timebase_info_data_t timebase = {0};
	if (usage && mach_timebase_info(&timebase) != KERN_SUCCESS)
	{
		timebase.denom = 0;
	}
	if (list_all_pids(&scratch, &pids, &count))
	{
		status = DD_OK;
		for (size_t i = 0; i < count; ++i)
		{
			const pid_t pid = pids[i];
			if (pid <= 0)
			{
				continue;
			}
			sm_process process;
			memset(&process, 0, sizeof process);
			struct proc_taskallinfo all;
			memset(&all, 0, sizeof all);
			if (proc_pidinfo(pid, PROC_PIDTASKALLINFO, 0, &all, sizeof all) != (int)sizeof all)
			{
				struct proc_bsdinfo bsd;
				memset(&bsd, 0, sizeof bsd);
				if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bsd, sizeof bsd) != (int)sizeof bsd)
				{
					continue;
				}
				process.pid = (uint32_t)pid;
				process.parent_pid = bsd.pbi_ppid;
				process.created = process_created_stamp(&bsd);
				process.name = bsd.pbi_name[0] != '\0' ? sm_text(arena, bsd.pbi_name) : sm_text(arena, bsd.pbi_comm);
				process.path = process_path_for(arena, pid);
			}
			else
			{
				process.pid = (uint32_t)pid;
				process.parent_pid = all.pbsd.pbi_ppid;
				process.created = process_created_stamp(&all.pbsd);
				process.name = all.pbsd.pbi_name[0] != '\0' ? sm_text(arena, all.pbsd.pbi_name)
				                                            : sm_text(arena, all.pbsd.pbi_comm);
				process.path = process_path_for(arena, pid);
				process.working_set = (uint64_t)all.ptinfo.pti_resident_size;
				process.counters |= SM_PROCESS_HAS_MEMORY | SM_PROCESS_HAS_WORKING_SET;
			}
			process.memory_bytes = process.working_set;
			if (usage)
			{
				read_process_usage(&process, &timebase);
			}
			sm_process* slot = sm_list_push(arena, &result);
			if (slot == NULL)
			{
				status = DD_NO_MEMORY;
				break;
			}
			*slot = process;
		}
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

dd_status sm_snapshot_modules(const uint32_t pid, dd_arena* arena, sm_module_slice* out)
{
	sm_list result;
	sm_list_init(&result, sizeof(sm_module), _Alignof(sm_module));
	out->p = NULL;
	out->len = 0;
	uint64_t address = 0;
	for (int guard = 0; guard < SM_MAX_REGIONS; ++guard)
	{
		struct proc_regionwithpathinfo region;
		memset(&region, 0, sizeof region);
		errno = 0;
		const int bytes = proc_pidinfo((int)pid, PROC_PIDREGIONPATHINFO, address, &region, sizeof region);
		if (bytes <= 0)
		{
			/* EINVAL is the walk's end, no region at or above the address; a process that is denied or gone
			   fails the listing rather than answer the regions read so far, or none, as its modules. */
			const int reason = errno;
			if (reason == EINVAL)
			{
				break;
			}
			return reason == EPERM || reason == EACCES ? DD_ACCESS_DENIED : reason == ESRCH ? DD_NOT_FOUND : DD_IO;
		}
		if (bytes != (int)sizeof region)
		{
			return DD_IO;
		}

		const uint64_t next = region.prp_prinfo.pri_address + region.prp_prinfo.pri_size;
		if (region.prp_vip.vip_path[0] != '\0')
		{
			const dd_string path = dd_string_cstr(region.prp_vip.vip_path);
			bool seen = false;
			for (size_t i = 0; i < result.count && !seen; ++i)
			{
				seen = dd_string_eq(((const sm_module*)result.items)[i].path, path);
			}
			if (!seen)
			{
				sm_module* module = sm_list_push(arena, &result);
				if (module == NULL)
				{
					return DD_NO_MEMORY;
				}
				module->path = dd_arena_string(arena, path);
				const char* slash = strrchr(region.prp_vip.vip_path, '/');
				module->name = sm_text(arena, slash == NULL ? region.prp_vip.vip_path : slash + 1);
				module->size = (uint64_t)region.prp_vip.vip_vi.vi_stat.vst_size;
				if (module->path.len == 0 || module->name.len == 0)
				{
					return DD_NO_MEMORY;
				}
			}
		}
		if (next <= address)
		{
			break;
		}
		address = next;
	}

	if (result.count == 0)
	{
		const dd_string exe = process_path_for(arena, (pid_t)pid);
		if (exe.len != 0)
		{
			sm_module* module = sm_list_push(arena, &result);
			if (module == NULL)
			{
				return DD_NO_MEMORY;
			}
			size_t slash = exe.len;
			while (slash > 0 && exe.p[slash - 1] != '/')
			{
				--slash;
			}
			module->name = dd_arena_string(arena, dd_string_make(exe.p + slash, exe.len - slash));
			module->path = exe;
		}
	}
	out->p = (sm_module*)result.items;
	out->len = result.count;
	return DD_OK;
}

/* Adds id to seen, kept sorted, and says whether it was new. A descriptor duplicated in one process, or inherited by
   another, is the same kernel socket: it is listed once, for the first process found holding it. */
static dd_status socket_first_seen(dd_arena* arena, sm_list* seen, const uint64_t id, bool* first)
{
	const uint64_t* ids = (const uint64_t*)seen->items;
	size_t low = 0;
	size_t high = seen->count;
	while (low < high)
	{
		const size_t middle = low + (high - low) / 2;
		if (ids[middle] < id)
		{
			low = middle + 1;
		}
		else
		{
			high = middle;
		}
	}
	if (low < seen->count && ids[low] == id)
	{
		*first = false;
		return DD_OK;
	}
	if (sm_list_push(arena, seen) == NULL)
	{
		return DD_NO_MEMORY;
	}
	uint64_t* grown = (uint64_t*)seen->items;
	memmove(grown + low + 1, grown + low, (seen->count - 1 - low) * sizeof *grown);
	grown[low] = id;
	*first = true;
	return DD_OK;
}

/* The TCP and UDP sockets over IPv4 and IPv6 one process holds, into result. A process that exits or is denied while
   it is read is passed over, as one that closed its sockets. */
static dd_status process_connections(const pid_t pid, dd_arena* arena, dd_arena* scratch, dd_arena* seen_arena,
                                     sm_list* seen, sm_list* result)
{
	const int fd_bytes = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, NULL, 0);
	if (fd_bytes <= 0)
	{
		return DD_OK;
	}
	struct proc_fdinfo* fds = dd_arena_alloc(scratch, (size_t)fd_bytes, _Alignof(struct proc_fdinfo));
	if (fds == NULL)
	{
		return DD_NO_MEMORY;
	}
	const int actual = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, fds, fd_bytes);
	if (actual <= 0)
	{
		return DD_OK;
	}
	const size_t fd_count = (size_t)actual / sizeof(struct proc_fdinfo);
	dd_string process_name = dd_string_make(NULL, 0);
	for (size_t f = 0; f < fd_count; ++f)
	{
		if (fds[f].proc_fdtype != PROX_FDTYPE_SOCKET)
		{
			continue;
		}
		struct socket_fdinfo sock;
		memset(&sock, 0, sizeof sock);
		if (proc_pidfdinfo(pid, fds[f].proc_fd, PROC_PIDFDSOCKETINFO, &sock, sizeof sock) != (int)sizeof sock)
		{
			continue;
		}

		const int family = sock.psi.soi_family;
		if (family != AF_INET && family != AF_INET6)
		{
			continue;
		}
		const int kind = sock.psi.soi_kind;
		if (kind != SOCKINFO_TCP && kind != SOCKINFO_IN)
		{
			continue;
		}
		/* soi_so is the kernel's socket, the same for every descriptor that refers to it. */
		if (sock.psi.soi_so != 0)
		{
			bool first = false;
			const dd_status status = socket_first_seen(seen_arena, seen, (uint64_t)sock.psi.soi_so, &first);
			if (status != DD_OK)
			{
				return status;
			}
			if (!first)
			{
				continue;
			}
		}

		if (process_name.len == 0)
		{
			char name_buffer[MAXCOMLEN + 1];
			memset(name_buffer, 0, sizeof name_buffer);
			if (proc_name(pid, name_buffer, sizeof name_buffer) > 0)
			{
				process_name = dd_arena_string(arena, dd_string_cstr(name_buffer));
			}
		}

		const struct in_sockinfo* ini = kind == SOCKINFO_TCP ? &sock.psi.soi_proto.pri_tcp.tcpsi_ini
		                                                     : &sock.psi.soi_proto.pri_in;
		sm_connection connection;
		memset(&connection, 0, sizeof connection);
		connection.pid = (uint32_t)pid;
		connection.process_name = process_name;
		connection.protocol = sm_text(arena, kind == SOCKINFO_TCP ? (family == AF_INET6 ? "TCP6" : "TCP")
		                                                          : (family == AF_INET6 ? "UDP6" : "UDP"));
		const uint16_t local_port = ntohs((uint16_t)ini->insi_lport);
		const uint16_t foreign_port = ntohs((uint16_t)ini->insi_fport);
		if (family == AF_INET)
		{
			connection.local_address = format_socket_address(arena, AF_INET, &ini->insi_laddr.ina_46.i46a_addr4,
			                                                 local_port);
			connection.remote_address = format_socket_address(arena, AF_INET, &ini->insi_faddr.ina_46.i46a_addr4,
			                                                  foreign_port);
		}
		else
		{
			connection.local_address = format_socket_address(arena, AF_INET6, &ini->insi_laddr.ina_6, local_port);
			connection.remote_address = format_socket_address(arena, AF_INET6, &ini->insi_faddr.ina_6, foreign_port);
		}
		if (kind == SOCKINFO_TCP)
		{
			connection.state = sm_text(arena, tcp_state_name(sock.psi.soi_proto.pri_tcp.tcpsi_state));
		}
		sm_connection* slot = sm_list_push(arena, result);
		if (slot == NULL)
		{
			return DD_NO_MEMORY;
		}
		*slot = connection;
	}
	return DD_OK;
}

dd_status sm_snapshot_network(dd_arena* arena, sm_connection_slice* out)
{
	sm_list result;
	sm_list seen;
	sm_list_init(&result, sizeof(sm_connection), _Alignof(sm_connection));
	sm_list_init(&seen, sizeof(uint64_t), _Alignof(uint64_t));
	out->p = NULL;
	out->len = 0;
	dd_arena scratch;
	dd_arena seen_arena;
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	dd_arena_init_growable(&seen_arena, arena->alloc, 0);
	pid_t* pids = NULL;
	size_t count = 0;
	dd_status status = DD_OK;
	if (list_all_pids(&scratch, &pids, &count))
	{
		for (size_t i = 0; status == DD_OK && i < count; ++i)
		{
			if (pids[i] > 0)
			{
				const dd_arena_mark mark = dd_arena_save(&scratch);
				status = process_connections(pids[i], arena, &scratch, &seen_arena, &seen, &result);
				dd_arena_restore(&scratch, mark);
			}
		}
	}
	else
	{
		status = scratch.failed ? DD_NO_MEMORY : DD_IO;
	}
	dd_arena_free(&seen_arena);
	dd_arena_free(&scratch);
	if (status != DD_OK)
	{
		return status;
	}
	out->p = (sm_connection*)result.items;
	out->len = result.count;
	return DD_OK;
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
	return dd_string_cstr("Finder");
}

/* What the system says of the listed process: false when it has gone, or its PID is another's now. */
static bool read_listed(const sm_process* process, struct proc_bsdinfo* bsd)
{
	memset(bsd, 0, sizeof *bsd);
	return proc_pidinfo((pid_t)process->pid, PROC_PIDTBSDINFO, 0, bsd, sizeof *bsd) == (int)sizeof *bsd &&
	       process_created_stamp(bsd) == process->created;
}

const char* sm_suspend_process(const sm_process* process, const bool suspend, const dd_allocator* alloc)
{
	struct proc_bsdinfo bsd;
	(void)alloc;
	if ((pid_t)process->pid == getpid())
	{
		return "SysMate cannot suspend itself.";
	}
	if (!read_listed(process, &bsd))
	{
		return "The process has exited since the list was refreshed.";
	}
	if (kill((pid_t)process->pid, suspend ? SIGSTOP : SIGCONT) != 0)
	{
		return suspend ? "The process could not be suspended. Access may be denied."
		               : "The process could not be resumed. Access may be denied.";
	}
	return NULL;
}

const char* sm_set_process_priority(const sm_process* process, const sm_priority priority, const dd_allocator* alloc)
{
	struct proc_bsdinfo bsd;
	int nice_value;
	(void)alloc;
	if (!sm_priority_to_nice(priority, &nice_value))
	{
		return "That priority cannot be set.";
	}
	if (!read_listed(process, &bsd))
	{
		return "The process has exited since the list was refreshed.";
	}
	if (setpriority(PRIO_PROCESS, (id_t)process->pid, nice_value) != 0)
	{
		return errno == EACCES || errno == EPERM ? "Could not change the priority. Access is denied."
		                                         : "The priority could not be changed.";
	}
	return NULL;
}

/* The arguments as KERN_PROCARGS2 gives them: their count, the program's path, zeros, then each argument and its zero. */
static dd_string command_line_of(const pid_t pid, dd_arena* scratch, dd_arena* arena)
{
	int name[3] = {CTL_KERN, KERN_PROCARGS2, (int)pid};
	size_t size = 0;
	int count = 0;
	if (sysctl(name, 3, NULL, &size, NULL, 0) != 0 || size <= sizeof count)
	{
		return dd_string_make(NULL, 0);
	}
	uint8_t* text = dd_arena_alloc(scratch, size, 1);
	if (text == NULL || sysctl(name, 3, text, &size, NULL, 0) != 0 || size <= sizeof count)
	{
		return dd_string_make(NULL, 0);
	}
	memcpy(&count, text, sizeof count);
	size_t start = sizeof count;
	while (start < size && text[start] != 0)
	{
		++start;
	}
	while (start < size && text[start] == 0)
	{
		++start;
	}
	size_t end = start;
	for (int i = 0; i < count && end < size; ++i)
	{
		while (end < size && text[end] != 0)
		{
			++end;
		}
		end += end < size ? 1u : 0u;
	}
	return sm_join_arguments(dd_string_make(text + start, end - start), arena);
}

bool sm_read_process_details(const sm_process* process, dd_arena* arena, sm_process_details* out)
{
	struct proc_bsdinfo bsd;
	struct proc_taskinfo task;
	dd_arena scratch;
	const pid_t pid = (pid_t)process->pid;
	memset(out, 0, sizeof *out);
	if (!read_listed(process, &bsd))
	{
		return false;
	}
	out->started = sm_local_time_text((int64_t)bsd.pbi_start_tvsec, arena);
	out->priority = (uint32_t)sm_priority_of_nice((int)bsd.pbi_nice);
	out->suspended = bsd.pbi_status == SSTOP;
	out->handles = bsd.pbi_nfiles;
	out->has |= SM_DETAIL_SUSPENDED | SM_DETAIL_HANDLES;
	memset(&task, 0, sizeof task);
	if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &task, sizeof task) == (int)sizeof task)
	{
		out->threads = (uint32_t)task.pti_threadnum;
		out->has |= SM_DETAIL_THREADS;
	}
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	out->command_line = command_line_of(pid, &scratch, arena);
	dd_arena_free(&scratch);
	return true;
}

void sm_read_process_identity(const sm_process* process, const dd_allocator* alloc, sm_process_identity* out)
{
	struct proc_bsdinfo bsd;
	char buffer[4096];
	struct passwd record;
	struct passwd* found = NULL;
	(void)alloc;
	memset(out, 0, sizeof *out);
	if (read_listed(process, &bsd) && getpwuid_r(bsd.pbi_uid, &record, buffer, sizeof buffer, &found) == 0 &&
	    found != NULL)
	{
		snprintf(out->user, sizeof out->user, "%s", record.pw_name);
	}
}

const char* sm_terminate_process(const sm_process* process, const dd_allocator* alloc)
{
	(void)alloc;
	const pid_t pid = (pid_t)process->pid;
	struct proc_bsdinfo bsd;
	if (!read_listed(process, &bsd))
	{
		return "The process has exited since the list was refreshed.";
	}
	if (kill(pid, SIGKILL) != 0)
	{
		return errno == EPERM ? "Could not terminate the process. Access is denied."
		                      : "Failed to terminate the process.";
	}
	return NULL;
}

const char* sm_show_window_process(const sm_window* window, const dd_allocator* alloc)
{
	(void)alloc;
	(void)window;
	return "Other programs' windows are not listed on macOS.";
}

const char* sm_close_window(const sm_window* window, const dd_allocator* alloc)
{
	(void)window;
	(void)alloc;
	return "Other programs' windows are not listed on macOS.";
}

dd_status sm_system_summary(const sm_hardware* hardware, dd_arena* arena, sm_summary* out)
{
	sm_list rows;
	sm_list_init(&rows, sizeof(sm_summary_row), _Alignof(sm_summary_row));
	out->p = NULL;
	out->len = 0;

	struct utsname names;
	memset(&names, 0, sizeof names);
	if (uname(&names) == 0)
	{
		sm_summary_add(arena, &rows, "Computer Name", sm_text(arena, names.nodename));
		const dd_string product = sysctl_text(arena, "kern.osproductversion");
		char text[256];
		if (product.len == 0)
		{
			snprintf(text, sizeof text, "%s %s", names.sysname, names.release);
		}
		else
		{
			snprintf(text, sizeof text, "macOS %.*s (%s %s)", (int)product.len, (const char*)product.p, names.sysname,
			         names.release);
		}
		sm_summary_add(arena, &rows, "Operating System", sm_text(arena, text));
		sm_summary_add(arena, &rows, "Architecture", sm_text(arena, names.machine));
	}
	if (hardware->cpu_name.len != 0)
	{
		sm_summary_add(arena, &rows, "Processor", hardware->cpu_name);
	}
	if (hardware->logical_cores > 0)
	{
		sm_summary_add(arena, &rows, "Logical Processors", sm_format_uint(arena, hardware->logical_cores));
	}
	if (hardware->gpu_name.len != 0)
	{
		sm_summary_add(arena, &rows, "Graphics", hardware->gpu_name);
	}
	const uint64_t memory = sysctl_u64("hw.memsize");
	if (memory > 0)
	{
		sm_summary_add(arena, &rows, "Memory", sm_format_bytes(arena, memory));
	}
	sm_summary_add_disk(arena, &rows, hardware);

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
