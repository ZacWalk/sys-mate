#ifndef SYSMATE_APP_H
#define SYSMATE_APP_H

/* SysMate's state and what its window, views, agent and tests share. The state is one struct, defined once in app.c
   and never allocated: what a refresh makes lives in the arenas it holds, each freed whole when it is made again.
   app.c holds the start and end, the tables - commands, menus, theme - the refreshes, the sampling and what the
   commands do; views.c the window's views, their bindings and their callbacks; agent.c the agent's tools. */

#include "model.h"
#include "native.h"

#include "libdesktop/platform.h"
#include "libdesktop/sys/tasks.h"
#include "libdesktop/ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum
{
	SM_WINDOW = 1,
	SM_CHARTS = 6,
	SM_HISTORY = 60,
	SM_APP_ICON_SIZE = 120,
	SM_LIGHTING_WAITING = 32,
	SM_MIN_WIDTH = 800, /* a list tab's bar: its filter and four buttons */
	SM_MIN_HEIGHT = 464,
	SM_SAMPLE_MS = 1000, /* the performance and process sample period */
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
	SM_COMMANDS = SM_CMD_AUTHOR
};

/* The application popup and the lists' row menus. */
enum
{
	SM_MENU_MAIN = 1,
	SM_MENU_PROCESS_ROW,
	SM_MENU_MODULE_ROW,
	SM_MENU_WINDOW_ROW,
	SM_MENU_PLAIN_ROW,
	SM_MENU_LIGHTING_ROW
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
	SM_ID_APP_NAME
};

/* A chart's record: one sample of one series, keyed by the sample's number. */
typedef struct sm_chart_record
{
	uint64_t key;
	double value;
} sm_chart_record;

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
	ui_box_state performance_rows[2];
	sm_card cards[SM_CHARTS];
	/* Processes */
	ui_box_state processes_page;
	sm_empty process_network_status;
	ui_box_state processes_lists;
	ui_box_state processes_box;
	ui_table_state processes;
	sm_empty processes_empty;
	ui_box_state modules_box;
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

/* What a question asks to do once OK is pressed. */
typedef enum sm_ask
{
	SM_ASK_NONE = 0,
	SM_ASK_KILL,
	SM_ASK_CLOSE
} sm_ask;

/* The process or window a question is about, copied: a refresh frees the table it came from while it is open. */
typedef struct sm_question
{
	uint32_t ask; /* sm_ask */
	uint32_t cut; /* bit n set: text[n] was cut short to fit */
	sm_process process;
	sm_window window;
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
	sm_table network;
	sm_table windows;
	sm_table properties;
	sm_table lighting;
	sm_table summary_table;
	sm_expansion process_tree; /* the processes whose children are hidden: all open by default */
	sm_expansion window_tree;  /* the windows whose children show: all closed by default */
	sm_expansion network_tree;
	sm_dns dns;
	sm_filter filters[SM_TAB_COUNT];
	bool modules_unavailable; /* the selected process's modules could not be read */
	bool processes_failed;
	bool network_failed; /* the connections could not be read */
	bool windows_failed; /* the windows could not be read */
	uint64_t process_sample_ns;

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
	sm_chart_record history[SM_CHARTS][SM_HISTORY];
	uint32_t history_count; /* the records each chart holds, at most SM_HISTORY */
	uint32_t history_first; /* the oldest's index, once the ring is full */
	uint64_t samples;       /* taken so far: the next record's key */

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

	sm_main_view main_view;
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
void sm_refresh_windows(sm_app* a);
void sm_refresh_properties(sm_app* a);
void sm_refresh_lighting(sm_app* a);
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
/* A chart's latest value in percent or degrees Celsius, 0 before the first sample. */
double sm_chart_last(const sm_app* a, sm_chart chart);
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

#endif
