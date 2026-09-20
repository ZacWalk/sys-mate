/* SysMate by Zac Walker
 *
 * SysMate's start and end, its tables - commands, menus, theme - and what they run: the lists made again from the
 * system's cursors, or from fixed records with -fixtures; the performance sample and each chart's history; the row
 * actions, their questions, and the clipboard. The state every file reaches through sm_app_state() is defined here. */

#include "app.h"

#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/log.h"
#include "libdesktop/sys/resources.h"
#include "libdesktop/sys/time.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sm_app app;

sm_app* sm_app_state(void)
{
	return &app;
}

static dd_string cstr(const char* s)
{
	return dd_string_cstr(s);
}

static dd_string none(void)
{
	return dd_string_make(NULL, 0);
}

static void report(sm_app* a, const char* message);

/* The bytes snprintf wrote into text, as a string in the arena; empty where it wrote none. */
static dd_string printed(dd_arena* arena, const char* text, int n, size_t cap)
{
	if (n <= 0)
	{
		return none();
	}
	return dd_arena_string(arena, dd_string_make((const uint8_t*)text, (size_t)n < cap ? (size_t)n : cap - 1));
}

/* ---- The fixtures -------------------------------------------------------------------------------------------------- */

/* What -fixtures lists instead of the system's: fixed records, so a test sees the same rows on every machine. */
static const sm_process fixture_processes[] = {
	{.pid = 41001,
     .counters = SM_PROCESS_HAS_MEMORY | SM_PROCESS_HAS_WORKING_SET,
     .created = 1001,
     .name = DD_STR("zeta-\xC3\xA9.exe"),
     .path = DD_STR("C:\\fixture\\zeta.exe"),
     .working_set = (uint64_t)20 * 1024 * 1024,
     .memory_bytes = (uint64_t)2 * 1024 * 1024},
	{.pid = 41002,
     .counters = SM_PROCESS_HAS_MEMORY | SM_PROCESS_HAS_WORKING_SET,
     .created = 1002,
     .name = DD_STR("alpha-\xE7\x8C\xAB.exe"),
     .path = DD_STR("C:\\fixture\\alpha.exe"),
     .working_set = (uint64_t)5 * 1024 * 1024,
     .memory_bytes = (uint64_t)4 * 1024 * 1024},
	{.pid = 41004,
     .parent_pid = 41001,
     .counters = SM_PROCESS_HAS_MEMORY | SM_PROCESS_HAS_WORKING_SET,
     .created = 1004,
     .name = DD_STR("beta-\xC3\xA9.exe"),
     .path = DD_STR("C:\\fixture\\beta.exe"),
     .working_set = (uint64_t)3 * 1024 * 1024,
     .memory_bytes = (uint64_t)1 * 1024 * 1024},
};

static const sm_connection fixture_connections[] = {
	{.protocol = DD_STR("TCP"),
     .local_address = DD_STR("127.0.0.1:41001"),
     .remote_address = DD_STR("127.0.0.1:443"),
     .state = DD_STR("ESTABLISHED"),
     .pid = 41001,
     .process_name = DD_STR("zeta-\xC3\xA9.exe")},
	{.protocol = DD_STR("TCP"),
     .local_address = DD_STR("127.0.0.1:41002"),
     .remote_address = DD_STR("127.0.0.1:80"),
     .state = DD_STR("ESTABLISHED"),
     .pid = 41001,
     .process_name = DD_STR("zeta-\xC3\xA9.exe")},
	{.protocol = DD_STR("UDP"), .local_address = DD_STR("0.0.0.0:41003"), .remote_address = DD_STR("*:*"), .pid = 0},
	{.protocol = DD_STR("TCPv6"),
     .local_address = DD_STR("[::1]:41004"),
     .remote_address = DD_STR("[::1]:443"),
     .state = DD_STR("ESTABLISHED"),
     .pid = 41002,
     .process_name = DD_STR("alpha.exe")},
};

static const sm_window fixture_windows[] = {
	{.window_id = 0x1234,
     .title = DD_STR("Fixture Window"),
     .class_name = DD_STR("SysMateFixture"),
     .pid = 41001,
     .tid = 41003,
     .bounds = {10, 20, 410, 320},
     .style = 0x10,
     .extended_style = 0x20},
	{.window_id = 0x1235,
     .parent_id = 0x1234,
     .title = DD_STR("Fixture Child"),
     .class_name = DD_STR("SysMateFixtureChild"),
     .pid = 41001,
     .tid = 41003,
     .bounds = {20, 40, 220, 140},
     .style = 0x40000000},
};

static const sm_lighting_device fixture_lighting[] = {
	{.id = DD_STR("0C45:8508:0"),
     .name = DD_STR("SPC Gear GK530 Tournament"),
     .vendor_label = DD_STR("SPC Gear / EVision"),
     .transport_path = DD_STR("fixture://evision/0"),
     .status_text = DD_STR("Connected (fixture)"),
     .kind = SM_LIGHTING_KEYBOARD,
     .protocol = SM_LIGHTING_EVISION_V1,
     .vendor_id = 0x0C45,
     .product_id = 0x8508,
     .min_brightness = 0,
     .max_brightness = 5,
     .min_speed = 1,
     .max_speed = 5,
     .supports_custom_fill = true,
     .supports_direction = true,
     .supports_random_color = true,
     .state = {.mode = SM_EVISION_MODE_STATIC, .color = {0, 180, 255, 0}, .brightness = 5, .speed = 3}},
	{.id = DD_STR("1D57:FA61:0"),
     .name = DD_STR("Rapture Cobra Wireless"),
     .vendor_label = DD_STR("Rapture / Xenta"),
     .transport_path = DD_STR("fixture://xenta/0"),
     .status_text = DD_STR("Connected (fixture)"),
     .kind = SM_LIGHTING_MOUSE,
     .protocol = SM_LIGHTING_XENTA_1D57,
     .vendor_id = 0x1D57,
     .product_id = 0xFA61,
     .min_brightness = 1,
     .max_brightness = 8,
     .min_speed = 1,
     .max_speed = 5,
     .state = {.mode = SM_XENTA_MODE_STATIC, .color = {255, 96, 0, 0}, .brightness = 8, .speed = 3}},
	{.id = DD_STR("lamp:fixture"),
     .name = DD_STR("LampArray Light Strip"),
     .vendor_label = DD_STR("HID LampArray"),
     .transport_path = DD_STR("fixture://lamparray/0"),
     .status_text = DD_STR("Connected (fixture)"),
     .kind = SM_LIGHTING_CHASSIS,
     .protocol = SM_LIGHTING_LAMP_ARRAY,
     .max_brightness = 100,
     .state = {.mode = SM_LIGHTING_SOLID_STATIC, .color = {64, 112, 255, 0}, .brightness = 80}},
};

/* ---- The rows ------------------------------------------------------------------------------------------------------ */

/* A process's identity: its PID and creation time, hashed whole. */
static uint64_t process_key(const uint32_t pid, const uint64_t created)
{
	char text[48];
	const int n = snprintf(text, sizeof text, "%" PRIu32 ":%" PRIu64, pid, created);
	return sm_identity(dd_string_make((const uint8_t*)text, n > 0 ? (size_t)n : 0));
}

/* A module's identity: its path, then its size, hashed whole - a path longer than any buffer is still its own. */
static uint64_t module_key(const sm_module* m)
{
	char size[24];
	const int n = snprintf(size, sizeof size, ":%" PRIu64, m->size);
	const uint64_t hash = sm_identity_add(sm_identity_begin(), m->path);
	return sm_identity_end(sm_identity_add(hash, dd_string_make((const uint8_t*)size, n > 0 ? (size_t)n : 0)));
}

/* A connection's identity: its protocol, both endpoints and its PID, hashed whole. */
static uint64_t connection_key(const sm_connection* c)
{
	char pid[16];
	const int n = snprintf(pid, sizeof pid, "%" PRIu32, c->pid);
	uint64_t hash = sm_identity_add(sm_identity_begin(), c->protocol);
	hash = sm_identity_add(hash, dd_string_cstr("|"));
	hash = sm_identity_add(hash, c->local_address);
	hash = sm_identity_add(hash, dd_string_cstr("|"));
	hash = sm_identity_add(hash, c->remote_address);
	hash = sm_identity_add(hash, dd_string_cstr("|"));
	hash = sm_identity_add(hash, dd_string_make((const uint8_t*)pid, n > 0 ? (size_t)n : 0));
	return sm_identity_end(hash);
}

/* A row's arena refusal, which the table keeps until it is listed: a row that is added after one is refused too. */
static bool row_kept(const sm_table* t, const bool ok)
{
	return ok && !t->arena.failed;
}

static bool add_process(sm_table* t, const sm_process* p)
{
	sm_row* row = sm_table_add(t, SM_KIND_PROCESS);
	if (row == NULL)
	{
		return false;
	}
	row->id = process_key(p->pid, p->created);
	row->data.process = *p;
	row->data.process.name = dd_arena_string(&t->arena, p->name);
	row->data.process.path = dd_arena_string(&t->arena, p->path);
	if (p->gpu_time_count != 0)
	{
		sm_gpu_time* times = dd_arena_array(&t->arena, p->gpu_time_count, sizeof(sm_gpu_time), _Alignof(sm_gpu_time));
		if (times == NULL)
		{
			return false;
		}
		memcpy(times, p->gpu_times, p->gpu_time_count * sizeof *times);
		row->data.process.gpu_times = times;
	}
	if (p->socket_count != 0)
	{
		sm_socket_bytes* sockets = dd_arena_array(&t->arena, p->socket_count, sizeof(sm_socket_bytes),
		                                          _Alignof(sm_socket_bytes));
		if (sockets == NULL)
		{
			return false;
		}
		memcpy(sockets, p->sockets, p->socket_count * sizeof *sockets);
		row->data.process.sockets = sockets;
	}
	row->cell_count = SM_PROCESS_CPU;
	row->cells[SM_PROCESS_NAME] = row->data.process.name;
	row->cells[SM_PROCESS_MEMORY] = (p->counters & SM_PROCESS_HAS_MEMORY) != 0
	                                    ? sm_format_bytes(&t->arena, p->memory_bytes)
	                                    : cstr("n/a");
	return row_kept(t, (p->name.len == 0 || row->data.process.name.len != 0) &&
	                       (p->path.len == 0 || row->data.process.path.len != 0) &&
	                       row->cells[SM_PROCESS_MEMORY].len != 0);
}

static bool add_module(sm_table* t, const sm_module* m)
{
	sm_row* row = sm_table_add(t, SM_KIND_MODULE);
	if (row == NULL)
	{
		return false;
	}
	row->id = module_key(m);
	row->data.module = *m;
	row->data.module.name = dd_arena_string(&t->arena, m->name);
	row->data.module.path = dd_arena_string(&t->arena, m->path);
	row->cell_count = 3;
	row->cells[0] = row->data.module.name;
	row->cells[1] = row->data.module.path;
	row->cells[2] = sm_format_bytes(&t->arena, m->size);
	return row_kept(t, row->cells[0].len == m->name.len && row->cells[1].len == m->path.len && row->cells[2].len != 0);
}

static bool add_connection(sm_table* t, const sm_connection* c)
{
	sm_row* row = sm_table_add(t, SM_KIND_CONNECTION);
	sm_connection* d;
	if (row == NULL)
	{
		return false;
	}
	row->id = connection_key(c);
	d = &row->data.connection;
	d->protocol = dd_arena_string(&t->arena, c->protocol);
	d->local_address = dd_arena_string(&t->arena, c->local_address);
	d->remote_address = dd_arena_string(&t->arena, c->remote_address);
	d->state = dd_arena_string(&t->arena, c->state);
	d->pid = c->pid;
	d->process_name = dd_arena_string(&t->arena, c->process_name);
	row->cell_count = 6;
	row->cells[0] = d->protocol;
	row->cells[1] = d->local_address;
	row->cells[2] = d->remote_address;
	row->cells[3] = d->state;
	row->cells[4] = sm_format_uint(&t->arena, c->pid);
	return row_kept(t, true);
}

static bool add_window(sm_table* t, const sm_window* w)
{
	sm_row* row = sm_table_add(t, SM_KIND_WINDOW);
	if (row == NULL)
	{
		return false;
	}
	row->id = w->window_id != 0 ? w->window_id : 1;
	row->data.window = *w;
	row->data.window.title = dd_arena_string(&t->arena, w->title);
	row->data.window.class_name = dd_arena_string(&t->arena, w->class_name);
	row->cell_count = 4;
	row->cells[0] = row->data.window.title.len == 0 ? row->data.window.class_name : row->data.window.title;
	row->cells[1] = row->data.window.class_name;
	row->cells[2] = sm_format_uint(&t->arena, w->pid);
	row->cells[3] = sm_format_handle(&t->arena, w->window_id);
	return row_kept(t, true);
}

static void add_property(sm_table* t, dd_string name, dd_string value)
{
	sm_row* row = sm_table_add(t, SM_KIND_PROPERTY);
	if (row == NULL)
	{
		return;
	}
	row->id = sm_identity(name);
	row->cell_count = 2;
	row->cells[0] = dd_arena_string(&t->arena, name);
	row->cells[1] = dd_arena_string(&t->arena, value);
}

