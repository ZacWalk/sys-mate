/* SysMate by Zac Walker
 *
 * SysMate's agent tools beyond the generic ones: the five docs/mcp.md describes, each answering with words and with
 * structured JSON, and what the view hook reports when acting on the window. The performance and summary tools read
 * the window's latest sample and summary; the list tools read listings of their own, through the same cursors as the
 * window's lists, so a call never moves what the window shows. What a call makes lives in the agent arena, restored
 * when it returns. */

#include "app.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static const char* const tab_names[SM_TAB_COUNT] = {"Performance", "Processes", "Network",
                                                    "Windows",     "Lighting",  "About"};
static const char* const chart_names[SM_CHARTS] = {"CPU", "Memory", "Disk", "Network", "GPU", "GPU Temp"};

static dd_string cstr(const char* s)
{
	return dd_string_cstr(s);
}

static dd_string none(void)
{
	return dd_string_make(NULL, 0);
}

/* A reading to one decimal place, as the cards show it. */
static double round_tenth(double value)
{
	const double scaled = value * 10.0 + (value >= 0.0 ? 0.5 : -0.5);
	return (double)(int64_t)scaled / 10.0;
}

static size_t smaller(size_t a, size_t b)
{
	return a < b ? a : b;
}

static ld_string_buf text_buffer(dd_arena* arena, size_t bytes)
{
	return ld_string_buf_make(dd_arena_bytes(arena, bytes));
}

/* What snprintf wrote into line, appended; a line longer than its buffer is cut at the buffer's end. */
static void add_printed(ld_string_buf* text, const char* line, int n, size_t cap)
{
	if (n > 0)
	{
		ld_string_buf_add(text, dd_string_make((const uint8_t*)line, (size_t)n < cap ? (size_t)n : cap - 1));
	}
}

static bool contains(dd_string text, dd_string needle)
{
	return needle.len == 0 || sm_contains_folded(text, needle);
}

/* A process, a connection or a window matches a filter by its PID's digits too. */
static bool pid_matches(uint32_t pid, dd_string needle)
{
	char digits[16];
	const int n = snprintf(digits, sizeof digits, "%" PRIu32, pid);
	return n > 0 && sm_contains_folded(dd_string_make((const uint8_t*)digits, (size_t)n), needle);
}

static size_t limit_of(const ui_agent_call* call, double fallback)
{
	double value = fallback;
	(void)ui_agent_arg_number(call, cstr("limit"), &value);
	return value >= (double)SIZE_MAX ? SIZE_MAX : value >= 1.0 ? (size_t)value : 0;
}

static const sm_row* row_at(const sm_table* t, size_t i)
{
	return (const sm_row*)(t->rows.items + i * sizeof(sm_row));
}

/* ---- The order ------------------------------------------------------------------------------------------------- */

typedef int32_t sm_row_order(const sm_row* left, const sm_row* right);

static int32_t by_pid(const sm_row* left, const sm_row* right)
{
	const uint32_t l = left->data.process.pid;
	const uint32_t r = right->data.process.pid;
	return l < r ? -1 : l > r ? 1 : 0;
}

static int32_t by_name(const sm_row* left, const sm_row* right)
{
	const int32_t order = sm_compare_folded(left->data.process.name, right->data.process.name);
	return order != 0 ? order : by_pid(left, right);
}

/* The most memory first. */
static int32_t by_memory(const sm_row* left, const sm_row* right)
{
	const uint64_t l = left->data.process.working_set;
	const uint64_t r = right->data.process.working_set;
	return l > r ? -1 : l < r ? 1 : by_pid(left, right);
}

/* A stable merge sort of the row indices in order, through spare, which holds as many. */
static void sort_rows(const sm_table* t, uint32_t* order, uint32_t* spare, size_t count, sm_row_order* before)
{
	uint32_t* from = order;
	uint32_t* to = spare;
	size_t width;
	for (width = 1; width < count; width *= 2)
	{
		size_t lo;
		uint32_t* swap;
		for (lo = 0; lo < count; lo += 2 * width)
		{
			const size_t mid = smaller(lo + width, count);
			const size_t hi = smaller(lo + 2 * width, count);
			size_t i = lo;
			size_t j = mid;
			size_t k = lo;
			while (i < mid && j < hi)
			{
				to[k++] = before(row_at(t, from[j]), row_at(t, from[i])) < 0 ? from[j++] : from[i++];
			}
			while (i < mid)
			{
				to[k++] = from[i++];
			}
			while (j < hi)
			{
				to[k++] = from[j++];
			}
		}
		swap = from;
		from = to;
		to = swap;
	}
	if (from != order && count != 0)
	{
		memcpy(order, from, count * sizeof *order);
	}
}

/* ---- The performance readings ---------------------------------------------------------------------------------- */

