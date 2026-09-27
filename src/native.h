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
#include "libdesktop/sys/transfer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Windows supplies the command icons in Segoe. SDL uses the system text font, not Segoe's private code points. */
enum
{
#ifdef _WIN32
	SM_ICON_MENU = 0xE712,
	SM_ICON_MINIMISE = 0,
	SM_ICON_MAXIMISE = 0,
	SM_ICON_RESTORE = 0xE923,
	SM_ICON_CLOSE = 0
#else
	SM_ICON_MENU = 0x2026,
	SM_ICON_MINIMISE = 0x2212,
	SM_ICON_MAXIMISE = 0x25FB,
	SM_ICON_RESTORE = 0x2750,
	SM_ICON_CLOSE = 0x00D7
#endif
};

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

enum
{
	SM_MAX_CORES = 256
};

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
	double gpu_temperature_c; /* Hottest reported GPU, or zero when unavailable. */
	uint64_t handle_count;
	uint64_t disk_total_bytes;
	uint64_t disk_free_bytes;
	double network_received_per_second;
	double network_sent_per_second;
	bool has_disk_rates; /* whether the system counts the two below */
	double disk_read_per_second;
	double disk_written_per_second;
	uint64_t gpu_memory_used; /* dedicated memory, over every GPU; zero for either that is unknown */
	uint64_t gpu_memory_total;
	uint32_t core_count; /* the logical processors read, in the system's order; zero when it gives none */
	uint8_t core_percent[SM_MAX_CORES];
} sm_sample;

enum
{
	SM_PROCESS_HAS_CPU = 1,
	SM_PROCESS_HAS_IO = 2,
	SM_PROCESS_HAS_GPU = 4,
	SM_PROCESS_HAS_NETWORK = 8,
	SM_PROCESS_HAS_MEMORY = 16,
	SM_PROCESS_HAS_WORKING_SET = 32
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
	uint64_t working_set;  /* Total resident bytes, as reported by the agent; valid with SM_PROCESS_HAS_WORKING_SET. */
	uint64_t memory_bytes; /* Processes column: private working set on Windows, resident size elsewhere; valid with
	                          SM_PROCESS_HAS_MEMORY. */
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

enum
{
	SM_DNS_NAME_BYTES = 256
};
/* Blocking, worker only. The address is numeric and has no port. */
bool sm_reverse_dns(const char* address, char name[SM_DNS_NAME_BYTES]);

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
/* A whole percentage, from a share that may be out of range. */
uint8_t sm_whole_percent(double percent);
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
/* The processes' names, times and memory only, in no order: cheap enough to take every second. Read as the processes. */
dd_status sm_loads_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err);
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

/* Keeps a window of SysMate's, by its native handle, above the others. A Wayland desktop may not allow it. */
void sm_window_keep_on_top(void* window);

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
/* Stops every thread of the process, or lets them go on. */
const char* sm_suspend_process(const sm_process* process, bool suspend, const dd_allocator* alloc);

typedef enum sm_priority
{
	SM_PRIORITY_UNKNOWN = 0,
	SM_PRIORITY_LOW,
	SM_PRIORITY_BELOW_NORMAL,
	SM_PRIORITY_NORMAL,
	SM_PRIORITY_ABOVE_NORMAL,
	SM_PRIORITY_HIGH,
	SM_PRIORITY_REALTIME /* shown, never set */
} sm_priority;

const char* sm_set_process_priority(const sm_process* process, sm_priority priority, const dd_allocator* alloc);
/* Efficiency mode - Windows alone: slower, cooler processor time, and the lowest priority. */
bool sm_has_efficiency_mode(void);
const char* sm_set_process_efficiency(const sm_process* process, bool on, const dd_allocator* alloc);

enum
{
	SM_DETAIL_THREADS = 1,
	SM_DETAIL_HANDLES = 2,
	SM_DETAIL_EFFICIENCY = 4,
	SM_DETAIL_SUSPENDED = 8
};

/* What one process is, read when it is selected. Text is empty, and a bit of has clear, for what the system would not
   say. */