static void update_lighting_row_cells(dd_arena* arena, sm_row* row)
{
	const sm_lighting_device* dev = &row->data.lighting;
	char hex[8];
	const size_t hex_len = sm_rgb_format_hex(dev->state.color, hex);
	const bool is_off = sm_lighting_state_is_off(dev, &dev->state);
	switch (dev->kind)
	{
	case SM_LIGHTING_KEYBOARD: row->icon = 0xE765; break;
	case SM_LIGHTING_MOUSE: row->icon = 0xE962; break;
	case SM_LIGHTING_CHASSIS: row->icon = 0xE977; break;
	case SM_LIGHTING_PERIPHERAL: row->icon = 0xE772; break;
	}
	row->cell_count = 4;
	row->cells[0] = dev->name;
	row->cells[1] = sm_lighting_kind_label(dev->kind);
	row->cells[2] = sm_lighting_mode_label(dev->protocol, dev->state.mode);
	row->cells[3] = dev->control == SM_LIGHTING_CONNECTING    ? cstr("Connecting")
	                : dev->control == SM_LIGHTING_UNAVAILABLE ? cstr("Unavailable")
	                : dev->control == SM_LIGHTING_DISCOVERED  ? cstr("Not read")
	                : is_off ? cstr("Off")
	                         : dd_arena_string(arena, dd_string_make((const uint8_t*)hex, hex_len));
}

static void add_lighting_device(sm_table* t, const sm_lighting_device* dev)
{
	sm_row* row = sm_table_add(t, SM_KIND_LIGHTING);
	sm_lighting_device* d;
	if (row == NULL)
	{
		return;
	}
	row->id = sm_identity(dev->id);
	d = &row->data.lighting;
	*d = *dev;
	d->id = dd_arena_string(&t->arena, dev->id);
	d->name = dd_arena_string(&t->arena, dev->name);
	d->vendor_label = dd_arena_string(&t->arena, dev->vendor_label);
	d->transport_path = dd_arena_string(&t->arena, dev->transport_path);
	d->status_text = dd_arena_string(&t->arena, dev->status_text);
	update_lighting_row_cells(&t->arena, row);
}

/* ---- Reading a cursor ---------------------------------------------------------------------------------------------- */

enum
{
	BATCH = 256,
	BATCH_TEXT = 64 * 1024
};

static size_t record_size(sm_listing listing)
{
	switch (listing)
	{
	case SM_LIST_PROCESSES: return sizeof(sm_process);
	case SM_LIST_MODULES: return sizeof(sm_module);
	case SM_LIST_CONNECTIONS: return sizeof(sm_connection);
	case SM_LIST_WINDOWS: return sizeof(sm_window);
	}
	return 0;
}

static dd_status next_batch(sm_cursor* it, sm_listing listing, void* out, dd_slice_u8 text, size_t* count,
                            dd_error* err)
{
	switch (listing)
	{
	case SM_LIST_PROCESSES: return sm_processes_next(it, (sm_process*)out, BATCH, text, count, err);
	case SM_LIST_MODULES: return sm_modules_next(it, (sm_module*)out, BATCH, text, count, err);
	case SM_LIST_CONNECTIONS: return sm_connections_next(it, (sm_connection*)out, BATCH, text, count, err);
	case SM_LIST_WINDOWS: return sm_windows_next(it, (sm_window*)out, BATCH, text, count, err);
	}
	return DD_INVALID_ARGUMENT;
}

static bool add_record(sm_table* t, sm_listing listing, const void* record)
{
	switch (listing)
	{
	case SM_LIST_PROCESSES: return add_process(t, (const sm_process*)record);
	case SM_LIST_MODULES: return add_module(t, (const sm_module*)record);
	case SM_LIST_CONNECTIONS: return add_connection(t, (const sm_connection*)record);
	case SM_LIST_WINDOWS: return add_window(t, (const sm_window*)record);
	}
	return false;
}

/* Every record of an open cursor, a batch at a time, into the table: each batch's records and text in the scratch
   arena, each row's own copied into the table's. */
static dd_status read_cursor(sm_app* a, sm_cursor* it, sm_listing listing, sm_table* t, dd_error* err)
{
	const dd_arena_mark mark = dd_arena_save(&a->scratch);
	const size_t size = record_size(listing);
	uint8_t* records = (uint8_t*)dd_arena_alloc(&a->scratch, size * BATCH, 8);
	const dd_slice_u8 text = dd_arena_bytes(&a->scratch, BATCH_TEXT);
	dd_status status = DD_OK;
	if (records == NULL || text.p == NULL)
	{
		dd_arena_restore(&a->scratch, mark);
		return dd_fail(err, DD_NO_MEMORY, cstr("No memory for the listing."));
	}
	for (;;)
	{
		size_t count = 0;
		size_t i;
		status = next_batch(it, listing, records, text, &count, err);
		if (status != DD_OK || count == 0)
		{
			break;
		}
		for (i = 0; i < count; ++i)
		{
			if (!add_record(t, listing, records + i * size))
			{
				dd_arena_restore(&a->scratch, mark);
				return dd_fail(err, DD_NO_MEMORY, cstr("No memory for the listing."));
			}
		}
	}
	dd_arena_restore(&a->scratch, mark);
	return status;
}

static dd_status open_cursor(sm_app* a, sm_cursor* it, sm_listing listing, uint32_t pid, bool usage, dd_error* err)
{
	switch (listing)
	{
	case SM_LIST_PROCESSES: return sm_processes_open(it, usage, a->alloc, err);
	case SM_LIST_MODULES: return sm_modules_open(it, pid, a->alloc, err);
	case SM_LIST_CONNECTIONS: return sm_connections_open(it, a->alloc, err);
	case SM_LIST_WINDOWS: return sm_windows_open(it, a->alloc, err);
	}
	return DD_INVALID_ARGUMENT;
}

/* A listing of the system's into the table: whether it could be read. A table whose read fails is failed, not partly
   shown. */
static bool list_into(sm_app* a, sm_listing listing, uint32_t pid, sm_table* t)
{
	sm_cursor it;
	dd_error err;
	dd_status status;
	memset(&it, 0, sizeof it);
	memset(&err, 0, sizeof err);
	status = open_cursor(a, &it, listing, pid, t == &a->processes, &err);
	if (status == DD_OK)
	{
		status = read_cursor(a, &it, listing, t, &err);
	}
	sm_cursor_close(&it);
	if (status != DD_OK)
	{
		sm_table_fail(t);
		return false;
	}
	return true;
}

bool sm_read_listing(sm_app* a, sm_listing listing, uint32_t pid, sm_table* t)
{
	size_t i;
	bool read = true;
	sm_table_begin(t, a->alloc);
	if (!a->fixtures)
	{
		if (listing != SM_LIST_WINDOWS || sm_lists_windows())
		{
			read = list_into(a, listing, pid, t);
		}
	}
	else
	{
		switch (listing)
		{
		case SM_LIST_PROCESSES:
			for (i = 0; i < sizeof fixture_processes / sizeof fixture_processes[0]; ++i)
			{
				if (!add_process(t, &fixture_processes[i]))
				{
					read = false;
					break;
				}
			}
			break;
		case SM_LIST_MODULES: break;
		case SM_LIST_CONNECTIONS:
			for (i = 0; i < sizeof fixture_connections / sizeof fixture_connections[0]; ++i)
			{
				if (!add_connection(t, &fixture_connections[i]))
				{
					read = false;
					break;
				}
			}
			break;
		case SM_LIST_WINDOWS:
			for (i = 0; i < sizeof fixture_windows / sizeof fixture_windows[0]; ++i)
			{
				if (!add_window(t, &fixture_windows[i]))
				{
					read = false;
					break;
				}
			}
			break;
		}
	}
	if (read)
	{
		sm_table_finish(t, none());
	}
	if (!read || t->failed)
	{
		sm_table_fail(t);
		return false;
	}
	return true;
}

/* ---- The lists ----------------------------------------------------------------------------------------------------- */

dd_string sm_filter_of(const sm_app* a, sm_tab tab)
{
	return sm_filter_text(&a->filters[tab]);
}

sm_table* sm_tab_table(sm_app* a, sm_tab tab)
{
	switch (tab)
	{
	case SM_TAB_PERFORMANCE: return NULL;
	case SM_TAB_PROCESSES: return &a->processes;
	case SM_TAB_NETWORK: return &a->network;
	case SM_TAB_WINDOWS: return &a->windows;
	case SM_TAB_LIGHTING: return &a->lighting;
	case SM_TAB_ABOUT: return NULL;
	}
	return NULL;
}

sm_expansion* sm_tree_of(sm_app* a, const sm_table* t)
{
	if (t == &a->processes)
	{
		return &a->process_tree;
	}
	return t == &a->network ? &a->network_tree : t == &a->windows ? &a->window_tree : NULL;
}

/* What a filter matches shows: every row above a match is opened. Best effort - a row the allocator refuses to
   remember stays as it was. */
static void open_above_matches(sm_app* a, const sm_table* t)
{
	sm_expansion* set = sm_tree_of(a, t);
	size_t i;
	if (set == NULL || !t->tree)
	{
		return;
	}
	for (i = 0; i < sm_table_shown_count(t); ++i)
	{
		const sm_row* row = sm_table_shown_row(t, i);
		if (row != NULL && row->parent != SM_NO_PARENT && row->parent < t->rows.count)
		{
			const sm_row* parent = (const sm_row*)t->rows.items + row->parent;
			(void)sm_expansion_set(set, a->alloc, parent->id, true);
		}
	}
}

void sm_set_filter(sm_app* a, sm_tab tab, dd_string text)
{
	sm_table* t = sm_tab_table(a, tab);
	sm_filter_set(&a->filters[tab], text);
	if (t == NULL)
	{
		return;
	}
	sm_table_finish(t, sm_filter_of(a, tab));
	if (sm_filter_of(a, tab).len != 0)
	{
		open_above_matches(a, t);
	}
	switch (tab)
	{
	case SM_TAB_PERFORMANCE: break;
	case SM_TAB_PROCESSES: sm_refresh_modules(a); break;
	case SM_TAB_NETWORK: break;
	case SM_TAB_WINDOWS: sm_refresh_properties(a); break;
	case SM_TAB_LIGHTING: break;
	case SM_TAB_ABOUT: break;
	}
	sm_views_rebind(a, tab);
	sm_update_commands(a);
}

/* Move the table's current arena and row storage out so the new listing can be built and bound before the old
   records are freed (ui_bind triggers relayout across the view, so a control must never hold a freed arena). */
static sm_table take_old_table(sm_app* a, sm_table* t)
{
	const sm_table old = *t;
	memset(&t->arena, 0, sizeof t->arena);
	dd_arena_init_growable(&t->arena, a->alloc, 0);
	sm_list_init(&t->rows, sizeof(sm_row), _Alignof(sm_row));
	sm_list_init(&t->shown, sizeof(uint32_t), _Alignof(uint32_t));
	t->failed = false;
	return old;
}

static dd_string usage_percent(dd_arena* arena, double percent)
{
	char text[32];
	if (percent < 0.0)
	{
		return cstr("n/a");
	}
	const int length = snprintf(text, sizeof text, "%.1f%%", percent);
	return printed(arena, text, length, sizeof text);
}

static int compare_row_keys(const void* left, const void* right)
{
	const sm_row* const* a = left;
	const sm_row* const* b = right;
	return (*a)->id == (*b)->id ? 0 : (*a)->id < (*b)->id ? -1 : 1;
}

static bool update_process_rates(sm_app* a, const sm_table* old, uint64_t elapsed_ns, uint32_t cores)
{
	sm_table* t = &a->processes;
	const dd_arena_mark mark = dd_arena_save(&a->scratch);
	const sm_row** prior = NULL;
	if (elapsed_ns != 0 && old->rows.count != 0)
	{
		const sm_row* rows = (const sm_row*)old->rows.items;
		prior = dd_arena_array(&a->scratch, old->rows.count, sizeof *prior, _Alignof(const sm_row*));
		if (prior != NULL)
		{
			for (size_t i = 0; i < old->rows.count; ++i)
			{
				prior[i] = &rows[i];
			}
			qsort(prior, old->rows.count, sizeof *prior, compare_row_keys);
		}
	}
	for (size_t i = 0; i < t->rows.count; ++i)
	{
		sm_row* row = (sm_row*)t->rows.items + i;
		const sm_row* key = row;
		const sm_row* previous = NULL;
		if (prior != NULL)
		{
			const sm_row* const* found = bsearch(&key, prior, old->rows.count, sizeof *prior, compare_row_keys);
			previous = found != NULL ? *found : NULL;
		}
		else if (elapsed_ns != 0)
		{
			previous = sm_table_find(old, row->id);
		}
		row->usage = sm_process_usage_next(&row->data.process, previous != NULL ? &previous->data.process : NULL,
		                                   previous != NULL ? &previous->usage : NULL, elapsed_ns, cores);
		row->cell_count = SM_CELLS;
		row->cells[SM_PROCESS_CPU] = usage_percent(&t->arena, row->usage.cpu_percent);
		row->cells[SM_PROCESS_DISK] = row->usage.bytes_per_second < 0.0
		                                  ? cstr("n/a")
		                                  : sm_format_rate(&t->arena, row->usage.bytes_per_second);
		row->cells[SM_PROCESS_GPU] = usage_percent(&t->arena, row->usage.gpu_percent);
		row->cells[SM_PROCESS_NETWORK] = row->usage.network_bytes_per_second < 0.0
		                                     ? cstr("n/a")
		                                     : sm_format_rate(&t->arena, row->usage.network_bytes_per_second);
	}
	dd_arena_restore(&a->scratch, mark);
	return !t->arena.failed;
}

