#ifndef SYSMATE_APP_H
#define SYSMATE_APP_H

/* SysMate's state and what its window, views, agent and tests share. The state is one struct, defined once in app.c
   and never allocated: what a refresh makes lives in the arenas it holds, each freed whole when it is made again.
   app.c holds the start and end, the tables - commands, menus, theme - the refreshes, the sampling and what the
   commands do; views.c the window's views, their bindings and their callbacks; agent.c the agent's tools. */

#include "model.h"
#include "native.h"

#include "libdesktop/platform.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/sys/tasks.h"
#include "libdesktop/ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum
{
	SM_WINDOW = 1,
	SM_COMPACT_WINDOW,
	SM_COMPACT_CARDS = 4,
	SM_TRAY_SIZE = 32, /* the tray icon as it is drawn, in pixels */
	SM_POST_TRAY = 1,  /* what is posted to the main view: the tray, and the Save dialogs' answers */
	SM_POST_LIST,
	SM_POST_SNAPSHOT,
	SM_ALERT_CELSIUS = 85,
	SM_ALERT_SECONDS = 30,
	SM_ALERT_DISK_GB = 10,
	SM_ALERT_HEAT = 1, /* sm_check_alerts' answer */
	SM_ALERT_DISK = 2,
	SM_CHARTS = 6,
	SM_APP_ICON_SIZE = 120,
	SM_LIGHTING_WAITING = 32,
	SM_MIN_WIDTH = 880, /* the tabs, in the widest of the platforms' fonts */
	SM_MIN_HEIGHT = 464,
	SM_SAMPLE_MS = 1000,    /* the performance and process sample period */
	SM_NETWORK_SAMPLES = 3, /* the Network tab lists again every this many samples */
	SM_TIMER_SAMPLE = 1,
	SM_SLOT_MAIN = 1,
	SM_TEXT_BYTES = 256, /* a label's text */
	SM_DIALOG_BYTES = 1024
};

typedef enum sm_tab
{
	SM_TAB_PERFORMANCE = 0,
	SM_TAB_PROCESSES,
	SM_TAB_NETWORK,
	SM_TAB_WINDOWS,
	SM_TAB_LIGHTING,
	SM_TAB_STARTUP,
	SM_TAB_CLEANUP,
	SM_TAB_ABOUT
} sm_tab;

enum
{
	SM_TAB_COUNT = SM_TAB_ABOUT + 1
};

/* The charts, in the grid's order. */
typedef enum sm_chart
{
	SM_CHART_CPU = 0,
	SM_CHART_MEMORY,
	SM_CHART_DISK,
	SM_CHART_NETWORK,
	SM_CHART_GPU,
	SM_CHART_GPU_TEMP
} sm_chart;

/* The commands, from 1: command_states[id - 1] is each one's state. */
enum
{
	SM_CMD_REFRESH = 1,
	SM_CMD_EXIT,
	SM_CMD_VIEW_PERFORMANCE,
	SM_CMD_VIEW_PROCESSES,
	SM_CMD_VIEW_NETWORK,
	SM_CMD_VIEW_WINDOWS,
	SM_CMD_VIEW_LIGHTING,
	SM_CMD_VIEW_ABOUT,
	SM_CMD_NEXT_TAB,
	SM_CMD_PREVIOUS_TAB,
	SM_CMD_FOCUS_FILTER,
	SM_CMD_REPORT_ISSUE,
	SM_CMD_COPY_ROW,
	SM_CMD_SHOW,
	SM_CMD_KILL,
	SM_CMD_CLOSE_WINDOW,
	SM_CMD_COPY_ABOUT,
	SM_CMD_GO_TO_WINDOW,
	SM_CMD_GO_TO_PROCESS,
	SM_CMD_LIGHTING_APPLY,
	SM_CMD_LIGHTING_SYNC_ALL,
	SM_CMD_LIGHTING_OFF,
	SM_CMD_SUPPORT,
	SM_CMD_AUTHOR,
	SM_CMD_VIEW_STARTUP,
	SM_CMD_VIEW_CLEANUP,
	SM_CMD_STARTUP_ENABLE,
	SM_CMD_STARTUP_DISABLE,
	SM_CMD_CLEANUP_TICK,
	SM_CMD_CLEANUP_RUN,
	SM_CMD_CLEANUP_CANCEL,
	SM_CMD_KILL_TREE,
	SM_CMD_SUSPEND,
	SM_CMD_RESUME,
	SM_CMD_COPY_PATH,
	SM_CMD_COPY_COMMAND_LINE,
	SM_CMD_SEARCH_ONLINE,
	SM_CMD_PRIORITY_LOW, /* in sm_priority's order */
	SM_CMD_PRIORITY_BELOW_NORMAL,
	SM_CMD_PRIORITY_NORMAL,
	SM_CMD_PRIORITY_ABOVE_NORMAL,
	SM_CMD_PRIORITY_HIGH,
	SM_CMD_EFFICIENCY,
	SM_CMD_VIEW_COMPACT,
	SM_CMD_RESTORE,
	SM_CMD_HIDE,
	SM_CMD_TRAY,
	SM_CMD_TRAY_CPU,
	SM_CMD_TRAY_HEAT,
	SM_CMD_ALERT_HEAT,
	SM_CMD_ALERT_DISK,
	SM_CMD_EXPORT_LIST,
	SM_CMD_EXPORT_SNAPSHOT,
	SM_COMMANDS = SM_CMD_EXPORT_SNAPSHOT
};