typedef struct sm_process_details
{
	uint32_t has;
	uint32_t threads;
	uint32_t handles;  /* open files, where the system counts those */
	uint32_t priority; /* sm_priority */
	bool efficiency;
	bool suspended;
	dd_string started; /* local time */
	dd_string command_line;
	dd_string services; /* Windows: the services it hosts */
} sm_process_details;

/* Quick enough for the application's thread. False where the process has gone, or its PID is another's now. */
bool sm_read_process_details(const sm_process* process, dd_arena* arena, sm_process_details* out);

typedef enum sm_signature
{
	SM_SIGNATURE_UNKNOWN = 0,
	SM_SIGNATURE_NONE,
	SM_SIGNATURE_VALID,
	SM_SIGNATURE_INVALID
} sm_signature;

typedef struct sm_process_identity
{
	char user[256];
	char publisher[256]; /* who signed the program: Windows alone */
	uint32_t signature;  /* sm_signature */
} sm_process_identity;

/* Who runs the process and who signed it. Blocking, worker only: a name may come from a directory server, and a
   signature is checked over the whole file. It never goes to the network for a certificate. */
void sm_read_process_identity(const sm_process* process, const dd_allocator* alloc, sm_process_identity* out);

const char* sm_show_window_process(const sm_window* window, const dd_allocator* alloc);
const char* sm_close_window(const sm_window* window, const dd_allocator* alloc);
const char* sm_open_url(const char* url);

/* The system summary the About page and the system_info tool show, in arena. */
dd_status sm_system_summary(const sm_hardware* hardware, dd_arena* arena, sm_summary* out);

/* ---- Peripheral RGB lighting ------------------------------------------------------------------------------------- */

typedef struct sm_rgb_color
{
	uint8_t r;
	uint8_t g;
	uint8_t b;
	uint8_t reserved;
} sm_rgb_color;

typedef enum sm_lighting_kind
{
	SM_LIGHTING_KEYBOARD = 0,
	SM_LIGHTING_MOUSE,
	SM_LIGHTING_CHASSIS,
	SM_LIGHTING_PERIPHERAL
} sm_lighting_kind;

typedef enum sm_lighting_protocol
{
	SM_LIGHTING_EVISION_V1 = 0,
	SM_LIGHTING_XENTA_1D57,
	SM_LIGHTING_LAMP_ARRAY,
	SM_LIGHTING_RGB_FUSION
} sm_lighting_protocol;

typedef enum sm_lighting_control
{
	SM_LIGHTING_READY = 0,
	SM_LIGHTING_CONNECTING,
	SM_LIGHTING_UNAVAILABLE,
	SM_LIGHTING_DISCOVERED
} sm_lighting_control;

enum
{
	SM_LIGHTING_SOLID_OFF = 0,
	SM_LIGHTING_SOLID_STATIC = 1
};

typedef enum sm_reactive_source
{
	SM_REACTIVE_MANUAL = 0,
	SM_REACTIVE_CPU_LOAD,
	SM_REACTIVE_GPU_LOAD
} sm_reactive_source;

/* EVision V1 wire mode codes (verified on SPC Gear GK530, VID 0x0C45 PID 0x8508). */
enum
{
	SM_EVISION_MODE_OFF = 0x00,
	SM_EVISION_MODE_WAVE_SHORT = 0x01,
	SM_EVISION_MODE_WAVE_LONG = 0x02,
	SM_EVISION_MODE_COLOR_WHEEL = 0x03,
	SM_EVISION_MODE_SPECTRUM = 0x04,
	SM_EVISION_MODE_BREATHING = 0x05,
	SM_EVISION_MODE_STATIC = 0x06,
	SM_EVISION_MODE_REACTIVE = 0x07,
	SM_EVISION_MODE_RIPPLE = 0x08,
	SM_EVISION_MODE_REACTIVE_LINE = 0x09,
	SM_EVISION_MODE_STARLIGHT = 0x0A,
	SM_EVISION_MODE_BLOOMING = 0x0B,
	SM_EVISION_MODE_RAINBOW_VERTICAL = 0x0C,
	SM_EVISION_MODE_HURRICANE = 0x0D,
	SM_EVISION_MODE_ACCUMULATE = 0x0E,
	SM_EVISION_MODE_DIGITAL_RAIN = 0x0F,
	SM_EVISION_MODE_VISOR = 0x10,
	SM_EVISION_MODE_SURMOUNT = 0x11,
	SM_EVISION_MODE_RAINBOW_CIRCLE = 0x12,
	SM_EVISION_MODE_CUSTOM = 0x14
};

