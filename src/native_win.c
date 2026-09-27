/* SysMate's Windows monitoring: PDH counters, Toolhelp, IP Helper, window enumeration, and the process and window actions.
   Every string and record it returns lives in the arena its caller gives; the one monitor is a static of this file. */

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "native_internal.h"

#include "libdesktop/sys/launch.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#include <d3dkmthk.h>

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum
{
	SM_MAX_ENGINES = 128
};

typedef struct sm_monitor_state
{
	sm_hardware hardware;
	const dd_allocator* alloc;
	dd_arena strings; /* the hardware's text */
	PDH_HQUERY query;
	PDH_HCOUNTER cpu;
	PDH_HCOUNTER disk;
	PDH_HCOUNTER network;
	PDH_HCOUNTER gpu;
	PDH_HCOUNTER handles;
	PDH_HCOUNTER cores;
	PDH_HCOUNTER network_received;
	PDH_HCOUNTER network_sent;
	PDH_HCOUNTER disk_read;
	PDH_HCOUNTER disk_written;
	PDH_HCOUNTER gpu_memory;
	bool initialized;
	bool gpu_sampled;
	bool collected; /* a PDH collection has been made: rates come from the interval since the last one */
	ULONGLONG collected_ms;
	uint8_t* array;
	size_t array_capacity;
} sm_monitor_state;

static sm_monitor_state monitor;

static size_t wide_length(const wchar_t* text, const size_t capacity)
{
	size_t length = 0;
	while (length < capacity && text[length] != L'\0')
	{
		++length;
	}
	return length;
}

static dd_string utf8_text(dd_arena* arena, const wchar_t* text, const size_t count)
{
	if (count == 0 || count > INT32_MAX)
	{
		return dd_string_make(NULL, 0);
	}
	const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)count, NULL, 0, NULL, NULL);
	if (bytes <= 0)
	{
		return dd_string_make(NULL, 0);
	}
	const dd_slice_u8 out = dd_arena_bytes(arena, (size_t)bytes);
	if (out.p == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)count, (LPSTR)out.p, bytes, NULL, NULL);
	return dd_string_make(out.p, out.len);
}

static dd_string utf8_fixed(dd_arena* arena, const wchar_t* text, const size_t capacity)
{
	return utf8_text(arena, text, wide_length(text, capacity));
}

static uint64_t filetime_ticks(const FILETIME time)
{
	return ((uint64_t)time.dwHighDateTime << 32) | time.dwLowDateTime;
}

static bool process_times(const HANDLE process, uint64_t* created, uint64_t* cpu_ns)
{
	FILETIME started = {0};
	FILETIME exited = {0};
	FILETIME kernel = {0};
	FILETIME user = {0};
	if (!GetProcessTimes(process, &started, &exited, &kernel, &user))
	{
		return false;
	}
	*created = filetime_ticks(started);
	*cpu_ns = (filetime_ticks(kernel) + filetime_ticks(user)) * 100;
	return true;
}

static uint64_t process_creation_time(const HANDLE process)
{
	uint64_t created = 0;
	uint64_t cpu_ns;
	(void)process_times(process, &created, &cpu_ns);
	return created;
}

static dd_string process_path(dd_arena* arena, const HANDLE handle)
{
	wchar_t path[MAX_PATH];
	DWORD length = sizeof path / sizeof path[0];
	if (!QueryFullProcessImageNameW(handle, 0, path, &length))
	{
		return dd_string_make(NULL, 0);
	}
	return utf8_text(arena, path, length);
}

typedef struct sm_pid_name
{
	uint32_t pid;
	dd_string name;
} sm_pid_name;

/* The names of every process, by PID, in the arena: a network connection names its owner from them. */
static dd_status process_names(dd_arena* arena, sm_list* names)
{
	sm_list_init(names, sizeof(sm_pid_name), _Alignof(sm_pid_name));
	const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return DD_OK;
	}
	PROCESSENTRY32W entry;
	memset(&entry, 0, sizeof entry);
	entry.dwSize = sizeof entry;
	if (Process32FirstW(snapshot, &entry))
	{
		do
		{
			sm_pid_name* item = sm_list_push(arena, names);
			if (item == NULL)
			{
				break;
			}
			item->pid = entry.th32ProcessID;
			item->name = utf8_fixed(arena, entry.szExeFile, sizeof entry.szExeFile / sizeof entry.szExeFile[0]);
		} while (Process32NextW(snapshot, &entry));
	}
	CloseHandle(snapshot);
	/* The entries come in the order the system lists them, not by PID: sort them by PID for the lookup. */
	sm_pid_name* items = (sm_pid_name*)names->items;
	for (size_t i = 1; i < names->count; ++i)
	{
		const sm_pid_name key = items[i];
		size_t j = i;
		while (j > 0 && items[j - 1].pid > key.pid)
		{
			items[j] = items[j - 1];
			--j;
		}
		items[j] = key;
	}
	return DD_OK;
}

static dd_string process_name_of(const sm_list* names, const uint32_t pid)
{
	const sm_pid_name* items = (const sm_pid_name*)names->items;
	size_t low = 0;
	size_t high = names->count;
	while (low < high)
	{
		const size_t middle = low + (high - low) / 2;
		if (items[middle].pid < pid)
		{
			low = middle + 1;
		}
		else
		{
			high = middle;
		}
	}
	return low < names->count && items[low].pid == pid ? items[low].name : dd_string_make(NULL, 0);
}