/* The application popup and the lists' row menus. */
enum
{
	SM_MENU_MAIN = 1,
	SM_MENU_PROCESS_ROW,
	SM_MENU_MODULE_ROW,
	SM_MENU_WINDOW_ROW,
	SM_MENU_PLAIN_ROW,
	SM_MENU_LIGHTING_ROW,
	SM_MENU_STARTUP_ROW,
	SM_MENU_CLEANUP_ROW,
	SM_MENU_NETWORK_ROW,
	SM_MENU_PRIORITY,
	SM_MENU_OPTIONS,
	SM_MENU_TRAY
};

/* The main view's controls. */
enum
{
	SM_ID_TABS = 1,
	SM_ID_TAB_PERFORMANCE,
	SM_ID_TAB_PROCESSES,
	SM_ID_TAB_NETWORK,
	SM_ID_TAB_WINDOWS,
	SM_ID_TAB_ABOUT,
	SM_ID_PAGES,
	SM_ID_CARD_VALUE, /* + the chart: each card's value, detail and chart */
	SM_ID_CARD_DETAIL = SM_ID_CARD_VALUE + SM_CHARTS,
	SM_ID_CARD_CHART = SM_ID_CARD_DETAIL + SM_CHARTS,
	SM_ID_PROCESSES = SM_ID_CARD_CHART + SM_CHARTS,
	SM_ID_PROCESSES_EMPTY,
	SM_ID_PROCESS_NETWORK_STATUS,
	SM_ID_MODULES,
	SM_ID_MODULES_EMPTY,
	SM_ID_PROCESSES_FILTER,
	SM_ID_PROCESSES_REFRESH,
	SM_ID_PROCESSES_WINDOW,
	SM_ID_PROCESSES_SHOW,
	SM_ID_PROCESSES_KILL,
	SM_ID_NETWORK,
	SM_ID_NETWORK_EMPTY,
	SM_ID_NETWORK_FILTER,
	SM_ID_NETWORK_REFRESH,
	SM_ID_WINDOWS,
	SM_ID_WINDOWS_EMPTY,
	SM_ID_PROPERTIES,
	SM_ID_PROPERTIES_EMPTY,
	SM_ID_WINDOWS_FILTER,
	SM_ID_WINDOWS_REFRESH,
	SM_ID_WINDOWS_PROCESS,
	SM_ID_WINDOWS_SHOW,
	SM_ID_WINDOWS_CLOSE,
	SM_ID_WINDOWS_FINDER,
	SM_ID_WINDOWS_FOUND,
	SM_ID_APP_ICON = 59, /* keep the IDs exposed in agent snapshots stable */
	SM_ID_ABOUT_NAME,
	SM_ID_ABOUT_VERSION,
	SM_ID_ABOUT_COPYRIGHT,
	SM_ID_SUMMARY,
	SM_ID_ABOUT_REFRESH,
	SM_ID_ABOUT_COPY,
	SM_ID_ABOUT_REPORT,
	SM_ID_MENU,
	/* Lighting: appended after the upstream controls so their snapshot IDs stay unchanged. */
	SM_ID_TAB_LIGHTING,
	SM_ID_LIGHTING_DEVICES,
	SM_ID_LIGHTING_EMPTY,
	SM_ID_LIGHTING_TITLE,
	SM_ID_LIGHTING_META,
	SM_ID_LIGHTING_PALETTE,
	SM_ID_LIGHTING_MODE,
	SM_ID_LIGHTING_COLOR,
	SM_ID_LIGHTING_HEX,
	SM_ID_LIGHTING_BRIGHTNESS,
	SM_ID_LIGHTING_BRIGHTNESS_VALUE,
	SM_ID_LIGHTING_SPEED,
	SM_ID_LIGHTING_SPEED_VALUE,
	SM_ID_LIGHTING_RANDOM,
	SM_ID_LIGHTING_DIRECTION,
	SM_ID_LIGHTING_REACTIVE,
	SM_ID_LIGHTING_REACTIVE_MANUAL,
	SM_ID_LIGHTING_REACTIVE_CPU,
	SM_ID_LIGHTING_REACTIVE_GPU,
	SM_ID_LIGHTING_STATUS,
	SM_ID_LIGHTING_RESCAN,
	SM_ID_LIGHTING_OFF, /* former button; retain other lighting control IDs */
	SM_ID_LIGHTING_SYNC,
	SM_ID_LIGHTING_APPLY,
	SM_ID_LIGHTING_SPEED_ROW,
	SM_ID_LIGHTING_FLAGS_ROW,
	SM_ID_NETWORK_RESOLVE,
	SM_ID_WINDOW_BUTTONS,
	SM_ID_MINIMISE,
	SM_ID_MAXIMISE,
	SM_ID_CAPTION_CLOSE,
	SM_ID_ABOUT_SUPPORT,
	SM_ID_APP_NAME,
	SM_ID_TAB_STARTUP,
	SM_ID_STARTUP,
	SM_ID_STARTUP_EMPTY,
	SM_ID_STARTUP_FILTER,
	SM_ID_STARTUP_REFRESH,
	SM_ID_STARTUP_ENABLE,
	SM_ID_STARTUP_DISABLE,
	SM_ID_TAB_CLEANUP,
	SM_ID_CLEANUP_STATUS,
	SM_ID_CLEANUP,
	SM_ID_CLEANUP_EMPTY,
	SM_ID_CLEANUP_REFRESH,
	SM_ID_CLEANUP_TICK,
	SM_ID_CLEANUP_RUN,
	SM_ID_CLEANUP_CANCEL,
	SM_ID_PROCESS_DETAILS,
	SM_ID_PROCESS_DETAILS_EMPTY,
	SM_ID_NETWORK_LISTENING,
	SM_ID_NETWORK_PROCESS,
	SM_ID_RANGES,
	SM_ID_RANGE, /* + the range */
	SM_ID_PEAK = SM_ID_RANGE + SM_RANGES,
	SM_ID_PEAK_PROCESS,
	SM_ID_CORES
};