static void run_performance(void* ctx, ui_agent_call* call)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	const sm_sample* s = &a->sample;
	const sm_hardware* hw = a->hardware != NULL ? a->hardware : &a->fixture_hardware;
	const uint64_t memory_used = s->memory_total_bytes >= s->memory_available_bytes
	                                 ? s->memory_total_bytes - s->memory_available_bytes
	                                 : 0;
	const uint64_t disk_used = s->disk_total_bytes >= s->disk_free_bytes ? s->disk_total_bytes - s->disk_free_bytes : 0;
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* w = ui_agent_result_json(r);
	ld_string_buf text = text_buffer(&a->agent_arena, 512);
	const dd_string used_text = sm_format_bytes(&a->agent_arena, memory_used);
	const dd_string total_text = sm_format_bytes(&a->agent_arena, s->memory_total_bytes);
	const dd_string free_text = sm_format_bytes(&a->agent_arena, s->disk_free_bytes);
	const dd_string rate_text = sm_format_rate(&a->agent_arena, s->network_bytes_per_second);
	char line[512];
	int n;
	(void)ctx;

	txt_json_writer_object(w);
	txt_json_writer_member_number(w, cstr("cpu_percent"), round_tenth(s->cpu_percent));
	txt_json_writer_member_text(w, cstr("cpu_name"), hw->cpu_name);
	txt_json_writer_member_integer(w, cstr("logical_cores"), hw->logical_cores);
	txt_json_writer_member_integer(w, cstr("cpu_mhz"), hw->cpu_mhz);
	txt_json_writer_member_integer(w, cstr("memory_load_percent"), s->memory_load);
	txt_json_writer_member_integer(w, cstr("memory_used_bytes"), (int64_t)memory_used);
	txt_json_writer_member_integer(w, cstr("memory_available_bytes"), (int64_t)s->memory_available_bytes);
	txt_json_writer_member_integer(w, cstr("memory_total_bytes"), (int64_t)s->memory_total_bytes);
	txt_json_writer_member_number(w, cstr("disk_percent"), round_tenth(s->disk_percent));
	txt_json_writer_member_integer(w, cstr("disk_used_bytes"), (int64_t)disk_used);
	txt_json_writer_member_integer(w, cstr("disk_free_bytes"), (int64_t)s->disk_free_bytes);
	txt_json_writer_member_integer(w, cstr("disk_total_bytes"), (int64_t)s->disk_total_bytes);
	txt_json_writer_member_number(w, cstr("network_bytes_per_second"), s->network_bytes_per_second);
	txt_json_writer_member_boolean(w, cstr("gpu_available"), s->gpu_available);
	txt_json_writer_member_number(w, cstr("gpu_percent"), round_tenth(s->gpu_percent));
	txt_json_writer_member_text(w, cstr("gpu_name"), hw->gpu_name);
	txt_json_writer_member_integer(w, cstr("handle_count"), (int64_t)s->handle_count);
	txt_json_writer_end_object(w);

	n = snprintf(line, sizeof line,
	             "CPU %.1f%% (%" PRIu32 " cores), Memory %" PRIu32 "%% (%.*s / %.*s), Disk %.1f%% (free %.*s), "
	             "Network %.*s, GPU ",
	             s->cpu_percent, hw->logical_cores, s->memory_load, (int)used_text.len, (const char*)used_text.p,
	             (int)total_text.len, (const char*)total_text.p, s->disk_percent, (int)free_text.len,
	             (const char*)free_text.p, (int)rate_text.len, (const char*)rate_text.p);
	add_printed(&text, line, n, sizeof line);
	if (s->gpu_available)
	{
		n = snprintf(line, sizeof line, "%.1f%%", s->gpu_percent);
	}
	else
	{
		n = snprintf(line, sizeof line, "n/a");
	}
	add_printed(&text, line, n, sizeof line);
	n = snprintf(line, sizeof line, ", Handles %" PRIu64, s->handle_count);
	add_printed(&text, line, n, sizeof line);
	ui_agent_result_say(r, ld_string_buf_text(&text));
	dd_arena_restore(&a->agent_arena, mark);
}

/* ---- The system summary ---------------------------------------------------------------------------------------- */

static void run_info(void* ctx, ui_agent_call* call)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* w = ui_agent_result_json(r);
	size_t size = 64;
	size_t i;
	ld_string_buf text;
	(void)ctx;
	for (i = 0; i < a->summary.len; ++i)
	{
		size += a->summary.p[i].label.len + a->summary.p[i].value.len + 8;
	}
	text = text_buffer(&a->agent_arena, size);
	txt_json_writer_object(w);
	txt_json_writer_key(w, cstr("summary"));
	txt_json_writer_object(w);
	ld_string_buf_add(&text, cstr("System summary:"));
	for (i = 0; i < a->summary.len; ++i)
	{
		txt_json_writer_member_text(w, a->summary.p[i].label, a->summary.p[i].value);
		ld_string_buf_add(&text, cstr("\n  "));
		ld_string_buf_add(&text, a->summary.p[i].label);
		ld_string_buf_add(&text, cstr(": "));
		ld_string_buf_add(&text, a->summary.p[i].value);
	}
	txt_json_writer_end_object(w);
	txt_json_writer_end_object(w);
	ui_agent_result_say(r, ld_string_buf_text(&text));
	dd_arena_restore(&a->agent_arena, mark);
}

/* ---- Processes, with their modules ----------------------------------------------------------------------------- */

static void run_processes(void* ctx, ui_agent_call* call)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	const dd_string filter = ui_agent_arg_text(call, cstr("filter"), none());
	const dd_string sort = ui_agent_arg_text(call, cstr("sort"), cstr("memory"));
	const size_t limit = limit_of(call, 50.0);
	const bool has_pid = ui_agent_arg_has(call, cstr("pid"));
	double pid_value = 0.0;
	uint32_t pid = 0;
	sm_table processes;
	sm_table modules;
	bool modules_read = false;
	uint32_t* order;
	uint32_t* spare;
	size_t kept = 0;
	size_t size = 512;
	size_t i;
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* w = ui_agent_result_json(r);
	ld_string_buf text;
	char line[512];
	int n;
	(void)ctx;
	if (has_pid)
	{
		if (!ui_agent_arg_number(call, cstr("pid"), &pid_value) ||
		    !(pid_value >= 1.0 && pid_value <= (double)UINT32_MAX) || floor(pid_value) != pid_value)
		{
			ui_agent_result_fail(r, cstr("PID is outside the supported range."));
			return;
		}
		pid = (uint32_t)pid_value;
	}
	memset(&processes, 0, sizeof processes);
	memset(&modules, 0, sizeof modules);
	if (!sm_read_listing(a, SM_LIST_PROCESSES, 0, &processes))
	{
		sm_table_free(&processes);
		dd_arena_restore(&a->agent_arena, mark);
		ui_agent_result_fail(r, cstr("The process list could not be read."));
		return;
	}
	if (has_pid)
	{
		modules_read = sm_read_listing(a, SM_LIST_MODULES, pid, &modules);
	}
	order = (uint32_t*)dd_arena_alloc(&a->agent_arena, (processes.rows.count + 1) * sizeof(uint32_t), 4);
	spare = (uint32_t*)dd_arena_alloc(&a->agent_arena, (processes.rows.count + 1) * sizeof(uint32_t), 4);
	if (order == NULL || spare == NULL)
	{
		ui_agent_result_fail(r, cstr("No memory for the process list."));
		sm_table_free(&processes);
		sm_table_free(&modules);
		dd_arena_restore(&a->agent_arena, mark);
		return;
	}
	for (i = 0; i < processes.rows.count; ++i)
	{
		const sm_process* p = &row_at(&processes, i)->data.process;
		if (has_pid && p->pid != pid)
		{
			continue;
		}
		if (filter.len != 0 && !contains(p->name, filter) && !contains(p->path, filter) && !pid_matches(p->pid, filter))
		{
			continue;
		}
		order[kept++] = (uint32_t)i;
		size += p->name.len + p->path.len + 64;
	}
	if (dd_string_eq(sort, cstr("name")))
	{
		sort_rows(&processes, order, spare, kept, by_name);
	}
	else if (dd_string_eq(sort, cstr("pid")))
	{
		sort_rows(&processes, order, spare, kept, by_pid);
	}
	else
	{
		sort_rows(&processes, order, spare, kept, by_memory);
	}
	text = text_buffer(&a->agent_arena, size + 128);

	txt_json_writer_object(w);
	txt_json_writer_member_integer(w, cstr("total"), (int64_t)kept);
	txt_json_writer_key(w, cstr("processes"));
	txt_json_writer_array(w);
	n = snprintf(line, sizeof line, "%zu matching processes (showing %zu):", kept, smaller(kept, limit));
	add_printed(&text, line, n, sizeof line);
	for (i = 0; i < kept && i < limit; ++i)
	{
		const sm_process* p = &row_at(&processes, order[i])->data.process;
		const dd_string memory = sm_format_bytes(&a->agent_arena, p->working_set);
		txt_json_writer_object(w);
		txt_json_writer_member_text(w, cstr("name"), p->name);
		txt_json_writer_member_integer(w, cstr("pid"), p->pid);
		txt_json_writer_member_integer(w, cstr("working_set_bytes"), (int64_t)p->working_set);
		txt_json_writer_member_text(w, cstr("memory"), memory);
		txt_json_writer_member_text(w, cstr("path"), p->path);
		txt_json_writer_end_object(w);
		ld_string_buf_add(&text, cstr("\n  "));
		ld_string_buf_add(&text, p->name);
		n = snprintf(line, sizeof line, " (PID %" PRIu32 "): ", p->pid);
		add_printed(&text, line, n, sizeof line);
		ld_string_buf_add(&text, memory);
	}
	txt_json_writer_end_array(w);
	if (has_pid)
	{
		txt_json_writer_member_boolean(w, cstr("modules_available"), modules_read);
		txt_json_writer_key(w, cstr("modules"));
		txt_json_writer_array(w);
		const size_t module_count = modules_read ? modules.rows.count : 0;
		for (i = 0; i < module_count; ++i)
		{
			const sm_module* m = &row_at(&modules, i)->data.module;
			txt_json_writer_object(w);
			txt_json_writer_member_text(w, cstr("name"), m->name);
			txt_json_writer_member_text(w, cstr("path"), m->path);
			txt_json_writer_member_integer(w, cstr("size_bytes"), (int64_t)m->size);
			txt_json_writer_end_object(w);
		}
		txt_json_writer_end_array(w);
		n = snprintf(line, sizeof line, "\nModules (%zu): ", module_count);
		add_printed(&text, line, n, sizeof line);
		if (module_count != 0)
		{
			ld_string_buf_add(&text, cstr("listed in structuredContent"));
		}
		else
		{
			ld_string_buf_add(&text, modules_read ? cstr("none") : cstr("Modules unavailable"));
		}
	}
	txt_json_writer_end_object(w);
	ui_agent_result_say(r, ld_string_buf_text(&text));
	sm_table_free(&processes);
	sm_table_free(&modules);
	dd_arena_restore(&a->agent_arena, mark);
}