static const char* tcp_state_name(const DWORD state)
{
	switch (state)
	{
	case MIB_TCP_STATE_CLOSED: return "CLOSED";
	case MIB_TCP_STATE_LISTEN: return "LISTENING";
	case MIB_TCP_STATE_SYN_SENT: return "SYN_SENT";
	case MIB_TCP_STATE_SYN_RCVD: return "SYN_RCVD";
	case MIB_TCP_STATE_ESTAB: return "ESTABLISHED";
	case MIB_TCP_STATE_FIN_WAIT1: return "FIN_WAIT1";
	case MIB_TCP_STATE_FIN_WAIT2: return "FIN_WAIT2";
	case MIB_TCP_STATE_CLOSE_WAIT: return "CLOSE_WAIT";
	case MIB_TCP_STATE_CLOSING: return "CLOSING";
	case MIB_TCP_STATE_LAST_ACK: return "LAST_ACK";
	case MIB_TCP_STATE_TIME_WAIT: return "TIME_WAIT";
	default: return "?";
	}
}

/* "[address%scope]:port" for an IPv6 address with a scope, "[address]:port", or "address:port". */
static dd_string format_address(dd_arena* arena, const int family, const void* address, const DWORD port,
                                const DWORD scope_id)
{
	char ip[INET6_ADDRSTRLEN] = "?";
	if (InetNtopA(family, (PVOID)address, ip, sizeof ip) == NULL)
	{
		memcpy(ip, "?", sizeof "?");
	}
	const uint32_t number = ntohs((WORD)port);
	char text[INET6_ADDRSTRLEN + 32];
	int length = 0;
	if (family == AF_INET6 && scope_id != 0)
	{
		length = snprintf(text, sizeof text, "[%s%%%" PRIu32 "]:%" PRIu32, ip, (uint32_t)scope_id, number);
	}
	else if (family == AF_INET6)
	{
		length = snprintf(text, sizeof text, "[%s]:%" PRIu32, ip, number);
	}
	else
	{
		length = snprintf(text, sizeof text, "%s:%" PRIu32, ip, number);
	}
	if (length < 0 || (size_t)length >= sizeof text)
	{
		return dd_string_make(NULL, 0);
	}
	return dd_arena_string(arena, dd_string_make((const uint8_t*)text, (size_t)length));
}

typedef enum sm_table_kind
{
	SM_TABLE_TCP4,
	SM_TABLE_TCP6,
	SM_TABLE_UDP4,
	SM_TABLE_UDP6
} sm_table_kind;

