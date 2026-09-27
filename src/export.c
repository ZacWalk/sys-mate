/* SysMate by Zac Walker
 *
 * The files the user saves: the list on show as CSV, and a snapshot of the computer as text, for a support request. The
 * platform's dialog asks where; its answer comes back to the main view. */

#include "app.h"

#include "libdesktop/sys/file.h"

#include <stdio.h>
#include <string.h>

/* Text put in an arena in two passes: one that counts, where p is null, and one that writes. */
typedef struct sm_writer
{
	uint8_t* p;
	size_t len;
	size_t cap;
} sm_writer;

static dd_string cstr(const char* s)
{
	return dd_string_cstr(s);
}

static void put(sm_writer* w, dd_string s)
{
	if (w->p != NULL && s.len != 0 && s.len <= w->cap - w->len)
	{
		memcpy(w->p + w->len, s.p, s.len);
	}
	w->len += s.len;
}

static void put_csv(sm_writer* w, dd_string s)
{
	const size_t len = sm_csv_field(s, NULL, 0);
	if (w->p != NULL && len <= w->cap - w->len)
	{
		(void)sm_csv_field(s, w->p + w->len, len);
	}
	w->len += len;
}

static void put_list(sm_writer* w, sm_app* a, const sm_table* t, sm_tab tab)
{
	size_t i;
	uint32_t c;
	uint32_t hide_below = UINT32_MAX;
	const uint32_t columns = sm_views_columns(tab);
	put(w, cstr("\xEF\xBB\xBF")); /* a spreadsheet takes the file for UTF-8 by its mark */
	for (c = 0; c < columns; ++c)
	{
		put(w, cstr(c == 0 ? "" : ","));
		put_csv(w, sm_views_heading(tab, c));
	}
	put(w, cstr("\r\n"));
	for (i = 0; i < sm_table_shown_count(t); ++i)
	{
		const sm_row* row = sm_table_shown_row(t, i);
		if (!sm_row_in_view(a, t, row, &hide_below))
		{
			continue;
		}
		for (c = 0; c < columns; ++c)
		{
			put(w, cstr(c == 0 ? "" : ","));
			put_csv(w, c < row->cell_count ? row->cells[c] : cstr(""));
		}
		put(w, cstr("\r\n"));
	}
}

static void put_section(sm_writer* w, const char* title, const sm_table* t, sm_tab tab, bool failed)
{
	size_t i;
	uint32_t c;
	const uint32_t columns = sm_views_columns(tab);
	put(w, cstr("\r\n"));
	put(w, cstr(title));
	put(w, cstr("\r\n================================\r\n"));
	if (failed || t->failed)
	{
		put(w, cstr("Could not be read\r\n"));
		return;
	}
	for (c = 0; c < columns; ++c)
	{
		put(w, cstr(c == 0 ? "" : "\t"));
		put(w, sm_views_heading(tab, c));
	}
	put(w, cstr("\r\n"));
	for (i = 0; i < t->rows.count; ++i)
	{
		const sm_row* row = (const sm_row*)t->rows.items + i;
		for (c = 0; c < columns && c < row->cell_count; ++c)
		{
			put(w, cstr(c == 0 ? "" : "\t"));
			put(w, row->cells[c]);
		}
		put(w, cstr("\r\n"));
	}
}

typedef struct sm_snapshot
{
	dd_string about;
	dd_string names[SM_CHARTS];
	dd_string values[SM_CHARTS];
	dd_string details[SM_CHARTS];
	sm_table processes;
	sm_table connections;
	const sm_table* startup;
	bool startup_failed;
} sm_snapshot;

static void put_snapshot(sm_writer* w, const sm_snapshot* s)
{
	size_t i;
	put(w, s->about);
	put(w, cstr("\r\nPerformance\r\n================================\r\n"));
	for (i = 0; i < SM_CHARTS; ++i)
	{
		put(w, s->names[i]);
		put(w, cstr(": "));
		put(w, s->values[i]);
		put(w, cstr(s->details[i].len != 0 ? ", " : ""));
		put(w, s->details[i]);
		put(w, cstr("\r\n"));
	}
	put_section(w, "Startup", s->startup, SM_TAB_STARTUP, s->startup_failed);
	put_section(w, "Processes", &s->processes, SM_TAB_PROCESSES, false);
	put_section(w, "Network", &s->connections, SM_TAB_NETWORK, false);
}

dd_string sm_list_csv(sm_app* a, dd_arena* arena)
{
	const sm_table* t = sm_tab_table(a, a->tab);
	sm_writer w = {NULL, 0, 0};
	if (t == NULL)
	{
		return cstr("");
	}
	put_list(&w, a, t, a->tab);
	w.cap = w.len;
	w.len = 0;
	w.p = (uint8_t*)dd_arena_alloc(arena, w.cap, 1);
	if (w.p == NULL)
	{
		return cstr("");
	}
	put_list(&w, a, t, a->tab);
	return dd_string_make(w.p, w.len);
}