/* ---- Network connections --------------------------------------------------------------------------------------- */

static bool connection_matches(const sm_connection* c, dd_string filter)
{
	return filter.len == 0 || contains(c->protocol, filter) || contains(c->local_address, filter) ||
	       contains(c->remote_address, filter) || contains(c->state, filter) || contains(c->process_name, filter) ||
	       pid_matches(c->pid, filter);
}

static void run_network(void* ctx, ui_agent_call* call)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	const dd_string filter = ui_agent_arg_text(call, cstr("filter"), none());
	const size_t limit = limit_of(call, 100.0);
	sm_table t;
	size_t total = 0;
	size_t shown = 0;
	size_t size = 512;
	size_t i;
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* w = ui_agent_result_json(r);
	ld_string_buf text;
	char line[512];
	int n;
	(void)ctx;
	memset(&t, 0, sizeof t);
	if (!sm_read_listing(a, SM_LIST_CONNECTIONS, 0, &t))
	{
		sm_table_free(&t);
		dd_arena_restore(&a->agent_arena, mark);
		ui_agent_result_fail(r, cstr("The connection list could not be read."));
		return;
	}
	for (i = 0; i < t.rows.count; ++i)
	{
		const sm_connection* c = &row_at(&t, i)->data.connection;
		if (connection_matches(c, filter))
		{
			++total;
			size += c->protocol.len + c->local_address.len + c->remote_address.len + c->state.len +
			        c->process_name.len + 32;
		}
	}
	text = text_buffer(&a->agent_arena, size);

	txt_json_writer_object(w);
	txt_json_writer_member_integer(w, cstr("total"), (int64_t)total);
	txt_json_writer_key(w, cstr("connections"));
	txt_json_writer_array(w);
	n = snprintf(line, sizeof line, "%zu connections (showing %zu):", total, smaller(total, limit));
	add_printed(&text, line, n, sizeof line);
	for (i = 0; i < t.rows.count && shown < limit; ++i)
	{
		const sm_connection* c = &row_at(&t, i)->data.connection;
		if (!connection_matches(c, filter))
		{
			continue;
		}
		++shown;
		txt_json_writer_object(w);
		txt_json_writer_member_text(w, cstr("protocol"), c->protocol);
		txt_json_writer_member_text(w, cstr("local"), c->local_address);
		txt_json_writer_member_text(w, cstr("remote"), c->remote_address);
		txt_json_writer_member_text(w, cstr("state"), c->state);
		txt_json_writer_member_integer(w, cstr("pid"), c->pid);
		txt_json_writer_member_text(w, cstr("process"), c->process_name);
		txt_json_writer_end_object(w);
		ld_string_buf_add(&text, cstr("\n  "));
		ld_string_buf_add(&text, c->protocol);
		ld_string_buf_add(&text, cstr(" "));
		ld_string_buf_add(&text, c->local_address);
		ld_string_buf_add(&text, cstr(" -> "));
		ld_string_buf_add(&text, c->remote_address);
		ld_string_buf_add(&text, cstr(" ["));
		ld_string_buf_add(&text, c->state);
		ld_string_buf_add(&text, cstr("] "));
		ld_string_buf_add(&text, c->process_name);
		n = snprintf(line, sizeof line, " (%" PRIu32 ")", c->pid);
		add_printed(&text, line, n, sizeof line);
	}
	txt_json_writer_end_array(w);
	txt_json_writer_end_object(w);
	ui_agent_result_say(r, ld_string_buf_text(&text));
	sm_table_free(&t);
	dd_arena_restore(&a->agent_arena, mark);
}

/* ---- Top-level windows ----------------------------------------------------------------------------------------- */

static bool window_matches(const sm_window* win, dd_string filter)
{
	return filter.len == 0 || contains(win->title, filter) || contains(win->class_name, filter) ||
	       pid_matches(win->pid, filter);
}