static DWORD fetch_table(const sm_table_kind kind, void* buffer, ULONG* size)
{
	switch (kind)
	{
	case SM_TABLE_TCP4: return GetExtendedTcpTable(buffer, size, TRUE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
	case SM_TABLE_TCP6: return GetExtendedTcpTable(buffer, size, TRUE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0);
	case SM_TABLE_UDP4: return GetExtendedUdpTable(buffer, size, TRUE, AF_INET, UDP_TABLE_OWNER_PID, 0);
	case SM_TABLE_UDP6: return GetExtendedUdpTable(buffer, size, TRUE, AF_INET6, UDP_TABLE_OWNER_PID, 0);
	}
	return ERROR_INVALID_PARAMETER;
}

/* The table of one kind, in scratch: null where the system has none. */
static void* query_table(dd_arena* scratch, const sm_table_kind kind, dd_status* result)
{
	if (*result != DD_OK)
	{
		return NULL;
	}
	ULONG size = 0;
	DWORD status = fetch_table(kind, NULL, &size);
	void* table = NULL;
	for (int attempt = 0; status == ERROR_INSUFFICIENT_BUFFER && attempt < 5; ++attempt)
	{
		table = dd_arena_bytes(scratch, size).p;
		if (table == NULL)
		{
			*result = DD_NO_MEMORY;
			return NULL;
		}
		status = fetch_table(kind, table, &size);
		if (status == ERROR_INSUFFICIENT_BUFFER)
		{
			table = NULL;
		}
	}
	if (status != NO_ERROR && status != ERROR_NOT_SUPPORTED && status != ERROR_NO_DATA)
	{
		*result = DD_IO;
	}
	return status == NO_ERROR ? table : NULL;
}

static void add_connection(dd_arena* arena, sm_list* out, const char* protocol, const dd_string local,
                           const dd_string remote, const char* state, const uint32_t pid, const sm_list* names)
{
	sm_connection* connection = sm_list_push(arena, out);
	if (connection == NULL)
	{
		return;
	}
	connection->protocol = sm_text(arena, protocol);
	connection->local_address = local;
	connection->remote_address = remote;
	connection->state = sm_text(arena, state);
	connection->pid = pid;
	connection->process_name = process_name_of(names, pid);
}

dd_status sm_snapshot_network(dd_arena* arena, sm_connection_slice* out)
{
	sm_list result;
	sm_list names;
	sm_list_init(&result, sizeof(sm_connection), _Alignof(sm_connection));
	out->p = NULL;
	out->len = 0;
	dd_arena scratch;
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	dd_status status = process_names(arena, &names);

	void* tcp4 = query_table(&scratch, SM_TABLE_TCP4, &status);
	if (tcp4 != NULL)
	{
		const MIB_TCPTABLE_OWNER_PID* table = tcp4;
		for (DWORD i = 0; i < table->dwNumEntries; ++i)
		{
			const MIB_TCPROW_OWNER_PID* row = &table->table[i];
			const dd_string local = format_address(arena, AF_INET, &row->dwLocalAddr, row->dwLocalPort, 0);
			const dd_string remote = format_address(arena, AF_INET, &row->dwRemoteAddr, row->dwRemotePort, 0);
			add_connection(arena, &result, "TCP", local, remote, tcp_state_name(row->dwState), row->dwOwningPid,
			               &names);
		}
	}

	void* tcp6 = query_table(&scratch, SM_TABLE_TCP6, &status);
	if (tcp6 != NULL)
	{
		const MIB_TCP6TABLE_OWNER_PID* table = tcp6;
		for (DWORD i = 0; i < table->dwNumEntries; ++i)
		{
			const MIB_TCP6ROW_OWNER_PID* row = &table->table[i];
			const dd_string local = format_address(arena, AF_INET6, row->ucLocalAddr, row->dwLocalPort,
			                                       row->dwLocalScopeId);
			const dd_string remote = format_address(arena, AF_INET6, row->ucRemoteAddr, row->dwRemotePort,
			                                        row->dwRemoteScopeId);
			add_connection(arena, &result, "TCPv6", local, remote, tcp_state_name(row->dwState), row->dwOwningPid,
			               &names);
		}
	}

	void* udp4 = query_table(&scratch, SM_TABLE_UDP4, &status);
	if (udp4 != NULL)
	{
		const MIB_UDPTABLE_OWNER_PID* table = udp4;
		for (DWORD i = 0; i < table->dwNumEntries; ++i)
		{
			const MIB_UDPROW_OWNER_PID* row = &table->table[i];
			const dd_string local = format_address(arena, AF_INET, &row->dwLocalAddr, row->dwLocalPort, 0);
			add_connection(arena, &result, "UDP", local, dd_string_cstr("*:*"), "", row->dwOwningPid, &names);
		}
	}

	void* udp6 = query_table(&scratch, SM_TABLE_UDP6, &status);
	if (udp6 != NULL)
	{
		const MIB_UDP6TABLE_OWNER_PID* table = udp6;
		for (DWORD i = 0; i < table->dwNumEntries; ++i)
		{
			const MIB_UDP6ROW_OWNER_PID* row = &table->table[i];
			const dd_string local = format_address(arena, AF_INET6, row->ucLocalAddr, row->dwLocalPort,
			                                       row->dwLocalScopeId);
			add_connection(arena, &result, "UDPv6", local, dd_string_cstr("*:*"), "", row->dwOwningPid, &names);
		}
	}

	dd_arena_free(&scratch);
	out->p = (sm_connection*)result.items;
	out->len = result.count;
	return status;
}

static void read_process_gpu(sm_process* processes, size_t count);

static void read_process_memory(sm_process* process, HANDLE handle)
{
	PROCESS_MEMORY_COUNTERS_EX2 private_counters = {.cb = sizeof private_counters, .PrivateWorkingSetSize = SIZE_MAX};
	if (GetProcessMemoryInfo(handle, (PROCESS_MEMORY_COUNTERS*)&private_counters, sizeof private_counters))
	{
		process->working_set = private_counters.WorkingSetSize;
		process->counters |= SM_PROCESS_HAS_WORKING_SET;
		if (private_counters.PrivateWorkingSetSize != SIZE_MAX)
		{
			process->memory_bytes = private_counters.PrivateWorkingSetSize;
			process->counters |= SM_PROCESS_HAS_MEMORY;
		}
		return;
	}
	PROCESS_MEMORY_COUNTERS counters = {.cb = sizeof counters};
	if (GetProcessMemoryInfo(handle, &counters, sizeof counters))
	{
		process->working_set = counters.WorkingSetSize;
		process->counters |= SM_PROCESS_HAS_WORKING_SET;
	}
}

dd_status sm_snapshot_processes(dd_arena* arena, const bool usage, sm_process_slice* out)
{
	sm_list result;
	sm_list_init(&result, sizeof(sm_process), _Alignof(sm_process));
	out->p = NULL;
	out->len = 0;
	const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return DD_IO;
	}

	PROCESSENTRY32W entry;
	memset(&entry, 0, sizeof entry);
	entry.dwSize = sizeof entry;
	dd_status status = DD_OK;
	if (Process32FirstW(snapshot, &entry))
	{
		do
		{
			if (entry.th32ProcessID == 0)
			{
				continue;
			}
			sm_process process;
			memset(&process, 0, sizeof process);
			process.pid = entry.th32ProcessID;
			process.parent_pid = entry.th32ParentProcessID;
			process.name = utf8_fixed(arena, entry.szExeFile, sizeof entry.szExeFile / sizeof entry.szExeFile[0]);

			const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.pid);
			if (handle != NULL)
			{
				read_process_memory(&process, handle);
				process.path = process_path(arena, handle);
				if (process_times(handle, &process.created, &process.cpu_ns) && usage)
				{
					process.counters |= SM_PROCESS_HAS_CPU;
				}
				IO_COUNTERS io;
				if (usage && GetProcessIoCounters(handle, &io))
				{
					process.io_bytes = io.ReadTransferCount + io.WriteTransferCount;
					process.counters |= SM_PROCESS_HAS_IO;
				}
				CloseHandle(handle);
			}
			sm_process* slot = sm_list_push(arena, &result);
			if (slot == NULL)
			{
				status = DD_NO_MEMORY;
				break;
			}
			*slot = process;
		} while (Process32NextW(snapshot, &entry));
	}
	if (status == DD_OK && GetLastError() != ERROR_NO_MORE_FILES)
	{
		status = DD_IO;
	}
	CloseHandle(snapshot);

	if (status != DD_OK)
	{
		return status;
	}
	if (usage)
	{
		read_process_gpu((sm_process*)result.items, result.count);
		sm_win_process_network_sample((sm_process*)result.items, result.count, arena->alloc);
	}
	out->p = (sm_process*)result.items;
	out->len = result.count;
	return DD_OK;
}

static dd_status module_error(const DWORD reason)
{
	switch (reason)
	{
	case ERROR_ACCESS_DENIED: return DD_ACCESS_DENIED;
	case ERROR_INVALID_PARAMETER: return DD_NOT_FOUND;
	case ERROR_PARTIAL_COPY: return DD_UNSUPPORTED;
	default: return DD_IO;
	}
}