/* ---- The views ---------------------------------------------------------------------------------------------------- */

/* A performance card: its name and value, a line of detail, and its chart. */
typedef struct sm_card
{
	ui_box_state box;
	ui_box_state head;
	ui_label_state name;
	ui_label_state value;
	char value_text[64];
	ui_label_state detail;
	char detail_text[SM_TEXT_BYTES];
	ui_chart_state chart;
} sm_card;

/* A list's empty text: shown in place of what the list does not have. */
typedef struct sm_empty
{
	ui_label_state label;
	char text[SM_TEXT_BYTES];
} sm_empty;

/* A tab's filter and buttons. */
typedef struct sm_bar
{
	ui_box_state row;
	ui_edit_state filter;
	char filter_text[SM_FILTER_BYTES];
	ui_button_state buttons[4];
} sm_bar;

typedef struct sm_main_view
{
	ui_view view;
	ui_box_state root;
	ui_box_state app_header;
	ui_picture_state app_icon;
	ui_box_state header_stack;
	ui_box_state caption;
	ui_label_state app_name;
	ui_box_state window_buttons;
	ui_separator_state caption_separator;
	ui_button_state minimise;
	ui_button_state maximise;
	ui_button_state caption_close;
	ui_tabs_state tabs;
	ui_button_state menu;
	ui_switch_state pages;
	/* Performance */
	ui_box_state performance;
	ui_box_state range_row;
	ui_tabs_state ranges;
	ui_label_state peak; /* the reading pointed at or kept, and its processes */
	char peak_text[SM_TEXT_BYTES];
	ui_button_state peak_process;
	ui_box_state performance_rows[2];
	sm_card cards[SM_CHARTS];
	ui_canvas_state cores; /* a bar for each logical processor */
	/* Processes */
	ui_box_state processes_page;
	sm_empty process_network_status;
	ui_box_state processes_lists;
	ui_box_state processes_box;
	ui_table_state processes;
	sm_empty processes_empty;
	ui_box_state modules_box;
	ui_table_state details;
	sm_empty details_empty;
	ui_table_state modules;
	sm_empty modules_empty;
	sm_bar processes_bar;
	char show_text[64]; /* "Show in Explorer": the processes' and the windows' Show buttons */
	/* Network */
	ui_box_state network_page;
	ui_table_state network;
	sm_empty network_empty;
	sm_bar network_bar;
	ui_check_state network_resolve;
	ui_check_state network_listening;
	/* Windows */
	ui_box_state windows_page;
	ui_box_state windows_lists;
	ui_box_state windows_box;
	ui_table_state windows;
	sm_empty windows_empty;
	ui_box_state properties_box;
	ui_table_state properties;
	sm_empty properties_empty;
	sm_bar windows_bar;
	ui_canvas_state windows_finder; /* Spy++'s finder: dragged onto a window, selects it in the list */
	ui_label_state found;
	char found_text[SM_TEXT_BYTES]; /* the window under the finder as it is dragged */
	uint64_t found_id;
	bool finding;
	/* Lighting */
	ui_box_state lighting_page;
	ui_box_state lighting_body;
	ui_box_state lighting_list_box;
	ui_table_state lighting_devices;
	sm_empty lighting_empty;
	ui_button_state lighting_rescan;
	ui_box_state lighting_studio;
	ui_label_state lighting_title;
	char lighting_title_text[SM_TEXT_BYTES];
	ui_label_state lighting_meta;
	char lighting_meta_text[SM_TEXT_BYTES];
	ui_canvas_state lighting_palette;
	ui_box_state lighting_mode_row;
	ui_label_state lighting_mode_label;
	ui_dropdown_state lighting_mode;
	ui_box_state lighting_color_row;
	ui_label_state lighting_color_label;
	ui_color_state lighting_color;
	ui_edit_state lighting_hex;
	char lighting_hex_text[16];
	ui_box_state lighting_brightness_row;
	ui_label_state lighting_brightness_label;
	ui_slider_state lighting_brightness;
	ui_label_state lighting_brightness_value;
	char lighting_brightness_text[32];
	ui_box_state lighting_speed_row;
	ui_label_state lighting_speed_label;
	ui_slider_state lighting_speed;
	ui_label_state lighting_speed_value;
	char lighting_speed_text[32];
	ui_box_state lighting_flags_row;
	ui_check_state lighting_random;
	ui_check_state lighting_direction;
	ui_box_state lighting_reactive_row;
	ui_label_state lighting_reactive_label;
	ui_dropdown_state lighting_reactive;
	ui_label_state lighting_status;
	char lighting_status_text[SM_TEXT_BYTES];
	sm_lighting_mode_info lighting_modes[24];
	uint32_t lighting_modes_bound; /* the protocol the mode dropdown lists + 1; 0: none */
	ui_box_state lighting_actions;
	ui_button_state lighting_sync;
	ui_button_state lighting_apply;
	/* Startup */
	ui_box_state startup_page;
	ui_table_state startup;
	sm_empty startup_empty;
	sm_bar startup_bar;
	/* Cleanup */
	ui_box_state cleanup_page;
	ui_label_state cleanup_status;
	char cleanup_status_text[SM_TEXT_BYTES];
	ui_table_state cleanup;
	sm_empty cleanup_empty;
	sm_bar cleanup_bar;
	/* About */
	ui_box_state about_page;
	ui_box_state about_titles;
	ui_label_state about_name;
	ui_label_state about_version;
	ui_button_state about_copyright;
	ui_separator_state about_rule;
	ui_table_state summary;
	sm_bar about_bar;
	uint32_t focused;      /* the control with the keyboard, as UI_EV_FOCUS last said */
	uint32_t last_list;    /* the list that had it last: what a bar's Show acts on */
	uint32_t menu_control; /* the list a row menu was opened for, and its row */
	uint32_t reserved;
	uint64_t menu_item;
} sm_main_view;

