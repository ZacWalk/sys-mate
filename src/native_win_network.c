#define WIN32_LEAN_AND_MEAN
#include "native_internal.h"

#include "libdesktop/base/check.h"
#include "libdesktop/sys/thread.h"

#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const GUID network_provider = {0x7dd42a49, 0x5329, 0x4832, {0x8d, 0xfd, 0x43, 0xd9, 0x79, 0x15, 0x3a, 0x88}};
static const GUID tcpip_provider = {0x2f07e2ee, 0x15db, 0x40f1, {0x90, 0xef, 0x9d, 0x7b, 0xa2, 0x82, 0x18, 0x8a}};
static const uint64_t tcpip_keywords = UINT64_C(0x700000004); /* send, receive, connect and TCB */

enum
{
	SM_TCP_BITS = 14,
	SM_TCP_SLOTS = 1 << SM_TCP_BITS,
	SM_TCP_PROBES = 16,
	SM_TCP_ACCEPT = 1017,
	SM_TCP_CONNECT = 1033,
	SM_TCP_CLOSE = 1038,
	SM_TCP_ABORT = 1040,
	SM_TCP_RECEIVE = 1074,
	SM_UDP_SEND = 1169,
	SM_UDP_RECEIVE = 1170,
	SM_TCP_RUNDOWN = 1300,
	SM_TCP_SEND = 1426,
	SM_TRACE_RETRY_MS = 10000
};

typedef struct sm_tcp_owner
{
	uint64_t tcb;
	uint64_t seen_at;
	uint32_t pid;
} sm_tcp_owner;

typedef struct sm_trace_properties
{
	EVENT_TRACE_PROPERTIES value;
	wchar_t name[64];
} sm_trace_properties;

typedef struct sm_network_process
{
	uint32_t pid;
	uint32_t index; /* the record's place in the sample's process list */
	uint64_t created;
	uint64_t bytes;
} sm_network_process;

/* Taken exclusive by the main thread and the consumer, and never held across a sort or a call to the system. It keeps
   the live counters sorted by PID with each event's bytes added to its process's, and guards the TCP owners, tcp_full,
   running and consumer_error. The consumer adds to the counters as events arrive and the main thread carries them over
   to each sample's processes, so they are shared rather than handed over. AGENTS.md says what else crosses. */
static SRWLOCK network_lock = SRWLOCK_INIT;
static struct
{
	TRACEHANDLE session;
	TRACEHANDLE consumer;
	sys_thread thread;
	wchar_t name[64];
	const dd_allocator* alloc;
	sm_network_process* allocation;
	sm_network_process* processes;
	sm_network_process* next;
	sm_tcp_owner* tcp;
	size_t count;
	size_t capacity;
	uint64_t lost;
	uint64_t owner;    /* the thread that samples, the main thread */
	uint64_t retry_at; /* GetTickCount64's time to try a failed start again */
	dd_error error;
	ULONG consumer_error;
	bool denied;
	bool running;
	bool tcp_full;
} network;

static void check_owner(void)
{
	LD_CHECK(network.owner == 0 || network.owner == sys_thread_id());
}

static int compare_pid(const void* left, const void* right)
{
	const uint32_t a = ((const sm_network_process*)left)->pid;
	const uint32_t b = ((const sm_network_process*)right)->pid;
	return a < b ? -1 : a > b ? 1 : 0;
}

static sm_network_process* find_process(uint32_t pid)
{
	const sm_network_process key = {.pid = pid};
	return network.count == 0 ? NULL : bsearch(&key, network.processes, network.count, sizeof key, compare_pid);
}

static bool read_u32(dd_view_u8 data, size_t* at, uint32_t* n)
{
	if (*at > data.len || data.len - *at < sizeof *n)
	{
		return false;
	}
	memcpy(n, data.p + *at, sizeof *n);
	*at += sizeof *n;
	return true;
}

static bool skip_address(dd_view_u8 data, size_t* at)
{
	uint32_t bytes;
	if (!read_u32(data, at, &bytes) || bytes > data.len - *at)
	{
		return false;
	}
	*at += bytes;
	return true;
}

static bool read_pointer(dd_view_u8 data, size_t* at, size_t bytes, uint64_t* n)
{
	if (*at > data.len || data.len - *at < bytes)
	{
		return false;
	}
	*n = 0;
	memcpy(n, data.p + *at, bytes);
	*at += bytes;
	return true;
}