static bool add_process_fixtures(sm_app* a, const sm_table* old, uint32_t cores)
{
	for (size_t i = 0; i < sizeof fixture_processes / sizeof fixture_processes[0]; ++i)
	{
		sm_process p = fixture_processes[i];
		const sm_row* previous = i < old->rows.count ? (const sm_row*)old->rows.items + i : NULL;
		const bool busy = i == (size_t)(a->samples % 2);
		p.counters |= SM_PROCESS_HAS_CPU | SM_PROCESS_HAS_IO | SM_PROCESS_HAS_GPU | SM_PROCESS_HAS_NETWORK;
		p.cpu_ns = (previous != NULL ? previous->data.process.cpu_ns : 0) +
		           (busy ? UINT64_C(253000000) : UINT64_C(50000000)) * cores;
		p.io_bytes = (previous != NULL ? previous->data.process.io_bytes : 0) +
		             (busy ? UINT64_C(2097152) : UINT64_C(819200));
		p.gpu_percent = busy ? 80.0 : 25.0;
		p.network_bytes = (previous != NULL ? previous->data.process.network_bytes : 0) +
		                  (busy ? UINT64_C(262144) : UINT64_C(4096));
		if (!add_process(&a->processes, &p))
		{
			return false;
		}
	}
	return true;
}

static void refresh_processes(sm_app* a, bool refresh_modules)
{
	sm_table* t = &a->processes;
	sm_table old = take_old_table(a, t);
	const uint64_t previous = a->process_sample_ns;
	const uint64_t now = a->fixtures ? previous + UINT64_C(1000000000) : sys_monotonic_ns();
	const uint32_t cores = a->hardware->logical_cores != 0 ? a->hardware->logical_cores : (uint32_t)a->fixtures;
	bool listed = a->fixtures ? add_process_fixtures(a, &old, cores) : list_into(a, SM_LIST_PROCESSES, 0, t);
	if (listed)
	{
		listed = update_process_rates(a, &old, previous != 0 && now > previous ? now - previous : 0, cores);
	}
	if (!listed)
	{
		if (!a->processes_failed)
		{
			sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("processes"), cstr("The process list could not be read."));
		}
		sm_table_fail(t);
	}
	a->processes_failed = !listed;
	a->process_sample_ns = listed ? now : 0;
	sm_table_finish(t, sm_filter_of(a, SM_TAB_PROCESSES));
	if (listed && !t->failed)
	{
		sm_expansion_keep(&a->process_tree, t, &a->scratch);
	}
	sm_views_rebind_list(a, SM_ID_PROCESSES);
	dd_error network_error = {0};
	if (listed && !a->fixtures)
	{
		(void)sm_process_network_status(&network_error);
	}
	sm_views_process_network_status(a, &network_error);
	const bool selection_changed = t->selected != old.selected;
	sm_table_free(&old);
	if (refresh_modules || selection_changed)
	{
		sm_refresh_modules(a);
		sm_update_commands(a);
	}
}

void sm_refresh_processes(sm_app* a)
{
	refresh_processes(a, true);
}

/* The selected process's modules; none where no process is selected, and none from the fixtures. */
void sm_refresh_modules(sm_app* a)
{
	sm_table* t = &a->modules;
	sm_table old = take_old_table(a, t);
	const sm_row* process = sm_table_selected_row(&a->processes);
	a->modules_unavailable = false;
	if (process != NULL && !a->fixtures)
	{
		a->modules_unavailable = !list_into(a, SM_LIST_MODULES, process->data.process.pid, t);
	}
	sm_table_finish(t, none());
	sm_views_rebind_list(a, SM_ID_MODULES);
	sm_table_free(&old);
}

static dd_string remote_host(const dd_string endpoint)
{
	size_t colon = endpoint.len;
	while (colon != 0 && endpoint.p[colon - 1] != ':')
	{
		--colon;
	}
	if (colon < 2 || colon == endpoint.len || endpoint.p[colon] == '0' || endpoint.p[colon] == '*')
	{
		return none();
	}
	const bool ipv6 = endpoint.p[0] == '[';
	if (ipv6 && (colon < 5 || endpoint.p[colon - 2] != ']'))
	{
		return none();
	}
	const dd_string host = ipv6 ? dd_string_make(endpoint.p + 1, colon - 3) : dd_string_make(endpoint.p, colon - 1);
	return dd_string_eq(host, cstr("0.0.0.0")) || dd_string_eq(host, cstr("::")) ? none() : host;
}

/* Only the worker writes name until it publishes ready. A running slot is never recycled, even across refreshes. */
static void resolve_one(void* ctx, dd_view_u8 payload)
{
	sm_dns_entry* entry = ctx;
	if (payload.p[0] != 0)
	{
		memcpy(entry->name, "localhost", sizeof "localhost");
	}
	else if (!sm_reverse_dns(entry->address, entry->name))
	{
		entry->name[0] = '\0';
	}
	sys_atomic_store_u32(&entry->ready, 1);
}

static void assign_names(sm_app* a)
{
	sm_dns* dns = &a->dns;
	const uint64_t now = sys_monotonic_ns();
	for (size_t i = 0; i < SM_DNS_ENTRIES; ++i)
	{
		sm_dns_entry* entry = &dns->entries[i];
		entry->wanted = false;
		if (!entry->running && entry->expires <= now)
		{
			entry->expires = 0;
			entry->address[0] = '\0';
		}
	}
	sm_row* rows = (sm_row*)a->network.rows.items;
	for (size_t r = 0; r < a->network.rows.count; ++r)
	{
		const dd_string host = remote_host(rows[r].data.connection.remote_address);
		if (host.len == 0 || host.len >= sizeof dns->entries[0].address)
		{
			continue;
		}
		size_t slot = SM_DNS_ENTRIES;
		for (size_t i = 0; i < SM_DNS_ENTRIES; ++i)
		{
			const sm_dns_entry* entry = &dns->entries[i];
			if (dd_string_eq(host, cstr(entry->address)))
			{
				slot = i;
				break;
			}
			if (!entry->running && !entry->wanted &&
			    (slot == SM_DNS_ENTRIES || entry->expires < dns->entries[slot].expires))
			{
				slot = i;
			}
		}
		if (slot < SM_DNS_ENTRIES)
		{
			sm_dns_entry* entry = &dns->entries[slot];
			if (!dd_string_eq(host, cstr(entry->address)))
			{
				memcpy(entry->address, host.p, host.len);
				entry->address[host.len] = '\0';
				entry->expires = 0;
			}
			entry->wanted = true;
			rows[r].dns_slot = (uint8_t)(slot + 1);
		}
	}
}

static bool poll_names(sm_app* a, const bool refreshed)
{
	sm_dns* dns = &a->dns;
	size_t running = 0;
	bool changed = false;
	bool completed = false;
	for (size_t i = 0; i < SM_DNS_ENTRIES; ++i)
	{
		sm_dns_entry* entry = &dns->entries[i];
		if (entry->running && sys_atomic_load_u32(&entry->ready) != 0)
		{
			entry->running = false;
			entry->expires = sys_monotonic_ns() + UINT64_C(300000000000);
			completed = true;
		}
		running += entry->running ? 1u : 0u;
	}
	for (size_t i = 0; i < SM_DNS_ENTRIES && running < SM_DNS_WORKERS; ++i)
	{
		sm_dns_entry* entry = &dns->entries[i];
		if (!entry->wanted || entry->running || entry->expires != 0)
		{
			continue;
		}
		const uint8_t fixtures = a->fixtures ? 1 : 0;
		sys_atomic_store_u32(&entry->ready, 0);
		if (sys_queue_post(&dns->queue, resolve_one, entry, dd_view_u8_make(&fixtures, 1)) != DD_OK)
		{
			sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("network"), cstr("Could not queue a name lookup."));
			break;
		}
		entry->running = true;
		++running;
	}
	if (!refreshed && !completed)
	{
		return false;
	}
	sm_row* rows = (sm_row*)a->network.rows.items;
	for (size_t r = 0; r < a->network.rows.count; ++r)
	{
		sm_row* row = &rows[r];
		if (row->dns_slot != 0 && row->cells[5].len == 0)
		{
			const sm_dns_entry* entry = &dns->entries[row->dns_slot - 1];
			if (entry->expires != 0 && entry->name[0] != '\0')
			{
				row->cells[5] = sm_text(&a->network.arena, entry->name);
				if (row->cells[5].len == 0)
				{
					sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("network"), cstr("No memory for a remote name."));
					break;
				}
				changed = true;
			}
		}
	}
	return changed;
}

void sm_resolve_names(sm_app* a, const bool enabled)
{
	sm_dns* dns = &a->dns;
	if (enabled && dns->tasks == NULL)
	{
		const sys_tasks_config config = {.threads = SM_DNS_WORKERS, .max_strands = 1};
		const sys_strand_options options = {.priority = SYS_PRIORITY_BACKGROUND, .max_concurrency = SM_DNS_WORKERS};
		dd_status status = sys_tasks_create(&config, a->alloc, &dns->tasks, NULL);
		if (status == DD_OK)
		{
			sys_queue_init(&dns->queue, dns->tasks, (sys_task_slice){dns->items, SM_DNS_WORKERS});
			dns->queues[0] = &dns->queue;
			status = sys_strand_start(dns->tasks, (sys_queue_list){dns->queues, 1}, &options, &dns->strand);
		}
		if (status != DD_OK)
		{
			sys_tasks_destroy(dns->tasks, a->alloc);
			dns->tasks = NULL;
			report(a, "Could not start name resolution.");
			return;
		}
	}
	dns->enabled = enabled;
	sm_refresh_network(a);
}

void sm_refresh_network(sm_app* a)
{
	sm_table* t = &a->network;
	sm_table old = take_old_table(a, t);
	size_t i;
	bool listed = true;
	if (a->fixtures)
	{
		for (i = 0; i < sizeof fixture_connections / sizeof fixture_connections[0]; ++i)
		{
			if (!add_connection(t, &fixture_connections[i]))
			{
				listed = false;
				break;
			}
		}
	}
	else
	{
		listed = list_into(a, SM_LIST_CONNECTIONS, 0, t);
	}
	listed = listed && sm_group_connections(t, &a->scratch);
	if (!listed)
	{
		sm_table_fail(t);
	}
	a->network_failed = !listed;
	if (a->dns.enabled)
	{
		assign_names(a);
		(void)poll_names(a, true);
	}
	sm_table_finish(t, sm_filter_of(a, SM_TAB_NETWORK));
	if (listed && !t->failed)
	{
		sm_expansion_keep(&a->network_tree, t, &a->scratch);
		if (sm_filter_of(a, SM_TAB_NETWORK).len != 0)
		{
			open_above_matches(a, t);
		}
	}
	sm_views_rebind(a, SM_TAB_NETWORK);
	sm_table_free(&old);
	sm_update_commands(a);
}

void sm_refresh_windows(sm_app* a)
{
	sm_table* t = &a->windows;
	sm_table old = take_old_table(a, t);
	bool read = false;
	bool failed = false;
	size_t i;
	if (a->fixtures)
	{
		read = true;
		for (i = 0; i < sizeof fixture_windows / sizeof fixture_windows[0]; ++i)
		{
			if (!add_window(t, &fixture_windows[i]))
			{
				read = false;
				failed = true;
				break;
			}
		}
	}
	else if (sm_lists_windows())
	{
		read = list_into(a, SM_LIST_WINDOWS, 0, t);
		failed = !read;
	}
	a->windows_failed = failed;
	sm_table_finish(t, sm_filter_of(a, SM_TAB_WINDOWS));
	if (read && !t->failed)
	{
		sm_expansion_keep(&a->window_tree, t, &a->scratch);
	}
	sm_views_rebind_list(a, SM_ID_WINDOWS);
	sm_table_free(&old);
	sm_refresh_properties(a);
	sm_update_commands(a);
}