/* A message, or a question with OK and Cancel. */
typedef struct sm_dialog_view
{
	ui_view view;
	ui_box_state root;
	ui_label_state text;
	char text_buf[SM_DIALOG_BYTES];
	ui_box_state buttons;
	ui_button_state ok;
	ui_button_state cancel;
} sm_dialog_view;

typedef struct sm_compact_view
{
	ui_view view;
	ui_box_state root;
	sm_card cards[SM_COMPACT_CARDS];
} sm_compact_view;

/* What a question asks to do once OK is pressed. */
typedef enum sm_ask
{
	SM_ASK_NONE = 0,
	SM_ASK_KILL,
	SM_ASK_CLOSE,
	SM_ASK_CLEAN,
	SM_ASK_KILL_TREE
} sm_ask;

/* The process, window or places a question is about, copied: a refresh frees the table it came from while it is open. */
typedef struct sm_question
{
	uint32_t ask; /* sm_ask */
	uint32_t cut; /* bit n set: text[n] was cut short to fit */
	sm_process process;
	sm_window window;
	uint32_t places; /* the places to clear, one bit each */
	uint8_t text[2][512];
} sm_question;

/* ---- The state ---------------------------------------------------------------------------------------------------- */

enum
{
	SM_DNS_ENTRIES = 128,
	SM_DNS_WORKERS = 2
};

typedef struct sm_dns_entry
{
	char address[64];
	char name[SM_DNS_NAME_BYTES];
	uint64_t expires;
	bool wanted;
	bool running;
	uint32_t ready;
} sm_dns_entry;