/* Xenta 1D57 wire mode codes (verified on Rapture Cobra, VID 0x1D57 PID 0xFA61). */
enum
{
	SM_XENTA_MODE_OFF = 0x00,
	SM_XENTA_MODE_STATIC = 0x01,
	SM_XENTA_MODE_BREATHING = 0x02,
	SM_XENTA_MODE_NEON = 0x03,
	SM_XENTA_MODE_COLOR_CYCLE = 0x04,
	SM_XENTA_MODE_STATIC_DPI = 0x05,
	SM_XENTA_MODE_BREATHING_DPI = 0x06
};

enum
{
	SM_EVISION_PACKET_SIZE = 64,
	SM_EVISION_CONFIG_SIZE = 8,
	SM_EVISION_CUSTOM_CHUNK_SIZE = 0x36, /* 54 bytes (18 RGB LEDs per packet) */
	SM_EVISION_CUSTOM_LED_COUNT = 126,   /* 7 chunks x 18 LEDs = 378 bytes */
	SM_EVISION_CUSTOM_CHUNKS = 7,
	SM_XENTA_LIGHT_REPORT_SIZE = 15,
	SM_XENTA_GRANT_REPORT_SIZE = 8,
	SM_RGB_FUSION_REPORT_ID = 0xCC,
	SM_RGB_FUSION_REPORT_SIZE = 64,
	SM_RGB_FUSION_REPORT_COUNT = 9,
	SM_LIGHTING_PALETTE_COUNT = 16
};

typedef struct sm_lighting_mode_info
{
	uint64_t key; /* code + 1, non-zero for UI bindings */
	uint8_t code;
	bool uses_color;
	bool uses_speed;
	bool supports_random;
	bool supports_direction;
	dd_string id;
	dd_string label;
} sm_lighting_mode_info;

typedef struct sm_lighting_state
{
	uint8_t mode;
	sm_rgb_color color;
	uint8_t brightness;
	uint8_t speed; /* normalized 1 (slowest) .. 5 (fastest) */
	uint8_t direction;
	bool random_color;
} sm_lighting_state;

typedef struct sm_lighting_device
{
	dd_string id;
	dd_string name;
	dd_string vendor_label;
	dd_string transport_path;
	dd_string status_text;
	sm_lighting_kind kind;
	sm_lighting_protocol protocol;
	sm_lighting_control control;
	uint16_t vendor_id;
	uint16_t product_id;
	uint8_t min_brightness;
	uint8_t max_brightness;
	uint8_t min_speed;
	uint8_t max_speed;
	bool supports_custom_fill;
	bool supports_direction;
	bool supports_random_color;
	bool high_nibble_mode; /* true on 1D57:FA60 variants, false on 1D57:FA61 (Rapture Cobra) */
	bool state_pending;    /* state is a placeholder: the device's first read has not finished */
	bool busy;             /* the last apply was refused only because a request for the device was in flight */
	sm_lighting_state state;
} sm_lighting_device;

typedef struct sm_lighting_slice
{
	sm_lighting_device* p;
	size_t len;
} sm_lighting_slice;

/* Color, naming, mode metadata, cross-device sync and telemetry load bands (native_common.c). */
size_t sm_rgb_format_hex(sm_rgb_color color, char out[8]);
bool sm_rgb_parse_hex(dd_string text, sm_rgb_color* out);
sm_rgb_color sm_hsv_to_rgb(double hue_degrees, double saturation, double value);
void sm_rgb_to_hsv(sm_rgb_color color, double* hue_degrees, double* saturation, double* value);