static void run_windows(void* ctx, ui_agent_call* call)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	const dd_string filter = ui_agent_arg_text(call, cstr("filter"), none());
	const size_t limit = limit_of(call, 100.0);
	const bool supported = sm_shows_windows(a);
	sm_table t;
	size_t total = 0;
	size_t shown = 0;
	size_t size = 512;
	size_t i;
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* w = ui_agent_result_json(r);
	ld_string_buf text;
	char line[512];
	int n;
	(void)ctx;
	memset(&t, 0, sizeof t);
	if (!sm_read_listing(a, SM_LIST_WINDOWS, 0, &t))
	{
		sm_table_free(&t);
		dd_arena_restore(&a->agent_arena, mark);
		ui_agent_result_fail(r, cstr("The window list could not be read."));
		return;
	}
	for (i = 0; i < t.rows.count; ++i)
	{
		const sm_window* win = &row_at(&t, i)->data.window;
		if (win->parent_id == 0 && window_matches(win, filter))
		{
			++total;
			size += win->title.len + win->class_name.len + 64;
		}
	}
	text = text_buffer(&a->agent_arena, size);

	txt_json_writer_object(w);
	txt_json_writer_member_boolean(w, cstr("supported"), supported);
	txt_json_writer_member_integer(w, cstr("total"), (int64_t)total);
	txt_json_writer_key(w, cstr("windows"));
	txt_json_writer_array(w);
	if (supported)
	{
		n = snprintf(line, sizeof line, "%zu windows (showing %zu):", total, smaller(total, limit));
		add_printed(&text, line, n, sizeof line);
	}
	else
	{
		ld_string_buf_add(&text, cstr("Top-level window listing is unavailable on this platform."));
	}
	for (i = 0; i < t.rows.count && shown < limit; ++i)
	{
		const sm_window* win = &row_at(&t, i)->data.window;
		const int64_t width = (int64_t)win->bounds.right - win->bounds.left;
		const int64_t height = (int64_t)win->bounds.bottom - win->bounds.top;
		char handle[32];
		int handle_n;
		/* The tool lists top-level windows; the Windows tab shows their children under them. */
		if (win->parent_id != 0 || !window_matches(win, filter))
		{
			continue;
		}
		++shown;
		handle_n = snprintf(handle, sizeof handle, "0x%" PRIX64, win->window_id);
		txt_json_writer_object(w);
		txt_json_writer_member_text(w, cstr("title"), win->title);
		txt_json_writer_member_text(w, cstr("class"), win->class_name);
		txt_json_writer_member_integer(w, cstr("pid"), win->pid);
		txt_json_writer_member_integer(w, cstr("tid"), win->tid);
		txt_json_writer_member_text(w, cstr("handle"),
		                            dd_string_make((const uint8_t*)handle, handle_n > 0 ? (size_t)handle_n : 0));
		txt_json_writer_member_integer(w, cstr("left"), win->bounds.left);
		txt_json_writer_member_integer(w, cstr("top"), win->bounds.top);
		txt_json_writer_member_integer(w, cstr("width"), width);
		txt_json_writer_member_integer(w, cstr("height"), height);
		txt_json_writer_member_text(w, cstr("style"), sm_format_hex(&a->agent_arena, win->style));
		txt_json_writer_member_text(w, cstr("ex_style"), sm_format_hex(&a->agent_arena, win->extended_style));
		txt_json_writer_end_object(w);
		ld_string_buf_add(&text, cstr("\n  \""));
		ld_string_buf_add(&text, win->title);
		ld_string_buf_add(&text, cstr("\" ["));
		ld_string_buf_add(&text, win->class_name);
		n = snprintf(line, sizeof line, "] PID %" PRIu32 " (%" PRId64 "x%" PRId64 ")", win->pid, width, height);
		add_printed(&text, line, n, sizeof line);
	}
	txt_json_writer_end_array(w);
	txt_json_writer_end_object(w);
	ui_agent_result_say(r, ld_string_buf_text(&text));
	sm_table_free(&t);
	dd_arena_restore(&a->agent_arena, mark);
}

/* ---- RGB peripheral lighting ----------------------------------------------------------------------------------- */

static void write_lighting_device_json(txt_json_writer* w, const sm_lighting_device* dev)
{
	char hex[8];
	char id_hex[12];
	size_t mode_count = 0;
	const sm_lighting_mode_info* modes = sm_lighting_modes(dev->protocol, &mode_count);
	size_t m;
	int n;
	const size_t hex_len = sm_rgb_format_hex(dev->state.color, hex);

	txt_json_writer_object(w);
	txt_json_writer_member_text(w, cstr("id"), dev->id);
	txt_json_writer_member_text(w, cstr("name"), dev->name);
	txt_json_writer_member_text(w, cstr("vendor"), dev->vendor_label);
	txt_json_writer_member_text(w, cstr("kind"), sm_lighting_kind_label(dev->kind));
	txt_json_writer_member_text(w, cstr("protocol"), sm_lighting_protocol_label(dev->protocol));
	n = snprintf(id_hex, sizeof id_hex, "0x%04X", (unsigned)dev->vendor_id);
	txt_json_writer_member_text(w, cstr("vendor_id"), dd_string_make((const uint8_t*)id_hex, n > 0 ? (size_t)n : 0));
	n = snprintf(id_hex, sizeof id_hex, "0x%04X", (unsigned)dev->product_id);
	txt_json_writer_member_text(w, cstr("product_id"), dd_string_make((const uint8_t*)id_hex, n > 0 ? (size_t)n : 0));
	txt_json_writer_member_integer(w, cstr("mode_code"), dev->state.mode);
	txt_json_writer_member_text(w, cstr("mode"), sm_lighting_mode_label(dev->protocol, dev->state.mode));
	txt_json_writer_member_text(w, cstr("color"), dd_string_make((const uint8_t*)hex, hex_len));
	txt_json_writer_member_integer(w, cstr("brightness"), dev->state.brightness);
	txt_json_writer_member_integer(w, cstr("min_brightness"), dev->min_brightness);
	txt_json_writer_member_integer(w, cstr("max_brightness"), dev->max_brightness);
	txt_json_writer_member_integer(w, cstr("speed"), dev->state.speed);
	txt_json_writer_member_integer(w, cstr("direction"), dev->state.direction);
	txt_json_writer_member_boolean(w, cstr("random_color"), dev->state.random_color);
	txt_json_writer_member_text(w, cstr("status"), dev->status_text);
	txt_json_writer_key(w, cstr("modes"));
	txt_json_writer_array(w);
	for (m = 0; m < mode_count; ++m)
	{
		txt_json_writer_text(w, modes[m].id);
	}
	txt_json_writer_end_array(w);
	txt_json_writer_end_object(w);
}

