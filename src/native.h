#ifndef SYSMATE_NATIVE_H
#define SYSMATE_NATIVE_H

/* SysMate's only OS-facing surface: what each system's monitoring gives the application, as UTF-8 records and integer
   identities. The application includes no system header. Each system's backend is fenced in its own files -
   native_win.c with native_win_network.c and native_win_finder.c, native_linux.c, native_macos.c - and native_common.c
   holds what they share.

   sys lists no processes, modules, sockets or windows, and reads no performance counters, so SysMate keeps its own,
   shaped as sys's listings are: a cursor opened with the caller's allocator fills the caller's array and the caller's
   text, a batch at a time, and is closed. */

#include "dd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* NEEDS sys: a process cursor - sys_processes_open(sys_processes*, const dd_allocator*, dd_error*),
   sys_processes_next(sys_processes*, sys_process* out, size_t cap, dd_slice_u8 text, size_t* count, dd_error*),
   sys_processes_close(sys_processes*) - with the modules of one, terminate and the performance counters below. */

typedef struct sm_rect
{
	int32_t left;
	int32_t top;
	int32_t right;
	int32_t bottom;
} sm_rect;

typedef struct sm_hardware
{
	dd_string cpu_name;
	uint32_t logical_cores;
	uint32_t cpu_mhz;
	dd_string gpu_name;
	uint8_t system_drive; /* the drive's letter on Windows, '/' elsewhere */
	uint64_t disk_total_bytes;
	uint64_t disk_free_bytes;
} sm_hardware;

typedef struct sm_sample
{
	double cpu_percent;
	uint32_t memory_load;
	uint64_t memory_total_bytes;
	uint64_t memory_available_bytes;
	double disk_percent;
	double network_bytes_per_second;
	double gpu_percent;
	bool gpu_available;
	uint64_t handle_count;
	uint64_t disk_total_bytes;
	uint64_t disk_free_bytes;
} sm_sample;

enum
{
	SM_PROCESS_HAS_CPU = 1,
	SM_PROCESS_HAS_IO = 2,
	SM_PROCESS_HAS_GPU = 4,
	SM_PROCESS_HAS_NETWORK = 8,
	SM_PROCESS_HAS_MEMORY = 16
};

typedef struct sm_socket_bytes
{
	uint64_t id;
	uint64_t bytes;
} sm_socket_bytes;

typedef struct sm_gpu_time
{
	uint64_t engine;
	uint64_t client;
	uint64_t busy_ns;
} sm_gpu_time;

typedef struct sm_process
{
	uint32_t pid;
	uint32_t parent_pid; /* the process that started it, 0 for none; on Windows it may have exited and its PID been
	                        reused, which a creation time later than this process's shows */
	uint32_t counters;
	uint32_t reserved;
	uint64_t created;
	dd_string name;
	dd_string path;
	uint64_t working_set;  /* Total resident bytes, as reported by the agent. */
	uint64_t memory_bytes; /* Processes column: private working set on Windows, resident size elsewhere. */
	uint64_t cpu_ns;
	uint64_t io_bytes;
	uint64_t network_bytes;       /* Windows: cumulative bytes observed by the trace */
	double gpu_percent;           /* Windows: already sampled over the PDH interval */
	const sm_gpu_time* gpu_times; /* Linux: cumulative, sorted by engine and client, borrowed from the cursor */
	size_t gpu_time_count;
	const sm_socket_bytes* sockets; /* Linux: cumulative, sorted by socket ID, borrowed from the cursor */
	size_t socket_count;
} sm_process;

typedef struct sm_module
{
	dd_string name;
	dd_string path;
	uint64_t size;
} sm_module;

typedef struct sm_connection
{
	dd_string protocol;
	dd_string local_address;
	dd_string remote_address;
	dd_string state;
	uint32_t pid;
	dd_string process_name;
} sm_connection;

typedef struct sm_window
{
	uint64_t window_id;
	dd_string title;
	dd_string class_name;
	uint32_t pid;
	uint32_t tid;
	sm_rect bounds;
	uint32_t style;
	uint32_t extended_style;
	uint64_t parent_id; /* a child window's parent; 0 for a top-level window */
	uint64_t owner_id;  /* a top-level window's owner; 0 for none */
} sm_window;

typedef struct sm_summary_row
{
	dd_string label;
	dd_string value;
} sm_summary_row;

typedef struct sm_summary
{
	sm_summary_row* p;
	size_t len;
} sm_summary;

/* NEEDS sys: performance counters - sys_counters_open(sys_counters*, const dd_allocator*, dd_error*),
   sys_counters_read(sys_counters*, sys_counter_sample* out), sys_counters_close(sys_counters*) - for the processor,
   memory, the system disk, the network, the GPU and handles.

   The performance monitor is the one the backend keeps, in its own file, read by one thread at a time: the main
   thread's timer. Its hardware text comes from alloc, which outlives it, and shutdown gives it back. */