typedef struct sm_dns
{
	bool enabled;
	sys_tasks* tasks;
	sys_strand strand;
	sys_queue queue;
	sys_queue* queues[1];
	sys_task items[SM_DNS_WORKERS];
	sm_dns_entry entries[SM_DNS_ENTRIES];
} sm_dns;

enum
{
	SM_CLEANUP_PLACES = 16 /* at most this many are listed */
};

/* The Cleanup tab: what is ticked, what each place was last measured at, and the pass that measures or clears them on a
   worker. The worker writes a place's job_ results and then its job_done, and job_ended last of all; the window reads
   them only after, and changes nothing the worker reads while it runs. */
typedef struct sm_cleanup
{
	const sm_cleanup_place* places;
	size_t count;
	bool ticked[SM_CLEANUP_PLACES];
	bool known[SM_CLEANUP_PLACES]; /* sizes holds what was measured */
	bool taken[SM_CLEANUP_PLACES]; /* this pass's result has been read */
	sm_cleanup_result sizes[SM_CLEANUP_PLACES];
	uint64_t freed;
	uint64_t skipped;
	bool scanned; /* a scan has been started, so showing the tab does not start another */
	bool running;
	bool removing;
	bool cleaned; /* the last pass was a clean: freed and skipped are its totals */
	bool stale;   /* a result is not shown yet: the user was holding the list */
	/* The pass's, set before it starts. */
	const dd_allocator* alloc;
	sys_tasks* tasks;
	sys_strand strand;
	sys_queue queue;
	sys_queue* queues[1];
	sys_task items[1];
	sys_cancel cancel;
	bool job_wanted[SM_CLEANUP_PLACES];
	sm_cleanup_result job_sizes[SM_CLEANUP_PLACES];
	sm_cleanup_result job_freed[SM_CLEANUP_PLACES];
	uint32_t job_done[SM_CLEANUP_PLACES];
	uint32_t job_ended;
} sm_cleanup;

enum
{
	SM_PATH_BYTES = 4096,
	SM_FIXTURE_PROCESSES = 3
};

/* Who runs the selected process and who signed it, which can take seconds to learn: asked of a worker, one process at a
   time. The window sets process and path before it posts, and reads result only once ready is set. */
typedef struct sm_identity_check
{
	const dd_allocator* alloc;
	sys_tasks* tasks;
	sys_strand strand;
	sys_queue queue;
	sys_queue* queues[1];
	sys_task items[1];
	bool running;
	sm_process process;
	uint8_t path[SM_PATH_BYTES];
	sm_process_identity result;
	uint32_t ready;
	bool known; /* identity is that of the process pid and created name */
	uint32_t pid;
	uint64_t created;
	sm_process_identity identity;
} sm_identity_check;

/* Every process's counters at the last sample, in order of pid: what the next sample's rates are measured from. */
typedef struct sm_loads
{
	dd_arena arena; /* the records and their names */
	sm_process* items;
	sm_process_usage* usage; /* one to each of items */
	size_t count;
	uint64_t taken_ns; /* 0 before the first */
} sm_loads;

/* -fixtures: what was done to a process, simulated. */
typedef struct sm_fixture_process
{
	uint32_t priority; /* sm_priority, SM_PRIORITY_UNKNOWN for as it began */
	bool ended;
	bool suspended;
	bool efficiency;
} sm_fixture_process;

/* The icon on the tray and the notifications it sends: what the user chose, and what shows. */
typedef struct sm_tray
{
	bool wanted;
	bool shows_heat; /* the GPU's temperature, not the processor's load */
	bool alert_heat;
	bool alert_disk;
	bool installed;
	bool drawn_heat;
	bool menu_waits; /* for the compact view to close */
	int32_t menu_x;
	int32_t menu_y;
	uint32_t value;
	char tip[128];
	sm_alert heat;
	sm_alert disk;
} sm_tray;