/* TCB addresses are opaque keys, not process IDs. Keep the time of the ownership record to reject PID reuse. */
static sm_tcp_owner* tcp_owner(uint64_t tcb, bool insert)
{
	const size_t start = (size_t)(((tcb >> 4) * UINT64_C(11400714819323198485)) >> (64 - SM_TCP_BITS));
	sm_tcp_owner* free_slot = NULL;
	for (size_t i = 0; i < SM_TCP_PROBES; ++i)
	{
		sm_tcp_owner* owner = &network.tcp[(start + i) % SM_TCP_SLOTS];
		if (owner->tcb == tcb)
		{
			return owner;
		}
		if (free_slot == NULL && owner->tcb == 0)
		{
			free_slot = owner;
		}
	}
	if (insert && free_slot == NULL)
	{
		network.tcp_full = true;
	}
	return insert ? free_slot : NULL;
}

static void set_tcp_owner(uint64_t tcb, uint64_t time, uint32_t pid)
{
	AcquireSRWLockExclusive(&network_lock);
	sm_tcp_owner* owner = tcp_owner(tcb, pid != 0);
	if (owner != NULL && time >= owner->seen_at)
	{
		*owner = pid != 0 ? (sm_tcp_owner){tcb, time, pid} : (sm_tcp_owner){0};
	}
	ReleaseSRWLockExclusive(&network_lock);
}

static void add_bytes(uint32_t pid, uint32_t bytes, uint64_t at)
{
	sm_network_process* process = find_process(pid);
	if (process != NULL && at >= process->created)
	{
		process->bytes += bytes;
	}
}

static void tcpip_event(const EVENT_RECORD* event, dd_view_u8 data, uint64_t time)
{
	const EVENT_DESCRIPTOR desc = event->EventHeader.EventDescriptor;
	const size_t ptr = (event->EventHeader.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER) != 0 ? 4u : 8u;
	size_t at = 0;
	uint64_t tcb;
	uint32_t pid;
	uint32_t bytes;
	uint32_t ignored;
	switch (desc.Id)
	{
	case SM_TCP_ACCEPT:
	case SM_TCP_CONNECT:
	case SM_TCP_CLOSE:
	case SM_TCP_ABORT:
	{
		uint32_t status;
		if (desc.Version > 1 || !skip_address(data, &at) || !skip_address(data, &at) || !read_u32(data, &at, &status) ||
		    !read_u32(data, &at, &pid) || !read_u32(data, &at, &ignored) || !read_pointer(data, &at, ptr, &tcb) ||
		    tcb == 0)
		{
			return;
		}
		const bool opened = desc.Id == SM_TCP_ACCEPT || desc.Id == SM_TCP_CONNECT;
		set_tcp_owner(tcb, time, opened && status == 0 ? pid : 0);
		return;
	}
	case SM_TCP_RUNDOWN:
		if (desc.Version > 3 || !read_pointer(data, &at, ptr, &tcb) || tcb == 0 || !skip_address(data, &at) ||
		    !skip_address(data, &at) || !read_u32(data, &at, &ignored) || !read_u32(data, &at, &pid) || pid == 0)
		{
			return;
		}
		set_tcp_owner(tcb, time, pid);
		return;
	case SM_UDP_SEND:
	case SM_UDP_RECEIVE:
		at = ptr + sizeof(uint32_t);
		if (desc.Version <= 1 && read_u32(data, &at, &bytes) && bytes != 0 && skip_address(data, &at) &&
		    skip_address(data, &at) && read_u32(data, &at, &pid))
		{
			AcquireSRWLockExclusive(&network_lock);
			add_bytes(pid, bytes, time);
			ReleaseSRWLockExclusive(&network_lock);
		}
		return;
	case SM_TCP_SEND:
	case SM_TCP_RECEIVE:
		if (desc.Version > 1 || !read_pointer(data, &at, ptr, &tcb) || tcb == 0)
		{
			return;
		}
		if (desc.Id == SM_TCP_SEND)
		{
			/* The send-completion record has a NUL-terminated UTF-16 reason before NumBytes. */
			while (data.len - at >= 2 && (data.p[at] != 0 || data.p[at + 1] != 0))
			{
				at += 2;
			}
			at += 2;
		}
		if (read_u32(data, &at, &bytes) && bytes != 0)
		{
			AcquireSRWLockExclusive(&network_lock);
			const sm_tcp_owner* owner = tcp_owner(tcb, false);
			if (owner != NULL && time >= owner->seen_at)
			{
				add_bytes(owner->pid, bytes, owner->seen_at);
			}
			ReleaseSRWLockExclusive(&network_lock);
		}
		return;
	default: return;
	}
}