bool sm_monitor_initialize(const dd_allocator* alloc);
const sm_hardware* sm_monitor_hardware(void);
void sm_monitor_sample(sm_sample* out);
void sm_monitor_shutdown(void);
/* Discards the previous Processes tab sampling session, if the backend keeps one. */
void sm_process_sampling_stop(void);
/* Status of the last attempt to sample process network traffic. */
dd_status sm_process_network_status(dd_error* error);

/* ---- Listings ---------------------------------------------------------------------------------------------------- */

typedef enum sm_listing
{
	SM_LIST_PROCESSES = 1,
	SM_LIST_MODULES,
	SM_LIST_CONNECTIONS,
	SM_LIST_WINDOWS
} sm_listing;

/* A listing taken when it is opened and handed out in batches. Its storage comes from the allocator it was opened with
   and goes back when it is closed; a zeroed cursor may be closed. */
typedef struct sm_cursor
{
	dd_arena arena; /* the system's answer */
	const void* records;
	size_t count;
	size_t next;
	uint32_t listing; /* sm_listing */
	uint32_t reserved;
} sm_cursor;

/* NEEDS sys: sys_modules_open(sys_modules*, uint32_t pid, const dd_allocator*, dd_error*), _next and _close;
   sys_sockets_open(sys_sockets*, const dd_allocator*, dd_error*), _next and _close, with each socket's owning pid;
   sys_windows_open(sys_windows*, const dd_allocator*, dd_error*), _next and _close, for other programs' top-level
   windows. Until then these cursors are SysMate's. */
/* With usage, also collect the counters for the live Processes tab. GPU times remain valid until close. */
dd_status sm_processes_open(sm_cursor* it, bool usage, const dd_allocator* alloc, dd_error* err);
dd_status sm_modules_open(sm_cursor* it, uint32_t pid, const dd_allocator* alloc, dd_error* err);
dd_status sm_connections_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err);
dd_status sm_windows_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err);

/* The next records into out, at most cap, their text copied into text: *count of them, 0 at the end. Processes come by
   name, ignoring ASCII case, then by PID. DD_TOO_SMALL when not even the next record and its text fit. */
dd_status sm_processes_next(sm_cursor* it, sm_process* out, size_t cap, dd_slice_u8 text, size_t* count, dd_error* err);
dd_status sm_modules_next(sm_cursor* it, sm_module* out, size_t cap, dd_slice_u8 text, size_t* count, dd_error* err);
dd_status sm_connections_next(sm_cursor* it, sm_connection* out, size_t cap, dd_slice_u8 text, size_t* count,
                              dd_error* err);
dd_status sm_windows_next(sm_cursor* it, sm_window* out, size_t cap, dd_slice_u8 text, size_t* count, dd_error* err);
void sm_cursor_close(sm_cursor* it);

/* Whether the system lists other programs' top-level windows - Windows alone - and can close an individual listed
   window. Elsewhere the Windows tab is gone and the window calls below answer nothing. */
bool sm_lists_windows(void);
bool sm_can_close_windows(void);

/* The window finder, as Spy++'s - Windows alone. While the finder is dragged, track answers the window under the pointer
   and frames it on screen: its record into out, its class and title copied into text. 0, with the frame hidden, for
   none and for SysMate's own windows. stop takes the frame away. On the application's thread; elsewhere they answer
   nothing. */
bool sm_can_find_windows(void);
uint64_t sm_finder_track(sm_window* out, dd_slice_u8 text);
void sm_finder_stop(void);

/* What the system calls the program that shows a path: Explorer on Windows, File Manager on Linux, Finder on macOS.
   Static. */
dd_string sm_file_browser_name(void);

/* NEEDS sys: sys_terminate_process(uint32_t pid, uint64_t created, dd_error*) and
   sys_close_window(uint64_t window, dd_error*).

   The actions answer null when they are done, else the message the user is told; the strings are literals. alloc is
   for what an action reads on the way. */
const char* sm_show_process(const sm_process* process);
const char* sm_show_module(const sm_module* module);
const char* sm_terminate_process(const sm_process* process, const dd_allocator* alloc);
const char* sm_show_window_process(const sm_window* window, const dd_allocator* alloc);
const char* sm_close_window(const sm_window* window, const dd_allocator* alloc);
const char* sm_open_issue(void);

/* The system summary the About page and the system_info tool show, in arena. */
dd_status sm_system_summary(const sm_hardware* hardware, dd_arena* arena, sm_summary* out);

#endif