typedef struct sm_app
{
	const dd_allocator* alloc;
	bool unseen;   /* the window is kept out of sight: a test's or an agent's run */
	bool fixtures; /* -fixtures: the lists are fixed records, not the system's */
	bool monitor;  /* the monitor initialised */
	bool views_open;

	sm_tab tab;
	sm_table processes;
	sm_table modules;
	sm_table details;
	sm_table network;
	sm_table windows;
	sm_table properties;
	sm_table lighting;
	sm_table startup;
	sm_table cleanup_table;
	sm_table summary_table;
	sm_expansion process_tree; /* the processes whose children are hidden: all open by default */
	sm_expansion window_tree;  /* the windows whose children show: all closed by default */
	sm_expansion network_tree;
	sm_dns dns;
	sm_identity_check identity;
	/* What the selected process was last read to be, for its commands' states: no text. */
	uint32_t process_has; /* SM_DETAIL_* */
	uint32_t process_priority;
	bool process_efficiency;
	bool process_suspended;
	sm_fixture_process fixture_processes[SM_FIXTURE_PROCESSES];
	bool listening_only; /* the Network tab leaves out what is not waiting for a connection */
	uint32_t network_samples;
	sm_filter filters[SM_TAB_COUNT];
	bool modules_unavailable; /* the selected process's modules could not be read */
	bool processes_failed;
	bool network_failed;              /* the connections could not be read */
	bool windows_failed;              /* the windows could not be read */
	bool startup_failed;              /* the startup apps could not be read */
	uint32_t fixture_startup_changed; /* -fixtures: the items switched from how they began, one bit each */
	uint64_t process_sample_ns;
	sm_cleanup cleanup;

	/* Lighting studio draft & telemetry-reactive state */
	sm_lighting_state lighting_draft;
	bool lighting_has_draft;
	sm_reactive_source lighting_reactive;
	int lighting_last_band;
	uint64_t lighting_waiting[SM_LIGHTING_WAITING]; /* devices that were busy when the band was sent, to try again */
	size_t lighting_waiting_count;
	char lighting_status[SM_TEXT_BYTES];

	const sm_hardware* hardware;
	sm_hardware fixture_hardware;
	sm_summary summary;

	sm_sample sample;
	double network_peak;
	sm_history history[SM_CHARTS][SM_RANGES];
	sm_range range;
	uint64_t samples; /* taken so far: the next point's key */
	sm_loads loads;
	sm_leaders leaders[SM_CHARTS]; /* the last sample's busiest processes for each chart */
	bool network_leaders;          /* the GPU and network ones are measured, as they are while Processes shows */
	uint32_t kept_chart;           /* the chart and the point the user clicked, 0 for none */
	uint64_t kept_point;

	sm_question question;
	bool dialog_open;  /* the question shows */
	bool answered;     /* its OK was pressed: what it asks is done once it has closed */
	bool message_open; /* a message shows */

	draw_texture_ref tab_texture[SM_TAB_COUNT];
	ld_size tab_image_size[SM_TAB_COUNT];

	dd_arena scratch;     /* what one refresh, sample or command needs for a moment: restored after it */
	dd_arena agent_arena; /* what one agent call makes: freed whole at the start of the next */

	ui_command commands[SM_COMMANDS];
	uint8_t command_states[SM_COMMANDS];
	char show_command_text[64]; /* "Show in Explorer", as the file browser names itself */
	ui_app_def tables;
	ui_theme theme;

	sm_tray tray;
	bool compact_open;

	sm_main_view main_view;
	sm_compact_view compact_view;
	sm_dialog_view dialog_view;  /* the question */
	sm_dialog_view message_view; /* a message, which may follow the question's answer */
} sm_app;

sm_app* sm_app_state(void);

/* The run: the platform's configuration over the command line args - empty for the process's own - and its
   callbacks. headless keeps no files and the window out of sight, as a test's run does. */
pf_config sm_config(const dd_allocator* alloc, dd_view_string args, bool headless);
pf_app sm_callbacks(void);

/* The agent's tables (agent.c). */
const ui_agent_app* sm_agent_app(void);

/* ---- What the lists, the charts and the commands do (app.c) ---------------------------------------------------- */

dd_string sm_filter_of(const sm_app* a, sm_tab tab);
void sm_set_filter(sm_app* a, sm_tab tab, dd_string text);
/* The table a tab's first list shows, or null for Performance and About. */
sm_table* sm_tab_table(sm_app* a, sm_tab tab);
/* Which rows of a tree table are open: the processes' or the windows'; null for a table that is not a tree. */
sm_expansion* sm_tree_of(sm_app* a, const sm_table* t);
/* Whether a tree's shown row is in view: no closed row above it. hide_below carries the walk through the rows in
   order - the depth below which rows hide, UINT32_MAX for none. A table that is not a tree's has every row in view. */
bool sm_row_in_view(sm_app* a, const sm_table* t, const sm_row* row, uint32_t* hide_below);
/* Fills the usage columns of a process listing from the last sample, or from the Processes tab while it shows. GPU time and
   traffic are measured only there: elsewhere they are n/a. */
void sm_add_usage(sm_app* a, sm_table* processes);

/* One listing into a table of the caller's, which it begins and the caller frees: from the system, or from the
   fixtures, every row shown in the order read. False where the system's could not be read, or the table's arena
   refused a row: the table is then failed, and none of its rows are shown. The agent's tools read their lists so, and
   the window's lists stay as they are. */
bool sm_read_listing(sm_app* a, sm_listing listing, uint32_t pid, sm_table* t);

/* Each list made again: from the system, or from the fixtures. A refresh keeps the sort and the selection where the
   selected row is still there, and the views show it. */