/* The selected window's facts, the Windows tab's second list. */
void sm_refresh_properties(sm_app* a)
{
	sm_table* t = &a->properties;
	sm_table old = take_old_table(a, t);
	const sm_row* selected = sm_table_selected_row(&a->windows);
	if (selected != NULL)
	{
		const sm_window* w = &selected->data.window;
		char text[96];
		int length;
		add_property(t, cstr("Title"), w->title);
		add_property(t, cstr("Class"), w->class_name);
		add_property(t, cstr("PID"), sm_format_uint(&t->arena, w->pid));
		add_property(t, cstr("Thread ID"), sm_format_uint(&t->arena, w->tid));
		add_property(t, cstr("Handle"), sm_format_handle(&t->arena, w->window_id));
		add_property(t, cstr("Parent"), w->parent_id != 0 ? sm_format_handle(&t->arena, w->parent_id) : cstr("None"));
		add_property(t, cstr("Owner"), w->owner_id != 0 ? sm_format_handle(&t->arena, w->owner_id) : cstr("None"));
		length = snprintf(text, sizeof text, "%" PRId32 ", %" PRId32 ", %" PRId32 ", %" PRId32, w->bounds.left,
		                  w->bounds.top, w->bounds.right, w->bounds.bottom);
		add_property(t, cstr("Rect"), printed(&t->arena, text, length, sizeof text));
		length = snprintf(text, sizeof text, "%" PRId32 " x %" PRId32, w->bounds.right - w->bounds.left,
		                  w->bounds.bottom - w->bounds.top);
		add_property(t, cstr("Size"), printed(&t->arena, text, length, sizeof text));
		add_property(t, cstr("Style"), sm_format_hex(&t->arena, w->style));
		add_property(t, cstr("ExStyle"), sm_format_hex(&t->arena, w->extended_style));
	}
	sm_table_finish(t, none());
	sm_views_rebind_list(a, SM_ID_PROPERTIES);
	sm_table_free(&old);
}

void sm_refresh_summary(sm_app* a)
{
	sm_table* t = &a->summary_table;
	sm_table old = take_old_table(a, t);
	memset(&a->summary, 0, sizeof a->summary);
	if (sm_system_summary(a->hardware, &t->arena, &a->summary) != DD_OK)
	{
		sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("summary"), cstr("The system summary could not be read."));
	}
	for (size_t i = 0; i < a->summary.len; ++i)
	{
		add_property(t, a->summary.p[i].label, a->summary.p[i].value);
	}
	sm_table_finish(t, none());
	sm_views_rebind_list(a, SM_ID_SUMMARY);
	sm_table_free(&old);
}

static void set_lighting_status(sm_app* a, const char* text)
{
	(void)snprintf(a->lighting_status, sizeof a->lighting_status, "%s", text != NULL ? text : "");
}

dd_status sm_lighting_read(const sm_app* a, dd_arena* arena, sm_lighting_slice* out)
{
	out->p = NULL;
	out->len = 0;
	if (a->fixtures)
	{
		const size_t count = sizeof fixture_lighting / sizeof fixture_lighting[0];
		sm_lighting_device* items = (sm_lighting_device*)dd_arena_array(arena, count, sizeof *items,
		                                                                _Alignof(sm_lighting_device));
		size_t i;
		if (items == NULL)
		{
			return DD_NO_MEMORY;
		}
		for (i = 0; i < count; ++i)
		{
			items[i] = fixture_lighting[i];
			/* Reflect any live fixture edits stored in the lighting table. */
			if (a->lighting.rows.count > 0)
			{
				const sm_row* row = sm_table_find(&a->lighting, sm_identity(fixture_lighting[i].id));
				if (row != NULL)
				{
					items[i].state = row->data.lighting.state;
					items[i].status_text = dd_arena_string(arena, row->data.lighting.status_text);
				}
			}
		}
		out->p = items;
		out->len = count;
		return DD_OK;
	}
	if (!sm_lighting_supported())
	{
		return DD_OK;
	}
	return sm_lighting_snapshot(arena, out);
}

static sm_row* mutable_lighting_row(sm_table* t, uint64_t id);
static void update_lighting_row_cells(dd_arena* arena, sm_row* row);

const char* sm_lighting_apply_device(sm_app* a, sm_lighting_device* device, const sm_lighting_state* state)
{
	if (device == NULL || state == NULL)
	{
		return "No lighting device selected.";
	}
	if (a->fixtures)
	{
		/* Fixtures never touch hardware; a device the agent read afresh keeps its state in the table's row too. */
		sm_row* row = mutable_lighting_row(&a->lighting, sm_identity(device->id));
		device->state = *state;
		device->status_text = cstr("Applied (fixture)");
		if (row != NULL && &row->data.lighting != device)
		{
			row->data.lighting.state = *state;
			row->data.lighting.status_text = cstr("Applied (fixture)");
			update_lighting_row_cells(&a->lighting.arena, row);
		}
		return NULL;
	}
	return sm_lighting_apply(device, state);
}

static void load_lighting_draft(sm_app* a)
{
	const sm_row* selected = sm_table_selected_row(&a->lighting);
	if (selected != NULL)
	{
		a->lighting_draft = selected->data.lighting.state;
		a->lighting_has_draft = true;
	}
	else
	{
		a->lighting_has_draft = false;
	}
}

static void refresh_lighting(sm_app* a, const bool keep_draft)
{
	sm_table* t = &a->lighting;
	const uint64_t selected = t->selected;
	sm_table old = take_old_table(a, t);
	const dd_arena_mark mark = dd_arena_save(&a->scratch);
	sm_lighting_slice slice = {0};
	dd_status status = DD_OK;
	size_t i;
	size_t finished = 0;
	size_t failed = 0;
	size_t pending = 0;

	if (a->fixtures)
	{
		for (i = 0; i < sizeof fixture_lighting / sizeof fixture_lighting[0]; ++i)
		{
			sm_lighting_device dev = fixture_lighting[i];
			const sm_row* prior = sm_table_find(&old, sm_identity(dev.id));
			if (prior != NULL)
			{
				dev.state = prior->data.lighting.state;
				dev.status_text = prior->data.lighting.status_text;
			}
			add_lighting_device(t, &dev);
		}
	}
	else if (sm_lighting_supported())
	{
		status = sm_lighting_snapshot(&a->scratch, &slice);
		if (status == DD_OK)
		{
			for (i = 0; i < slice.len; ++i)
			{
				add_lighting_device(t, &slice.p[i]);
			}
		}
		else
		{
			sm_table_fail(t);
		}
	}

	sm_table_finish(t, none());
	if (t->selected == 0 && sm_table_shown_count(t) > 0)
	{
		(void)sm_table_select(t, sm_table_shown_row(t, 0)->id);
	}
	const sm_row* drafted = sm_table_find(&old, selected);
	const sm_row* current = sm_table_selected_row(t);
	if (!keep_draft || selected != t->selected || !a->lighting_has_draft || drafted == NULL || current == NULL ||
	    sm_lighting_draft_outdated(&drafted->data.lighting, &current->data.lighting, &a->lighting_draft))
	{
		load_lighting_draft(a);
	}
	for (i = 0; keep_draft && i < old.rows.count; ++i)
	{
		const sm_row* before = (const sm_row*)old.rows.items + i;
		if (before->data.lighting.control == SM_LIGHTING_CONNECTING)
		{
			const sm_row* after = sm_table_find(t, before->id);
			if (after != NULL && after->data.lighting.control == SM_LIGHTING_CONNECTING)
			{
				++pending;
			}
			else if (after != NULL && after->data.lighting.control == SM_LIGHTING_READY)
			{
				++finished;
			}
			else
			{
				++failed;
			}
		}
	}
	if (status != DD_OK)
	{
		set_lighting_status(a, "Could not scan Windows lighting devices.");
	}
	else if (failed != 0)
	{
		(void)snprintf(a->lighting_status, sizeof a->lighting_status,
		               "Could not apply to %zu device%s. Check the device status.", failed, failed == 1 ? "" : "s");
	}
	else if (pending != 0)
	{
		set_lighting_status(a, "Applying lighting...");
	}
	else if (finished != 0)
	{
		set_lighting_status(a, "Lighting applied.");
	}
	else if (t->rows.count == 0)
	{
		set_lighting_status(a, sm_lighting_supported() ? "No compatible RGB devices detected."
		                                               : "RGB lighting control is supported on Windows alone.");
	}
	else
	{
		(void)snprintf(a->lighting_status, sizeof a->lighting_status, "Detected %zu compatible RGB device%s.",
		               t->rows.count, t->rows.count == 1 ? "" : "s");
	}
	sm_views_rebind_list(a, SM_ID_LIGHTING_DEVICES);
	sm_views_sync_lighting(a);
	sm_table_free(&old);
	dd_arena_restore(&a->scratch, mark);
	sm_update_commands(a);
}

void sm_refresh_lighting(sm_app* a)
{
	if (!a->fixtures)
	{
		sm_lighting_rescan();
	}
	refresh_lighting(a, false);
}

void sm_select_lighting(sm_app* a, uint64_t id)
{
	if (id == a->lighting.selected)
	{
		return;
	}
	if (!sm_table_select(&a->lighting, id))
	{
		a->lighting.selected = 0;
	}
	load_lighting_draft(a);
	sm_views_sync_lighting(a);
	sm_update_commands(a);
}

void sm_lighting_set_reactive(sm_app* a, sm_reactive_source source)
{
	a->lighting_reactive = source;
	a->lighting_last_band = -1;
	switch (source)
	{
	case SM_REACTIVE_MANUAL: set_lighting_status(a, "Manual RGB control active."); break;
	case SM_REACTIVE_CPU_LOAD: set_lighting_status(a, "Telemetry sync: tracking live CPU load."); break;
	case SM_REACTIVE_GPU_LOAD: set_lighting_status(a, "Telemetry sync: tracking live GPU load."); break;
	}
	sm_views_sync_lighting(a);
}

static sm_row* mutable_lighting_row(sm_table* t, uint64_t id)
{
	size_t i;
	for (i = 0; i < t->rows.count; ++i)
	{
		sm_row* row = (sm_row*)t->rows.items + i;
		if (row->id == id)
		{
			return row;
		}
	}
	return NULL;
}

void sm_lighting_apply_selected(sm_app* a)
{
	sm_row* row = mutable_lighting_row(&a->lighting, a->lighting.selected);
	const char* err;
	if (row == NULL || !a->lighting_has_draft)
	{
		return;
	}
	err = sm_lighting_apply_device(a, &row->data.lighting, &a->lighting_draft);
	if (err != NULL)
	{
		set_lighting_status(a, err);
		report(a, err);
	}
	else
	{
		update_lighting_row_cells(&a->lighting.arena, row);
		if (row->data.lighting.control == SM_LIGHTING_CONNECTING)
		{
			set_lighting_status(a, "Applying lighting...");
		}
		else
		{
			a->lighting_draft = row->data.lighting.state;
			(void)snprintf(a->lighting_status, sizeof a->lighting_status, "Applied to %.*s.",
			               (int)row->data.lighting.name.len, (const char*)row->data.lighting.name.p);
		}
	}
	sm_views_rebind_list(a, SM_ID_LIGHTING_DEVICES);
	sm_views_sync_lighting(a);
	sm_update_commands(a);
}

void sm_lighting_sync_all(sm_app* a)
{
	sm_row* source_row = mutable_lighting_row(&a->lighting, a->lighting.selected);
	size_t i;
	size_t ok = 0;
	size_t pending = 0;
	const char* last_err = NULL;
	if (source_row == NULL || !a->lighting_has_draft)
	{
		return;
	}
	{
		const sm_lighting_device source_copy = source_row->data.lighting;
		const sm_lighting_state source_draft = a->lighting_draft;
		for (i = 0; i < a->lighting.rows.count; ++i)
		{
			sm_row* row = (sm_row*)a->lighting.rows.items + i;
			const sm_lighting_state mapped = row->id == source_row->id
			                                     ? source_draft
			                                     : sm_lighting_map_synced(&source_copy, &source_draft,
			                                                              &row->data.lighting);
			const char* err = sm_lighting_apply_device(a, &row->data.lighting, &mapped);
			if (err == NULL)
			{
				update_lighting_row_cells(&a->lighting.arena, row);
				if (row->data.lighting.control == SM_LIGHTING_CONNECTING)
				{
					++pending;
				}
				else
				{
					++ok;
					if (row->id == source_row->id)
					{
						a->lighting_draft = row->data.lighting.state;
					}
				}
			}
			else
			{
				last_err = err;
				row->data.lighting.status_text = cstr(err);
			}
		}
	}
	if (ok == a->lighting.rows.count)
	{
		(void)snprintf(a->lighting_status, sizeof a->lighting_status, "Synced lighting across all %zu devices.", ok);
	}
	else if (last_err != NULL)
	{
		(void)snprintf(a->lighting_status, sizeof a->lighting_status, "Applied to %zu; %zu pending. %s", ok, pending,
		               last_err);
	}
	else if (pending != 0)
	{
		(void)snprintf(a->lighting_status, sizeof a->lighting_status, "Applied to %zu; %zu pending.", ok, pending);
	}
	sm_views_rebind_list(a, SM_ID_LIGHTING_DEVICES);
	sm_views_sync_lighting(a);
	sm_update_commands(a);
}

void sm_lighting_turn_off(sm_app* a)
{
	sm_row* row = mutable_lighting_row(&a->lighting, a->lighting.selected);
	if (row == NULL)
	{
		return;
	}
	if (!a->lighting_has_draft)
	{
		a->lighting_draft = row->data.lighting.state;
		a->lighting_has_draft = true;
	}
	sm_lighting_state_off(&row->data.lighting, &a->lighting_draft);
	sm_lighting_apply_selected(a);
}