static bool lighting_device_matches(const sm_lighting_device* dev, dd_string query)
{
	if (query.len == 0 || sm_compare_folded(query, cstr("all")) == 0)
	{
		return true;
	}
	return sm_compare_folded(dev->id, query) == 0 || sm_contains_folded(dev->name, query) ||
	       sm_compare_folded(sm_lighting_kind_label(dev->kind), query) == 0;
}

static void run_lighting(void* ctx, ui_agent_call* call)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	const bool supported = sm_shows_lighting(a);
	sm_lighting_slice slice = {0};
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* w = ui_agent_result_json(r);
	ld_string_buf text;
	char line[256];
	size_t i;
	int n;
	dd_status status = DD_OK;
	(void)ctx;

	if (supported)
	{
		status = sm_lighting_read(a, &a->agent_arena, &slice);
		if (status != DD_OK)
		{
			ui_agent_result_fail(r, cstr("Could not scan Windows lighting devices."));
			dd_arena_restore(&a->agent_arena, mark);
			return;
		}
	}
	text = text_buffer(&a->agent_arena, 256 + slice.len * 192);

	txt_json_writer_object(w);
	txt_json_writer_member_boolean(w, cstr("supported"), supported);
	txt_json_writer_member_text(w, cstr("reactive_source"), sm_reactive_source_label(a->lighting_reactive));
	txt_json_writer_member_integer(w, cstr("total"), (int64_t)slice.len);
	txt_json_writer_key(w, cstr("devices"));
	txt_json_writer_array(w);
	if (!supported)
	{
		ld_string_buf_add(&text, cstr("RGB lighting control is unavailable on this platform."));
	}
	else
	{
		n = snprintf(line, sizeof line, "%zu lighting device%s (reactive: ", slice.len, slice.len == 1 ? "" : "s");
		add_printed(&text, line, n, sizeof line);
		ld_string_buf_add(&text, sm_reactive_source_label(a->lighting_reactive));
		ld_string_buf_add(&text, cstr("):"));
	}
	for (i = 0; i < slice.len; ++i)
	{
		const sm_lighting_device* dev = &slice.p[i];
		char hex[8];
		const size_t hex_len = sm_rgb_format_hex(dev->state.color, hex);
		const dd_string mode_name = sm_lighting_mode_label(dev->protocol, dev->state.mode);
		write_lighting_device_json(w, dev);
		ld_string_buf_add(&text, cstr("\n  "));
		ld_string_buf_add(&text, dev->name);
		ld_string_buf_add(&text, cstr(" ["));
		ld_string_buf_add(&text, dev->id);
		ld_string_buf_add(&text, cstr("]: "));
		ld_string_buf_add(&text, mode_name);
		ld_string_buf_add(&text, cstr(" "));
		ld_string_buf_add(&text, dd_string_make((const uint8_t*)hex, hex_len));
		n = snprintf(line, sizeof line, " (brightness %u/%u; %.*s)", (unsigned)dev->state.brightness,
		             (unsigned)dev->max_brightness, (int)dev->status_text.len, (const char*)dev->status_text.p);
		add_printed(&text, line, n, sizeof line);
	}
	txt_json_writer_end_array(w);
	txt_json_writer_end_object(w);
	ui_agent_result_say(r, ld_string_buf_text(&text));
	dd_arena_restore(&a->agent_arena, mark);
}