void sm_refresh_processes(sm_app* a);
void sm_refresh_modules(sm_app* a);
void sm_refresh_network(sm_app* a);
void sm_resolve_names(sm_app* a, bool enabled);
void sm_show_listening(sm_app* a, bool only);
void sm_refresh_windows(sm_app* a);
void sm_refresh_properties(sm_app* a);
void sm_refresh_lighting(sm_app* a);
void sm_refresh_startup(sm_app* a);
/* Measures every place again, on a worker: nothing while a pass runs. */
void sm_refresh_cleanup(sm_app* a);
void sm_refresh_summary(sm_app* a);
/* What Refresh does on the tab shown. */
void sm_refresh_current(sm_app* a);

/* The selection of a list moved to row id: a process's modules, a window's properties, or the lighting studio follow. */
void sm_select_process(sm_app* a, uint64_t id);
void sm_select_window(sm_app* a, uint64_t id);
void sm_select_lighting(sm_app* a, uint64_t id);
void sm_lighting_set_reactive(sm_app* a, sm_reactive_source source);
void sm_lighting_apply_selected(sm_app* a);
/* A quick-pick swatch edits the draft, replacing an Off or colourless mode with Static. */
void sm_lighting_pick_color(sm_app* a, sm_rgb_color color);
/* A mode chosen for the draft; leaving Off with no brightness restores the device's full brightness. */
void sm_lighting_set_draft_mode(sm_app* a, uint8_t mode);
void sm_lighting_sync_all(sm_app* a);
void sm_lighting_turn_off(sm_app* a);
/* Applies state to device (fixture-safe in -fixtures mode); returns null on success or literal error string. */
const char* sm_lighting_apply_device(sm_app* a, sm_lighting_device* device, const sm_lighting_state* state);
/* Snapshot of lighting devices (fixture-safe in -fixtures mode) into caller's arena. */
dd_status sm_lighting_read(const sm_app* a, dd_arena* arena, sm_lighting_slice* out);
/* The finder let go over window id: the windows listed again, and its row selected and shown on the Windows tab - its
   filter cleared where it hid the row - or the user told it is not there. */
void sm_pick_window(sm_app* a, uint64_t id);

/* A sample of the monitor, into each chart's history, and a Processes refresh if that tab is visible. */
void sm_take_sample(sm_app* a);
/* A chart's current value as its card writes it: "12.3%", a rate, a temperature, or "n/a". */
dd_string sm_chart_value(const sm_app* a, sm_chart chart, bool whole_percent, dd_arena* arena);
/* The latest value in the chart's unit - percent, degrees Celsius or MB a second - 0 before the first sample. */
double sm_chart_last(const sm_app* a, sm_chart chart);
/* How far back the charts reach; a point kept from another range is let go. */
void sm_set_range(sm_app* a, sm_range range);
/* Keeps the point named key on show with its processes, or lets it go where it is the one kept. */
void sm_keep_point(sm_app* a, sm_chart chart, uint64_t key);
/* The point kept, else the one the chart hot is pointed at; null for neither. */
const sm_point* sm_shown_point(const sm_app* a, sm_chart* chart);
/* What a point was, and the processes responsible. */
dd_string sm_point_text(const sm_app* a, sm_chart chart, const sm_point* point, dd_arena* arena);
/* "8 processors, busiest: 3 at 90%". */
dd_string sm_cores_text(const sm_app* a, dd_arena* arena);
/* A card's line of detail. */
dd_string sm_chart_detail(const sm_app* a, sm_chart chart, dd_arena* arena);

/* Whether the Windows or Lighting tabs are shown: on Windows alone, and with -fixtures on every system so tests reach
   them. Elsewhere their tabs, commands and pages are hidden. */
bool sm_shows_windows(const sm_app* a);
bool sm_shows_lighting(const sm_app* a);
/* Shows tab, as its tab, its command and the agent do: nothing for a tab that is not there. */
void sm_switch_tab(sm_app* a, sm_tab tab);

/* Runs command id, for the record item where a row's menu ran it (0: the selection), from control (0: a key or the
   application menu): false for a command that is not SysMate's. */
bool sm_run_command(sm_app* a, uint32_t id, uint64_t item, uint32_t control);
/* OK was pressed on the question the dialog asked: a->question is done. */
void sm_answered(sm_app* a);
/* The command states, after the selection or the tab changed. */
void sm_update_commands(sm_app* a);

/* The text a row copies: its cells, tab-separated. */
dd_string sm_row_text(const sm_row* row, dd_arena* arena);
/* The About page's summary as Copy to Clipboard writes it. */
dd_string sm_about_text(const sm_app* a, dd_arena* arena);

/* A tab's title for the window: "SysMate - <Computer Name>". */
dd_string sm_title(const sm_app* a, dd_arena* arena);

/* ---- The views (views.c) ----------------------------------------------------------------------------------------- */