dd_status sm_snapshot_modules(const uint32_t pid, dd_arena* arena, sm_module_slice* out)
{
	sm_list result;
	sm_list_init(&result, sizeof(sm_module), _Alignof(sm_module));
	out->p = NULL;
	out->len = 0;
	if (pid == 0)
	{
		return DD_INVALID_ARGUMENT;
	}
	HANDLE snapshot = INVALID_HANDLE_VALUE;
	for (int attempt = 0; attempt < 3; ++attempt)
	{
		snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
		if (snapshot != INVALID_HANDLE_VALUE)
		{
			break;
		}
		const DWORD reason = GetLastError();
		if (reason != ERROR_BAD_LENGTH)
		{
			return module_error(reason);
		}
	}
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return DD_IO;
	}

	MODULEENTRY32W entry;
	memset(&entry, 0, sizeof entry);
	entry.dwSize = sizeof entry;
	for (BOOL found = Module32FirstW(snapshot, &entry); found; found = Module32NextW(snapshot, &entry))
	{
		sm_module* slot = sm_list_push(arena, &result);
		if (slot == NULL)
		{
			CloseHandle(snapshot);
			return DD_NO_MEMORY;
		}
		slot->name = utf8_fixed(arena, entry.szModule, sizeof entry.szModule / sizeof entry.szModule[0]);
		slot->path = utf8_fixed(arena, entry.szExePath, sizeof entry.szExePath / sizeof entry.szExePath[0]);
		slot->size = entry.modBaseSize;
	}
	const DWORD reason = GetLastError();
	CloseHandle(snapshot);
	if (reason != ERROR_NO_MORE_FILES)
	{
		return module_error(reason);
	}

	out->p = (sm_module*)result.items;
	out->len = result.count;
	return DD_OK;
}

typedef struct sm_window_collect
{
	dd_arena* arena;
	sm_list* list;
	dd_status status; /* DD_NO_MEMORY once a window could not be kept: the walks stop */
} sm_window_collect;

/* Keeps a visible window: a top-level window with its owner, a child with its parent. A window is visible only where
   its parents are, so a listed child's ancestors are listed too, unless one changed while the windows were walked. */
static BOOL collect_one(sm_window_collect* collect, HWND hwnd, const bool top_level)
{
	if (!IsWindowVisible(hwnd))
	{
		return TRUE;
	}

	sm_window window;
	memset(&window, 0, sizeof window);
	window.window_id = (uint64_t)(uintptr_t)hwnd;
	wchar_t text[512];
	text[0] = L'\0';
	GetWindowTextW(hwnd, text, sizeof text / sizeof text[0]);
	window.title = utf8_fixed(collect->arena, text, sizeof text / sizeof text[0]);
	text[0] = L'\0';
	GetClassNameW(hwnd, text, sizeof text / sizeof text[0]);
	window.class_name = utf8_fixed(collect->arena, text, sizeof text / sizeof text[0]);
	DWORD pid = 0;
	window.tid = GetWindowThreadProcessId(hwnd, &pid);
	window.pid = pid;
	RECT bounds;
	memset(&bounds, 0, sizeof bounds);
	GetWindowRect(hwnd, &bounds);
	window.bounds.left = bounds.left;
	window.bounds.top = bounds.top;
	window.bounds.right = bounds.right;
	window.bounds.bottom = bounds.bottom;
	window.style = (uint32_t)GetWindowLongW(hwnd, GWL_STYLE);
	window.extended_style = (uint32_t)GetWindowLongW(hwnd, GWL_EXSTYLE);
	if (top_level)
	{
		window.owner_id = (uint64_t)(uintptr_t)GetWindow(hwnd, GW_OWNER);
	}
	else
	{
		window.parent_id = (uint64_t)(uintptr_t)GetAncestor(hwnd, GA_PARENT);
	}

	sm_window* slot = sm_list_push(collect->arena, collect->list);
	if (slot == NULL)
	{
		collect->status = DD_NO_MEMORY;
		return FALSE;
	}
	*slot = window;
	return TRUE;
}

static BOOL CALLBACK collect_child(HWND hwnd, LPARAM parameter)
{
	return collect_one((sm_window_collect*)parameter, hwnd, false);
}

/* A visible top-level window, then its visible descendants: EnumChildWindows walks the children's children too. */
static BOOL CALLBACK collect_window(HWND hwnd, LPARAM parameter)
{
	sm_window_collect* collect = (sm_window_collect*)parameter;
	const size_t before = collect->list->count;
	if (!collect_one(collect, hwnd, true))
	{
		return FALSE;
	}
	if (collect->list->count != before)
	{
		EnumChildWindows(hwnd, collect_child, parameter);
	}
	return collect->status == DD_OK;
}

bool sm_lists_windows(void)
{
	return true;
}