static void run_lighting_set(void* ctx, ui_agent_call* call)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	ui_agent_result* r = ui_agent_call_result(call);
	const dd_string query = ui_agent_arg_text(call, cstr("device"), cstr("all"));
	const dd_string mode_arg = ui_agent_arg_text(call, cstr("mode"), none());
	const dd_string color_arg = ui_agent_arg_text(call, cstr("color"), none());
	const dd_string reactive_arg = ui_agent_arg_text(call, cstr("reactive_source"), none());
	const bool sync_all = ui_agent_arg_flag(call, cstr("sync_all"), false);
	const bool has_brightness = ui_agent_arg_has(call, cstr("brightness"));
	const bool has_speed = ui_agent_arg_has(call, cstr("speed"));
	const bool has_direction = ui_agent_arg_has(call, cstr("direction"));
	const bool has_random = ui_agent_arg_has(call, cstr("random_color"));
	const bool change_devices = mode_arg.len != 0 || color_arg.len != 0 || has_brightness || has_speed ||
	                            has_direction || has_random || sync_all;
	double brightness_num = 0.0;
	double speed_num = 0.0;
	double direction_num = 0.0;
	sm_rgb_color parsed_color = {0};
	sm_lighting_slice slice = {0};
	size_t applied = 0;
	size_t pending = 0;
	size_t matched = 0;
	size_t sync_failed = 0;
	size_t i;
	txt_json_writer* w;
	ld_string_buf text;
	char line[256];
	int n;
	(void)ctx;

	if (!sm_shows_lighting(a))
	{
		ui_agent_result_fail(r, cstr("RGB lighting control is supported on Windows alone."));
		dd_arena_restore(&a->agent_arena, mark);
		return;
	}
	if (color_arg.len != 0 && !sm_rgb_parse_hex(color_arg, &parsed_color))
	{
		ui_agent_result_fail(r, cstr("Invalid hex color. Expected #RRGGBB (for example #00B4FF)."));
		dd_arena_restore(&a->agent_arena, mark);
		return;
	}
	if (reactive_arg.len != 0)
	{
		if (sm_compare_folded(reactive_arg, cstr("manual")) == 0)
		{
			sm_lighting_set_reactive(a, SM_REACTIVE_MANUAL);
		}
		else if (sm_compare_folded(reactive_arg, cstr("cpu")) == 0 ||
		         sm_compare_folded(reactive_arg, cstr("cpu_load")) == 0)
		{
			sm_lighting_set_reactive(a, SM_REACTIVE_CPU_LOAD);
		}
		else if (sm_compare_folded(reactive_arg, cstr("gpu")) == 0 ||
		         sm_compare_folded(reactive_arg, cstr("gpu_load")) == 0)
		{
			sm_lighting_set_reactive(a, SM_REACTIVE_GPU_LOAD);
		}
		else
		{
			ui_agent_result_fail(r, cstr("Invalid reactive_source. Use manual, cpu or gpu."));
			dd_arena_restore(&a->agent_arena, mark);
			return;
		}
	}
	if (has_brightness)
	{
		(void)ui_agent_arg_number(call, cstr("brightness"), &brightness_num);
	}
	if (has_speed)
	{
		(void)ui_agent_arg_number(call, cstr("speed"), &speed_num);
	}
	if (has_direction)
	{
		(void)ui_agent_arg_number(call, cstr("direction"), &direction_num);
	}

	if (sm_lighting_read(a, &a->agent_arena, &slice) != DD_OK)
	{
		ui_agent_result_fail(r, cstr("Could not scan Windows lighting devices."));
		dd_arena_restore(&a->agent_arena, mark);
		return;
	}
	for (i = 0; change_devices && i < slice.len; ++i)
	{
		sm_lighting_device* dev = &slice.p[i];
		sm_lighting_state next;
		const char* err;
		if (!lighting_device_matches(dev, query))
		{
			continue;
		}
		++matched;
		next = dev->state;
		if (mode_arg.len != 0)
		{
			const sm_lighting_mode_info* info = sm_lighting_find_mode_id(dev->protocol, mode_arg);
			if (info == NULL)
			{
				ui_agent_result_fail(r, cstr("Unknown lighting mode for the target device."));
				dd_arena_restore(&a->agent_arena, mark);
				return;
			}
			next.mode = info->code;
		}
		if (color_arg.len != 0)
		{
			next.color = parsed_color;
		}
		if (has_brightness)
		{
			int b = brightness_num > 8.0 ? 8 : brightness_num > 0.0 ? (int)brightness_num : 0;
			/* The existing tool accepts 0..8; devices with finer control scale that input to their range. */
			if (dev->max_brightness > 8)
			{
				b = (b * (int)dev->max_brightness + 4) / 8;
			}
			if (b < (int)dev->min_brightness)
			{
				b = (int)dev->min_brightness;
			}
			if (b > (int)dev->max_brightness)
			{
				b = (int)dev->max_brightness;
			}
			next.brightness = (uint8_t)b;
		}
		if (has_speed)
		{
			int sp = (int)speed_num;
			if (sp < (int)dev->min_speed)
			{
				sp = (int)dev->min_speed;
			}
			if (sp > (int)dev->max_speed)
			{
				sp = (int)dev->max_speed;
			}
			next.speed = (uint8_t)sp;
		}
		if (has_direction)
		{
			next.direction = (uint8_t)(direction_num != 0.0 ? 1 : 0);
		}
		if (has_random)
		{
			next.random_color = ui_agent_arg_flag(call, cstr("random_color"), false);
		}

		err = sm_lighting_apply_device(a, dev, &next);
		if (err != NULL)
		{
			ui_agent_result_fail(r, cstr(err));
			dd_arena_restore(&a->agent_arena, mark);
			return;
		}
		if (dev->control == SM_LIGHTING_CONNECTING)
		{
			++pending;
		}
		else
		{
			++applied;
		}

		if (sync_all)
		{
			size_t j;
			for (j = 0; j < slice.len; ++j)
			{
				sm_lighting_state mapped;
				if (j == i)
				{
					continue;
				}
				mapped = sm_lighting_map_synced(dev, &next, &slice.p[j]);
				err = sm_lighting_apply_device(a, &slice.p[j], &mapped);
				if (err == NULL)
				{
					if (slice.p[j].control == SM_LIGHTING_CONNECTING)
					{
						++pending;
					}
					else
					{
						++applied;
					}
				}
				else
				{
					slice.p[j].status_text = cstr(err);
					++sync_failed;
				}
			}
			break;
		}
	}

	if (change_devices && matched == 0)
	{
		ui_agent_result_fail(r, cstr("No matching RGB lighting device found."));
		dd_arena_restore(&a->agent_arena, mark);
		return;
	}

	if (a->views_open && a->tab == SM_TAB_LIGHTING)
	{
		sm_refresh_lighting(a);
	}

	w = ui_agent_result_json(r);
	text = text_buffer(&a->agent_arena, 256 + slice.len * 160);
	txt_json_writer_object(w);
	txt_json_writer_member_integer(w, cstr("updated"), (int64_t)applied);
	txt_json_writer_member_text(w, cstr("reactive_source"), sm_reactive_source_label(a->lighting_reactive));
	txt_json_writer_key(w, cstr("devices"));
	txt_json_writer_array(w);
	for (i = 0; i < slice.len; ++i)
	{
		write_lighting_device_json(w, &slice.p[i]);
	}
	txt_json_writer_end_array(w);
	txt_json_writer_end_object(w);
	n = snprintf(line, sizeof line, "Updated %zu lighting device%s.", applied, applied == 1 ? "" : "s");
	add_printed(&text, line, n, sizeof line);
	if (pending != 0)
	{
		n = snprintf(line, sizeof line, " %zu pending; check system_lighting for completion.", pending);
		add_printed(&text, line, n, sizeof line);
	}
	if (sync_failed != 0)
	{
		n = snprintf(line, sizeof line, " Could not sync %zu device%s; see the device statuses.", sync_failed,
		             sync_failed == 1 ? "" : "s");
		add_printed(&text, line, n, sizeof line);
	}
	ui_agent_result_say(r, ld_string_buf_text(&text));
	dd_arena_restore(&a->agent_arena, mark);
}

/* ---- What the window shows ------------------------------------------------------------------------------------- */

/* Whether a tree's shown row is in view: no closed row above it. hide_below carries the walk through the rows in
   order - the depth below which rows hide, UINT32_MAX for none. A table that is not a tree's has every row in view. */
static bool in_view(sm_app* a, const sm_table* t, const sm_row* row, uint32_t* hide_below)
{
	const sm_expansion* set = t->tree ? sm_tree_of(a, t) : NULL;
	if (set == NULL || row == NULL)
	{
		return row != NULL;
	}
	if (*hide_below != UINT32_MAX && row->depth > *hide_below)
	{
		return false;
	}
	*hide_below = sm_expansion_is_open(set, row->id) ? UINT32_MAX : row->depth;
	return true;
}

/* Two spaces a level, as deep as 16 levels. */
static void add_indent(ld_string_buf* text, uint32_t depth)
{
	static const char spaces[] = "                                ";
	ld_string_buf_add(text, dd_string_make((const uint8_t*)spaces, smaller((size_t)depth * 2, sizeof spaces - 1)));
}

/* For the agent's view hook (returned by act, press and set_text): the tab, and on a list its filter, its rows and
   the one selected. The charts' readings change every second, so the words alone say them beside the structured
   performance object. */