static void WINAPI network_event(PEVENT_RECORD event)
{
	const EVENT_DESCRIPTOR desc = event->EventHeader.EventDescriptor;
	const uint64_t time = (uint64_t)event->EventHeader.TimeStamp.QuadPart;
	if (event->UserData == NULL)
	{
		return;
	}
	if (network.tcp != NULL && IsEqualGUID(&event->EventHeader.ProviderId, &tcpip_provider))
	{
		tcpip_event(event, dd_view_u8_make(event->UserData, event->UserDataLength), time);
		return;
	}
	switch (desc.Id)
	{
	case 10:
	case 11: /* TCPv4 send and receive */
	case 26:
	case 27: /* TCPv6 */
	case 42:
	case 43: /* UDPv4 */
	case 58:
	case 59: /* UDPv6 */ break;
	default: return;
	}
	/* Version-zero send/receive events lead with two UInt32 fields, PID and size. */
	uint32_t data[2];
	if (desc.Version != 0 || event->UserDataLength < sizeof data ||
	    !IsEqualGUID(&event->EventHeader.ProviderId, &network_provider))
	{
		return;
	}
	memcpy(data, event->UserData, sizeof data);
	AcquireSRWLockExclusive(&network_lock);
	add_bytes(data[0], data[1], time);
	ReleaseSRWLockExclusive(&network_lock);
}

static void consume_network(void* ctx)
{
	(void)ctx;
	TRACEHANDLE handle = network.consumer;
	const ULONG status = ProcessTrace(&handle, 1, NULL, NULL);
	AcquireSRWLockExclusive(&network_lock);
	network.consumer_error = status;
	network.running = false;
	ReleaseSRWLockExclusive(&network_lock);
}

static sm_trace_properties trace_properties(void)
{
	sm_trace_properties p = {0};
	p.value.Wnode.BufferSize = sizeof p;
	p.value.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
	p.value.Wnode.ClientContext = 1; /* QPC; ProcessTrace converts event times to FILETIME */
	p.value.LoggerNameOffset = offsetof(sm_trace_properties, name);
	p.value.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
	p.value.FlushTimer = 1;
	return p;
}

/* The join waits only for the events already queued: CloseTrace ends ProcessTrace once it has delivered them, and each
   takes network_lock, which this thread does not hold, for a moment. */
void sm_process_sampling_stop(void)
{
	check_owner();
	if (network.session != 0)
	{
		sm_trace_properties p = trace_properties();
		(void)ControlTraceW(network.session, NULL, &p.value, EVENT_TRACE_CONTROL_STOP);
	}
	if (network.consumer != 0)
	{
		(void)CloseTrace(network.consumer);
		sys_thread_join(&network.thread);
	}
	if (network.allocation != NULL)
	{
		dd_free(network.alloc, network.allocation, network.capacity * 2 * sizeof *network.allocation);
	}
	if (network.tcp != NULL)
	{
		dd_free(network.alloc, network.tcp, SM_TCP_SLOTS * sizeof *network.tcp);
	}
	memset(&network, 0, sizeof network);
}

static dd_status trace_error(dd_error* error, const char* operation, ULONG code)
{
	char text[128];
	(void)snprintf(text, sizeof text, "%s failed (Windows error %lu).", operation, code);
	return dd_fail(error, code == ERROR_ACCESS_DENIED || code == ERROR_PRIVILEGE_NOT_HELD ? DD_ACCESS_DENIED : DD_IO,
	               dd_string_cstr(text));
}

static dd_status capture_tcp_owners(dd_error* error)
{
	const ULONG status = EnableTraceEx2(network.session, &tcpip_provider, EVENT_CONTROL_CODE_CAPTURE_STATE,
	                                    TRACE_LEVEL_VERBOSE, tcpip_keywords, 0, 0, NULL);
	return status == ERROR_SUCCESS ? DD_OK : trace_error(error, "Reading existing Windows TCP connections", status);
}