void sm_window_keep_on_top(void* window)
{
	(void)SetWindowPos((HWND)window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool sm_can_close_windows(void)
{
	return true;
}

dd_status sm_snapshot_windows(dd_arena* arena, sm_window_slice* out)
{
	sm_list result;
	sm_list_init(&result, sizeof(sm_window), _Alignof(sm_window));
	sm_window_collect collect = {arena, &result, DD_OK};
	out->p = NULL;
	out->len = 0;
	EnumWindows(collect_window, (LPARAM)&collect);
	if (collect.status != DD_OK)
	{
		return collect.status;
	}
	out->p = (sm_window*)result.items;
	out->len = result.count;
	return DD_OK;
}

dd_string sm_file_browser_name(void)
{
	return dd_string_cstr("Explorer");
}

const char* sm_terminate_process(const sm_process* process, const dd_allocator* alloc)
{
	(void)alloc;
	const HANDLE handle = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process->pid);
	if (handle == NULL)
	{
		return GetLastError() == ERROR_INVALID_PARAMETER ? "The process has already exited."
		                                                 : "Could not open the process. Access may be denied.";
	}

	DWORD exit_code = 0;
	const bool running = GetExitCodeProcess(handle, &exit_code) && exit_code == STILL_ACTIVE;
	const bool same_process = process->created != 0 && process_creation_time(handle) == process->created;
	if (!running || !same_process)
	{
		CloseHandle(handle);
		return "The process has exited since the list was refreshed.";
	}

	const bool terminated = TerminateProcess(handle, 1) != FALSE;
	CloseHandle(handle);
	return terminated ? NULL : "Failed to terminate the process.";
}

const char* sm_show_window_process(const sm_window* window, const dd_allocator* alloc)
{
	const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, window->pid);
	if (process == NULL)
	{
		return "Could not open the owning process. Access may be denied.";
	}
	dd_arena scratch;
	dd_arena_init_growable(&scratch, alloc, 0);
	const dd_string path = process_path(&scratch, process);
	CloseHandle(process);
	if (path.len == 0)
	{
		dd_arena_free(&scratch);
		return "The owning process path is unavailable.";
	}
	dd_error error = {0};
	const dd_status revealed = sys_reveal_path(path, &error);
	dd_arena_free(&scratch);
	return revealed == DD_OK ? NULL : "The owning process's file could not be shown.";
}

const char* sm_close_window(const sm_window* window, const dd_allocator* alloc)
{
	(void)alloc;
	const HWND hwnd = (HWND)(uintptr_t)window->window_id;
	DWORD pid = 0;
	if (!IsWindow(hwnd) || GetWindowThreadProcessId(hwnd, &pid) != window->tid || pid != window->pid)
	{
		return "The window has closed since the list was refreshed.";
	}
	if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0)
	{
		/* WM_CLOSE's default destroys a child window out from under its application. */
		return "Only a top-level window can be closed.";
	}
	if (!PostMessageW(hwnd, WM_CLOSE, 0, 0))
	{
		return "The close request could not be posted.";
	}
	return NULL;
}

static dd_string current_hardware_text(dd_arena* arena, const wchar_t* text, const size_t capacity)
{
	return utf8_fixed(arena, text, capacity);
}

static void collect_hardware(dd_arena* arena, sm_hardware* hardware)
{
	HKEY key = NULL;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &key) ==
	    ERROR_SUCCESS)
	{
		wchar_t name[256];
		memset(name, 0, sizeof name);
		DWORD size = sizeof name;
		if (RegQueryValueExW(key, L"ProcessorNameString", NULL, NULL, (LPBYTE)name, &size) == ERROR_SUCCESS)
		{
			const dd_string raw = current_hardware_text(arena, name, sizeof name / sizeof name[0]);
			size_t first = 0;
			size_t last = raw.len;
			while (first < last && (raw.p[first] == ' ' || raw.p[first] == '\t'))
			{
				++first;
			}
			while (last > first && (raw.p[last - 1] == ' ' || raw.p[last - 1] == '\t'))
			{
				--last;
			}
			hardware->cpu_name = dd_string_make(raw.p + first, last - first);
		}
		DWORD mhz = 0;
		size = sizeof mhz;
		if (RegQueryValueExW(key, L"~MHz", NULL, NULL, (LPBYTE)&mhz, &size) == ERROR_SUCCESS)
		{
			hardware->cpu_mhz = mhz;
		}
		RegCloseKey(key);
	}

	SYSTEM_INFO system;
	memset(&system, 0, sizeof system);
	GetSystemInfo(&system);
	hardware->logical_cores = system.dwNumberOfProcessors;

	DISPLAY_DEVICEW display;
	memset(&display, 0, sizeof display);
	display.cb = sizeof display;
	for (DWORD index = 0; EnumDisplayDevicesW(NULL, index, &display, 0); ++index)
	{
		if (display.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)
		{
			hardware->gpu_name = utf8_fixed(arena, display.DeviceString,
			                                sizeof display.DeviceString / sizeof display.DeviceString[0]);
			break;
		}
		display.cb = sizeof display;
	}
	if (hardware->gpu_name.len == 0)
	{
		memset(&display, 0, sizeof display);
		display.cb = sizeof display;
		if (EnumDisplayDevicesW(NULL, 0, &display, 0))
		{
			hardware->gpu_name = utf8_fixed(arena, display.DeviceString,
			                                sizeof display.DeviceString / sizeof display.DeviceString[0]);
		}
	}

	wchar_t system_directory[MAX_PATH];
	memset(system_directory, 0, sizeof system_directory);
	if (GetSystemDirectoryW(system_directory, MAX_PATH) > 0)
	{
		hardware->system_drive = (uint8_t)system_directory[0];
	}
	wchar_t root[] = {(wchar_t)hardware->system_drive, L':', L'\\', L'\0'};
	ULARGE_INTEGER free_available;
	ULARGE_INTEGER total;
	ULARGE_INTEGER total_free;
	if (GetDiskFreeSpaceExW(root, &free_available, &total, &total_free))
	{
		hardware->disk_total_bytes = total.QuadPart;
		hardware->disk_free_bytes = total_free.QuadPart;
	}
}