static void view(void* ctx, ui_agent_out* out, size_t listed)
{
	sm_app* a = sm_app_state();
	const dd_arena_mark mark = dd_arena_save(&a->agent_arena);
	const char* tab = tab_names[a->tab];
	char line[256];
	int n;
	size_t i;
	(void)ctx;
	txt_json_writer_member_text(out->json, cstr("tab"), cstr(tab));
	n = snprintf(line, sizeof line, "The %s tab", tab);
	add_printed(out->text, line, n, sizeof line);

	if (a->tab == SM_TAB_PERFORMANCE)
	{
		const sm_sample* s = &a->sample;
		txt_json_writer_key(out->json, cstr("performance"));
		txt_json_writer_object(out->json);
		txt_json_writer_member_number(out->json, cstr("cpu_percent"), round_tenth(s->cpu_percent));
		txt_json_writer_member_integer(out->json, cstr("memory_load_percent"), s->memory_load);
		txt_json_writer_member_number(out->json, cstr("disk_percent"), round_tenth(s->disk_percent));
		txt_json_writer_member_number(out->json, cstr("network_bytes_per_second"), s->network_bytes_per_second);
		txt_json_writer_member_boolean(out->json, cstr("gpu_available"), s->gpu_available);
		txt_json_writer_member_number(out->json, cstr("gpu_percent"), round_tenth(s->gpu_percent));
		txt_json_writer_member_integer(out->json, cstr("handle_count"), (int64_t)s->handle_count);
		txt_json_writer_end_object(out->json);
		for (i = 0; i < SM_CHARTS; ++i)
		{
			n = snprintf(line, sizeof line, "%s %s ", i == 0 ? ":" : ",", chart_names[i]);
			add_printed(out->text, line, n, sizeof line);
			ld_string_buf_add(out->text, sm_chart_value(a, (sm_chart)i, false, &a->agent_arena));
		}
	}
	else if (a->tab == SM_TAB_LIGHTING)
	{
		const sm_table* t = &a->lighting;
		const size_t count = sm_table_shown_count(t);
		const sm_row* selected = sm_table_selected_row(t);
		txt_json_writer_member_integer(out->json, cstr("devices"), (int64_t)count);
		txt_json_writer_member_text(out->json, cstr("reactive_source"), sm_reactive_source_label(a->lighting_reactive));
		n = snprintf(line, sizeof line, ": %zu lighting devices", count);
		add_printed(out->text, line, n, sizeof line);
		if (selected != NULL)
		{
			const dd_string row = sm_row_text(selected, &a->agent_arena);
			txt_json_writer_member_text(out->json, cstr("selected"), row);
			ld_string_buf_add(out->text, cstr(", selected: "));
			ld_string_buf_add(out->text, row);
		}
	}
	else if (a->tab == SM_TAB_ABOUT)
	{
		txt_json_writer_key(out->json, cstr("summary"));
		txt_json_writer_array(out->json);
		for (i = 0; i < a->summary.len; ++i)
		{
			const dd_string label = a->summary.p[i].label;
			const dd_string value = a->summary.p[i].value;
			ld_string_buf joined = text_buffer(&a->agent_arena, label.len + value.len + 4);
			ld_string_buf_add(&joined, label);
			ld_string_buf_add(&joined, cstr(": "));
			ld_string_buf_add(&joined, value);
			txt_json_writer_text(out->json, ld_string_buf_text(&joined));
			ld_string_buf_add(out->text, cstr("\n  "));
			ld_string_buf_add(out->text, ld_string_buf_text(&joined));
		}
		txt_json_writer_end_array(out->json);
	}
	else
	{
		const sm_table* t = sm_tab_table(a, a->tab);
		const dd_string filter = sm_filter_of(a, a->tab);
		const size_t count = sm_table_shown_count(t);
		const sm_row* selected = sm_table_selected_row(t);
		uint32_t hide_below = UINT32_MAX;
		size_t rows = 0;
		size_t said = 0;
		for (i = 0; i < count; ++i)
		{
			rows += in_view(a, t, sm_table_shown_row(t, i), &hide_below) ? 1u : 0u;
		}
		txt_json_writer_member_text(out->json, cstr("filter"), filter);
		txt_json_writer_member_integer(out->json, cstr("rows"), (int64_t)rows);
		n = snprintf(line, sizeof line, ": %zu rows", rows);
		add_printed(out->text, line, n, sizeof line);
		if (filter.len != 0)
		{
			n = snprintf(line, sizeof line, " matching \"%.*s\"", (int)smaller(filter.len, 200), (const char*)filter.p);
			add_printed(out->text, line, n, sizeof line);
		}
		if (selected != NULL)
		{
			const dd_string row = sm_row_text(selected, &a->agent_arena);
			txt_json_writer_member_text(out->json, cstr("selected"), row);
			ld_string_buf_add(out->text, cstr(", selected: "));
			ld_string_buf_add(out->text, row);
		}
		txt_json_writer_key(out->json, cstr("items"));
		txt_json_writer_array(out->json);
		hide_below = UINT32_MAX;
		for (i = 0; i < count && said < listed; ++i)
		{
			const sm_row* shown = sm_table_shown_row(t, i);
			dd_string row;
			if (!in_view(a, t, shown, &hide_below))
			{
				continue;
			}
			++said;
			row = sm_row_text(shown, &a->agent_arena);
			txt_json_writer_text(out->json, row);
			ld_string_buf_add(out->text, cstr("\n  "));
			add_indent(out->text, shown->depth);
			ld_string_buf_add(out->text, row);
		}
		txt_json_writer_end_array(out->json);
	}
	dd_arena_restore(&a->agent_arena, mark);
}

/* ---- The tables ------------------------------------------------------------------------------------------------ */