dd_string sm_lighting_kind_label(sm_lighting_kind kind);
dd_string sm_lighting_protocol_label(sm_lighting_protocol protocol);
dd_string sm_reactive_source_label(sm_reactive_source source);

const sm_lighting_mode_info* sm_lighting_modes(sm_lighting_protocol protocol, size_t* count);
const sm_lighting_mode_info* sm_lighting_find_mode_code(sm_lighting_protocol protocol, uint8_t code);
const sm_lighting_mode_info* sm_lighting_find_mode_id(sm_lighting_protocol protocol, dd_string id);
dd_string sm_lighting_mode_label(sm_lighting_protocol protocol, uint8_t code);
const sm_rgb_color* sm_lighting_palette(size_t* count);
bool sm_lighting_mode_is_off(sm_lighting_protocol protocol, uint8_t mode);
bool sm_lighting_state_is_off(const sm_lighting_device* device, const sm_lighting_state* state);
/* True when a draft made from before must be made again from after: before was a placeholder that after has replaced, or
   the draft was never edited. An edit made to a state that was really read is kept. */
bool sm_lighting_draft_outdated(const sm_lighting_device* before, const sm_lighting_device* after,
                                const sm_lighting_state* draft);
void sm_lighting_state_off(const sm_lighting_device* device, sm_lighting_state* state);
void sm_lighting_state_solid(const sm_lighting_device* device, sm_lighting_state* state);

sm_lighting_state sm_lighting_map_synced(const sm_lighting_device* source, const sm_lighting_state* source_state,
                                         const sm_lighting_device* target);
int sm_lighting_load_band(double percent, int previous_band);
sm_rgb_color sm_lighting_load_color(int band);

/* EVision V1 wire-protocol framing. */
void sm_evision_build_packet(uint8_t command, uint16_t offset, uint8_t length, const uint8_t* payload,
                             size_t payload_len, uint8_t out[SM_EVISION_PACKET_SIZE]);
void sm_evision_encode_config(const sm_lighting_state* state, uint8_t out[SM_EVISION_CONFIG_SIZE]);
sm_lighting_state sm_evision_decode_config(const uint8_t* config_bytes, size_t len);
void sm_evision_build_custom_fill_packet(sm_rgb_color color, size_t chunk_index, uint8_t out[SM_EVISION_PACKET_SIZE]);

/* Xenta 1D57 wire-protocol framing. */
void sm_xenta_build_read_grant(uint8_t report_id, uint8_t declared_length, uint8_t out[SM_XENTA_GRANT_REPORT_SIZE]);
void sm_xenta_build_lighting_report(const sm_lighting_state* state, const uint8_t* base_report, size_t base_len,
                                    bool high_nibble_mode, uint8_t out[SM_XENTA_LIGHT_REPORT_SIZE]);
bool sm_xenta_decode_lighting_report(const uint8_t* report, size_t len, bool high_nibble_mode, sm_lighting_state* out);

/* Stages one setting for every RGB Fusion channel, followed by a volatile apply. */
bool sm_rgb_fusion_build_reports(const sm_lighting_state* state,
                                 uint8_t out[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE]);

/* Platform lighting operations. Scan, poll, apply and stop on the same thread, the application's. Direct HID I/O and its
   waits run on a background strand that initialize starts and stop ends; poll applies what it finished. */
bool sm_lighting_initialize(const dd_allocator* alloc);
bool sm_lighting_supported(void);
dd_status sm_lighting_snapshot(dd_arena* arena, sm_lighting_slice* out);
/* Advances OS-owned asynchronous discovery and writes, and applies the background work finished, without waiting. True
   when the listing or a device changed. */
bool sm_lighting_poll(void);
/* Has the next snapshot read every device's state again, as another app may have changed it. */
void sm_lighting_rescan(void);
void sm_lighting_stop(void);
/* Returns null when applied or queued, else a literal error message. CONNECTING means queued: the state changes, and
   the status says why, only once poll applies the result. A device with a change queued, or whose state is not yet read, refuses it and is
   busy: the same change can be tried again. */