dd_status sm_process_network_status(dd_error* error)
{
	check_owner();
	if (error != NULL)
	{
		*error = network.error;
	}
	return network.error.status;
}

static dd_status start_network(dd_error* error)
{
	sm_trace_properties p = trace_properties();
	TRACEHANDLE session = 0;
	(void)swprintf(network.name, sizeof network.name / sizeof network.name[0], L"SysMate-Network-%lu",
	               GetCurrentProcessId());
	const ULONG started = StartTraceW(&session, network.name, &p.value);
	if (started != ERROR_SUCCESS)
	{
		return trace_error(error, "Starting the network trace", started);
	}
	network.session = session;
	const uint64_t ipv4_ipv6 = 0x30;
	const ULONG enabled = EnableTraceEx2(session, &network_provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
	                                     TRACE_LEVEL_INFORMATION, ipv4_ipv6, 0, 0, NULL);
	if (enabled == ERROR_ACCESS_DENIED || enabled == ERROR_PRIVILEGE_NOT_HELD)
	{
		network.tcp = dd_alloc(network.alloc, SM_TCP_SLOTS * sizeof *network.tcp);
		if (network.tcp == NULL)
		{
			return dd_fail(error, DD_NO_MEMORY, dd_string_cstr("Allocating TCP connection owners failed."));
		}
		memset(network.tcp, 0, SM_TCP_SLOTS * sizeof *network.tcp);
		static const USHORT events[] = {SM_TCP_ACCEPT, SM_TCP_CONNECT, SM_TCP_CLOSE,   SM_TCP_ABORT, SM_TCP_RECEIVE,
		                                SM_UDP_SEND,   SM_UDP_RECEIVE, SM_TCP_RUNDOWN, SM_TCP_SEND};
		struct
		{
			BOOLEAN in;
			UCHAR reserved;
			USHORT count;
			USHORT ids[sizeof events / sizeof events[0]];
		} selection = {TRUE, 0, (USHORT)(sizeof events / sizeof events[0]), {0}};
		memcpy(selection.ids, events, sizeof events);
		EVENT_FILTER_DESCRIPTOR filter = {(ULONGLONG)(uintptr_t)&selection, sizeof selection,
		                                  EVENT_FILTER_TYPE_EVENT_ID};
		ENABLE_TRACE_PARAMETERS params = {.Version = ENABLE_TRACE_PARAMETERS_VERSION_2,
		                                  .EnableFilterDesc = &filter,
		                                  .FilterDescCount = 1};
		const ULONG fallback = EnableTraceEx2(session, &tcpip_provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
		                                      TRACE_LEVEL_VERBOSE, tcpip_keywords, 0, 0, &params);
		if (fallback != ERROR_SUCCESS)
		{
			return trace_error(error, "Enabling Windows TCP/IP events", fallback);
		}
	}
	else if (enabled != ERROR_SUCCESS)
	{
		return trace_error(error, "Enabling Windows network events", enabled);
	}
	EVENT_TRACE_LOGFILEW trace = {0};
	trace.LoggerName = network.name;
	trace.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
	trace.EventRecordCallback = network_event;
	const TRACEHANDLE consumer = OpenTraceW(&trace);
	if (consumer == INVALID_PROCESSTRACE_HANDLE)
	{
		return trace_error(error, "Opening the network trace", GetLastError());
	}
	network.consumer = consumer;
	network.running = true;
	const dd_status started_thread = sys_thread_start(&network.thread, consume_network, NULL, error);
	if (started_thread != DD_OK || network.tcp == NULL)
	{
		return started_thread;
	}
	return capture_tcp_owners(error);
}