static PDH_HCOUNTER add_counter(const PDH_HQUERY query, const wchar_t* path)
{
	PDH_HCOUNTER counter = NULL;
	if (PdhAddEnglishCounterW(query, path, 0, &counter) == ERROR_SUCCESS)
	{
		return counter;
	}
	return NULL;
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
	collect_hardware(arena, &monitor.hardware);
	if (PdhOpenQueryW(NULL, 0, &monitor.query) == ERROR_SUCCESS)
	{
		monitor.cpu = add_counter(monitor.query, L"\\Processor(_Total)\\% Processor Time");
		monitor.disk = add_counter(monitor.query, L"\\PhysicalDisk(_Total)\\% Disk Time");
		monitor.network = add_counter(monitor.query, L"\\Network Interface(*)\\Bytes Total/sec");
		monitor.handles = add_counter(monitor.query, L"\\Process(_Total)\\Handle Count");
		monitor.gpu = add_counter(monitor.query, L"\\GPU Engine(*)\\Utilization Percentage");
		/* By processor group, where "Processor" counts only the first group's. */
		monitor.cores = add_counter(monitor.query, L"\\Processor Information(*)\\% Processor Time");
		monitor.network_received = add_counter(monitor.query, L"\\Network Interface(*)\\Bytes Received/sec");
		monitor.network_sent = add_counter(monitor.query, L"\\Network Interface(*)\\Bytes Sent/sec");
		monitor.disk_read = add_counter(monitor.query, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec");
		monitor.disk_written = add_counter(monitor.query, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec");
		monitor.gpu_memory = add_counter(monitor.query, L"\\GPU Adapter Memory(*)\\Dedicated Usage");
		PdhCollectQueryData(monitor.query);
		monitor.collected = true;
		monitor.collected_ms = GetTickCount64();
	}
	monitor.initialized = true;
	return true;
}

const sm_hardware* sm_monitor_hardware(void)
{
	return &monitor.hardware;
}

void sm_monitor_shutdown(void)
{
	sm_process_sampling_stop();
	if (monitor.query != NULL)
	{
		PdhCloseQuery(monitor.query);
	}
	dd_arena_free(&monitor.strings);
	memset(&monitor, 0, sizeof monitor);
}

static double read_counter(const PDH_HCOUNTER counter)
{
	PDH_FMT_COUNTERVALUE value;
	memset(&value, 0, sizeof value);
	if (counter != NULL && PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, NULL, &value) == ERROR_SUCCESS &&
	    value.CStatus == PDH_CSTATUS_VALID_DATA)
	{
		return value.doubleValue;
	}
	return 0.0;
}

/* The items of a counter array, in the monitor's buffer, which the next read reuses. Null when there are none. */
static PDH_FMT_COUNTERVALUE_ITEM_W* read_array(const PDH_HCOUNTER counter, DWORD* count)
{
	*count = 0;
	if (counter == NULL)
	{
		return NULL;
	}
	DWORD size = 0;
	DWORD items = 0;
	if ((DWORD)PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &items, NULL) != PDH_MORE_DATA || size == 0)
	{
		return NULL;
	}
	if (monitor.array_capacity < size)
	{
		monitor.array = dd_arena_bytes(&monitor.strings, size).p;
		if (monitor.array == NULL)
		{
			monitor.array_capacity = 0;
			return NULL;
		}
		monitor.array_capacity = size;
	}
	if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &items,
	                                 (PDH_FMT_COUNTERVALUE_ITEM_W*)monitor.array) != ERROR_SUCCESS)
	{
		return NULL;
	}
	*count = items;
	return (PDH_FMT_COUNTERVALUE_ITEM_W*)monitor.array;
}

/* Whether a PDH network instance is a loopback adapter: the other systems leave loopback out of their network totals. */
static bool loopback_instance(const wchar_t* name)
{
	static const wchar_t word[] = L"loopback";
	const size_t length = ARRAYSIZE(word) - 1;
	if (name == NULL)
	{
		return false;
	}
	for (const wchar_t* at = name; *at != L'\0'; ++at)
	{
		if (_wcsnicmp(at, word, length) == 0)
		{
			return true;
		}
	}
	return false;
}

static double read_network(const PDH_HCOUNTER counter)
{
	DWORD count = 0;
	const PDH_FMT_COUNTERVALUE_ITEM_W* items = read_array(counter, &count);
	double result = 0.0;
	for (DWORD i = 0; i < count; ++i)
	{
		if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA && !loopback_instance(items[i].szName))
		{
			result += items[i].FmtValue.doubleValue;
		}
	}
	return result;
}

static double read_gpu_memory(void)
{
	DWORD count = 0;
	const PDH_FMT_COUNTERVALUE_ITEM_W* items = read_array(monitor.gpu_memory, &count);
	double result = 0.0;
	for (DWORD i = 0; i < count; ++i)
	{
		if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
		{
			result += items[i].FmtValue.doubleValue;
		}
	}
	return result;
}

/* Each logical processor's load, in order of group and number: the instances are "group,number", with totals between
   them. */
static void read_cores(sm_sample* out)
{
	DWORD count = 0;
	const PDH_FMT_COUNTERVALUE_ITEM_W* items = read_array(monitor.cores, &count);
	uint32_t keys[SM_MAX_CORES];
	uint32_t found = 0;
	for (DWORD i = 0; i < count && found < SM_MAX_CORES; ++i)
	{
		const wchar_t* name = items[i].szName;
		wchar_t* end = NULL;
		const unsigned long group = name != NULL ? wcstoul(name, &end, 10) : 0;
		if (name == NULL || end == name || *end != L',' || end[1] < L'0' || end[1] > L'9')
		{
			continue;
		}
		const uint32_t key = (uint32_t)(group * 1024 + wcstoul(end + 1, NULL, 10));
		const uint8_t percent = items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA
		                            ? sm_whole_percent(items[i].FmtValue.doubleValue)
		                            : 0;
		uint32_t at = found;
		for (; at > 0 && keys[at - 1] > key; --at)
		{
			keys[at] = keys[at - 1];
			out->core_percent[at] = out->core_percent[at - 1];
		}
		keys[at] = key;
		out->core_percent[at] = percent;
		++found;
	}
	out->core_count = found;
}

static int compare_process_pid(const void* left, const void* right)
{
	const sm_process* a = left;
	const sm_process* b = right;
	return a->pid == b->pid ? 0 : a->pid < b->pid ? -1 : 1;
}

