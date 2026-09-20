#include "native_internal.h"

#include "libdesktop/sys/launch.h"

#include <stdio.h>
#include <string.h>

/* ---- The process order -------------------------------------------------------------------------------------------- */

static bool process_before(const sm_process* left, const sm_process* right)
{
	const int32_t name_order = sm_compare_folded(left->name, right->name);
	if (name_order != 0)
	{
		return name_order < 0;
	}
	return left->pid < right->pid;
}

/* A stable merge sort, bottom up, through a copy in scratch; unsorted where scratch refuses the copy. */
static void sort_processes(sm_process* processes, const size_t count, dd_arena* scratch)
{
	sm_process* copy;
	size_t width;
	if (count < 2)
	{
		return;
	}
	copy = (sm_process*)dd_arena_array(scratch, count, sizeof(sm_process), _Alignof(sm_process));
	if (copy == NULL)
	{
		return;
	}
	for (width = 1; width < count; width *= 2)
	{
		size_t lo;
		for (lo = 0; lo < count; lo += 2 * width)
		{
			const size_t mid = lo + width < count ? lo + width : count;
			const size_t hi = lo + 2 * width < count ? lo + 2 * width : count;
			size_t i = lo;
			size_t j = mid;
			size_t k = lo;
			while (i < mid && j < hi)
			{
				if (process_before(&processes[j], &processes[i]))
				{
					copy[k++] = processes[j++];
				}
				else
				{
					copy[k++] = processes[i++];
				}
			}
			while (i < mid)
			{
				copy[k++] = processes[i++];
			}
			while (j < hi)
			{
				copy[k++] = processes[j++];
			}
		}
		memcpy(processes, copy, count * sizeof(sm_process));
	}
}

/* ---- Cursors ------------------------------------------------------------------------------------------------------ */

static size_t record_size(const uint32_t listing)
{
	switch ((sm_listing)listing)
	{
	case SM_LIST_PROCESSES: return sizeof(sm_process);
	case SM_LIST_MODULES: return sizeof(sm_module);
	case SM_LIST_CONNECTIONS: return sizeof(sm_connection);
	case SM_LIST_WINDOWS: return sizeof(sm_window);
	}
	return 0;
}

/* The text fields of a record, which next copies into the caller's text. */
static size_t strings_of(const uint32_t listing, uint8_t* record, dd_string* fields[5])
{
	switch ((sm_listing)listing)
	{
	case SM_LIST_PROCESSES:
	{
		sm_process* p = (sm_process*)record;
		fields[0] = &p->name;
		fields[1] = &p->path;
		return 2;
	}
	case SM_LIST_MODULES:
	{
		sm_module* m = (sm_module*)record;
		fields[0] = &m->name;
		fields[1] = &m->path;
		return 2;
	}
	case SM_LIST_CONNECTIONS:
	{
		sm_connection* c = (sm_connection*)record;
		fields[0] = &c->protocol;
		fields[1] = &c->local_address;
		fields[2] = &c->remote_address;
		fields[3] = &c->state;
		fields[4] = &c->process_name;
		return 5;
	}
	case SM_LIST_WINDOWS:
	{
		sm_window* w = (sm_window*)record;
		fields[0] = &w->title;
		fields[1] = &w->class_name;
		return 2;
	}
	}
	return 0;
}

static dd_status cursor_begin(sm_cursor* it, const uint32_t listing, const dd_allocator* alloc, dd_error* err)
{
	memset(it, 0, sizeof *it);
	if (alloc == NULL)
	{
		return dd_fail(err, DD_INVALID_ARGUMENT, dd_string_cstr("A listing needs an allocator."));
	}
	dd_arena_init_growable(&it->arena, alloc, 0);
	it->listing = listing;
	return DD_OK;
}

static dd_status cursor_taken(sm_cursor* it, const dd_status status, const void* records, const size_t count,
                              dd_error* err)
{
	if (status != DD_OK)
	{
		sm_cursor_close(it);
		return dd_fail(err, status, dd_string_cstr("The system's listing could not be read."));
	}
	it->records = records;
	it->count = count;
	it->next = 0;
	return DD_OK;
}

static bool copy_text(const dd_slice_u8 text, size_t* used, dd_string* s)
{
	if (s->len > text.len - *used)
	{
		return false;
	}
	if (s->len != 0)
	{
		memcpy(text.p + *used, s->p, s->len);
		*s = dd_string_make(text.p + *used, s->len);
	}
	*used += s->len;
	return true;
}