/* The brightness a device lights at once it leaves Off: what it had, or its full brightness where that was none. */
static void restore_brightness(sm_app* a, const sm_lighting_device* dev)
{
	const uint8_t min_on = dev->min_brightness > 1 ? dev->min_brightness : (uint8_t)1;
	if (a->lighting_draft.brightness < min_on)
	{
		a->lighting_draft.brightness = dev->max_brightness;
	}
}

void sm_lighting_set_draft_mode(sm_app* a, uint8_t mode)
{
	const sm_row* row = sm_table_selected_row(&a->lighting);
	if (row == NULL || !a->lighting_has_draft)
	{
		return;
	}
	if (sm_lighting_mode_is_off(row->data.lighting.protocol, mode))
	{
		sm_lighting_state_off(&row->data.lighting, &a->lighting_draft);
	}
	else
	{
		a->lighting_draft.mode = mode;
		restore_brightness(a, &row->data.lighting);
	}
	sm_views_sync_lighting(a);
}

void sm_lighting_pick_color(sm_app* a, sm_rgb_color color)
{
	const sm_row* row = sm_table_selected_row(&a->lighting);
	const sm_lighting_mode_info* mode;
	if (row == NULL || !a->lighting_has_draft)
	{
		return;
	}
	a->lighting_draft.color = color;
	a->lighting_draft.random_color = false;
	mode = sm_lighting_find_mode_code(row->data.lighting.protocol, a->lighting_draft.mode);
	/* A colour picked on a device that is off, or in a mode that ignores colour, would change nothing visible. */
	if (mode == NULL || !mode->uses_color)
	{
		sm_lighting_state_solid(&row->data.lighting, &a->lighting_draft);
	}
	restore_brightness(a, &row->data.lighting);
	sm_views_sync_lighting(a);
}

static bool lighting_band_waits(const sm_app* a, const uint64_t id)
{
	for (size_t i = 0; i < a->lighting_waiting_count; ++i)
	{
		if (a->lighting_waiting[i] == id)
		{
			return true;
		}
	}
	return false;
}

/* Sends the load's band to every device when it changes, and again to those that were busy then. */
static void update_reactive_lighting(sm_app* a)
{
	double load = 0.0;
	int band;
	sm_rgb_color color;
	size_t i;
	if (a->lighting_reactive == SM_REACTIVE_MANUAL || a->fixtures || a->lighting.rows.count == 0)
	{
		return;
	}
	if (a->lighting_reactive == SM_REACTIVE_GPU_LOAD)
	{
		if (!a->sample.gpu_available)
		{
			return;
		}
		load = a->sample.gpu_percent;
	}
	else
	{
		load = a->sample.cpu_percent;
	}
	band = sm_lighting_load_band(load, a->lighting_last_band);
	const bool changed = band != a->lighting_last_band;
	if (!changed && a->lighting_waiting_count == 0)
	{
		return;
	}
	a->lighting_last_band = band;
	uint64_t waiting[SM_LIGHTING_WAITING];
	size_t waiting_count = 0;
	color = sm_lighting_load_color(band);
	for (i = 0; i < a->lighting.rows.count; ++i)
	{
		sm_row* row = (sm_row*)a->lighting.rows.items + i;
		if (!changed && !lighting_band_waits(a, row->id))
		{
			continue;
		}
		sm_lighting_state next = row->data.lighting.state;
		next.color = color;
		sm_lighting_state_solid(&row->data.lighting, &next);
		if (sm_lighting_apply_device(a, &row->data.lighting, &next) == NULL)
		{
			update_lighting_row_cells(&a->lighting.arena, row);
			if (row->id == a->lighting.selected && row->data.lighting.control != SM_LIGHTING_CONNECTING)
			{
				a->lighting_draft = row->data.lighting.state;
			}
		}
		else if (row->data.lighting.busy && waiting_count < SM_LIGHTING_WAITING)
		{
			waiting[waiting_count++] = row->id;
		}
	}
	memcpy(a->lighting_waiting, waiting, waiting_count * sizeof waiting[0]);
	a->lighting_waiting_count = waiting_count;
	if (a->tab == SM_TAB_LIGHTING)
	{
		sm_views_rebind_list(a, SM_ID_LIGHTING_DEVICES);
		sm_views_sync_lighting(a);
		sm_update_commands(a);
	}
}

void sm_refresh_current(sm_app* a)
{
	switch (a->tab)
	{
	case SM_TAB_PERFORMANCE: break;
	case SM_TAB_PROCESSES: sm_refresh_processes(a); break;
	case SM_TAB_NETWORK: sm_refresh_network(a); break;
	case SM_TAB_WINDOWS: sm_refresh_windows(a); break;
	case SM_TAB_LIGHTING: sm_refresh_lighting(a); break;
	case SM_TAB_ABOUT: sm_refresh_summary(a); break;
	}
}

void sm_select_process(sm_app* a, uint64_t id)
{
	if (id == a->processes.selected)
	{
		return;
	}
	if (!sm_table_select(&a->processes, id))
	{
		a->processes.selected = 0;
	}
	sm_refresh_modules(a);
	sm_update_commands(a);
}

void sm_select_window(sm_app* a, uint64_t id)
{
	if (id == a->windows.selected)
	{
		return;
	}
	if (!sm_table_select(&a->windows, id))
	{
		a->windows.selected = 0;
	}
	sm_refresh_properties(a);
	sm_update_commands(a);
}

bool sm_shows_windows(const sm_app* a)
{
	return sm_lists_windows() || a->fixtures;
}

bool sm_shows_lighting(const sm_app* a)
{
	return sm_lighting_supported() || a->fixtures;
}

/* Shows tab, its list taken afresh; listed says the caller has just taken it, and the moment it was sampled is kept, so
   the next refresh measures its rates from there. */
static void show_tab(sm_app* a, sm_tab tab, bool listed)
{
	if (a->tab == SM_TAB_PROCESSES)
	{
		sm_process_sampling_stop();
	}
	if (!listed || tab != SM_TAB_PROCESSES)
	{
		a->process_sample_ns = 0;
	}
	a->tab = tab;
	sm_views_show_tab(a);
	if (!listed)
	{
		sm_refresh_current(a);
	}
	sm_update_commands(a);
}

void sm_switch_tab(sm_app* a, sm_tab tab)
{
	if (tab == a->tab || (tab == SM_TAB_WINDOWS && !sm_shows_windows(a)) ||
	    (tab == SM_TAB_LIGHTING && !sm_shows_lighting(a)))
	{
		return;
	}
	show_tab(a, tab, false);
}

/* ---- The performance sample ---------------------------------------------------------------------------------------- */

/* Whether the user is in the middle of a click or a drag in table: rebinding its rows would cancel it. */
static bool table_busy(const ui_table_state* table)
{
	return table->resizing != 0 || table->items.scroll.dragging != 0 || table->items.pressed_on != 0 ||
	       table->items.pressed != 0 || table->items.drag != UI_DRAG_NONE;
}

static double clamp_percent(double value)
{
	return value < 0.0 ? 0.0 : value > 100.0 ? 100.0 : value;
}

void sm_take_sample(sm_app* a)
{
	sm_sample s;
	double values[SM_CHARTS];
	uint32_t slot;
	uint32_t c;
	memset(&s, 0, sizeof s);
	if (a->monitor)
	{
		sm_monitor_sample(&s);
	}
	a->sample = s;
	if (s.network_bytes_per_second > a->network_peak)
	{
		a->network_peak = s.network_bytes_per_second * 1.2;
	}
	values[SM_CHART_CPU] = clamp_percent(s.cpu_percent);
	values[SM_CHART_MEMORY] = clamp_percent((double)s.memory_load);
	values[SM_CHART_DISK] = clamp_percent(s.disk_percent);
	values[SM_CHART_NETWORK] = clamp_percent(s.network_bytes_per_second / a->network_peak * 100.0);
	values[SM_CHART_GPU] = s.gpu_available ? clamp_percent(s.gpu_percent) : 0.0;
	values[SM_CHART_GPU_TEMP] = s.gpu_temperature_c;
	slot = a->history_count < SM_HISTORY ? a->history_count : a->history_first;
	a->samples += 1;
	for (c = 0; c < SM_CHARTS; ++c)
	{
		a->history[c][slot].key = a->samples;
		a->history[c][slot].value = values[c];
	}
	if (a->history_count < SM_HISTORY)
	{
		a->history_count += 1;
	}
	else
	{
		a->history_first = (a->history_first + 1) % SM_HISTORY;
	}
	if (a->tab == SM_TAB_PERFORMANCE)
	{
		sm_views_sampled(a);
	}
	else if (a->tab == SM_TAB_NETWORK && a->dns.enabled && !table_busy(&a->main_view.network) && poll_names(a, false))
	{
		sm_table_finish(&a->network, sm_filter_of(a, SM_TAB_NETWORK));
		if (sm_filter_of(a, SM_TAB_NETWORK).len != 0)
		{
			open_above_matches(a, &a->network);
		}
		sm_views_rebind(a, SM_TAB_NETWORK);
		sm_update_commands(a);
	}
	else if (a->tab == SM_TAB_PROCESSES)
	{
		/* Rebinding the rows would cancel an in-progress click or drag. */
		if (!table_busy(&a->main_view.processes))
		{
			refresh_processes(a, false);
		}
	}
	const bool lighting_visible = a->views_open && a->tab == SM_TAB_LIGHTING;
	if (!a->fixtures && (!lighting_visible || !table_busy(&a->main_view.lighting_devices)) && sm_lighting_poll() &&
	    lighting_visible)
	{
		refresh_lighting(a, true);
	}
	update_reactive_lighting(a);
}

double sm_chart_last(const sm_app* a, sm_chart chart)
{
	uint32_t last;
	if (a->history_count == 0)
	{
		return 0.0;
	}
	last = a->history_count < SM_HISTORY ? a->history_count - 1 : (a->history_first + SM_HISTORY - 1) % SM_HISTORY;
	return a->history[chart][last].value;
}

dd_string sm_chart_value(const sm_app* a, sm_chart chart, bool whole_percent, dd_arena* arena)
{
	char text[32];
	switch (chart)
	{
	case SM_CHART_NETWORK: return sm_format_rate(arena, a->sample.network_bytes_per_second);
	case SM_CHART_GPU_TEMP:
	{
		const double temperature = a->sample.gpu_temperature_c;
		if (temperature == 0.0)
		{
			return sm_text(arena, "n/a");
		}
		const int n = snprintf(text, sizeof text,
		                       "%.*f\xC2\xB0"
		                       "C",
		                       whole_percent ? 0 : 1, temperature);
		return printed(arena, text, n, sizeof text);
	}
	case SM_CHART_GPU:
		if (!a->sample.gpu_available)
		{
			return sm_text(arena, "n/a");
		}
		break;
	case SM_CHART_CPU:
	case SM_CHART_MEMORY:
	case SM_CHART_DISK: break;
	}
	const double percent = sm_chart_last(a, chart);
	const int length = whole_percent ? snprintf(text, sizeof text, "%.0f%%", round(percent))
	                                 : snprintf(text, sizeof text, "%.1f%%", percent);
	return printed(arena, text, length, sizeof text);
}

dd_string sm_chart_detail(const sm_app* a, sm_chart chart, dd_arena* arena)
{
	char text[SM_TEXT_BYTES];
	const sm_hardware* hw = a->hardware;
	const sm_sample* s = &a->sample;
	int n = 0;
	switch (chart)
	{
	case SM_CHART_CPU:
	{
		const double ghz = hw != NULL ? (double)hw->cpu_mhz / 1000.0 : 0.0;
		const uint32_t cores = hw != NULL ? hw->logical_cores : 0;
		if (hw != NULL && hw->cpu_name.len != 0)
		{
			n = snprintf(text, sizeof text, "%.*s  (%" PRIu32 " cores @ %.2f GHz)", (int)hw->cpu_name.len,
			             (const char*)hw->cpu_name.p, cores, ghz);
		}
		else
		{
			n = snprintf(text, sizeof text, "%" PRIu32 " logical cores @ %.2f GHz", cores, ghz);
		}
		break;
	}
	case SM_CHART_MEMORY:
	{
		const uint64_t used = s->memory_total_bytes > s->memory_available_bytes
		                          ? s->memory_total_bytes - s->memory_available_bytes
		                          : 0;
		const dd_string u = sm_format_bytes(arena, used);
		const dd_string t = sm_format_bytes(arena, s->memory_total_bytes);
		const dd_string f = sm_format_bytes(arena, s->memory_available_bytes);
		n = snprintf(text, sizeof text, "Used %.*s / %.*s  (Available %.*s)", (int)u.len, (const char*)u.p, (int)t.len,
		             (const char*)t.p, (int)f.len, (const char*)f.p);
		break;
	}
	case SM_CHART_DISK:
	{
		const uint8_t drive = hw != NULL ? hw->system_drive : (uint8_t)'/';
		const uint64_t used = s->disk_total_bytes > s->disk_free_bytes ? s->disk_total_bytes - s->disk_free_bytes : 0;
		const dd_string u = sm_format_bytes(arena, used);
		const dd_string t = sm_format_bytes(arena, s->disk_total_bytes);
		const dd_string f = sm_format_bytes(arena, s->disk_free_bytes);
		char where[4];
		if (drive == (uint8_t)'/' || drive == 0)
		{
			where[0] = '/';
			where[1] = 0;
		}
		else
		{
			where[0] = (char)drive;
			where[1] = ':';
			where[2] = 0;
		}
		n = snprintf(text, sizeof text, "%s  Used %.*s / %.*s  (Free %.*s)", where, (int)u.len, (const char*)u.p,
		             (int)t.len, (const char*)t.p, (int)f.len, (const char*)f.p);
		break;
	}
	case SM_CHART_NETWORK:
	{
		const dd_string peak = sm_format_rate(arena, a->network_peak);
		n = snprintf(text, sizeof text, "Scale %.*s (peak seen)", (int)peak.len, (const char*)peak.p);
		break;
	}
	case SM_CHART_GPU:
		if (!s->gpu_available)
		{
			return sm_text(arena, "GPU counters unavailable");
		}
		if (hw != NULL && hw->gpu_name.len != 0)
		{
			return dd_arena_string(arena, hw->gpu_name);
		}
		return sm_text(arena, "Busiest engine");
	case SM_CHART_GPU_TEMP:
		return sm_text(arena, s->gpu_temperature_c > 0.0 ? "Hottest GPU" : "GPU temperature unavailable");
	}
	return printed(arena, text, n, sizeof text);
}