static void read_process_gpu(sm_process* processes, const size_t count)
{
	if (!monitor.gpu_sampled || count == 0)
	{
		return;
	}
	DWORD item_count = 0;
	const PDH_FMT_COUNTERVALUE_ITEM_W* items = read_array(monitor.gpu, &item_count);
	if (item_count == 0)
	{
		return;
	}
	qsort(processes, count, sizeof *processes, compare_process_pid);
	bool available = false;
	for (DWORD i = 0; i < item_count; ++i)
	{
		const wchar_t* name = items[i].szName;
		if (name == NULL || wcsncmp(name, L"pid_", 4) != 0 || name[4] < L'0' || name[4] > L'9')
		{
			continue;
		}
		wchar_t* end;
		const unsigned long pid = wcstoul(name + 4, &end, 10);
		if (*end != L'_')
		{
			continue;
		}
		const PDH_FMT_COUNTERVALUE counter = items[i].FmtValue;
		const bool valid = (counter.CStatus == PDH_CSTATUS_VALID_DATA || counter.CStatus == PDH_CSTATUS_NEW_DATA) &&
		                   isfinite(counter.doubleValue);
		available = available || valid;
		const sm_process key = {.pid = (uint32_t)pid};
		sm_process* p = bsearch(&key, processes, count, sizeof *processes, compare_process_pid);
		if (p == NULL)
		{
			continue;
		}
		if (valid)
		{
			/* Like Task Manager, report the busiest engine rather than adding concurrent engines. */
			p->gpu_percent = fmin(fmax(fmax(p->gpu_percent, counter.doubleValue), 0.0), 100.0);
			p->counters |= SM_PROCESS_HAS_GPU;
		}
		else if ((p->counters & SM_PROCESS_HAS_GPU) == 0)
		{
			p->gpu_percent = -1.0;
		}
	}
	if (available)
	{
		for (size_t i = 0; i < count; ++i)
		{
			if (processes[i].gpu_percent >= 0.0)
			{
				processes[i].counters |= SM_PROCESS_HAS_GPU;
			}
		}
	}
}