dd_string sm_snapshot_text(sm_app* a, dd_arena* arena)
{
	static const char* const names[SM_CHARTS] = {"CPU", "Memory", "Disk", "Network", "GPU", "GPU temperature"};
	sm_snapshot s;
	sm_writer w = {NULL, 0, 0};
	size_t i;
	memset(&s, 0, sizeof s);
	s.about = sm_about_text(a, arena);
	for (i = 0; i < SM_CHARTS; ++i)
	{
		s.names[i] = cstr(names[i]);
		s.values[i] = sm_chart_value(a, (sm_chart)i, false, arena);
		s.details[i] = sm_chart_detail(a, (sm_chart)i, arena);
	}
	if (a->startup.rows.count == 0)
	{
		sm_refresh_startup(a);
	}
	s.startup = &a->startup;
	s.startup_failed = a->startup_failed;
	if (sm_read_listing(a, SM_LIST_PROCESSES, 0, &s.processes))
	{
		sm_add_usage(a, &s.processes);
	}
	(void)sm_read_listing(a, SM_LIST_CONNECTIONS, 0, &s.connections);
	put_snapshot(&w, &s);
	w.cap = w.len;
	w.len = 0;
	w.p = (uint8_t*)dd_arena_alloc(arena, w.cap, 1);
	if (w.p != NULL)
	{
		put_snapshot(&w, &s);
	}
	sm_table_free(&s.processes);
	sm_table_free(&s.connections);
	return w.p != NULL ? dd_string_make(w.p, w.len) : cstr("");
}

dd_status sm_export_to(sm_app* a, bool snapshot, dd_string path)
{
	const dd_arena_mark mark = dd_arena_save(&a->scratch);
	const dd_string text = snapshot ? sm_snapshot_text(a, &a->scratch) : sm_list_csv(a, &a->scratch);
	dd_status status = DD_NO_MEMORY;
	if (text.len != 0)
	{
		sys_file file;
		size_t done = 0;
		status = sys_file_open(path,
		                       (sys_open_mode){.access = SYS_ACCESS_WRITE,
		                                       .disposition = SYS_CREATE_ALWAYS,
		                                       .share = SYS_SHARE_READ},
		                       &file, NULL);
		if (status == DD_OK)
		{
			status = sys_file_write_at(&file, 0, dd_view_u8_make(text.p, text.len), &done, NULL);
			if (status == DD_OK && done != text.len)
			{
				status = DD_IO;
			}
			sys_file_close(&file);
		}
	}
	dd_arena_restore(&a->scratch, mark);
	return status;
}

bool sm_can_export(const sm_app* a)
{
	return !a->unseen && (pf_capabilities() & PF_CAP_FILE_DIALOGS) != 0;
}

static dd_string suggested_name(sm_tab tab)
{
	switch (tab)
	{
	case SM_TAB_PROCESSES: return cstr("SysMate processes.csv");
	case SM_TAB_NETWORK: return cstr("SysMate network.csv");
	case SM_TAB_WINDOWS: return cstr("SysMate windows.csv");
	case SM_TAB_LIGHTING: return cstr("SysMate lighting.csv");
	case SM_TAB_STARTUP: return cstr("SysMate startup.csv");
	case SM_TAB_CLEANUP: return cstr("SysMate cleanup.csv");
	case SM_TAB_PERFORMANCE:
	case SM_TAB_ABOUT: break;
	}
	return cstr("SysMate.csv");
}

void sm_export_ask(sm_app* a, bool snapshot)
{
	static const pf_file_filter csv[] = {{DD_STR("CSV files"), DD_STR("*.csv")}};
	static const pf_file_filter txt[] = {{DD_STR("Text files"), DD_STR("*.txt")}};
	pf_file_dialog d;
	dd_status status;
	if (!sm_can_export(a) || (!snapshot && sm_tab_table(a, a->tab) == NULL))
	{
		return;
	}
	memset(&d, 0, sizeof d);
	d.kind = PF_DIALOG_SAVE;
	d.window = SM_WINDOW;
	d.view = &a->main_view.view;
	d.token = snapshot ? SM_POST_SNAPSHOT : SM_POST_LIST;
	d.generation = a->main_view.view.generation;
	d.title = cstr(snapshot ? "Save Snapshot" : "Export List");
	d.name = snapshot ? cstr("SysMate snapshot.txt") : suggested_name(a->tab);
	d.filters.p = snapshot ? txt : csv;
	d.filters.len = 1;
	d.extension = cstr(snapshot ? "txt" : "csv");
	status = pf_file_dialog_show(&d);
	if (status != DD_OK && status != DD_LIMIT)
	{
		sm_views_message(a, cstr("SysMate"), cstr("The Save dialog could not be opened."));
	}
}

void sm_export_heard(sm_app* a, bool snapshot, dd_view_u8 payload)
{
	const pf_paths_block* b = pf_paths_check(payload);
	if (b == NULL || (b->flags & PF_PATHS_CANCELLED) != 0 || pf_paths_count(b) == 0)
	{
		return;
	}
	if (sm_export_to(a, snapshot, pf_paths_at(b, 0)) != DD_OK)
	{
		sm_views_message(a, cstr("SysMate"), cstr("The file could not be saved."));
	}
}