/* ---- Text for the clipboard and the title -------------------------------------------------------------------------- */

dd_string sm_row_text(const sm_row* row, dd_arena* arena)
{
	size_t len = 0;
	size_t i;
	uint8_t* p;
	for (i = 0; i < row->cell_count; ++i)
	{
		len += row->cells[i].len + (i != 0 ? 1 : 0);
	}
	p = (uint8_t*)dd_arena_alloc(arena, len + 1, 1);
	if (p == NULL)
	{
		return none();
	}
	len = 0;
	for (i = 0; i < row->cell_count; ++i)
	{
		if (i != 0)
		{
			p[len++] = '\t';
		}
		if (row->cells[i].len != 0)
		{
			memcpy(p + len, row->cells[i].p, row->cells[i].len);
		}
		len += row->cells[i].len;
	}
	p[len] = 0;
	return dd_string_make(p, len);
}

dd_string sm_about_text(const sm_app* a, dd_arena* arena)
{
	static const char head[] = "SysMate - System Information\r\n================================\r\n";
	size_t len = sizeof head - 1;
	size_t i;
	uint8_t* p;
	for (i = 0; i < a->summary.len; ++i)
	{
		len += a->summary.p[i].label.len + 2 + a->summary.p[i].value.len + 2;
	}
	p = (uint8_t*)dd_arena_alloc(arena, len + 1, 1);
	if (p == NULL)
	{
		return none();
	}
	memcpy(p, head, sizeof head - 1);
	len = sizeof head - 1;
	for (i = 0; i < a->summary.len; ++i)
	{
		const dd_string label = a->summary.p[i].label;
		const dd_string value = a->summary.p[i].value;
		if (label.len != 0)
		{
			memcpy(p + len, label.p, label.len);
		}
		len += label.len;
		p[len++] = ':';
		p[len++] = ' ';
		if (value.len != 0)
		{
			memcpy(p + len, value.p, value.len);
		}
		len += value.len;
		p[len++] = '\r';
		p[len++] = '\n';
	}
	p[len] = 0;
	return dd_string_make(p, len);
}

dd_string sm_title(const sm_app* a, dd_arena* arena)
{
	char text[256];
	size_t i;
	for (i = 0; i < a->summary.len; ++i)
	{
		const dd_string value = a->summary.p[i].value;
		if (dd_string_eq(a->summary.p[i].label, cstr("Computer Name")) && value.len != 0)
		{
			const int length = snprintf(text, sizeof text, "SysMate - %.*s", (int)value.len, (const char*)value.p);
			return printed(arena, text, length, sizeof text);
		}
	}
	return sm_text(arena, "SysMate");
}

static void report(sm_app* a, const char* message)
{
	if (message != NULL)
	{
		sm_views_message(a, cstr("SysMate"), cstr(message));
	}
}

static void copy_text(sm_app* a, dd_string text)
{
	pf_clip_data clip;
	memset(&clip, 0, sizeof clip);
	clip.text = text;
	if (pf_clipboard_set(&clip) != DD_OK)
	{
		report(a, "The clipboard is unavailable.");
	}
}

/* ---- The row actions ----------------------------------------------------------------------------------------------- */

static sm_table* table_of_control(sm_app* a, uint32_t control)
{
	switch (control)
	{
	case SM_ID_PROCESSES: return &a->processes;
	case SM_ID_MODULES: return &a->modules;
	case SM_ID_NETWORK: return &a->network;
	case SM_ID_WINDOWS: return &a->windows;
	case SM_ID_PROPERTIES: return &a->properties;
	case SM_ID_LIGHTING_DEVICES: return &a->lighting;
	default: return NULL;
	}
}

/* The list a command acts on: the one its row menu was opened for, the one it came from, the one the keyboard was on
   last where that is on the tab shown, or the tab's first. */
static sm_table* command_table(sm_app* a, uint64_t item, uint32_t control)
{
	const sm_main_view* v = &a->main_view;
	sm_table* t = table_of_control(a, control);
	if (t == NULL && item != 0 && item == v->menu_item)
	{
		t = table_of_control(a, v->menu_control);
	}
	if (t == NULL)
	{
		sm_table* last = table_of_control(a, v->last_list);
		const bool on_tab = (a->tab == SM_TAB_PROCESSES && (last == &a->processes || last == &a->modules)) ||
		                    (a->tab == SM_TAB_NETWORK && last == &a->network) ||
		                    (a->tab == SM_TAB_WINDOWS && (last == &a->windows || last == &a->properties)) ||
		                    (a->tab == SM_TAB_LIGHTING && last == &a->lighting);
		t = on_tab ? last : sm_tab_table(a, a->tab);
	}
	return t;
}

static const sm_row* command_row(sm_app* a, uint64_t item, uint32_t control)
{
	sm_table* t = command_table(a, item, control);
	const sm_row* row;
	if (t == NULL)
	{
		return NULL;
	}
	row = item != 0 ? sm_table_find(t, item) : NULL;
	return row != NULL ? row : sm_table_selected_row(t);
}

/* What Show, Kill and Close act on: a row of the right kind, or null. */
static const sm_row* row_of(sm_app* a, uint64_t item, uint32_t control, sm_kind kind)
{
	const sm_row* row = command_row(a, item, control);
	if (row != NULL && row->kind == (uint32_t)kind)
	{
		return row;
	}
	switch (kind)
	{
	case SM_KIND_PROCESS: return sm_table_selected_row(&a->processes);
	case SM_KIND_WINDOW: return sm_table_selected_row(&a->windows);
	case SM_KIND_NONE:
	case SM_KIND_MODULE:
	case SM_KIND_CONNECTION:
	case SM_KIND_OWNER:
	case SM_KIND_PROPERTY:
	case SM_KIND_LIGHTING: break;
	}
	return NULL;
}

static const sm_row* show_target(sm_app* a, uint64_t item, uint32_t control)
{
	const sm_row* row = command_row(a, item, control);
	if (row != NULL && (row->kind == (uint32_t)SM_KIND_PROCESS || row->kind == (uint32_t)SM_KIND_MODULE ||
	                    row->kind == (uint32_t)SM_KIND_WINDOW))
	{
		return row;
	}
	switch (a->tab)
	{
	case SM_TAB_PROCESSES: return sm_table_selected_row(&a->processes);
	case SM_TAB_WINDOWS: return sm_table_selected_row(&a->windows);
	case SM_TAB_PERFORMANCE:
	case SM_TAB_NETWORK:
	case SM_TAB_LIGHTING:
	case SM_TAB_ABOUT: break;
	}
	return NULL;
}

static void show_row(sm_app* a, const sm_row* row)
{
	switch ((sm_kind)row->kind)
	{
	case SM_KIND_PROCESS: report(a, sm_show_process(&row->data.process)); break;
	case SM_KIND_MODULE: report(a, sm_show_module(&row->data.module)); break;
	case SM_KIND_WINDOW: report(a, sm_show_window_process(&row->data.window, a->alloc)); break;
	case SM_KIND_NONE:
	case SM_KIND_CONNECTION:
	case SM_KIND_OWNER:
	case SM_KIND_PROPERTY:
	case SM_KIND_LIGHTING: break;
	}
}

/* ---- The links between the tabs ------------------------------------------------------------------------------------ */

/* Whether a link to pid lands on row: the process, or a top-level window of it. The first child window of it met is
   kept in *fallback, for a process with no top-level window listed. */
static bool link_lands(const sm_row* row, sm_kind kind, uint32_t pid, uint64_t* fallback)
{
	if (row == NULL || row->kind != (uint32_t)kind)
	{
		return false;
	}
	if (kind == SM_KIND_PROCESS)
	{
		return row->data.process.pid == pid;
	}
	if (row->data.window.pid != pid)
	{
		return false;
	}
	if (row->data.window.parent_id == 0)
	{
		return true;
	}
	if (*fallback == 0)
	{
		*fallback = row->id;
	}
	return false;
}

/* The row of t a link to pid lands on, 0 where none: a row the filter shows before one it hides, which leaves *shown
   false, and a top-level window before a child. */
static uint64_t link_target(const sm_table* t, sm_kind kind, uint32_t pid, bool* shown)
{
	uint64_t fallback = 0;
	size_t i;
	*shown = true;
	for (i = 0; i < sm_table_shown_count(t); ++i)
	{
		const sm_row* row = sm_table_shown_row(t, i);
		if (link_lands(row, kind, pid, &fallback))
		{
			return row->id;
		}
	}
	if (fallback != 0)
	{
		return fallback;
	}
	*shown = false;
	for (i = 0; i < t->rows.count; ++i)
	{
		const sm_row* row = (const sm_row*)t->rows.items + i;
		if (link_lands(row, kind, pid, &fallback))
		{
			return row->id;
		}
	}
	return fallback;
}

/* Lands on row id of tab's list - Processes or Windows - which is listed: its filter cleared where it hides the row
   (shown false), the tab shown, and the row selected, made the keyboard's cursor and scrolled to. */
static void land(sm_app* a, sm_tab tab, uint64_t id, bool shown)
{
	const bool windows = tab == SM_TAB_WINDOWS;
	if (!shown)
	{
		sm_views_clear_filter(a, tab);
	}
	show_tab(a, tab, true);
	if (windows)
	{
		sm_select_window(a, id);
	}
	else
	{
		sm_select_process(a, id);
	}
	sm_views_reveal(a, windows ? SM_ID_WINDOWS : SM_ID_PROCESSES);
}

/* Follows a link to the row of tab - Processes or Windows - for pid, which comes by value: the listing taken here frees
   the rows the caller read it from. The list is taken afresh, and the row landed on. Where the list has none, says none
   and leaves the tab shown, and the sampling that runs only while Processes is shown, as they were. */
static void go_to(sm_app* a, sm_tab tab, uint32_t pid, const char* none)
{
	const bool windows = tab == SM_TAB_WINDOWS;
	sm_table* t = windows ? &a->windows : &a->processes;
	bool shown;
	uint64_t id;
	if (windows)
	{
		sm_refresh_windows(a);
	}
	else
	{
		sm_refresh_processes(a);
	}
	id = link_target(t, windows ? SM_KIND_WINDOW : SM_KIND_PROCESS, pid, &shown);
	if (id == 0)
	{
		if (!windows)
		{
			sm_process_sampling_stop();
			a->process_sample_ns = 0;
		}
		report(a, none);
		return;
	}
	land(a, tab, id, shown);
}

void sm_pick_window(sm_app* a, uint64_t id)
{
	bool shown = false;
	size_t i;
	if (id == 0 || !sm_shows_windows(a))
	{
		return;
	}
	sm_refresh_windows(a);
	if (sm_table_find(&a->windows, id) == NULL)
	{
		report(a, "The window is not in the list. It may have closed or hidden itself.");
		return;
	}
	for (i = 0; i < sm_table_shown_count(&a->windows) && !shown; ++i)
	{
		shown = sm_table_shown_row(&a->windows, i)->id == id;
	}
	land(a, SM_TAB_WINDOWS, id, shown);
}

/* Copies text into the question's slot, cut to fit at a whole character; a cut is flagged so the question says so. */
static dd_string keep(sm_question* q, uint32_t slot, dd_string text)
{
	size_t n = text.len < sizeof q->text[slot] ? text.len : sizeof q->text[slot];
	if (n < text.len)
	{
		q->cut |= UINT32_C(1) << slot;
		while (n != 0 && (text.p[n] & 0xC0) == 0x80)
		{
			--n;
		}
	}
	if (n != 0)
	{
		memcpy(q->text[slot], text.p, n);
	}
	return dd_string_make(q->text[slot], n);
}