static dd_status cursor_next(sm_cursor* it, const uint32_t listing, void* out, const size_t cap, const dd_slice_u8 text,
                             size_t* count, dd_error* err)
{
	const size_t size = record_size(listing);
	size_t used = 0;
	size_t n = 0;
	*count = 0;
	if (it->listing != listing)
	{
		return dd_fail(err, DD_INVALID_ARGUMENT, dd_string_cstr("The cursor lists something else."));
	}
	while (n < cap && it->next < it->count)
	{
		uint8_t* record = (uint8_t*)out + n * size;
		dd_string* fields[5];
		const size_t mark = used;
		bool fits = true;
		size_t field_count;
		size_t f;
		memcpy(record, (const uint8_t*)it->records + it->next * size, size);
		field_count = strings_of(listing, record, fields);
		for (f = 0; f < field_count && fits; ++f)
		{
			fits = copy_text(text, &used, fields[f]);
		}
		if (!fits)
		{
			used = mark;
			break;
		}
		++n;
		++it->next;
	}
	if (n == 0 && it->next < it->count)
	{
		return dd_fail(err, DD_TOO_SMALL, dd_string_cstr("The buffer holds not one record and its text."));
	}
	*count = n;
	return DD_OK;
}

dd_status sm_processes_open(sm_cursor* it, const bool usage, const dd_allocator* alloc, dd_error* err)
{
	sm_process_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_PROCESSES, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_processes(&it->arena, usage, &list);
	if (status == DD_OK)
	{
		sort_processes(list.p, list.len, &it->arena);
	}
	return cursor_taken(it, status, list.p, list.len, err);
}

#ifndef _WIN32
void sm_process_sampling_stop(void)
{
}
#endif

dd_status sm_modules_open(sm_cursor* it, const uint32_t pid, const dd_allocator* alloc, dd_error* err)
{
	sm_module_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_MODULES, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_modules(pid, &it->arena, &list);
	return cursor_taken(it, status, list.p, list.len, err);
}

dd_status sm_connections_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err)
{
	sm_connection_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_CONNECTIONS, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_network(&it->arena, &list);
	return cursor_taken(it, status, list.p, list.len, err);
}

dd_status sm_windows_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err)
{
	sm_window_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_WINDOWS, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_windows(&it->arena, &list);
	return cursor_taken(it, status, list.p, list.len, err);
}

dd_status sm_processes_next(sm_cursor* it, sm_process* out, const size_t cap, const dd_slice_u8 text, size_t* count,
                            dd_error* err)
{
	return cursor_next(it, SM_LIST_PROCESSES, out, cap, text, count, err);
}

dd_status sm_modules_next(sm_cursor* it, sm_module* out, const size_t cap, const dd_slice_u8 text, size_t* count,
                          dd_error* err)
{
	return cursor_next(it, SM_LIST_MODULES, out, cap, text, count, err);
}

dd_status sm_connections_next(sm_cursor* it, sm_connection* out, const size_t cap, const dd_slice_u8 text,
                              size_t* count, dd_error* err)
{
	return cursor_next(it, SM_LIST_CONNECTIONS, out, cap, text, count, err);
}

dd_status sm_windows_next(sm_cursor* it, sm_window* out, const size_t cap, const dd_slice_u8 text, size_t* count,
                          dd_error* err)
{
	return cursor_next(it, SM_LIST_WINDOWS, out, cap, text, count, err);
}

void sm_cursor_close(sm_cursor* it)
{
	if (it->arena.alloc != NULL)
	{
		dd_arena_free(&it->arena);
	}
	memset(it, 0, sizeof *it);
}

/* ---- The summary -------------------------------------------------------------------------------------------------- */

void sm_summary_add(dd_arena* arena, sm_list* rows, const char* label, const dd_string value)
{
	sm_summary_row* row = (sm_summary_row*)sm_list_push(arena, rows);
	if (row == NULL)
	{
		return;
	}
	row->label = sm_text(arena, label);
	row->value = value;
}

void sm_summary_add_disk(dd_arena* arena, sm_list* rows, const sm_hardware* hardware)
{
	char label[48];
	if (hardware->disk_total_bytes == 0)
	{
		return;
	}
	(void)snprintf(label, sizeof label, "Disk %c: Total", (char)hardware->system_drive);
	sm_summary_add(arena, rows, label, sm_format_bytes(arena, hardware->disk_total_bytes));
	(void)snprintf(label, sizeof label, "Disk %c: Free", (char)hardware->system_drive);
	sm_summary_add(arena, rows, label, sm_format_bytes(arena, hardware->disk_free_bytes));
}

/* ---- The actions every system words alike ------------------------------------------------------------------------ */

const char* sm_show_process(const sm_process* process)
{
	dd_error error = {0};
	if (process->path.len == 0)
	{
		return "The process path is unavailable.";
	}
	(void)sys_reveal_path(process->path, &error);
	return NULL;
}

/* A module's "Show in" reveals its file, and does nothing where the module has no path. */
const char* sm_show_module(const sm_module* module)
{
	dd_error error = {0};
	if (module->path.len == 0)
	{
		return NULL;
	}
	(void)sys_reveal_path(module->path, &error);
	return NULL;
}

const char* sm_open_issue(void)
{
	dd_error error = {0};
	if (sys_open_url(dd_string_cstr("https://github.com/ZacWalk/sys-mate/issues"), &error) != DD_OK)
	{
		return "The requested action could not be started.";
	}
	return NULL;
}
