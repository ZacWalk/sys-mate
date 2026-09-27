#ifndef SYSMATE_NATIVE_INTERNAL_H
#define SYSMATE_NATIVE_INTERNAL_H

/* What the three backends share with native_common.c, which only they include: each backend's snapshot of a listing,
   whole, into an arena, and the helpers they word alike. */

#include "model.h"
#include "native.h"

void sm_record_gpu_temperature(sm_sample* sample, double celsius);

typedef struct sm_process_slice
{
	sm_process* p;
	size_t len;
} sm_process_slice;

typedef struct sm_module_slice
{
	sm_module* p;
	size_t len;
} sm_module_slice;

typedef struct sm_connection_slice
{
	sm_connection* p;
	size_t len;
} sm_connection_slice;

typedef struct sm_window_slice
{
	sm_window* p;
	size_t len;
} sm_window_slice;

/* Each backend's listing, records and text in arena, which is growable: its scratch comes from the same allocator. */
dd_status sm_snapshot_processes(dd_arena* arena, bool usage, sm_process_slice* out);
/* What the charts' record of busy processes needs, every second: each process's name, times and memory, without its
   path, its GPU time or its traffic. */
dd_status sm_snapshot_loads(dd_arena* arena, sm_process_slice* out);
dd_status sm_snapshot_modules(uint32_t pid, dd_arena* arena, sm_module_slice* out);
dd_status sm_snapshot_network(dd_arena* arena, sm_connection_slice* out);
dd_status sm_snapshot_windows(dd_arena* arena, sm_window_slice* out);

#ifdef _WIN32
void sm_win_process_network_sample(sm_process* processes, size_t count, const dd_allocator* alloc);
dd_string sm_win_lighting_text(dd_arena* arena, const wchar_t* text, size_t count);
dd_status sm_win_lamp_snapshot(dd_arena* arena, sm_list* devices);
const char* sm_win_lamp_apply(const wchar_t* path, sm_lighting_device* device, const sm_lighting_state* state);
/* The LampArray half of the lighting poll and stop, which native_win_lighting.c calls with the HID half. */
bool sm_win_lamp_poll(void);
void sm_win_lamp_stop(void);
#endif

#ifndef _WIN32
/* What Linux and macOS share of a process's details: the nice value for a priority, and back; a local time from seconds
   of UTC; and a command line from arguments that each end in a zero. */
bool sm_priority_to_nice(sm_priority priority, int* nice_value);
sm_priority sm_priority_of_nice(int nice_value);
dd_string sm_local_time_text(int64_t seconds, dd_arena* arena);
dd_string sm_join_arguments(dd_string text, dd_arena* arena);
#endif

/* One row of the system summary: its label, copied into arena, and its value. */
void sm_summary_add(dd_arena* arena, sm_list* rows, const char* label, dd_string value);

/* The system drive's total and free space, worded alike on every system. */
void sm_summary_add_disk(dd_arena* arena, sm_list* rows, const sm_hardware* hardware);

#endif