static const char* cut_mark(const sm_question* q, uint32_t slot)
{
	return (q->cut & (UINT32_C(1) << slot)) != 0 ? "..." : "";
}

static void ask_kill(sm_app* a, const sm_row* row)
{
	sm_question* q = &a->question;
	char text[SM_DIALOG_BYTES];
	int n;
	if (a->dialog_open)
	{
		return;
	}
	memset(q, 0, sizeof *q);
	q->ask = (uint32_t)SM_ASK_KILL;
	q->process.pid = row->data.process.pid;
	q->process.created = row->data.process.created;
	q->process.name = keep(q, 0, row->data.process.name);
	q->process.path = keep(q, 1, row->data.process.path);
	n = snprintf(text, sizeof text, "Terminate %.*s%s (PID %" PRIu32 ")?\n\nUnsaved work in this process will be lost.",
	             (int)q->process.name.len, (const char*)q->process.name.p, cut_mark(q, 0), q->process.pid);
	sm_views_ask(a, cstr("Kill Process"), dd_string_make((const uint8_t*)text, n > 0 ? (size_t)n : 0));
}

static void ask_close(sm_app* a, const sm_row* row)
{
	sm_question* q = &a->question;
	char text[SM_DIALOG_BYTES];
	dd_string name;
	bool titled;
	int n;
	if (a->dialog_open)
	{
		return;
	}
	memset(q, 0, sizeof *q);
	q->ask = (uint32_t)SM_ASK_CLOSE;
	q->window = row->data.window;
	q->window.title = keep(q, 0, row->data.window.title);
	q->window.class_name = keep(q, 1, row->data.window.class_name);
	titled = q->window.title.len != 0;
	name = titled ? q->window.title : q->window.class_name;
	n = snprintf(text, sizeof text, "Close \"%.*s%s\"?", (int)name.len, (const char*)name.p,
	             cut_mark(q, titled ? 0 : 1));
	sm_views_ask(a, cstr("Close Window"), dd_string_make((const uint8_t*)text, n > 0 ? (size_t)n : 0));
}

/* OK was pressed on a question, and the question has closed. */
void sm_answered(sm_app* a)
{
	const sm_ask ask = (sm_ask)a->question.ask;
	a->question.ask = (uint32_t)SM_ASK_NONE;
	switch (ask)
	{
	case SM_ASK_NONE: break;
	case SM_ASK_KILL:
	{
		const char* failed = sm_terminate_process(&a->question.process, a->alloc);
		sm_refresh_processes(a);
		report(a, failed);
		break;
	}
	case SM_ASK_CLOSE:
	{
		const char* failed = sm_close_window(&a->question.window, a->alloc);
		report(a, failed);
		sm_refresh_windows(a);
		break;
	}
	}
}

/* The tab step tabs on from the one shown, round the strip, past tabs that are not there. */
static sm_tab tab_after(const sm_app* a, uint32_t step)
{
	uint32_t tab = (uint32_t)a->tab;
	do
	{
		tab = (tab + step) % SM_TAB_COUNT;
	} while ((tab == SM_TAB_WINDOWS && !sm_shows_windows(a)) || (tab == SM_TAB_LIGHTING && !sm_shows_lighting(a)));
	return (sm_tab)tab;
}

bool sm_run_command(sm_app* a, uint32_t id, uint64_t item, uint32_t control)
{
	const dd_arena_mark mark = dd_arena_save(&a->scratch);
	bool ran = true;
	switch (id)
	{
	case SM_CMD_REFRESH: sm_refresh_current(a); break;
	case SM_CMD_EXIT: (void)pf_window_close(SM_WINDOW); break;
	case SM_CMD_VIEW_PERFORMANCE: sm_switch_tab(a, SM_TAB_PERFORMANCE); break;
	case SM_CMD_VIEW_PROCESSES: sm_switch_tab(a, SM_TAB_PROCESSES); break;
	case SM_CMD_VIEW_NETWORK: sm_switch_tab(a, SM_TAB_NETWORK); break;
	case SM_CMD_VIEW_WINDOWS:
		ran = sm_shows_windows(a);
		sm_switch_tab(a, SM_TAB_WINDOWS);
		break;
	case SM_CMD_VIEW_LIGHTING:
		ran = sm_shows_lighting(a);
		sm_switch_tab(a, SM_TAB_LIGHTING);
		break;
	case SM_CMD_VIEW_ABOUT: sm_switch_tab(a, SM_TAB_ABOUT); break;
	case SM_CMD_NEXT_TAB: sm_switch_tab(a, tab_after(a, 1)); break;
	case SM_CMD_PREVIOUS_TAB: sm_switch_tab(a, tab_after(a, SM_TAB_COUNT - 1)); break;
	case SM_CMD_FOCUS_FILTER: sm_views_focus_filter(a); break;
	case SM_CMD_SUPPORT: report(a, sm_open_url("https://github.com/ZacWalk/sys-mate/issues")); break;
	case SM_CMD_REPORT_ISSUE: report(a, sm_open_url("https://github.com/ZacWalk/sys-mate/issues/new")); break;
	case SM_CMD_AUTHOR: report(a, sm_open_url("https://zacwalk.com/")); break;
	case SM_CMD_COPY_ROW:
	{
		const sm_row* row = command_row(a, item, control);
		if (row != NULL)
		{
			copy_text(a, sm_row_text(row, &a->scratch));
		}
		break;
	}
	case SM_CMD_SHOW:
	{
		const sm_row* row = show_target(a, item, control);
		if (row != NULL)
		{
			show_row(a, row);
		}
		break;
	}
	case SM_CMD_KILL:
	{
		const sm_row* row = row_of(a, item, control, SM_KIND_PROCESS);
		if (row != NULL)
		{
			ask_kill(a, row);
		}
		break;
	}
	case SM_CMD_CLOSE_WINDOW:
	{
		if (!sm_can_close_windows())
		{
			ran = false;
			break;
		}
		const sm_row* row = row_of(a, item, control, SM_KIND_WINDOW);
		if (row != NULL && row->data.window.parent_id != 0)
		{
			/* A child window closes with its top-level window, never alone. */
			ran = false;
			break;
		}
		if (row != NULL)
		{
			ask_close(a, row);
		}
		break;
	}
	case SM_CMD_COPY_ABOUT: copy_text(a, sm_about_text(a, &a->scratch)); break;
	case SM_CMD_GO_TO_WINDOW:
	{
		const sm_row* row = row_of(a, item, control, SM_KIND_PROCESS);
		ran = a->tab == SM_TAB_PROCESSES && sm_shows_windows(a);
		if (ran && row != NULL)
		{
			go_to(a, SM_TAB_WINDOWS, row->data.process.pid, "This process has no visible window.");
		}
		break;
	}
	case SM_CMD_GO_TO_PROCESS:
	{
		const sm_row* row = row_of(a, item, control, SM_KIND_WINDOW);
		ran = a->tab == SM_TAB_WINDOWS;
		if (ran && row != NULL)
		{
			go_to(a, SM_TAB_PROCESSES, row->data.window.pid, "The window's process is no longer listed.");
		}
		break;
	}
	case SM_CMD_LIGHTING_APPLY:
		ran = a->tab == SM_TAB_LIGHTING && sm_shows_lighting(a);
		if (ran)
		{
			sm_lighting_apply_selected(a);
		}
		break;
	case SM_CMD_LIGHTING_SYNC_ALL:
		ran = a->tab == SM_TAB_LIGHTING && sm_shows_lighting(a);
		if (ran)
		{
			sm_lighting_sync_all(a);
		}
		break;
	case SM_CMD_LIGHTING_OFF:
		ran = a->tab == SM_TAB_LIGHTING && sm_shows_lighting(a);
		if (ran)
		{
			sm_lighting_turn_off(a);
		}
		break;
	default: ran = false; break;
	}
	a->main_view.menu_item = 0;
	a->main_view.menu_control = 0;
	dd_arena_restore(&a->scratch, mark);
	return ran;
}

static void set_disabled(sm_app* a, uint32_t id, bool disabled)
{
	uint8_t* state = &a->command_states[id - 1];
	*state = disabled ? (uint8_t)(*state | UI_COMMAND_DISABLED) : (uint8_t)(*state & ~UI_COMMAND_DISABLED);
}

void sm_update_commands(sm_app* a)
{
	ui_window* w = pf_window_ui(SM_WINDOW);
	const sm_table* t = sm_tab_table(a, a->tab);
	const bool process = sm_table_selected_row(&a->processes) != NULL;
	const bool module = sm_table_selected_row(&a->modules) != NULL;
	const sm_row* window_row = sm_table_selected_row(&a->windows);
	const bool window = window_row != NULL;
	const bool top_window = window && window_row->data.window.parent_id == 0;
	const bool on_processes = a->tab == SM_TAB_PROCESSES;
	const bool on_windows = a->tab == SM_TAB_WINDOWS;
	const bool on_lighting = a->tab == SM_TAB_LIGHTING;
	const sm_row* lighting = sm_table_selected_row(&a->lighting);
	const bool lighting_selected = lighting != NULL && lighting->data.lighting.control != SM_LIGHTING_CONNECTING;
	set_disabled(a, SM_CMD_COPY_ROW,
	             t == NULL ||
	                 (sm_table_selected_row(t) == NULL && !module && sm_table_selected_row(&a->properties) == NULL));
	set_disabled(a, SM_CMD_SHOW, !((on_processes && (process || module)) || (on_windows && window)));
	set_disabled(a, SM_CMD_KILL, !(on_processes && process));
	set_disabled(a, SM_CMD_CLOSE_WINDOW, !(on_windows && top_window && sm_can_close_windows()));
	set_disabled(a, SM_CMD_GO_TO_WINDOW, !(on_processes && process && sm_shows_windows(a)));
	set_disabled(a, SM_CMD_GO_TO_PROCESS, !(on_windows && window));
	set_disabled(a, SM_CMD_LIGHTING_APPLY, !(on_lighting && lighting_selected && sm_shows_lighting(a)));
	set_disabled(a, SM_CMD_LIGHTING_SYNC_ALL,
	             !(on_lighting && lighting_selected && a->lighting.rows.count >= 2 && sm_shows_lighting(a)));
	set_disabled(a, SM_CMD_LIGHTING_OFF, !(on_lighting && lighting_selected && sm_shows_lighting(a)));
	if (w != NULL)
	{
		ui_commands_changed(w);
	}
}

/* ---- The tables ---------------------------------------------------------------------------------------------------- */

/* The name names the command to an agent's command_run, whatever its text says: its menu's path, file_refresh. Show's
   text is the file browser's name, written at the start. Refresh, the view and tab commands and Focus Filter change what
   the user sees and so need write; the links from a process to its windows, and back, only move the view, so they have
   no tier of their own. */
static const ui_command command_table_init[SM_COMMANDS] = {
	{.id = SM_CMD_REFRESH,
     .text = DD_STR("&Refresh"),
     .name = DD_STR("file_refresh"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_KEY_F1 + 4, UI_MOD_CTRL | 'R'}},
	/* Exit would end an agent's session, so it is the watching user's alone. */
	{.id = SM_CMD_EXIT,
     .text = DD_STR("E&xit"),
     .name = DD_STR("file_exit"),
     .tier = UI_AGENT_TIER_REFUSED,
     .role = UI_COMMAND_ROLE_QUIT},
	{.id = SM_CMD_VIEW_PERFORMANCE,
     .text = DD_STR("Performance"),
     .name = DD_STR("view_performance"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | '1'}},
	{.id = SM_CMD_VIEW_PROCESSES,
     .text = DD_STR("Processes"),
     .name = DD_STR("view_processes"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | '2'}},
	{.id = SM_CMD_VIEW_NETWORK,
     .text = DD_STR("Network"),
     .name = DD_STR("view_network"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | '3'}},
	{.id = SM_CMD_VIEW_WINDOWS,
     .text = DD_STR("Windows"),
     .name = DD_STR("view_windows"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | '4'}},
	{.id = SM_CMD_VIEW_LIGHTING,
     .text = DD_STR("Lighting"),
     .name = DD_STR("view_lighting"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | '5'}},
	{.id = SM_CMD_VIEW_ABOUT,
     .text = DD_STR("About"),
     .name = DD_STR("view_about"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | '6'}},
	{.id = SM_CMD_NEXT_TAB,
     .text = DD_STR("Next Tab"),
     .name = DD_STR("view_next_tab"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | UI_KEY_TAB, UI_MOD_CTRL | UI_KEY_PAGE_DOWN}},
	{.id = SM_CMD_PREVIOUS_TAB,
     .text = DD_STR("Previous Tab"),
     .name = DD_STR("view_previous_tab"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | UI_MOD_SHIFT | UI_KEY_TAB, UI_MOD_CTRL | UI_KEY_PAGE_UP}},
	{.id = SM_CMD_FOCUS_FILTER,
     .text = DD_STR("Focus Filter"),
     .name = DD_STR("view_focus_filter"),
     .tier = UI_AGENT_TIER_WRITE,
     .keys = {UI_MOD_CTRL | 'F'}},
	{.id = SM_CMD_REPORT_ISSUE,
     .text = DD_STR("Report an Issue"),
     .name = DD_STR("help_report_an_issue"),
     .tier = UI_AGENT_TIER_LAUNCH},
	{.id = SM_CMD_COPY_ROW, .text = DD_STR("&Copy"), .name = DD_STR("row_copy"), .tier = UI_AGENT_TIER_WRITE},
	{.id = SM_CMD_SHOW, .text = DD_STR("Show"), .name = DD_STR("row_show"), .tier = UI_AGENT_TIER_LAUNCH},
	{.id = SM_CMD_KILL, .text = DD_STR("Kill Process"), .name = DD_STR("process_kill"), .tier = UI_AGENT_TIER_WRITE},
	{.id = SM_CMD_CLOSE_WINDOW,
     .text = DD_STR("Close Window"),
     .name = DD_STR("window_close"),
     .tier = UI_AGENT_TIER_WRITE},
	{.id = SM_CMD_COPY_ABOUT,
     .text = DD_STR("Copy to Clipboard"),
     .name = DD_STR("about_copy"),
     .tier = UI_AGENT_TIER_WRITE},
	{.id = SM_CMD_GO_TO_WINDOW, .text = DD_STR("Go to Window"), .name = DD_STR("process_go_to_window")},
	{.id = SM_CMD_GO_TO_PROCESS, .text = DD_STR("Go to Process"), .name = DD_STR("window_go_to_process")},
	{.id = SM_CMD_LIGHTING_APPLY,
     .text = DD_STR("Apply Lighting"),
     .name = DD_STR("lighting_apply"),
     .tier = UI_AGENT_TIER_WRITE},
	{.id = SM_CMD_LIGHTING_SYNC_ALL,
     .text = DD_STR("Sync All Devices"),
     .name = DD_STR("lighting_sync_all"),
     .tier = UI_AGENT_TIER_WRITE},
	{.id = SM_CMD_LIGHTING_OFF,
     .text = DD_STR("Turn Off"),
     .name = DD_STR("lighting_off"),
     .tier = UI_AGENT_TIER_WRITE},
	{.id = SM_CMD_SUPPORT, .text = DD_STR("Support"), .name = DD_STR("help_support"), .tier = UI_AGENT_TIER_LAUNCH},
	{.id = SM_CMD_AUTHOR, .text = DD_STR("Zac Walker"), .name = DD_STR("help_author"), .tier = UI_AGENT_TIER_LAUNCH},
};