/* clang-format off */
static const ui_agent_tool tools[] = {
	{.name = DD_STR("system_performance"),
	 .title = DD_STR("Sample system performance metrics"),
	 .description = DD_STR("Returns current CPU %, memory load and bytes, system drive usage, network throughput, GPU % "
	                       "and handle count, plus hardware details."),
	 .input_schema = DD_STR("{\"type\":\"object\",\"additionalProperties\":false}"),
	 .tier = UI_AGENT_TIER_READ,
	 .flags = UI_AGENT_TOOL_READ_ONLY,
	 .run = run_performance},
	{.name = DD_STR("system_info"),
	 .title = DD_STR("Read hardware and OS summary"),
	 .description = DD_STR("Returns the system summary from SysMate's About tab: OS build, architecture, CPU, GPU, "
	                       "memory, system drive and uptime."),
	 .input_schema = DD_STR("{\"type\":\"object\",\"additionalProperties\":false}"),
	 .tier = UI_AGENT_TIER_READ,
	 .flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_IDEMPOTENT,
	 .run = run_info},
	{.name = DD_STR("system_processes"),
	 .title = DD_STR("List running processes and modules"),
	 .description = DD_STR("Lists running processes with name, PID, path and working-set memory, optionally filtered by "
	                       "substring (filter) and sorted by memory (default), name or pid. Pass pid to inspect a "
	                       "specific process and its loaded modules/DLLs."),
	 .input_schema = DD_STR("{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\",\"description\":"
	                        "\"Case-insensitive filter on process name, path or PID\"},\"pid\":{\"type\":\"integer\","
	                        "\"minimum\":1,\"maximum\":4294967295,"
	                        "\"description\":\"Specific PID to inspect with its loaded modules\"},"
	                        "\"sort\":{\"type\":\"string\",\"enum\":[\"memory\",\"name\",\"pid\"],\"description\":"
	                        "\"Sort order (default memory descending)\"},\"limit\":{\"type\":\"integer\",\"minimum\":1,"
	                        "\"maximum\":1000,\"description\":\"Maximum processes to return (default 50)\"}},"
	                        "\"additionalProperties\":false}"),
	 .tier = UI_AGENT_TIER_READ,
	 .flags = UI_AGENT_TOOL_READ_ONLY,
	 .run = run_processes},
	{.name = DD_STR("system_network"),
	 .title = DD_STR("List active network connections and ports"),
	 .description = DD_STR("Lists active TCP and UDP sockets (IPv4 and IPv6) with protocol, local/remote address, "
	                       "state, PID and owning process name. Filter by port, state (e.g. LISTEN), address, protocol "
	                       "or process."),
	 .input_schema = DD_STR("{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\",\"description\":"
	                        "\"Case-insensitive filter on protocol, address, port, state, PID or process name\"},"
	                        "\"limit\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":2000,\"description\":"
	                        "\"Maximum connections to return (default 100)\"}},\"additionalProperties\":false}"),
	 .tier = UI_AGENT_TIER_READ,
	 .flags = UI_AGENT_TOOL_READ_ONLY,
	 .run = run_network},
	{.name = DD_STR("system_windows"),
	 .title = DD_STR("List visible top-level windows"),
	 .description = DD_STR("Lists visible top-level desktop windows with title, class name, PID, TID, handle, "
	                       "bounding rectangle and styles (Windows only: elsewhere it answers supported false)."),
	 .input_schema = DD_STR("{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\",\"description\":"
	                        "\"Case-insensitive filter on title, class name or PID\"},\"limit\":{\"type\":\"integer\","
	                        "\"minimum\":1,\"maximum\":1000,\"description\":\"Maximum windows to return (default "
	                        "100)\"}},\"additionalProperties\":false}"),
	 .tier = UI_AGENT_TIER_READ,
	 .flags = UI_AGENT_TOOL_READ_ONLY,
	 .run = run_windows},
	{.name = DD_STR("system_lighting"),
	 .title = DD_STR("List RGB lighting devices"),
	 .description = DD_STR("Lists Windows Dynamic Lighting and compatible native HID devices with their status, "
	                       "mode, hex color, brightness, speed and supported modes "
	                       "(Windows only: elsewhere it answers supported false)."),
	 .input_schema = DD_STR("{\"type\":\"object\",\"additionalProperties\":false}"),
	 .tier = UI_AGENT_TIER_READ,
	 .flags = UI_AGENT_TOOL_READ_ONLY,
	 .run = run_lighting},
	{.name = DD_STR("system_lighting_set"),
	 .title = DD_STR("Configure RGB lighting"),
	 .description = DD_STR("Sets mode, hex color (#RRGGBB), brightness, speed, direction, random_color, sync_all or "
	                       "telemetry reactive_source (manual/cpu/gpu) on supported devices, where available."),
	 .input_schema = DD_STR("{\"type\":\"object\",\"properties\":{\"device\":{\"type\":\"string\",\"description\":"
	                        "\"Device id, name substring, keyboard, mouse or all (default all)\"},"
	                        "\"mode\":{\"type\":\"string\",\"description\":\"Effect mode id or label (e.g. static, "
	                        "breathing, wave, neon, off)\"},\"color\":{\"type\":\"string\",\"description\":"
	                        "\"Hex color #RRGGBB (e.g. #00B4FF)\"},\"brightness\":{\"type\":\"integer\",\"minimum\":0,"
	                        "\"maximum\":8},\"speed\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":5},"
	                        "\"direction\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":1},"
	                        "\"random_color\":{\"type\":\"boolean\"},\"sync_all\":{\"type\":\"boolean\"},"
	                        "\"reactive_source\":{\"type\":\"string\",\"enum\":[\"manual\",\"cpu\",\"gpu\"]}},"
	                        "\"additionalProperties\":false}"),
	 .tier = UI_AGENT_TIER_WRITE,
	 .flags = UI_AGENT_TOOL_IDEMPOTENT,
	 .run = run_lighting_set},
};

static const ui_agent_topic topics[] = {
	{DD_STR("overview"),
	 DD_STR("System inspection and RGB lighting in SysMate over MCP:\n"
	        "- system_performance returns CPU %, memory used/available/total, disk free/total, network throughput, "
	        "GPU % and handle count.\n"
	        "- system_processes lists running processes filtered by name/path/PID and sorted by memory, name or pid; "
	        "pass pid to also list that process's loaded modules/DLLs.\n"
	        "- system_network lists active TCP/UDP connections and listening sockets, optionally filtered by port, "
	        "address, state (e.g. LISTEN), process name or PID.\n"
	        "- system_windows lists visible top-level windows with title, class, PID, TID, handle, rect and styles "
	        "(Windows only, where the Windows tab is).\n"
	        "- system_lighting lists compatible RGB devices with status and modes (Windows "
	        "only); system_lighting_set (write tier) updates their color, mode, brightness, speed or reactive sync.\n"
	        "- system_info returns OS, CPU, GPU, memory, disk and uptime summary.\n"
	        "- run_command view_performance / view_processes / view_network / view_windows / view_lighting / "
	        "view_about switches tabs before a screenshot; view_windows and view_lighting only on Windows.")},
};
/* clang-format on */

static const ui_agent_app agent = {
	.name = DD_STR("SysMate"),
	.version = DD_STR("2.1.0"),
	.instructions = DD_STR("SysMate is a live system monitor for Windows, Linux and macOS. Use system_performance for "
                           "CPU/memory/disk/network/GPU/handles readings, system_processes to list/sort/filter running "
                           "processes and inspect a process's loaded modules, system_network to inspect active TCP/UDP "
                           "sockets and listening ports, system_windows to list top-level desktop windows and their "
                           "properties, system_lighting to inspect compatible RGB devices (and "
                           "system_lighting_set with write tier to configure them), and system_info for hardware and "
                           "OS summary. The read-only tools also work standalone with -tool:<name>."),
	.topics = topics,
	.topic_count = sizeof topics / sizeof topics[0],
	.tools = tools,
	.tool_count = sizeof tools / sizeof tools[0],
	.view = view,
};

const ui_agent_app* sm_agent_app(void)
{
	return &agent;
}