void sm_win_process_network_sample(sm_process* processes, size_t count, const dd_allocator* alloc)
{
	check_owner();
	const uint64_t now = GetTickCount64();
	if (network.session == 0 && !network.denied && now >= network.retry_at)
	{
		dd_error error = {0};
		network.alloc = alloc;
		if (start_network(&error) != DD_OK)
		{
			/* A denial stands until sampling stops; anything else is tried again after a pause. */
			sm_process_sampling_stop();
			network.error = error;
			network.denied = error.status == DD_ACCESS_DENIED;
			network.retry_at = now + SM_TRACE_RETRY_MS;
		}
	}
	network.owner = sys_thread_id();
	if (network.session == 0 || count == 0)
	{
		return;
	}

	sm_network_process* grown = NULL;
	const size_t capacity = count > network.capacity ? count : network.capacity;
	if (capacity != network.capacity)
	{
		grown = dd_alloc(network.alloc, capacity * 2 * sizeof *grown);
		if (grown == NULL)
		{
			(void)dd_fail(&network.error, DD_NO_MEMORY, dd_string_cstr("Allocating process network counters failed."));
			return;
		}
	}
	/* The consumer reads only the live half, so the spare one is filled and sorted before the lock is taken. */
	sm_network_process* const next = grown != NULL ? grown : network.next;
	size_t used = 0;
	for (size_t i = 0; i < count; ++i)
	{
		if (processes[i].created != 0)
		{
			next[used++] = (sm_network_process){processes[i].pid, (uint32_t)i, processes[i].created, 0};
		}
	}
	qsort(next, used, sizeof *next, compare_pid);
	sm_trace_properties p = trace_properties();
	const ULONG queried = ControlTraceW(network.session, NULL, &p.value, EVENT_TRACE_CONTROL_QUERY);
	const uint64_t lost = (uint64_t)p.value.EventsLost + p.value.RealTimeBuffersLost;

	AcquireSRWLockExclusive(&network_lock);
	const bool running = network.running;
	const ULONG consumer_error = network.consumer_error;
	const bool dropped = queried == ERROR_SUCCESS && lost != network.lost;
	const bool tcp_full = network.tcp_full;
	/* Both halves are in PID order, so one pass carries each counter over. */
	size_t live = 0;
	for (size_t i = 0; i < used; ++i)
	{
		while (live < network.count && network.processes[live].pid < next[i].pid)
		{
			++live;
		}
		const sm_network_process* before = live < network.count && network.processes[live].pid == next[i].pid
		                                       ? &network.processes[live]
		                                       : NULL;
		next[i].bytes = before != NULL && before->created == next[i].created ? before->bytes : 0;
		processes[next[i].index].network_bytes = next[i].bytes;
	}
	sm_network_process* const old_allocation = network.allocation;
	const size_t old_capacity = network.capacity;
	network.next = grown != NULL ? grown + capacity : network.processes;
	network.processes = next;
	network.count = used;
	if (queried == ERROR_SUCCESS)
	{
		network.lost = lost;
	}
	if (dropped && network.tcp != NULL)
	{
		memset(network.tcp, 0, SM_TCP_SLOTS * sizeof *network.tcp);
		network.tcp_full = false;
	}
	if (grown != NULL)
	{
		network.allocation = grown;
		network.capacity = capacity;
	}
	ReleaseSRWLockExclusive(&network_lock);
	if (running && queried == ERROR_SUCCESS && !dropped)
	{
		for (size_t i = 0; i < count; ++i)
		{
			if (processes[i].created != 0)
			{
				processes[i].counters |= SM_PROCESS_HAS_NETWORK;
			}
		}
	}
	if (!running)
	{
		if (consumer_error != ERROR_SUCCESS)
		{
			(void)trace_error(&network.error, "Reading the network trace", consumer_error);
		}
		else
		{
			(void)dd_fail(&network.error, DD_IO, dd_string_cstr("The network trace stopped."));
		}
	}
	else if (queried != ERROR_SUCCESS)
	{
		(void)trace_error(&network.error, "Querying the network trace", queried);
	}
	else if (dropped)
	{
		(void)dd_fail(&network.error, DD_IO,
		              dd_string_cstr("Windows dropped network events. Waiting for a fresh reading."));
		if (network.tcp != NULL)
		{
			(void)capture_tcp_owners(&network.error);
		}
	}
	else if (tcp_full)
	{
		(void)dd_fail(&network.error, DD_LIMIT, dd_string_cstr("Some Windows TCP connections could not be tracked."));
	}
	else
	{
		network.error = (dd_error){0};
	}
	if (grown != NULL && old_allocation != NULL)
	{
		dd_free(network.alloc, old_allocation, old_capacity * 2 * sizeof *grown);
	}
}