static const ui_menu_entry main_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_REFRESH},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_VIEW_PERFORMANCE},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_VIEW_PROCESSES},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_VIEW_NETWORK},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_VIEW_WINDOWS},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_VIEW_LIGHTING},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_VIEW_ABOUT},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_NEXT_TAB},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_PREVIOUS_TAB},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_FOCUS_FILTER},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_REPORT_ISSUE},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_EXIT},
};

/* A list's row menu: Copy, then a rule and the row's actions. */
static const ui_menu_entry process_row_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_COPY_ROW}, {.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_SHOW},     {.kind = UI_MENU_COMMAND, .command = SM_CMD_GO_TO_WINDOW},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_KILL},
};

static const ui_menu_entry module_row_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_COPY_ROW},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_SHOW},
};

static const ui_menu_entry window_row_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_COPY_ROW},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_SHOW},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_GO_TO_PROCESS},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_CLOSE_WINDOW},
};

static const ui_menu_entry plain_row_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_COPY_ROW},
};

static const ui_menu_entry lighting_row_entries[] = {
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_COPY_ROW},
	{.kind = UI_MENU_SEPARATOR},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_LIGHTING_APPLY},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_LIGHTING_SYNC_ALL},
	{.kind = UI_MENU_COMMAND, .command = SM_CMD_LIGHTING_OFF},
};

static const ui_menu menus[] = {
	{.id = SM_MENU_MAIN, .entries = main_entries, .entry_count = sizeof main_entries / sizeof main_entries[0]},
	{.id = SM_MENU_PROCESS_ROW,
     .entries = process_row_entries,
     .entry_count = sizeof process_row_entries / sizeof process_row_entries[0]},
	{.id = SM_MENU_MODULE_ROW,
     .entries = module_row_entries,
     .entry_count = sizeof module_row_entries / sizeof module_row_entries[0]},
	{.id = SM_MENU_WINDOW_ROW,
     .entries = window_row_entries,
     .entry_count = sizeof window_row_entries / sizeof window_row_entries[0]},
	{.id = SM_MENU_PLAIN_ROW,
     .entries = plain_row_entries,
     .entry_count = sizeof plain_row_entries / sizeof plain_row_entries[0]},
	{.id = SM_MENU_LIGHTING_ROW,
     .entries = lighting_row_entries,
     .entry_count = sizeof lighting_row_entries / sizeof lighting_row_entries[0]},
};

static ui_color rgb(uint32_t r, uint32_t g, uint32_t b)
{
	return (ui_color)((uint32_t)0xFF000000 | (b << 16) | (g << 8) | r);
}

/* SysMate is always dark. */
static void make_theme(ui_theme* t)
{
	memset(t, 0, sizeof *t);
	t->dark = 1;
	t->ground = rgb(0x1E, 0x1E, 0x1E);
	t->text = rgb(0xE1, 0xE1, 0xE1);
	t->text_muted = rgb(0xA5, 0xA5, 0xAA);
	t->header = rgb(0x32, 0x32, 0x38);
	t->edit = rgb(0x2A, 0x2A, 0x2E);
	t->accent = rgb(0x00, 0x96, 0xE6);
	t->button = rgb(0x46, 0x46, 0x46);
}

static void make_tables(sm_app* a)
{
	const dd_string browser = sm_file_browser_name();
	int n;
	memcpy(a->commands, command_table_init, sizeof a->commands);
	n = snprintf(a->show_command_text, sizeof a->show_command_text, "Show in %.*s", (int)browser.len,
	             (const char*)browser.p);
	if (n > 0)
	{
		a->commands[SM_CMD_SHOW - 1].text = dd_string_make((const uint8_t*)a->show_command_text,
		                                                   (size_t)n < sizeof a->show_command_text
		                                                       ? (size_t)n
		                                                       : sizeof a->show_command_text - 1);
	}
	memset(a->command_states, 0, sizeof a->command_states);
	if (!sm_can_close_windows())
	{
		a->command_states[SM_CMD_CLOSE_WINDOW - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
	}
	memset(&a->tables, 0, sizeof a->tables);
	make_theme(&a->theme);
	a->tables.name = cstr("SysMate");
	a->tables.commands = a->commands;
	a->tables.command_count = SM_COMMANDS;
	a->tables.command_states = a->command_states;
	a->tables.menus = menus;
	a->tables.menu_count = (uint32_t)(sizeof menus / sizeof menus[0]);
	a->tables.theme = &a->theme;
}

/* ---- The start and the end ----------------------------------------------------------------------------------------- */

static bool switch_named(dd_string part, const char* name)
{
	const size_t n = strlen(name);
	size_t dashes = 0;
	while (dashes < part.len && dashes < 2 && part.p[dashes] == '-')
	{
		dashes += 1;
	}
	return dashes != 0 && part.len - dashes == n && memcmp(part.p + dashes, name, n) == 0;
}

static void read_command_line(sm_app* a, dd_view_string args)
{
	size_t i;
	for (i = 1; i < args.len; ++i)
	{
		if (switch_named(args.p[i], "fixtures"))
		{
			a->fixtures = true;
		}
	}
}

static dd_status open_window(sm_app* a)
{
	pf_window_desc desc;
	memset(&desc, 0, sizeof desc);
	desc.title = sm_title(a, &a->scratch);
	desc.size.width = 1000;
	desc.size.height = 700;
	desc.min_size.width = SM_MIN_WIDTH;
	desc.min_size.height = SM_MIN_HEIGHT;
	desc.flags = a->unseen ? (uint32_t)PF_WINDOW_OFFSCREEN : 0;
	if ((pf_capabilities() & PF_CAP_DRAWN_CAPTION) != 0)
	{
		desc.flags |= (uint32_t)PF_WINDOW_DRAWN_CAPTION;
	}
	return pf_window_open(SM_WINDOW, &desc);
}

static dd_status app_start(void* ctx, const pf_start* start)
{
	sm_app* a = (sm_app*)ctx;
	const dd_arena_mark mark = dd_arena_save(&a->scratch);
	ui_window* w;
	dd_status status;
	read_command_line(a, start->args);
	if (!sm_shows_windows(a))
	{
		a->command_states[SM_CMD_VIEW_WINDOWS - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
		a->command_states[SM_CMD_GO_TO_WINDOW - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
		a->command_states[SM_CMD_GO_TO_PROCESS - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
	}
	if (!sm_shows_lighting(a))
	{
		a->command_states[SM_CMD_VIEW_LIGHTING - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
		a->command_states[SM_CMD_LIGHTING_APPLY - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
		a->command_states[SM_CMD_LIGHTING_SYNC_ALL - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
		a->command_states[SM_CMD_LIGHTING_OFF - 1] = UI_COMMAND_HIDDEN | UI_COMMAND_DISABLED;
	}
	a->processes.sort_column = -1;
	a->modules.sort_column = -1;
	a->network.sort_column = -1;
	a->windows.sort_column = -1;
	a->properties.sort_column = -1;
	a->lighting.sort_column = -1;
	a->summary_table.sort_column = -1;
	a->lighting_last_band = -1;
	/* Processes under the process that started them, open; child windows under their parents, closed. */
	a->processes.tree = true;
	a->network.tree = true;
	a->network_tree.open_by_default = true;
	a->windows.tree = true;
	a->process_tree.open_by_default = true;
	a->window_tree.open_by_default = false;
	a->network_peak = 1024.0 * 1024.0;
	a->monitor = sm_monitor_initialize(a->alloc);
	a->hardware = a->monitor ? sm_monitor_hardware() : NULL;
	if (a->hardware == NULL)
	{
		memset(&a->fixture_hardware, 0, sizeof a->fixture_hardware);
		a->fixture_hardware.system_drive = (uint8_t)'/';
		a->hardware = &a->fixture_hardware;
	}
	if (!a->fixtures && !sm_lighting_initialize(a->alloc))
	{
		sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("lighting"), cstr("Lighting control could not start."));
	}
	sm_refresh_summary(a);
	sm_take_sample(a);
	status = open_window(a);
	dd_arena_restore(&a->scratch, mark);
	if (status != DD_OK)
	{
		return status;
	}
	w = pf_window_ui(SM_WINDOW);
	status = sm_views_open(a, w);
	if (status != DD_OK)
	{
		return status;
	}
	a->views_open = true;
	sm_views_rebind_list(a, SM_ID_SUMMARY);
	sm_views_sampled(a);
	sm_update_commands(a);
	return DD_OK;
}

static void app_stop(void* ctx)
{
	sm_app* a = (sm_app*)ctx;
	a->views_open = false;
	if (a->dns.tasks != NULL)
	{
		sys_strand_stop(&a->dns.strand);
		sys_tasks_destroy(a->dns.tasks, a->alloc);
		a->dns.tasks = NULL;
	}
	if (!a->fixtures)
	{
		sm_lighting_stop();
	}
	sm_table_free(&a->processes);
	sm_table_free(&a->modules);
	sm_table_free(&a->network);
	sm_table_free(&a->windows);
	sm_table_free(&a->properties);
	sm_table_free(&a->lighting);
	sm_table_free(&a->summary_table);
	sm_expansion_free(&a->process_tree, a->alloc);
	sm_expansion_free(&a->network_tree, a->alloc);
	sm_expansion_free(&a->window_tree, a->alloc);
	memset(&a->summary, 0, sizeof a->summary);
	if (a->monitor)
	{
		sm_monitor_shutdown();
		a->monitor = false;
	}
	a->hardware = NULL;
	dd_arena_free(&a->agent_arena);
	dd_arena_free(&a->scratch);
}

pf_config sm_config(const dd_allocator* alloc, dd_view_string args, bool headless)
{
	pf_config config;
	memset(&app, 0, sizeof app);
	app.alloc = alloc;
	app.unseen = headless;
	/* The scratch arena's first chunk is taken now, so that the marks taken after it keep it: a cursor's batch fits. */
	dd_arena_init_growable(&app.scratch, alloc, (size_t)256 * 1024);
	(void)dd_arena_reserve(&app.scratch, (size_t)BATCH * 128 + BATCH_TEXT);
	dd_arena_init_growable(&app.agent_arena, alloc, (size_t)64 * 1024);
	make_tables(&app);
	memset(&config, 0, sizeof config);
	/* A run nobody sees - a test's, an agent's - keeps no files: with no name, its log is in memory alone. */
	config.name = headless ? none() : cstr("SysMate");
	config.args = args;
	config.alloc = alloc;
	config.render = PF_RENDER_SOFTWARE_DEFAULT;
	config.ui = &app.tables;
	config.agent = sm_agent_app();
	return config;
}

pf_app sm_callbacks(void)
{
	pf_app callbacks;
	memset(&callbacks, 0, sizeof callbacks);
	callbacks.ctx = &app;
	callbacks.start = app_start;
	callbacks.stop = app_stop;
	return callbacks;
}