const char* sm_lighting_apply(sm_lighting_device* device, const sm_lighting_state* state);

/* ---- Startup apps ------------------------------------------------------------------------------------------------ */

/* One program the system starts when the user signs in. */
typedef struct sm_startup_item
{
	uint32_t source;    /* the backend's: which place lists it */
	dd_string key;      /* what the place knows it by: a registry value's name, a file's name, a job's label */
	dd_string name;     /* what the user knows it by */
	dd_string command;  /* what it runs */
	dd_string location; /* where it is listed, in words */
	bool enabled;
	bool needs_admin; /* changing it needs administrator rights */
} sm_startup_item;

typedef struct sm_startup_slice
{
	sm_startup_item* p;
	size_t len;
} sm_startup_slice;

/* The items, records and text in arena, which is growable. */
dd_status sm_startup_snapshot(dd_arena* arena, sm_startup_slice* out);
/* Has the system start the item at sign-in, or not. The item itself is kept, so either can be undone. Null when it was
   done, else a literal error message. */
const char* sm_startup_set_enabled(const sm_startup_item* item, bool enabled, const dd_allocator* alloc);

/* The value of a key in a desktop entry's [Desktop Entry] group, a view into text; empty when it has none. */
dd_string sm_desktop_entry_value(dd_string text, dd_string key);
/* The desktop entry with its Hidden and X-GNOME-Autostart-enabled keys set for enabled, in arena: empty when the arena
   refuses it or text has no [Desktop Entry] group. */
dd_string sm_desktop_entry_enable(dd_arena* arena, dd_string text, bool enabled);

/* ---- Cleanup ----------------------------------------------------------------------------------------------------- */

/* One folder a place clears. below is written with '/', and one of its parts may be '*': each subfolder there. */
typedef struct sm_cleanup_folder
{
	const char* root;     /* the environment variable naming the folder that below starts from */
	const char* fallback; /* the folder below the home folder used when root is not set; null for none */
	const char* below;
	const char* match; /* null for everything below; else files of this name in the folder itself, one '*' allowed */
} sm_cleanup_folder;

typedef struct sm_cleanup_place
{
	const char* name;
	const char* note; /* what clearing it means, in one line */
	const sm_cleanup_folder* folders;
	size_t folder_count;
	uint32_t min_age_hours; /* files made or changed since are kept */
	bool chosen;            /* cleared unless the user says otherwise */
	bool trash;             /* the Recycle Bin, through the system's own calls: it has no folders here */
} sm_cleanup_place;

typedef struct sm_cleanup_result
{
	uint64_t bytes; /* of the files that can be cleared, or that were */
	uint64_t files;
	uint64_t skipped; /* could not be deleted: in use, or not permitted */
	bool found;       /* the place exists */
	bool failed;      /* some of it could not be read */
	bool cancelled;
} sm_cleanup_result;

/* This system's places, in the order they are listed. They never change. */
size_t sm_cleanup_places(const sm_cleanup_place** out);
/* Measures a place, or clears it where remove is set. It takes as long as the disk does, so it runs on a worker; cancel,
   which may be null, stops it between files. Links are never followed, and only a place of no age, the trash, has its own
   deleted. The place's own folders are kept. A folder that holds the user's own folders is refused whatever the
   environment says, and so is a variable that alone names one with no Temp or Tmp in its path. */
void sm_cleanup_run(const sm_cleanup_place* place, bool remove, const dd_allocator* alloc, const sys_cancel* cancel,
                    sm_cleanup_result* out);
/* The same for one folder, given by its path, with its links left. now is sys_utc_now's. */
void sm_cleanup_folder_run(dd_string path, const char* match, uint32_t min_age_hours, int64_t now, bool remove,
                           const dd_allocator* alloc, const sys_cancel* cancel, sm_cleanup_result* out);
/* The Recycle Bin's size, and emptying it: false where the system refuses, or keeps its trash in a folder instead. */
bool sm_trash_size(uint64_t* bytes, uint64_t* files);
bool sm_trash_empty(void);

#endif