dd_status sm_views_open(sm_app* a, ui_window* w);
/* The lists of a tab bound again after a refresh, and its empty texts and buttons with them. */
void sm_views_rebind(sm_app* a, sm_tab tab);
/* One list (by its control id) bound again: its rows, selection, tree state and empty text. */
void sm_views_rebind_list(sm_app* a, uint32_t id);
void sm_views_process_network_status(sm_app* a, const dd_error* error);
void sm_views_sync_lighting(sm_app* a);
void sm_views_cleanup_status(sm_app* a, dd_string text);
/* One chart and its value, in card of view, as far back as range. */
void sm_views_show_chart(sm_app* a, ui_view* view, sm_card* card, sm_chart chart, sm_range range);
/* The columns of the tab's first list, and a column's heading; column n is a row's cell n. */
uint32_t sm_views_columns(sm_tab tab);
dd_string sm_views_heading(sm_tab tab, uint32_t column);
/* Each list's order and column widths, written to the store and read back. */
void sm_views_save_lists(sm_app* a, sys_settings* s);
void sm_views_load_lists(sm_app* a, const sys_settings* s);
/* The cards and charts after a sample. */
void sm_views_sampled(sm_app* a);
/* The tab strip and pages to a->tab. */
void sm_views_show_tab(sm_app* a);
/* A tab's control in the strip: what tabs.selected holds and a tab's select names. */
uint32_t sm_tab_control(sm_tab tab);
/* The filter of the tab shown takes the keyboard. */
void sm_views_focus_filter(sm_app* a);
/* A tab's filter emptied, in its edit and in the table it filters. */
void sm_views_clear_filter(sm_app* a, sm_tab tab);
/* The selected row of list control scrolled into view, the rows above it in a tree opened. */
void sm_views_reveal(sm_app* a, uint32_t control);
/* A message the user dismisses with OK, and a question OK or Cancel answers: a->question says what OK does. */
void sm_views_message(sm_app* a, dd_string title, dd_string text);
void sm_views_ask(sm_app* a, dd_string title, dd_string text);

/* ---- The compact view (compact.c) --------------------------------------------------------------------------------- */

dd_status sm_compact_show(sm_app* a);
void sm_compact_sampled(sm_app* a);

/* ---- What is remembered between runs (settings.c) ----------------------------------------------------------------- */

/* Whether this run starts from the user's choices and keeps them: not one nobody sees, nor one of fixtures. */
bool sm_keeps_settings(const sm_app* a);
/* The choices into a, and the tab to show; the lists' own are sm_views_load_lists'. */
sm_tab sm_settings_load(sm_app* a);
void sm_settings_save(sm_app* a);
/* Where window was last, not valid where the store holds no place; and where it is now, kept. */
void sm_settings_place(uint64_t window, pf_placement* place);
void sm_settings_save_place(uint64_t window);
/* The look last applied to a device; load answers false, and leaves look alone, where there is none it can show. */
void sm_settings_save_lighting(const sm_lighting_device* device, const sm_lighting_state* look);
bool sm_settings_load_lighting(const sm_lighting_device* device, sm_lighting_state* look);

/* ---- The tray icon and the notifications (tray.c) ----------------------------------------------------------------- */

bool sm_has_tray(void);
bool sm_has_alerts(void);
/* The icon's SM_TRAY_SIZE square of BGRA8: value, or two dashes where it is not known. */
void sm_tray_draw(uint32_t value, bool known, bool heat, uint8_t* pixels);
void sm_tray_tip(const sm_app* a, char* text, size_t cap);
/* The notifications the last sample raises, SM_ALERT_*. */
uint32_t sm_check_alerts(sm_app* a, uint64_t now_ns);
void sm_tray_sampled(sm_app* a);
void sm_tray_heard(sm_app* a, dd_view_u8 payload);
/* The compact view has closed and the main window is back: the tray menu that waited for it opens. */
void sm_tray_compact_closed(sm_app* a);
void sm_tray_command(sm_app* a, uint32_t id);
void sm_tray_stop(sm_app* a);
void sm_show_main(void);
void sm_hide_to_tray(sm_app* a);

/* ---- The files the user saves (export.c) -------------------------------------------------------------------------- */

bool sm_can_export(const sm_app* a);
/* Asks where to save the list on show, or the snapshot; heard is the answer. */
void sm_export_ask(sm_app* a, bool snapshot);
void sm_export_heard(sm_app* a, bool snapshot, dd_view_u8 payload);
dd_status sm_export_to(sm_app* a, bool snapshot, dd_string path);
/* What they write: the rows shown, and the computer, its processes, connections and startup apps - without command
   lines or window titles, which may be private. */
dd_string sm_list_csv(sm_app* a, dd_arena* arena);
dd_string sm_snapshot_text(sm_app* a, dd_arena* arena);

#endif