static double read_gpu(bool* available)
{
	DWORD count = 0;
	const PDH_FMT_COUNTERVALUE_ITEM_W* items = read_array(monitor.gpu, &count);
	*available = monitor.gpu != NULL && count > 0;
	if (count == 0)
	{
		return 0.0;
	}

	/* Each engine's busy time is summed over its processes; the busiest engine is the GPU's load. */
	const wchar_t* keys[SM_MAX_ENGINES];
	size_t key_lengths[SM_MAX_ENGINES];
	double sums[SM_MAX_ENGINES];
	size_t engines = 0;
	const wchar_t marker[] = L"engtype_";
	for (DWORD i = 0; i < count; ++i)
	{
		if (items[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA)
		{
			continue;
		}
		const wchar_t* name = items[i].szName;
		const size_t name_length = name != NULL ? wcslen(name) : 0;
		const wchar_t* found = name != NULL ? wcsstr(name, marker) : NULL;
		const wchar_t* engine = found != NULL ? found + 8 : (name != NULL ? name + name_length : L"");
		const size_t engine_length = found != NULL ? name_length - (size_t)(found - name) - 8 : 0;
		size_t slot = 0;
		while (slot < engines && !(key_lengths[slot] == engine_length &&
		                           (engine_length == 0 || wcsncmp(keys[slot], engine, engine_length) == 0)))
		{
			++slot;
		}
		if (slot == engines)
		{
			if (engines == SM_MAX_ENGINES)
			{
				continue;
			}
			keys[engines] = engine;
			key_lengths[engines] = engine_length;
			sums[engines] = 0.0;
			++engines;
		}
		sums[slot] += items[i].FmtValue.doubleValue;
	}

	double busiest = 0.0;
	for (size_t i = 0; i < engines; ++i)
	{
		if (sums[i] > busiest)
		{
			busiest = sums[i];
		}
	}
	return fmin(fmax(busiest, 0.0), 100.0);
}

static void read_gpu_adapters(sm_sample* out)
{
	D3DKMT_ENUMADAPTERS adapters = {0};
	if (D3DKMTEnumAdapters(&adapters) < 0)
	{
		return;
	}
	for (ULONG i = 0; i < adapters.NumAdapters; ++i)
	{
		const D3DKMT_HANDLE handle = adapters.Adapters[i].hAdapter;
		D3DKMT_ADAPTER_PERFDATA data = {0};
		D3DKMT_QUERYADAPTERINFO query = {.hAdapter = handle,
		                                 .Type = KMTQAITYPE_ADAPTERPERFDATA,
		                                 .pPrivateDriverData = &data,
		                                 .PrivateDriverDataSize = sizeof data};
		if (D3DKMTQueryAdapterInfo(&query) >= 0)
		{
			sm_record_gpu_temperature(out, (double)data.Temperature / 10.0);
		}
		D3DKMT_SEGMENTSIZEINFO memory = {0};
		query.Type = KMTQAITYPE_GETSEGMENTSIZE;
		query.pPrivateDriverData = &memory;
		query.PrivateDriverDataSize = sizeof memory;
		if (D3DKMTQueryAdapterInfo(&query) >= 0)
		{
			out->gpu_memory_total += memory.DedicatedVideoMemorySize;
		}
		const D3DKMT_CLOSEADAPTER close = {.hAdapter = handle};
		(void)D3DKMTCloseAdapter(&close);
	}
}

void sm_monitor_sample(sm_sample* out)
{
	memset(out, 0, sizeof *out);
	if (!monitor.initialized)
	{
		sm_monitor_initialize(monitor.alloc);
	}
	/* PDH's rates are taken between two collections. One closer than SM_MIN_RATE_NS to the last keeps the readings
	   that collection left, so the first sample after start-up and a fast refresh measure no moment. */
	const ULONGLONG now = GetTickCount64();
	const bool collect = !monitor.collected || now - monitor.collected_ms >= (ULONGLONG)(SM_MIN_RATE_NS / 1000000);
	if (collect)
	{
		monitor.gpu_sampled = monitor.query != NULL && PdhCollectQueryData(monitor.query) == ERROR_SUCCESS;
		monitor.collected = true;
		monitor.collected_ms = now;
	}

	out->cpu_percent = read_counter(monitor.cpu);
	out->disk_percent = read_counter(monitor.disk);
	const double handles = read_counter(monitor.handles);
	out->handle_count = handles > 0.0 ? (uint64_t)handles : 0;
	out->network_bytes_per_second = read_network(monitor.network);
	out->network_received_per_second = read_network(monitor.network_received);
	out->network_sent_per_second = read_network(monitor.network_sent);
	out->has_disk_rates = monitor.disk_read != NULL && monitor.disk_written != NULL;
	out->disk_read_per_second = read_counter(monitor.disk_read);
	out->disk_written_per_second = read_counter(monitor.disk_written);
	read_cores(out);
	const double gpu_memory = read_gpu_memory();
	out->gpu_memory_used = gpu_memory > 0.0 ? (uint64_t)gpu_memory : 0;
	out->gpu_percent = read_gpu(&out->gpu_available);
	read_gpu_adapters(out);

	MEMORYSTATUSEX memory;
	memset(&memory, 0, sizeof memory);
	memory.dwLength = sizeof memory;
	if (GlobalMemoryStatusEx(&memory))
	{
		out->memory_load = memory.dwMemoryLoad;
		out->memory_total_bytes = memory.ullTotalPhys;
		out->memory_available_bytes = memory.ullAvailPhys;
	}

	wchar_t root[] = {(wchar_t)monitor.hardware.system_drive, L':', L'\\', L'\0'};
	ULARGE_INTEGER free_available;
	ULARGE_INTEGER total;
	ULARGE_INTEGER total_free;
	if (GetDiskFreeSpaceExW(root, &free_available, &total, &total_free))
	{
		out->disk_total_bytes = total.QuadPart;
		out->disk_free_bytes = total_free.QuadPart;
	}
}

dd_status sm_system_summary(const sm_hardware* hardware, dd_arena* arena, sm_summary* out)
{
	sm_list rows;
	sm_list_init(&rows, sizeof(sm_summary_row), _Alignof(sm_summary_row));
	out->p = NULL;
	out->len = 0;

	wchar_t buffer[256];
	DWORD length = sizeof buffer / sizeof buffer[0];
	memset(buffer, 0, sizeof buffer);
	if (GetComputerNameW(buffer, &length))
	{
		sm_summary_add(arena, &rows, "Computer Name", utf8_text(arena, buffer, length));
	}
	length = sizeof buffer / sizeof buffer[0];
	memset(buffer, 0, sizeof buffer);
	if (GetUserNameW(buffer, &length))
	{
		size_t count = length;
		while (count > 0 && buffer[count - 1] == L'\0')
		{
			--count;
		}
		sm_summary_add(arena, &rows, "User Name", utf8_text(arena, buffer, count));
	}

	OSVERSIONINFOW version;
	memset(&version, 0, sizeof version);
	version.dwOSVersionInfoSize = sizeof version;
	const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	if (ntdll != NULL)
	{
		typedef LONG(WINAPI * rtl_get_version_fn)(PRTL_OSVERSIONINFOW);
		const rtl_get_version_fn get_version = (rtl_get_version_fn)(void*)GetProcAddress(ntdll, "RtlGetVersion");
		if (get_version != NULL)
		{
			get_version(&version);
		}
	}
	char build[64];
	snprintf(build, sizeof build, "%" PRIu32 ".%" PRIu32 ".%" PRIu32, (uint32_t)version.dwMajorVersion,
	         (uint32_t)version.dwMinorVersion, (uint32_t)version.dwBuildNumber);
	sm_summary_add(arena, &rows, "OS Version", sm_text(arena, build));

	SYSTEM_INFO system;
	memset(&system, 0, sizeof system);
	GetNativeSystemInfo(&system);
	const char* architecture = "Unknown";
	switch (system.wProcessorArchitecture)
	{
	case PROCESSOR_ARCHITECTURE_AMD64: architecture = "x64"; break;
	case PROCESSOR_ARCHITECTURE_ARM64: architecture = "ARM64"; break;
	case PROCESSOR_ARCHITECTURE_INTEL: architecture = "x86"; break;
	default: break;
	}
	sm_summary_add(arena, &rows, "Architecture", sm_text(arena, architecture));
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

	MEMORYSTATUSEX memory;
	memset(&memory, 0, sizeof memory);
	memory.dwLength = sizeof memory;
	if (GlobalMemoryStatusEx(&memory))
	{
		sm_summary_add(arena, &rows, "Total RAM", sm_format_bytes(arena, memory.ullTotalPhys));
		sm_summary_add(arena, &rows, "Available RAM", sm_format_bytes(arena, memory.ullAvailPhys));
		char load[32];
		snprintf(load, sizeof load, "%" PRIu32 "%%", (uint32_t)memory.dwMemoryLoad);
		sm_summary_add(arena, &rows, "Memory Load", sm_text(arena, load));
	}
	sm_summary_add_disk(arena, &rows, hardware);

	const uint64_t uptime = GetTickCount64();
	char time_text[64];
	snprintf(time_text, sizeof time_text, "%" PRIu64 " hours, %" PRIu64 " minutes", uptime / 3600000,
	         uptime % 3600000 / 60000);
	sm_summary_add(arena, &rows, "System Uptime", sm_text(arena, time_text));

	out->p = (sm_summary_row*)rows.items;
	out->len = rows.count;
	return DD_OK;
}
