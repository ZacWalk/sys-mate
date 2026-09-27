/* SysMate by Zac Walker
 *
 * UI suite: runs the real SysMate application headlessly with -fixtures through pf_begin / pf_pump / pf_end, driving
 * its tabs, tables, sort, selection, UTF-8 filter, commands, context menu, dialog cancellation, the message log's scope
 * and resize through ui_window_act and pf_window_input. Every allocation goes through t->alloc, locked across threads. */

#include "sm_test.h"

#include "app.h"

#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/time.h"

#include <stdio.h>
#include <string.h>

enum
{
	PATIENCE_MS = 20000
};

static sys_mutex sm_tally_lock;

static void tally_lock(void* ctx)
{
	sys_mutex_lock_exclusive((sys_mutex*)ctx);
}

static void tally_unlock(void* ctx)
{
	sys_mutex_unlock_exclusive((sys_mutex*)ctx);
}

static void tally_alone(dd_test* t)
{
	t->tally.lock = NULL;
	t->tally.unlock = NULL;
	t->tally.lock_ctx = NULL;
}

static bool begin_as(dd_test* t, bool fixtures)
{
	static const dd_string args[] = {DD_STR("sys-mate"), DD_STR("-fixtures")};
	pf_config config;
	pf_app callbacks;
	t->tally.lock = tally_lock;
	t->tally.unlock = tally_unlock;
	t->tally.lock_ctx = &sm_tally_lock;
	config = sm_config(t->alloc, dd_view_string_make(args, fixtures ? 2 : 1), true);
	callbacks = sm_callbacks();
	if (!DD_EXPECT_OK(t, pf_begin(&config, &callbacks)))
	{
		tally_alone(t);
		return false;
	}
	return true;
}

static bool begin(dd_test* t)
{
	return begin_as(t, true);
}

static int end(dd_test* t)
{
	const int code = pf_end();
	tally_alone(t);
	return code;
}

typedef bool sm_ready_fn(sm_app* a, const void* ctx);

/* The process table's Name column, which the user may size. */
static ui_table_column* process_name_column(sm_app* a)
{
	return ui_table_column_of(&a->main_view.processes, (uint32_t)offsetof(sm_row, cells[SM_PROCESS_NAME]));
}

static bool pump_until(sm_ready_fn* ready, const void* ctx)
{
	sm_app* a = sm_app_state();
	const uint64_t start = sys_monotonic_ns();
	while (!ready(a, ctx))
	{
		if ((sys_monotonic_ns() - start) / UINT64_C(1000000) >= (uint64_t)PATIENCE_MS || !pf_pump(10))
		{
			return ready(a, ctx);
		}
	}
	return true;
}

static void pump_for(uint32_t ms)
{
	const uint64_t start = sys_monotonic_ns();
	while ((sys_monotonic_ns() - start) / UINT64_C(1000000) < (uint64_t)ms)
	{
		if (!pf_pump(10))
		{
			return;
		}
	}
}

static bool frame_drawn(sm_app* a, const void* ctx)
{
	pf_window_info info;
	(void)a;
	const uint64_t previous = ctx != NULL ? *(const uint64_t*)ctx : 0;
	return pf_window_get(SM_WINDOW, &info) == DD_OK && info.frames > previous;
}

static bool dialog_closed(sm_app* a, const void* ctx)
{
	(void)ctx;
	return !a->dialog_open;
}

static bool message_closed(sm_app* a, const void* ctx)
{
	(void)ctx;
	return !a->message_open;
}

static dd_status act(uint32_t view, uint32_t id, uint32_t kind, uint64_t key, double number, dd_string text)
{
	ui_action action;
	memset(&action, 0, sizeof action);
	action.kind = kind;
	action.via = (uint32_t)UI_VIA_TEST;
	action.view = view;
	action.id = id;
	action.key = key;
	action.number = number;
	action.text = text;
	return ui_window_act(pf_window_ui(SM_WINDOW), &action);
}

static dd_status select_tab(sm_app* a, sm_tab tab)
{
	return act(a->main_view.view.index, SM_ID_TABS, UI_DO_SELECT, 0, (double)sm_tab_control(tab),
	           dd_string_make(NULL, 0));
}

static void send_key_to(uint64_t window, uint16_t code, uint16_t mods)
{
	pf_input in;
	memset(&in, 0, sizeof in);
	in.kind = (uint8_t)PF_IN_KEY_DOWN;
	in.key = code;
	in.mods = mods;
	(void)pf_window_input(window, &in, NULL);
	in.kind = (uint8_t)PF_IN_KEY_UP;
	(void)pf_window_input(window, &in, NULL);
}

static void send_key(uint16_t code, uint16_t mods)
{
	send_key_to(SM_WINDOW, code, mods);
}

static void send_text(const char* utf8)
{
	pf_input in;
	memset(&in, 0, sizeof in);
	in.kind = (uint8_t)PF_IN_TEXT;
	in.text = dd_string_cstr(utf8);
	(void)pf_window_input(SM_WINDOW, &in, NULL);
}

static void pointer(pf_input_kind kind, int32_t x, int32_t y)
{
	pf_input in = {0};
	in.kind = (uint8_t)kind;
	in.pointer = PF_POINTER_MOUSE;
	in.button = PF_BUTTON_LEFT;
	in.at = (ld_point){x, y};
	(void)pf_window_input(SM_WINDOW, &in, NULL);
}

static void click(int32_t x, int32_t y)
{
	pointer(PF_IN_POINTER_DOWN, x, y);
	pointer(PF_IN_POINTER_UP, x, y);
}

static const ui_snapshot_node* find_node(const ui_snapshot* snap, uint32_t view, uint32_t id)
{
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	size_t i;
	for (i = 0; i < nodes.len; ++i)
	{
		if (nodes.p[i].view == view && nodes.p[i].id == id)
		{
			return &nodes.p[i];
		}
	}
	return NULL;
}

static bool header_bounds(dd_test* t, uint32_t id, const char* name, ld_rect* bounds)
{
	const ui_snapshot* snap = NULL;
	dd_pack pack = dd_pack_alloc(t->alloc);
	bool found = false;
	if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_WINDOW), &pack, &snap)))
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
		for (size_t i = 0; i < nodes.len; ++i)
		{
			const ui_snapshot_node* h = &nodes.p[i];
			if (h->role == UI_ROLE_COLUMN_HEADER && h->parent < nodes.len && nodes.p[h->parent].id == id &&
			    h->width > 0 && dd_string_eq(ui_snapshot_string(snap, h->name), dd_string_cstr(name)))
			{
				*bounds = (ld_rect){h->x, h->y, h->x + h->width, h->y + h->height};
				found = true;
				break;
			}
		}
		dd_block_free(&snap->block, t->alloc);
	}
	return DD_EXPECT(t, found);
}

static bool sample_advanced(sm_app* a, const void* ctx)
{
	const uint64_t* before = ctx;
	return a->samples > *before;
}

/* Clicks the lighting palette's swatch index with the pointer, as a person does: the swatch's centre worked out as
   views.c lays the canvas out - a 12-dip preview bar and a 6-dip gap, then 8 x 2 swatches 5 dips apart - in the
   window's pixels. False where the palette has not been laid out. */
static bool click_swatch(dd_test* t, sm_app* a, size_t index)
{
	pf_window_info info = {0};
	uint64_t frames = 0;
	if (pf_window_get(SM_WINDOW, &info) == DD_OK)
	{
		frames = info.frames;
	}
	(void)pump_until(frame_drawn, &frames);
	if (!DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info)))
	{
		return false;
	}
	{
		const ld_rectf b = a->main_view.lighting_palette.control.bounds;
		const float gap = 5.0f;
		const float grid_y = 18.0f;
		const float cell_w = (b.width - gap * 7.0f) / 8.0f;
		const float cell_h = (b.height - grid_y - gap) / 2.0f;
		const float col = (float)(index % 8);
		const float row = (float)(index / 8);
		const float x = b.x + col * (cell_w + gap) + cell_w * 0.5f;
		const float y = b.y + grid_y + row * (cell_h + gap) + cell_h * 0.5f;
		const double reported_scale = (double)info.scale;
		const double scale = reported_scale > 0.0 ? reported_scale : 1.0;
		if (b.width <= 0.0f || b.height <= 0.0f || cell_w <= 0.0f || cell_h <= 0.0f)
		{
			return false;
		}
		click((int32_t)((double)x * scale), (int32_t)((double)y * scale));
	}
	return true;
}

/* ---- Cases ------------------------------------------------------------------------------------------------------- */

/* The drawn text's vertical extent, excluding the dark card background. */
static ld_rect header_ink(dd_image_slice shot, ld_rectf bounds, double scale)
{
	ld_rect ink = {.top = shot.height};
	const int32_t left = (int32_t)((double)bounds.x * scale);
	const int32_t right = (int32_t)((double)(bounds.x + bounds.width) * scale + 0.5);
	const int32_t top = (int32_t)((double)bounds.y * scale);
	const int32_t bottom = (int32_t)((double)(bounds.y + bounds.height) * scale + 0.5);
	for (int32_t y = top; y < bottom && y < shot.height; ++y)
	{
		const uint8_t* line = shot.pixels + (ptrdiff_t)y * shot.stride;
		for (int32_t x = left; x < right && x < shot.width; ++x)
		{
			const uint8_t* pixel = line + (ptrdiff_t)x * 4;
			if (pixel[0] >= 128 && pixel[1] >= 128 && pixel[2] >= 128)
			{
				if (y < ink.top)
				{
					ink.top = y;
				}
				ink.bottom = y + 1;
				break;
			}
		}
	}
	return ink;
}

static void expect_header_ink(dd_test* t, const sm_main_view* view)
{
	pf_window_info info = {0};
	if (!DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info)) || info.size.width <= 0 || info.size.height <= 0)
	{
		return;
	}
	const ptrdiff_t stride = (ptrdiff_t)info.size.width * 4;
	const size_t bytes = (size_t)stride * (size_t)info.size.height;
	uint8_t* pixels = dd_alloc(t->alloc, bytes);
	if (!DD_EXPECT(t, pixels != NULL))
	{
		return;
	}
	dd_image_slice shot = {.pixels = pixels,
	                       .width = info.size.width,
	                       .height = info.size.height,
	                       .stride = stride,
	                       .format = DD_PIXEL_BGRA8};
	if (DD_EXPECT_OK(t, pf_window_screenshot(SM_WINDOW, shot)))
	{
		const sm_card* card = &view->cards[SM_CHART_CPU];
		const ld_rect name = header_ink(shot, card->name.control.bounds, info.scale);
		const ld_rect value = header_ink(shot, card->value.control.bounds, info.scale);
		DD_EXPECT(t, name.bottom > name.top && value.bottom > value.top);
		DD_EXPECT(t, value.bottom - value.top > name.bottom - name.top);
		DD_EXPECT_NEAR(t, (double)(name.top + name.bottom) * 0.5, (double)(value.top + value.bottom) * 0.5, 1.0);
		const ld_rect close = header_ink(shot, view->caption_close.control.bounds, info.scale);
		const ld_rect zoom = header_ink(shot, view->maximise.control.bounds, info.scale);
		DD_EXPECT(t, close.bottom > close.top && close.bottom - close.top <= 13.0 * info.scale);
		DD_EXPECT(t, zoom.bottom > zoom.top && zoom.bottom - zoom.top <= 13.0 * info.scale);
	}
	dd_free(t->alloc, pixels, bytes);
}

static void test_offscreen_startup_and_snapshot(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		pf_window_info info;
		dd_pack pack = dd_pack_alloc(t->alloc);
		const ui_snapshot* snap = NULL;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT(t, a->unseen && a->fixtures && a->views_open);
		DD_EXPECT(t, a->samples >= 1);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PERFORMANCE, a->tab);
		DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info));
		DD_EXPECT(t, info.size.width > 0 && info.size.height > 0);
		const ld_rectf icon = a->main_view.app_icon.control.bounds;
		const ld_rectf tabs = a->main_view.tabs.control.bounds;
		const ld_rectf title = a->main_view.app_name.control.bounds;
		const ld_rectf menu = a->main_view.menu.control.bounds;
		DD_EXPECT_NEAR(t, title.y + title.height * 0.5f, menu.y + menu.height * 0.5f, 1.0);
		DD_EXPECT(t, title.x >= icon.x + icon.width && title.x + title.width <= menu.x);
		DD_EXPECT_NEAR(t, icon.width, 120.0, 0.5);
		DD_EXPECT_NEAR(t, icon.height, 120.0, 0.5);
		DD_EXPECT_NEAR(t, icon.x, a->main_view.cards[SM_CHART_CPU].box.control.bounds.x, 0.5);
		DD_EXPECT(t, icon.x + icon.width <= tabs.x && tabs.y + tabs.height <= icon.y + icon.height);
		DD_EXPECT_NEAR(t, icon.y + icon.height, a->main_view.pages.control.bounds.y, 0.5);
		const uint32_t last = a->history[SM_CHART_CPU][SM_RANGE_MINUTE].count - 1;
		a->history[SM_CHART_CPU][SM_RANGE_MINUTE].points[last].reading.value = 29.5;
		a->history[SM_CHART_DISK][SM_RANGE_MINUTE].points[last].reading.value = 29.4;
		a->sample.gpu_temperature_c = 0.0;
		DD_EXPECT_STR(t, "n/a", sm_chart_value(a, SM_CHART_GPU_TEMP, true, &a->scratch));
		a->sample.gpu_available = false;
		a->sample.gpu_temperature_c = 48.9;
		a->history[SM_CHART_GPU_TEMP][SM_RANGE_MINUTE].points[last].reading.value = a->sample.gpu_temperature_c;
		sm_views_sampled(a);
		DD_EXPECT(t, pump_until(frame_drawn, &info.frames));
		expect_header_ink(t, &a->main_view);
		if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_WINDOW), &pack, &snap)) && snap != NULL)
		{
			uint32_t c;
			DD_EXPECT(t, find_node(snap, a->main_view.view.index, SM_ID_TABS) != NULL);
			for (c = 0; c < SM_CHARTS; ++c)
			{
				DD_EXPECT(t, find_node(snap, a->main_view.view.index, SM_ID_CARD_CHART + c) != NULL);
				const sm_card* card = &a->main_view.cards[c];
				const ld_rectf name = card->name.control.bounds;
				const ld_rectf value = card->value.control.bounds;
				DD_EXPECT(t, value.x - name.x - name.width >= 11.9f);
				DD_EXPECT(t, name.height < value.height);
				DD_EXPECT_NEAR(t, (double)name.y + (double)name.height * 0.5,
				               (double)value.y + (double)value.height * 0.5, 0.1);
			}
			const ui_snapshot_node* cpu = find_node(snap, a->main_view.view.index, SM_ID_CARD_VALUE + SM_CHART_CPU);
			const ui_snapshot_node* disk = find_node(snap, a->main_view.view.index, SM_ID_CARD_VALUE + SM_CHART_DISK);
			const ui_snapshot_node* temp = find_node(snap, a->main_view.view.index,
			                                         SM_ID_CARD_VALUE + SM_CHART_GPU_TEMP);
			if (DD_EXPECT(t, temp != NULL))
			{
				DD_EXPECT_STR(t,
				              "49\xC2\xB0"
				              "C",
				              ui_snapshot_string(snap, temp->name));
			}
			if (DD_EXPECT(t, cpu != NULL && disk != NULL))
			{
				DD_EXPECT_STR(t, "30%", ui_snapshot_string(snap, cpu->name));
				DD_EXPECT_STR(t, "29%", ui_snapshot_string(snap, disk->name));
			}
			dd_block_free(&snap->block, t->alloc);
		}
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_cpu_rendering(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	pf_window_info info;
	DD_EXPECT(t, pump_until(frame_drawn, NULL));
	if (DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info)))
	{
		DD_EXPECT(t, info.frames != 0 && !info.gpu);
	}
	DD_EXPECT_EQ_I64(t, 0, end(t));
}

static void test_tabs_and_commands(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		for (int i = 0; i < SM_TAB_COUNT; ++i)
		{
			pf_window_info info;
			if (i != 0 && DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info)))
			{
				DD_EXPECT_OK(t, select_tab(a, (sm_tab)i));
				DD_EXPECT(t, pump_until(frame_drawn, &info.frames));
			}
			DD_EXPECT(t, a->tab_texture[i].generation != 0);
		}

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PROCESSES, a->tab);
		DD_EXPECT_EQ_U64(t, SM_ID_TAB_PROCESSES, a->main_view.tabs.selected);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PROCESSES, a->main_view.pages.shown);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_NETWORK, a->tab);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_WINDOWS));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_WINDOWS, a->tab);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_LIGHTING));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_LIGHTING, a->tab);
		DD_EXPECT_EQ_U64(t, SM_ID_TAB_LIGHTING, a->main_view.tabs.selected);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_LIGHTING, a->main_view.pages.shown);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_ABOUT));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_ABOUT, a->tab);
		DD_EXPECT(t, a->summary.len >= 3 && a->summary.len == sm_table_shown_count(&a->summary_table));
		dd_pack pack = dd_pack_alloc(t->alloc);
		const ui_snapshot* snap = NULL;
		if (DD_EXPECT_OK(t, ui_window_snapshot(w, &pack, &snap)) && snap != NULL)
		{
			const ui_snapshot_node* support = find_node(snap, a->main_view.view.index, SM_ID_ABOUT_SUPPORT);
			const ui_snapshot_node* author = find_node(snap, a->main_view.view.index, SM_ID_ABOUT_COPYRIGHT);
			if (DD_EXPECT(t, author != NULL))
			{
				DD_EXPECT_EQ_U64(t, UI_ROLE_LINK, author->role);
				DD_EXPECT_EQ_U64(t, SM_CMD_AUTHOR, author->command);
				DD_EXPECT_EQ_U64(t, UI_AGENT_TIER_LAUNCH, a->commands[SM_CMD_AUTHOR - 1].tier);
			}
			const ui_snapshot_node* issue = find_node(snap, a->main_view.view.index, SM_ID_ABOUT_REPORT);
			if (DD_EXPECT(t, support != NULL && issue != NULL))
			{
				DD_EXPECT_EQ_U64(t, SM_CMD_SUPPORT, support->command);
				DD_EXPECT_EQ_U64(t, SM_CMD_REPORT_ISSUE, issue->command);
				DD_EXPECT_EQ_U64(t, UI_AGENT_TIER_LAUNCH, a->commands[SM_CMD_SUPPORT - 1].tier);
			}
			dd_block_free(&snap->block, t->alloc);
		}

		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_NEXT_TAB, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PERFORMANCE, a->tab);

		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_PREVIOUS_TAB, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_ABOUT, a->tab);

		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_VIEW_PROCESSES, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PROCESSES, a->tab);

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_fixture_rows_and_sort(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		/* beta is zeta's child: listed under it, a level deeper. */
		DD_EXPECT_EQ_U64(t, 3, sm_table_shown_count(&a->processes));
		DD_EXPECT_EQ_U64(t, 41001, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		DD_EXPECT_EQ_U64(t, 41004, sm_table_shown_row(&a->processes, 1)->data.process.pid);
		DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&a->processes, 1)->depth);
		DD_EXPECT_EQ_U64(t, 41002, sm_table_shown_row(&a->processes, 2)->data.process.pid);

		/* Sort by Name (field index 2 -> column 1-based field number 3): ascending then descending, the roots sorted
		   and each child kept under its parent. */
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES, UI_DO_PRESS, 0, 3.0, dd_string_make(NULL, 0)));
		DD_EXPECT_EQ_U64(t, 41002, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		DD_EXPECT_EQ_U64(t, 41004, sm_table_shown_row(&a->processes, 2)->data.process.pid);
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES, UI_DO_PRESS, 0, 3.0, dd_string_make(NULL, 0)));
		DD_EXPECT_EQ_U64(t, 41001, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		DD_EXPECT_EQ_U64(t, 41004, sm_table_shown_row(&a->processes, 1)->data.process.pid);

		/* Order by displayed private memory rather than the opposite order of the total working sets. */
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES, UI_DO_PRESS, 0, 4.0, dd_string_make(NULL, 0)));
		DD_EXPECT_EQ_U64(t, 41001, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		DD_EXPECT_STR(t, "2.0 MB", sm_table_shown_row(&a->processes, 0)->cells[SM_PROCESS_MEMORY]);
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES, UI_DO_PRESS, 0, 4.0, dd_string_make(NULL, 0)));
		DD_EXPECT_EQ_U64(t, 41002, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		DD_EXPECT_STR(t, "4.0 MB", sm_table_shown_row(&a->processes, 0)->cells[SM_PROCESS_MEMORY]);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
		DD_EXPECT_EQ_U64(t, 7, sm_table_shown_count(&a->network));
		DD_EXPECT_EQ_U64(t, 41001, sm_table_shown_row(&a->network, 0)->data.connection.pid);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_WINDOWS));
		DD_EXPECT_EQ_U64(t, 2, sm_table_shown_count(&a->windows));
		DD_EXPECT_EQ_U64(t, 0x1234, sm_table_shown_row(&a->windows, 0)->data.window.window_id);
		DD_EXPECT_EQ_U64(t, 0x1235, sm_table_shown_row(&a->windows, 1)->data.window.window_id);
		DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&a->windows, 1)->depth);

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_live_process_sort_and_resize(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	sm_app* a = sm_app_state();
	DD_EXPECT(t, pump_until(frame_drawn, NULL));
	ui_window_resize(pf_window_ui(SM_WINDOW), (ld_size){1100, 650}, 1.0f);
	DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
	const sm_row* first = sm_table_shown_row(&a->processes, 0);
	const uint64_t selected = first->id;
	DD_EXPECT_STR(t, "n/a", first->cells[SM_PROCESS_CPU]);
	DD_EXPECT_STR(t, "n/a", first->cells[SM_PROCESS_DISK]);
	DD_EXPECT_STR(t, "n/a", first->cells[SM_PROCESS_NETWORK]);
	DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES, UI_DO_SELECT, selected, 0, (dd_string){0}));

	const ui_snapshot* snap = NULL;
	dd_pack pack = dd_pack_alloc(t->alloc);
	if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_WINDOW), &pack, &snap)))
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
		for (size_t i = 0; i < nodes.len; ++i)
		{
			const ui_snapshot_node* h = &nodes.p[i];
			if (h->role == UI_ROLE_COLUMN_HEADER && h->parent < nodes.len && nodes.p[h->parent].id == SM_ID_PROCESSES)
			{
				DD_EXPECT(t, !dd_string_eq(ui_snapshot_string(snap, h->name), dd_string_cstr("PID")));
			}
		}
		dd_block_free(&snap->block, t->alloc);
	}
	ld_rect name = {0};
	float resized_width = 0;
	if (header_bounds(t, SM_ID_PROCESSES, "Name", &name))
	{
		const int32_t edge = name.right - 1;
		const int32_t y = (name.top + name.bottom) / 2;
		pointer(PF_IN_POINTER_DOWN, edge, y);
		const uint64_t sample_ns = a->process_sample_ns;
		sm_take_sample(a);
		DD_EXPECT_EQ_U64(t, sample_ns, a->process_sample_ns);
		pointer(PF_IN_POINTER_MOVE, edge + 35, y);
		pointer(PF_IN_POINTER_UP, edge + 35, y);
		resized_width = process_name_column(a)->width;
		ld_rect wider;
		if (header_bounds(t, SM_ID_PROCESSES, "Name", &wider))
		{
			DD_EXPECT_EQ_I64(t, name.right - name.left + 35, wider.right - wider.left);
		}
		DD_EXPECT_EQ_I64(t, -1, a->processes.sort_column);
	}

	uint64_t before = a->samples;
	DD_EXPECT(t, pump_until(sample_advanced, &before));
	static const char* const headers[] = {"CPU", "Disk I/O", "GPU", "Network"};
	for (int32_t i = 0; i < (int32_t)(sizeof headers / sizeof headers[0]); ++i)
	{
		ld_rect heading;
		if (header_bounds(t, SM_ID_PROCESSES, headers[i], &heading))
		{
			click((heading.left + heading.right) / 2, (heading.top + heading.bottom) / 2);
			DD_EXPECT_EQ_I64(t, SM_PROCESS_CPU + i, a->processes.sort_column);
			DD_EXPECT(t, !a->processes.sort_ascending);
			DD_EXPECT_EQ_U64(t, 41001 + a->samples % 2, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		}
	}
	const uint32_t leader = sm_table_shown_row(&a->processes, 0)->data.process.pid;
	before = a->samples;
	DD_EXPECT(t, pump_until(sample_advanced, &before));
	DD_EXPECT_EQ_I64(t, SM_PROCESS_NETWORK, a->processes.sort_column);
	DD_EXPECT(t, sm_table_shown_row(&a->processes, 0)->data.process.pid != leader);
	DD_EXPECT_EQ_U64(t, selected, a->processes.selected);
	DD_EXPECT_NEAR(t, 80.0, sm_table_shown_row(&a->processes, 0)->usage.gpu_percent, 1e-9);
	DD_EXPECT_STR(t, "25.3%", sm_table_shown_row(&a->processes, 0)->cells[SM_PROCESS_CPU]);
	DD_EXPECT_NEAR(t, 2097152.0, sm_table_shown_row(&a->processes, 0)->usage.bytes_per_second, 1e-9);
	DD_EXPECT_NEAR(t, 262144.0, sm_table_shown_row(&a->processes, 0)->usage.network_bytes_per_second, 1e-9);
	DD_EXPECT_NEAR(t, (double)resized_width, (double)process_name_column(a)->width, 1e-9);
	DD_EXPECT_EQ_I64(t, 0, end(t));
}

static void test_process_network_status(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	sm_app* a = sm_app_state();
	DD_EXPECT(t, pump_until(frame_drawn, NULL));
	DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
	const dd_error states[] = {{0}, {.status = DD_ACCESS_DENIED}, {0}};
	for (size_t i = 0; i < sizeof states / sizeof states[0]; ++i)
	{
		sm_views_process_network_status(a, &states[i]);
		const ui_snapshot* snap = NULL;
		dd_pack pack = dd_pack_alloc(t->alloc);
		if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_WINDOW), &pack, &snap)))
		{
			const ui_snapshot_node* notice = find_node(snap, a->main_view.view.index, SM_ID_PROCESS_NETWORK_STATUS);
			if (i == 1)
			{
				DD_EXPECT(t, notice != NULL);
				if (notice != NULL)
				{
					DD_EXPECT_STR(
						t,
						"Windows blocked process network monitoring. Run SysMate as administrator to see network usage.",
						ui_snapshot_string(snap, notice->name));
				}
			}
			else
			{
				DD_EXPECT(t, notice == NULL);
			}
			DD_EXPECT(t, find_node(snap, a->main_view.view.index, SM_ID_PROCESSES) != NULL);
			dd_block_free(&snap->block, t->alloc);
		}
	}
	DD_EXPECT_EQ_I64(t, 0, end(t));
}

static bool names_ready(sm_app* a, const void* ctx)
{
	(void)ctx;
	const sm_row* rows = (const sm_row*)a->network.rows.items;
	return a->network.rows.count >= 4 && rows[0].cells[5].len != 0 && rows[3].cells[5].len != 0;
}

static void test_network_names(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	sm_app* a = sm_app_state();
	const uint32_t view = a->main_view.view.index;
	const dd_string empty = {0};
	DD_EXPECT(t, pump_until(frame_drawn, NULL));
	DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
	DD_EXPECT(t, !a->dns.enabled && a->dns.tasks == NULL);
	DD_EXPECT_OK(t, act(view, SM_ID_NETWORK_RESOLVE, UI_DO_TOGGLE, 0, 1, empty));
	sm_refresh_network(a);
	if (DD_EXPECT(t, pump_until(names_ready, NULL)))
	{
		const sm_row* rows = (const sm_row*)a->network.rows.items;
		DD_EXPECT_STR(t, "127.0.0.1:443", rows[0].cells[2]);
		DD_EXPECT_STR(t, "localhost", rows[0].cells[5]);
		DD_EXPECT(t, rows[0].dns_slot == rows[1].dns_slot && rows[0].dns_slot != rows[3].dns_slot);
		DD_EXPECT_EQ_U64(t, 0, rows[2].dns_slot);
		DD_EXPECT_STR(t, "::1", dd_string_cstr(a->dns.entries[rows[3].dns_slot - 1].address));
		DD_EXPECT_OK(t, act(view, SM_ID_NETWORK_FILTER, UI_DO_SET_TEXT, 0, 0, dd_string_cstr("localhost")));
		DD_EXPECT_EQ_U64(t, 5, sm_table_shown_count(&a->network));
		sm_refresh_network(a);
		DD_EXPECT(t, names_ready(a, NULL));
	}
	DD_EXPECT_OK(t, act(view, SM_ID_NETWORK_RESOLVE, UI_DO_TOGGLE, 0, 0, empty));
	DD_EXPECT(t, !a->dns.enabled && !names_ready(a, NULL));
	DD_EXPECT_EQ_I64(t, 0, end(t));
}

static void test_network_failed_text(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	sm_app* a = sm_app_state();
	DD_EXPECT(t, pump_until(frame_drawn, NULL));
	DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
	/* The listing a failed read leaves: empty, and marked as failed. */
	a->network.rows.count = 0;
	sm_table_finish(&a->network, dd_string_make(NULL, 0));
	a->network_failed = true;
	sm_views_rebind(a, SM_TAB_NETWORK);
	const ui_snapshot* snap = NULL;
	dd_pack pack = dd_pack_alloc(t->alloc);
	if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_WINDOW), &pack, &snap)))
	{
		const ui_snapshot_node* empty = find_node(snap, a->main_view.view.index, SM_ID_NETWORK_EMPTY);
		if (DD_EXPECT(t, empty != NULL))
		{
			DD_EXPECT_STR(t, "The connection list could not be read", ui_snapshot_string(snap, empty->name));
		}
		dd_block_free(&snap->block, t->alloc);
	}
	DD_EXPECT_EQ_I64(t, 0, end(t));
}

/* A command's bit in the masks below. */
#define COMMAND_BIT(command) (UINT64_C(1) << ((command) - 1))

static uint64_t open_menu_commands(dd_test* t)
{
	const ui_snapshot* snap = NULL;
	dd_pack pack = dd_pack_alloc(t->alloc);
	uint64_t commands = 0;
	if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_WINDOW), &pack, &snap)))
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
		for (size_t i = 0; i < nodes.len; ++i)
		{
			const ui_snapshot_node* n = &nodes.p[i];
			if (n->role == UI_ROLE_MENU_ITEM && n->surface != 0)
			{
				DD_EXPECT(t, n->command <= SM_COMMANDS);
				if (n->command == 0)
				{
					/* The one row that is no command opens the options. */
					DD_EXPECT_STR(t, "Options", ui_snapshot_string(snap, n->name));
				}
				if (n->command > 0 && n->command <= SM_COMMANDS)
				{
					commands |= COMMAND_BIT(n->command);
				}
			}
		}
		dd_block_free(&snap->block, t->alloc);
	}
	return commands;
}

static void test_flat_application_menu(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	sm_app* a = sm_app_state();
	DD_EXPECT(t, pump_until(frame_drawn, NULL));
	DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
	const ui_snapshot* snap = NULL;
	dd_pack pack = dd_pack_alloc(t->alloc);
	if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_WINDOW), &pack, &snap)))
	{
		const ui_snapshot_node* menu = find_node(snap, a->main_view.view.index, SM_ID_MENU);
		const ui_snapshot_node* tabs = find_node(snap, a->main_view.view.index, SM_ID_TABS);
		if (DD_EXPECT(t, menu != NULL && tabs != NULL))
		{
			DD_EXPECT_STR(t, "Menu", ui_snapshot_string(snap, menu->name));
			DD_EXPECT(t, menu->y + menu->height <= tabs->y);
			DD_EXPECT(t, menu->x > tabs->x + tabs->width / 2);
			click(menu->x + menu->width / 2, menu->y + menu->height / 2);
		}
		dd_block_free(&snap->block, t->alloc);
	}
	const uint64_t flat_commands = (COMMAND_BIT(SM_CMD_REPORT_ISSUE + 1) - 1) | COMMAND_BIT(SM_CMD_VIEW_STARTUP) |
	                               COMMAND_BIT(SM_CMD_VIEW_CLEANUP) | COMMAND_BIT(SM_CMD_VIEW_COMPACT) |
	                               COMMAND_BIT(SM_CMD_EXPORT_LIST) | COMMAND_BIT(SM_CMD_EXPORT_SNAPSHOT) |
	                               (sm_has_tray() ? COMMAND_BIT(SM_CMD_HIDE) : 0);
	DD_EXPECT_EQ_U64(t, flat_commands, open_menu_commands(t));
	send_key(PF_KEY_ESCAPE, 0);
	DD_EXPECT_EQ_U64(t, 0, open_menu_commands(t));

	ld_rect heading;
	if (header_bounds(t, SM_ID_PROCESSES, "Name", &heading))
	{
		click((heading.left + heading.right) / 2, (heading.top + heading.bottom) / 2);
	}
	DD_EXPECT_EQ_U64(t, SM_ID_PROCESSES, a->main_view.view.focus);
	send_key(PF_KEY_MENU, 0);
	DD_EXPECT_EQ_U64(t, flat_commands, open_menu_commands(t));
	send_key(PF_KEY_ESCAPE, 0);

	DD_EXPECT(t, ui_focus(&a->main_view.view, SM_ID_PROCESSES_FILTER));
	DD_EXPECT_EQ_U64(t, SM_ID_PROCESSES_FILTER, a->main_view.view.focus);
	send_key(PF_KEY_MENU, 0);
	DD_EXPECT_EQ_U64(t, flat_commands, open_menu_commands(t));
	send_key(PF_KEY_ESCAPE, 0);
	DD_EXPECT_EQ_U64(t, 0, open_menu_commands(t));
	send_key(PF_KEY_F10, PF_MOD_SHIFT);
	DD_EXPECT_EQ_U64(t, flat_commands, open_menu_commands(t));
	send_key(PF_KEY_ESCAPE, 0);
	DD_EXPECT_EQ_I64(t, 0, end(t));
}

/* The Windows tab is there only where the system lists other programs' windows: without fixtures, the tab, its command,
   tab cycling and the menu all follow sm_lists_windows(). */
static void test_windows_tab_where_listed(dd_test* t)
{
	if (!begin_as(t, false))
	{
		return;
	}
	sm_app* a = sm_app_state();
	ui_window* w = pf_window_ui(SM_WINDOW);
	const bool listed = sm_lists_windows();
	const bool lighting = sm_lighting_supported();
	const uint64_t view_windows = COMMAND_BIT(SM_CMD_VIEW_WINDOWS);
	DD_EXPECT(t, pump_until(frame_drawn, NULL));
	DD_EXPECT(t, listed == sm_shows_windows(a));
	DD_EXPECT(t, lighting == sm_shows_lighting(a));

	DD_EXPECT_STATUS(t, listed ? DD_OK : DD_NOT_FOUND, select_tab(a, SM_TAB_WINDOWS));
	DD_EXPECT_EQ_U64(t, (uint64_t)(listed ? SM_TAB_WINDOWS : SM_TAB_PERFORMANCE), a->tab);

	DD_EXPECT_OK(t, select_tab(a, SM_TAB_PERFORMANCE));
	DD_EXPECT_STATUS(t, listed ? DD_OK : DD_ACCESS_DENIED, ui_command_run(w, SM_CMD_VIEW_WINDOWS, 0, UI_VIA_TEST));
	DD_EXPECT_EQ_U64(t, (uint64_t)(listed ? SM_TAB_WINDOWS : SM_TAB_PERFORMANCE), a->tab);

	DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
	DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_NEXT_TAB, 0, UI_VIA_TEST));
	DD_EXPECT_EQ_U64(t, (uint64_t)(listed ? SM_TAB_WINDOWS : lighting ? SM_TAB_LIGHTING : SM_TAB_STARTUP), a->tab);
	DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_PREVIOUS_TAB, 0, UI_VIA_TEST));
	DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_NETWORK, a->tab);

	const ui_snapshot* snap = NULL;
	dd_pack pack = dd_pack_alloc(t->alloc);
	if (DD_EXPECT_OK(t, ui_window_snapshot(w, &pack, &snap)))
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
		size_t tabs = 0;
		bool windows_tab = false;
		for (size_t i = 0; i < nodes.len; ++i)
		{
			if (nodes.p[i].role == UI_ROLE_TAB)
			{
				++tabs;
				windows_tab |= dd_string_eq(ui_snapshot_string(snap, nodes.p[i].name), dd_string_cstr("Windows"));
			}
		}
		DD_EXPECT_EQ_U64(t, SM_TAB_COUNT - (listed ? 0u : 1u) - (lighting ? 0u : 1u), tabs);
		DD_EXPECT(t, windows_tab == listed);
		const ui_snapshot_node* menu = find_node(snap, a->main_view.view.index, SM_ID_MENU);
		DD_EXPECT(t, menu != NULL);
		if (menu != NULL)
		{
			click(menu->x + menu->width / 2, menu->y + menu->height / 2);
		}
		dd_block_free(&snap->block, t->alloc);
	}
	const uint64_t commands = open_menu_commands(t);
	DD_EXPECT(t, commands != 0);
	DD_EXPECT(t, ((commands & view_windows) != 0) == listed);
	send_key(PF_KEY_ESCAPE, 0);
	DD_EXPECT_EQ_I64(t, 0, end(t));
}

static void test_selection_and_refresh_identity(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		const sm_row* alpha;
		uint64_t alpha_id;
		const sm_row* selected;
		const sm_row* win_row;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		alpha = sm_table_shown_row(&a->processes, 2);
		DD_EXPECT(t, alpha != NULL && alpha->data.process.pid == 41002);
		alpha_id = alpha != NULL ? alpha->id : 0;
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES, UI_DO_SELECT, alpha_id, 0.0,
		                    dd_string_make(NULL, 0)));
		selected = sm_table_selected_row(&a->processes);
		DD_EXPECT(t, selected != NULL && selected->id == alpha_id && selected->data.process.pid == 41002);
		DD_EXPECT(t, (a->command_states[SM_CMD_KILL - 1] & UI_COMMAND_DISABLED) == 0);

		/* Refreshing preserves selection by row identity. */
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_REFRESH, 0, UI_VIA_TEST));
		selected = sm_table_selected_row(&a->processes);
		DD_EXPECT(t, selected != NULL && selected->id == alpha_id && selected->data.process.pid == 41002);

		/* Selecting the fixture window populates its properties; only Windows offers Close Window. */
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_WINDOWS));
		win_row = sm_table_shown_row(&a->windows, 0);
		if (DD_EXPECT(t, win_row != NULL))
		{
			DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_WINDOWS, UI_DO_SELECT, win_row->id, 0.0,
			                    dd_string_make(NULL, 0)));
			DD_EXPECT_EQ_U64(t, 11, sm_table_shown_count(&a->properties));
			const uint8_t close_state = a->command_states[SM_CMD_CLOSE_WINDOW - 1];
#if defined(_WIN32)
			DD_EXPECT(t, (close_state & (UI_COMMAND_DISABLED | UI_COMMAND_HIDDEN)) == 0);
#else
			DD_EXPECT(t, (close_state & UI_COMMAND_HIDDEN) != 0);
			DD_EXPECT_STATUS(t, DD_ACCESS_DENIED, ui_command_run(w, SM_CMD_CLOSE_WINDOW, 0, UI_VIA_TEST));
			DD_EXPECT(t, !a->dialog_open);
#endif
		}
		DD_EXPECT(t, (a->command_states[SM_CMD_KILL - 1] & UI_COMMAND_DISABLED) != 0);

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_filter_utf8_and_input(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_FOCUS_FILTER, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, SM_ID_PROCESSES_FILTER, a->main_view.view.focus);

		/* Type UTF-8 characters into the focused filter, delete one, and replace with Ctrl+A. */
		send_text("a");
		send_text("\xC3\xA9");
		send_text("\xE7\x8C\xAB");
		DD_EXPECT_STR(t, "a\xC3\xA9\xE7\x8C\xAB", sm_filter_of(a, SM_TAB_PROCESSES));
		send_key(PF_KEY_LEFT, PF_MOD_SHIFT);
		send_key(PF_KEY_BACKSPACE, 0);
		DD_EXPECT_STR(t, "a\xC3\xA9", sm_filter_of(a, SM_TAB_PROCESSES));
		send_key('A', PF_MOD_CTRL);
		send_text("x");
		DD_EXPECT_STR(t, "x", sm_filter_of(a, SM_TAB_PROCESSES));

		/* Filter through ui_window_act and verify row counts and empty label visibility. */
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES_FILTER, UI_DO_SET_TEXT, 0, 0.0,
		                    dd_string_cstr("\xC3\xA9")));
		DD_EXPECT_EQ_U64(t, 2, sm_table_shown_count(&a->processes));
		DD_EXPECT_EQ_U64(t, 41001, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		DD_EXPECT_EQ_U64(t, 41004, sm_table_shown_row(&a->processes, 1)->data.process.pid);

		/* A match's parent shows with it, though the filter does not match the parent. */
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES_FILTER, UI_DO_SET_TEXT, 0, 0.0,
		                    dd_string_cstr("beta")));
		DD_EXPECT_EQ_U64(t, 2, sm_table_shown_count(&a->processes));
		DD_EXPECT_EQ_U64(t, 41001, sm_table_shown_row(&a->processes, 0)->data.process.pid);

		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES_FILTER, UI_DO_SET_TEXT, 0, 0.0,
		                    dd_string_cstr("no-such-process")));
		DD_EXPECT_EQ_U64(t, 0, sm_table_shown_count(&a->processes));
		DD_EXPECT(t, (a->main_view.processes_empty.label.control.flags & UI_HIDDEN) == 0);

		DD_EXPECT_OK(t,
		             act(a->main_view.view.index, SM_ID_PROCESSES_FILTER, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr("")));
		DD_EXPECT_EQ_U64(t, 3, sm_table_shown_count(&a->processes));
		DD_EXPECT(t, (a->main_view.processes_empty.label.control.flags & UI_HIDDEN) != 0);

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_context_menu_and_dialog_cancel(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		const sm_row* first;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		first = sm_table_shown_row(&a->processes, 0);
		if (!DD_EXPECT(t, first != NULL))
		{
			DD_EXPECT_EQ_I64(t, 0, end(t));
			return;
		}
		DD_EXPECT_OK(t, act(a->main_view.view.index, SM_ID_PROCESSES, UI_DO_CONTEXT, first->id, 0.0,
		                    dd_string_make(NULL, 0)));
		DD_EXPECT_EQ_U64(t, first->id, a->processes.selected);
		DD_EXPECT_EQ_U64(t, SM_ID_PROCESSES, a->main_view.menu_control);
		DD_EXPECT_EQ_U64(t, first->id, a->main_view.menu_item);
		send_key(PF_KEY_ESCAPE, 0);
		pump_for(30);

		/* Pressing Kill Process opens the modal confirm dialog; Escape/Cancel dismisses it without killing. */
		DD_EXPECT_OK(t,
		             act(a->main_view.view.index, SM_ID_PROCESSES_KILL, UI_DO_PRESS, 0, 0.0, dd_string_make(NULL, 0)));
		DD_EXPECT(t, a->dialog_open);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_ASK_KILL, a->question.ask);

		DD_EXPECT_OK(t, act(a->dialog_view.view.index, 0, UI_DO_DISMISS, 0, 0.0, dd_string_make(NULL, 0)));
		DD_EXPECT(t, pump_until(dialog_closed, NULL));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_ASK_NONE, a->question.ask);
		DD_EXPECT_EQ_U64(t, 3, sm_table_shown_count(&a->processes));

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_window_resize_and_close(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		dd_pack pack = dd_pack_alloc(t->alloc);
		const ui_snapshot* snap = NULL;
		bool going = true;
		uint32_t passes;
		pf_window_info info = {0};
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info));
		DD_EXPECT_OK(t, pf_window_set_size(SM_WINDOW, (ld_size){SM_MIN_WIDTH, SM_MIN_HEIGHT}));
		DD_EXPECT(t, pump_until(frame_drawn, &info.frames));

		for (uint32_t i = 0; i < SM_CHARTS; ++i)
		{
			const ld_rectf card = a->main_view.cards[i].box.control.bounds;
			const ld_rectf chart = a->main_view.cards[i].chart.control.bounds;
			if (DD_EXPECT(t, chart.width > 0 && chart.height > 0))
			{
				DD_EXPECT(t, chart.y + chart.height <= card.y + card.height &&
				                 card.y + card.height <= SM_MIN_HEIGHT + 1.0f);
			}
			else
			{
				dd_test_note(t, "a Performance chart is empty after resize");
			}
		}

		if (DD_EXPECT_OK(t, ui_window_snapshot(w, &pack, &snap)) && snap != NULL)
		{
			const ui_snapshot_node* tabs = find_node(snap, a->main_view.view.index, SM_ID_TABS);
			const ui_snapshot_node* pages = find_node(snap, a->main_view.view.index, SM_ID_PAGES);
			DD_EXPECT(t, tabs != NULL && tabs->width > 0 && tabs->height > 0);
			if (tabs != NULL)
			{
				DD_EXPECT(t, (tabs->state & UI_STATE_SCROLLABLE) == 0);
			}
			DD_EXPECT(t, pages != NULL && pages->width > 0 && pages->height > 0);
			const ui_snapshot_node* maximise = find_node(snap, a->main_view.view.index, SM_ID_MAXIMISE);
			const ui_snapshot_node* close = find_node(snap, a->main_view.view.index, SM_ID_CAPTION_CLOSE);
			if (DD_EXPECT(t, maximise != NULL && close != NULL && tabs != NULL))
			{
				DD_EXPECT_NEAR(t, tabs->x + tabs->width, close->x + close->width, 1.0);
				DD_EXPECT(t, close->y + close->height <= tabs->y);
				const ld_point zoom = {maximise->x + maximise->width / 2, maximise->y + maximise->height / 2};
				const ld_point drag = {tabs->x + 10, zoom.y};
				const ld_point artwork = {tabs->x / 2, zoom.y};
				DD_EXPECT_EQ_U64(t, PF_HIT_MAXIMISE, pf_window_hit(SM_WINDOW, zoom));
				DD_EXPECT_EQ_U64(t, PF_HIT_CAPTION, pf_window_hit(SM_WINDOW, drag));
				DD_EXPECT_EQ_U64(t, PF_HIT_CAPTION, pf_window_hit(SM_WINDOW, artwork));
			}
			dd_block_free(&snap->block, t->alloc);
		}

		DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info));
		const ld_point corner = {info.size.width - 1, info.size.height - 1};
		DD_EXPECT_EQ_U64(t, PF_HIT_RESIZE_BOTTOM_RIGHT, pf_window_hit(SM_WINDOW, corner));
		for (sm_tab tab = SM_TAB_PROCESSES; tab <= SM_TAB_WINDOWS; ++tab)
		{
			DD_EXPECT_OK(t, pf_window_get(SM_WINDOW, &info));
			DD_EXPECT_OK(t, select_tab(a, tab));
			DD_EXPECT(t, pump_until(frame_drawn, &info.frames));
			const sm_main_view* v = &a->main_view;
			const sm_bar* bar = tab == SM_TAB_PROCESSES ? &v->processes_bar
			                    : tab == SM_TAB_NETWORK ? &v->network_bar
			                                            : &v->windows_bar;
			const ld_rectf row = bar->row.control.bounds;
			const ld_rectf last = bar->buttons[tab == SM_TAB_NETWORK ? 0 : 3].control.bounds;
			DD_EXPECT(t, row.height > 0 && row.x >= 12 && row.y + row.height <= v->root.control.bounds.height - 12);
			DD_EXPECT(t, last.x + last.width <= v->root.control.bounds.width - 12);
			const ld_point filter = {(int32_t)((double)bar->filter.control.bounds.x * info.scale) + 1,
			                         (int32_t)((double)(row.y + row.height - 1) * info.scale)};
			DD_EXPECT_EQ_U64(t, PF_HIT_CLIENT, pf_window_hit(SM_WINDOW, filter));
		}

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		const sm_main_view* main_view = &a->main_view;
		const int32_t widths[] = {800, 480, 1000};
		for (size_t i = 0; i < sizeof widths / sizeof widths[0]; ++i)
		{
			ui_window_resize(w, (ld_size){widths[i], 700}, 1.0f);
			if (DD_EXPECT_OK(t, ui_window_snapshot(w, &pack, &snap)) && snap != NULL)
			{
				const sm_bar* bar = &main_view->processes_bar;
				const ld_rectf kill = bar->buttons[3].control.bounds;
				DD_EXPECT(t, (main_view->app_name.control.bounds.width > 0) == (i != 1));
				DD_EXPECT(t, main_view->app_icon.control.bounds.width > 0 && main_view->menu.control.bounds.width > 0);
				DD_EXPECT(t, bar->buttons[1].control.bounds.width > 0 && bar->buttons[2].control.bounds.width > 0);
				DD_EXPECT(t, (kill.y > bar->buttons[0].control.bounds.y) == (i == 1));
				DD_EXPECT(t, bar->filter.control.bounds.width >= 100 && kill.width > 0 &&
				                 kill.x + kill.width <= (float)widths[i]);
				dd_block_free(&snap->block, t->alloc);
			}
		}
		ui_window_resize(w, (ld_size){0, 0}, 1.0f);
		(void)pf_pump(10);
		DD_EXPECT_OK(t, pf_window_close(SM_WINDOW));
		for (passes = 0; passes < 200 && going; ++passes)
		{
			going = pf_pump(10);
		}
		DD_EXPECT(t, !going);
		DD_EXPECT(t, !pf_window_exists(SM_WINDOW));
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* The rows a list control shows once a frame has laid it out: a closed row hides those below it. */
static uint32_t rows_in_view(const ui_table_state* table)
{
	pf_window_info info;
	uint64_t frames = 0;
	if (pf_window_get(SM_WINDOW, &info) == DD_OK)
	{
		frames = info.frames;
	}
	(void)pump_until(frame_drawn, &frames);
	return table->items.shown;
}

/* Processes and windows list as trees: a child process under its parent, open by default; a child window under its
   own, closed by default. Closing and opening a row survives a refresh, selecting or filtering for a hidden row opens
   the rows above it, and Close Window refuses a child window, whose WM_CLOSE would destroy it under its application. */
static void test_tree_collapse_expand(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		const uint32_t view = a->main_view.view.index;
		const dd_string none = dd_string_make(NULL, 0);
		const sm_row* row;
		uint64_t zeta_id = 0;
		uint64_t top_id = 0;
		uint64_t child_id = 0;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		row = sm_table_shown_row(&a->processes, 0);
		if (DD_EXPECT(t, row != NULL && row->data.process.pid == 41001))
		{
			zeta_id = row->id;
		}
		DD_EXPECT(t, sm_expansion_is_open(&a->process_tree, zeta_id));
		DD_EXPECT_EQ_U64(t, 3, rows_in_view(&a->main_view.processes));
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES, UI_DO_COLLAPSE, zeta_id, 0.0, none));
		DD_EXPECT(t, !sm_expansion_is_open(&a->process_tree, zeta_id));
		DD_EXPECT_EQ_U64(t, 2, rows_in_view(&a->main_view.processes));
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_REFRESH, 0, UI_VIA_TEST));
		DD_EXPECT(t, !sm_expansion_is_open(&a->process_tree, zeta_id));
		DD_EXPECT_EQ_U64(t, 2, rows_in_view(&a->main_view.processes));
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES, UI_DO_EXPAND, zeta_id, 0.0, none));
		DD_EXPECT(t, sm_expansion_is_open(&a->process_tree, zeta_id));
		DD_EXPECT_EQ_U64(t, 3, rows_in_view(&a->main_view.processes));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
		const sm_row* owner = sm_table_shown_row(&a->network, 0);
		if (DD_EXPECT(t, owner != NULL && owner->kind == SM_KIND_OWNER))
		{
			const uint64_t id = owner->id;
			DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&a->network, 1)->depth);
			DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&a->network, 2)->depth);
			DD_EXPECT_STR(t, "Unknown process", sm_table_shown_row(&a->network, 3)->cells[0]);
			DD_EXPECT_OK(t, act(view, SM_ID_NETWORK, UI_DO_COLLAPSE, id, 0.0, none));
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_REFRESH, 0, UI_VIA_TEST));
			DD_EXPECT_EQ_U64(t, 5, rows_in_view(&a->main_view.network));
			DD_EXPECT_OK(t, act(view, SM_ID_NETWORK_FILTER, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr(":80")));
			DD_EXPECT_EQ_U64(t, 2, rows_in_view(&a->main_view.network));
			DD_EXPECT_EQ_U64(t, id, sm_table_shown_row(&a->network, 0)->id);
		}

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_WINDOWS));
		row = sm_table_shown_row(&a->windows, 0);
		if (DD_EXPECT(t, row != NULL && row->data.window.window_id == 0x1234))
		{
			top_id = row->id;
		}
		row = sm_table_shown_row(&a->windows, 1);
		if (DD_EXPECT(t, row != NULL && row->data.window.window_id == 0x1235))
		{
			child_id = row->id;
		}
		DD_EXPECT(t, !sm_expansion_is_open(&a->window_tree, top_id));
		DD_EXPECT_EQ_U64(t, 1, rows_in_view(&a->main_view.windows));

		/* Selecting the hidden child opens its parent. */
		DD_EXPECT_OK(t, act(view, SM_ID_WINDOWS, UI_DO_SELECT, child_id, 0.0, none));
		DD_EXPECT_EQ_U64(t, child_id, a->windows.selected);
		DD_EXPECT(t, sm_expansion_is_open(&a->window_tree, top_id));
		DD_EXPECT_EQ_U64(t, 2, rows_in_view(&a->main_view.windows));
		DD_EXPECT(t, (a->command_states[SM_CMD_CLOSE_WINDOW - 1] & (UI_COMMAND_DISABLED | UI_COMMAND_HIDDEN)) != 0);
		DD_EXPECT_STATUS(t, DD_ACCESS_DENIED, ui_command_run(w, SM_CMD_CLOSE_WINDOW, 0, UI_VIA_TEST));
		DD_EXPECT(t, !a->dialog_open);

		/* Filtering for the closed child shows it under its opened parent. */
		DD_EXPECT_OK(t, act(view, SM_ID_WINDOWS, UI_DO_COLLAPSE, top_id, 0.0, none));
		DD_EXPECT(t, !sm_expansion_is_open(&a->window_tree, top_id));
		DD_EXPECT_EQ_U64(t, 1, rows_in_view(&a->main_view.windows));
		DD_EXPECT_OK(t, act(view, SM_ID_WINDOWS_FILTER, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr("Child")));
		DD_EXPECT_EQ_U64(t, 2, sm_table_shown_count(&a->windows));
		DD_EXPECT(t, sm_expansion_is_open(&a->window_tree, top_id));
		DD_EXPECT_EQ_U64(t, 2, rows_in_view(&a->main_view.windows));

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* Go to Window and Go to Process link a process and its windows: the other tab shown with its list taken afresh, the
   row selected and made the list's cursor, and the filter that hid it cleared. A process's top-level window comes
   before its child, and a link with nowhere to land says so and moves nothing. */
static void test_links_between_processes_and_windows(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		const uint32_t view = a->main_view.view.index;
		const dd_string none = dd_string_make(NULL, 0);
		const uint8_t off = UI_COMMAND_DISABLED | UI_COMMAND_HIDDEN;
		const sm_row* row;
		uint64_t zeta_id = 0;
		uint64_t alpha_id = 0;
		uint64_t child_id = 0;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		row = sm_table_shown_row(&a->processes, 0);
		if (DD_EXPECT(t, row != NULL && row->data.process.pid == 41001))
		{
			zeta_id = row->id;
		}
		row = sm_table_shown_row(&a->processes, 2);
		if (DD_EXPECT(t, row != NULL && row->data.process.pid == 41002))
		{
			alpha_id = row->id;
		}
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES, UI_DO_SELECT, zeta_id, 0.0, none));
		DD_EXPECT(t, (a->command_states[SM_CMD_GO_TO_WINDOW - 1] & off) == 0);
		DD_EXPECT(t, (a->command_states[SM_CMD_GO_TO_PROCESS - 1] & UI_COMMAND_DISABLED) != 0);
		DD_EXPECT_STATUS(t, DD_ACCESS_DENIED, ui_command_run(w, SM_CMD_GO_TO_PROCESS, 0, UI_VIA_TEST));

		/* The process's top-level window, not its child. */
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_GO_TO_WINDOW, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_WINDOWS, a->tab);
		row = sm_table_selected_row(&a->windows);
		DD_EXPECT(t, row != NULL && row->data.window.window_id == 0x1234);
		DD_EXPECT_EQ_U64(t, a->windows.selected, a->main_view.windows.items.focus);
		DD_EXPECT_EQ_U64(t, SM_ID_WINDOWS, a->main_view.view.focus);
		DD_EXPECT(t, (a->command_states[SM_CMD_GO_TO_PROCESS - 1] & off) == 0);
		DD_EXPECT(t, (a->command_states[SM_CMD_GO_TO_WINDOW - 1] & UI_COMMAND_DISABLED) != 0);

		/* From the child window back to its process, through a Processes filter that hides it. */
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES_FILTER, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr("alpha")));
		DD_EXPECT_EQ_U64(t, 1, sm_table_shown_count(&a->processes));
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_WINDOWS));
		row = sm_table_shown_row(&a->windows, 1);
		if (DD_EXPECT(t, row != NULL && row->data.window.window_id == 0x1235))
		{
			child_id = row->id;
		}
		DD_EXPECT_OK(t, act(view, SM_ID_WINDOWS, UI_DO_SELECT, child_id, 0.0, none));
		DD_EXPECT_OK(t, act(view, SM_ID_WINDOWS_PROCESS, UI_DO_PRESS, 0, 0.0, none));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PROCESSES, a->tab);
		DD_EXPECT_EQ_U64(t, 0, sm_filter_of(a, SM_TAB_PROCESSES).len);
		DD_EXPECT_EQ_U64(t, 0, strlen(a->main_view.processes_bar.filter_text));
		DD_EXPECT_EQ_U64(t, 3, sm_table_shown_count(&a->processes));
		DD_EXPECT_EQ_U64(t, zeta_id, a->processes.selected);
		DD_EXPECT_EQ_U64(t, zeta_id, a->main_view.processes.items.focus);

		/* A process with no window says so, and stays where it is. */
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES, UI_DO_SELECT, alpha_id, 0.0, none));
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES_WINDOW, UI_DO_PRESS, 0, 0.0, none));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PROCESSES, a->tab);
		DD_EXPECT_EQ_U64(t, alpha_id, a->processes.selected);
		DD_EXPECT(t, a->message_open);
		DD_EXPECT_OK(t, act(a->message_view.view.index, 0, UI_DO_DISMISS, 0, 0.0, none));
		DD_EXPECT(t, pump_until(message_closed, NULL));

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* The finder let go over a window lands on it as a link does: the Windows tab shown with its list taken afresh, the row
   selected and made the list's cursor, and a filter that hid it cleared; a window gone since is said to be gone. Only
   the pointer drags the finder - an agent's press on it starts no find. */
static void test_pick_window(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		const uint32_t view = a->main_view.view.index;
		const dd_string none = dd_string_make(NULL, 0);
		const sm_row* row;
		uint64_t selected;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		/* A child window, from another tab. */
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		sm_pick_window(a, 0x1235);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_WINDOWS, a->tab);
		row = sm_table_selected_row(&a->windows);
		DD_EXPECT(t, row != NULL && row->data.window.window_id == 0x1235);
		DD_EXPECT_EQ_U64(t, a->windows.selected, a->main_view.windows.items.focus);
		DD_EXPECT_EQ_U64(t, SM_ID_WINDOWS, a->main_view.view.focus);

		/* Through a filter that hides it. */
		DD_EXPECT_OK(t, act(view, SM_ID_WINDOWS_FILTER, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr("zzz")));
		DD_EXPECT_EQ_U64(t, 0, sm_table_shown_count(&a->windows));
		sm_pick_window(a, 0x1234);
		DD_EXPECT_EQ_U64(t, 0, sm_filter_of(a, SM_TAB_WINDOWS).len);
		DD_EXPECT_EQ_U64(t, 0, strlen(a->main_view.windows_bar.filter_text));
		row = sm_table_selected_row(&a->windows);
		DD_EXPECT(t, row != NULL && row->data.window.window_id == 0x1234);
		DD_EXPECT_EQ_U64(t, a->windows.selected, a->main_view.windows.items.focus);

		/* A window gone since: said, and the selection kept. */
		selected = a->windows.selected;
		sm_pick_window(a, 0x9999);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_WINDOWS, a->tab);
		DD_EXPECT_EQ_U64(t, selected, a->windows.selected);
		DD_EXPECT(t, a->message_open);
		DD_EXPECT_OK(t, act(a->message_view.view.index, 0, UI_DO_DISMISS, 0, 0.0, none));
		DD_EXPECT(t, pump_until(message_closed, NULL));

		if (sm_can_find_windows())
		{
			const ui_snapshot* snap = NULL;
			dd_pack pack = dd_pack_alloc(t->alloc);
			if (DD_EXPECT_OK(t, ui_window_snapshot(w, &pack, &snap)))
			{
				const ui_snapshot_node* finder = find_node(snap, view, SM_ID_WINDOWS_FINDER);
				if (DD_EXPECT(t, finder != NULL && finder->width > 0 && finder->height > 0))
				{
					ui_input in;
					memset(&in, 0, sizeof in);
					in.via = (uint16_t)UI_VIA_AGENT;
					in.button = (uint16_t)UI_POINTER_LEFT;
					in.at.x = (float)finder->x + (float)finder->width * 0.5f;
					in.at.y = (float)finder->y + (float)finder->height * 0.5f;
					in.kind = (uint16_t)UI_IN_POINTER_MOVE;
					(void)ui_window_input(w, &in);
					in.kind = (uint16_t)UI_IN_POINTER_DOWN;
					in.clicks = 1;
					(void)ui_window_input(w, &in);
					DD_EXPECT_EQ_U64(t, 1, a->main_view.windows_finder.captured);
					DD_EXPECT(t, !a->main_view.finding);
					in.kind = (uint16_t)UI_IN_POINTER_UP;
					(void)ui_window_input(w, &in);
					DD_EXPECT_EQ_U64(t, 0, a->main_view.windows_finder.captured);
					DD_EXPECT(t, !a->main_view.finding);
					DD_EXPECT_EQ_U64(t, 0, strlen(a->main_view.found_text));
					DD_EXPECT_EQ_U64(t, selected, a->windows.selected);
				}
				dd_block_free(&snap->block, t->alloc);
			}
		}

		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_lighting_tab_and_sync(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		const uint32_t view = a->main_view.view.index;
		dd_pack pack = dd_pack_alloc(t->alloc);
		const ui_snapshot* snap = NULL;
		size_t palette_count = 0;
		const sm_rgb_color* palette = sm_lighting_palette(&palette_count);
		const sm_row* keyboard;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_LIGHTING));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_LIGHTING, a->tab);
		DD_EXPECT_EQ_U64(t, 3, sm_table_shown_count(&a->lighting));
		DD_EXPECT(t, sm_table_selected_row(&a->lighting) != NULL);
		DD_EXPECT(t, a->lighting_has_draft);
		const sm_row* keyboard_row = sm_table_shown_row(&a->lighting, 0);
		const sm_row* mouse_row = sm_table_shown_row(&a->lighting, 1);
		const sm_row* chassis_row = sm_table_shown_row(&a->lighting, 2);
		if (DD_EXPECT(t, keyboard_row != NULL && mouse_row != NULL && chassis_row != NULL))
		{
			DD_EXPECT(t, keyboard_row->icon != 0 && mouse_row->icon != 0 && chassis_row->icon != 0);
			DD_EXPECT(t, keyboard_row->icon != mouse_row->icon && keyboard_row->icon != chassis_row->icon &&
			                 mouse_row->icon != chassis_row->icon);
			const uint64_t keyboard_id = keyboard_row->id;
			const uint64_t mouse_id = mouse_row->id;
			sm_select_lighting(a, mouse_id);
			sm_refresh_lighting(a);
			DD_EXPECT_EQ_U64(t, mouse_id, a->lighting.selected);
			const sm_row* selected = sm_table_selected_row(&a->lighting);
			if (DD_EXPECT(t, selected != NULL))
			{
				DD_EXPECT_STR(t, "Connected (fixture)", selected->data.lighting.status_text);
			}
			sm_select_lighting(a, keyboard_id);
		}

		if (DD_EXPECT_OK(t, ui_window_snapshot(w, &pack, &snap)) && snap != NULL)
		{
			const ui_snapshot_node* palette_node = find_node(snap, view, SM_ID_LIGHTING_PALETTE);
			const ui_snapshot_node* mode = find_node(snap, view, SM_ID_LIGHTING_MODE);
			const ui_snapshot_node* color = find_node(snap, view, SM_ID_LIGHTING_COLOR);
			const ui_snapshot_node* hex = find_node(snap, view, SM_ID_LIGHTING_HEX);
			const ui_snapshot_node* reactive = find_node(snap, view, SM_ID_LIGHTING_REACTIVE);
			DD_EXPECT(t, palette_node != NULL && palette_node->width > 0 && palette_node->height > 0);
			DD_EXPECT(t, mode != NULL && color != NULL && hex != NULL && reactive != NULL);
			DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_RESCAN) != NULL);
			DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_APPLY) != NULL);
			DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_SYNC) != NULL);
			DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_OFF) == NULL);
			dd_block_free(&snap->block, t->alloc);
		}

		/* A real pointer click changes only the draft until the Apply command. */
		DD_EXPECT(t, palette_count == SM_LIGHTING_PALETTE_COUNT);
		if (DD_EXPECT(t, click_swatch(t, a, 10)))
		{
			/* The form's rows span the panel, so their labels line up. */
			const sm_main_view* v = &a->main_view;
			const ld_rectf panel = v->lighting_palette.control.bounds;
			const ld_rectf rows[] = {v->lighting_mode_row.control.bounds, v->lighting_color_row.control.bounds,
			                         v->lighting_brightness_row.control.bounds,
			                         v->lighting_reactive_row.control.bounds};
			for (size_t r = 0; r < sizeof rows / sizeof rows[0]; ++r)
			{
				DD_EXPECT_NEAR(t, panel.x, rows[r].x, 0.5);
				DD_EXPECT_NEAR(t, panel.width, rows[r].width, 0.5);
			}
			keyboard = sm_table_selected_row(&a->lighting);
			if (DD_EXPECT(t, keyboard != NULL))
			{
				DD_EXPECT(t, keyboard->data.lighting.state.color.r != palette[10].r ||
				                 keyboard->data.lighting.state.color.g != palette[10].g ||
				                 keyboard->data.lighting.state.color.b != palette[10].b);
				DD_EXPECT_EQ_U64(t, palette[10].r, a->lighting_draft.color.r);
				DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_LIGHTING_APPLY, 0, UI_VIA_TEST));
				DD_EXPECT_EQ_U64(t, palette[10].r, keyboard->data.lighting.state.color.r);
				DD_EXPECT_EQ_U64(t, palette[10].g, keyboard->data.lighting.state.color.g);
				DD_EXPECT_EQ_U64(t, palette[10].b, keyboard->data.lighting.state.color.b);
			}
		}

		/* Typing a hex color updates the draft and Sync All propagates across all three backends. */
		DD_EXPECT_OK(t, act(view, SM_ID_LIGHTING_HEX, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr("#FF6000")));
		DD_EXPECT_EQ_U64(t, 255, a->lighting_draft.color.r);
		DD_EXPECT_EQ_U64(t, 96, a->lighting_draft.color.g);
		DD_EXPECT_EQ_U64(t, 0, a->lighting_draft.color.b);

		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_LIGHTING_SYNC_ALL, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, 255, sm_table_shown_row(&a->lighting, 0)->data.lighting.state.color.r);
		DD_EXPECT_EQ_U64(t, 255, sm_table_shown_row(&a->lighting, 1)->data.lighting.state.color.r);
		DD_EXPECT_EQ_U64(t, 96, sm_table_shown_row(&a->lighting, 1)->data.lighting.state.color.g);
		const sm_row* lamp = sm_table_shown_row(&a->lighting, 2);
		if (DD_EXPECT(t, lamp != NULL))
		{
			DD_EXPECT_EQ_U64(t, SM_LIGHTING_SOLID_STATIC, lamp->data.lighting.state.mode);
			DD_EXPECT_EQ_U64(t, 255, lamp->data.lighting.state.color.r);
			DD_EXPECT_EQ_U64(t, 96, lamp->data.lighting.state.color.g);
			DD_EXPECT_EQ_U64(t, 100, lamp->data.lighting.state.brightness);
		}

		/* Switching telemetry sync updates reactive_source. */
		DD_EXPECT_OK(t, act(view, SM_ID_LIGHTING_REACTIVE, UI_DO_SELECT, 0, (double)SM_ID_LIGHTING_REACTIVE_CPU,
		                    dd_string_make(NULL, 0)));
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_REACTIVE_CPU_LOAD, (uint64_t)a->lighting_reactive);

		/* Turning Off sets the selected fixture keyboard to Off with brightness 0. */
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_LIGHTING_OFF, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_OFF, sm_table_selected_row(&a->lighting)->data.lighting.state.mode);
		DD_EXPECT_EQ_U64(t, 0, sm_table_selected_row(&a->lighting)->data.lighting.state.brightness);

		/* Picking a swatch on a device that is off prepares Static at full brightness without turning it on. */
		if (DD_EXPECT(t, click_swatch(t, a, 0)))
		{
			keyboard = sm_table_selected_row(&a->lighting);
			if (DD_EXPECT(t, keyboard != NULL))
			{
				DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_OFF, keyboard->data.lighting.state.mode);
				DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_LIGHTING_APPLY, 0, UI_VIA_TEST));
				DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_STATIC, keyboard->data.lighting.state.mode);
				DD_EXPECT_EQ_U64(t, keyboard->data.lighting.max_brightness, keyboard->data.lighting.state.brightness);
				DD_EXPECT_EQ_U64(t, palette[0].r, keyboard->data.lighting.state.color.r);
			}
		}

		/* Off remains a mode and is applied by the same button. */
		sm_lighting_set_draft_mode(a, SM_EVISION_MODE_OFF);
		DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_STATIC, sm_table_selected_row(&a->lighting)->data.lighting.state.mode);
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_LIGHTING_APPLY, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_OFF, sm_table_selected_row(&a->lighting)->data.lighting.state.mode);
		sm_lighting_set_draft_mode(a, SM_EVISION_MODE_BREATHING);
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_LIGHTING_APPLY, 0, UI_VIA_TEST));
		DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_BREATHING, sm_table_selected_row(&a->lighting)->data.lighting.state.mode);
		DD_EXPECT(t, sm_table_selected_row(&a->lighting)->data.lighting.state.brightness > 0);

		if (lamp != NULL)
		{
			sm_select_lighting(a, lamp->id);
			if (DD_EXPECT_OK(t, ui_window_snapshot(w, &pack, &snap)) && snap != NULL)
			{
				DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_COLOR) != NULL);
				DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_BRIGHTNESS) != NULL);
				DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_SPEED) == NULL);
				DD_EXPECT(t, find_node(snap, view, SM_ID_LIGHTING_RANDOM) == NULL);
				dd_block_free(&snap->block, t->alloc);
			}
		}
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* The tiers docs/mcp.md names: refresh, the tabs, Focus Filter and the actions on rows need write; the links between a
   process and its windows only move the view, so they are read; the help and row links launch; Exit is refused. */
static void test_command_tiers(dd_test* t)
{
	static const struct
	{
		uint32_t command;
		ui_agent_tier tier;
	} expected[] = {
		{SM_CMD_REFRESH, UI_AGENT_TIER_WRITE},        {SM_CMD_VIEW_PERFORMANCE, UI_AGENT_TIER_WRITE},
		{SM_CMD_VIEW_PROCESSES, UI_AGENT_TIER_WRITE}, {SM_CMD_VIEW_NETWORK, UI_AGENT_TIER_WRITE},
		{SM_CMD_VIEW_WINDOWS, UI_AGENT_TIER_WRITE},   {SM_CMD_VIEW_LIGHTING, UI_AGENT_TIER_WRITE},
		{SM_CMD_VIEW_ABOUT, UI_AGENT_TIER_WRITE},     {SM_CMD_NEXT_TAB, UI_AGENT_TIER_WRITE},
		{SM_CMD_PREVIOUS_TAB, UI_AGENT_TIER_WRITE},   {SM_CMD_FOCUS_FILTER, UI_AGENT_TIER_WRITE},
		{SM_CMD_COPY_ROW, UI_AGENT_TIER_WRITE},       {SM_CMD_COPY_ABOUT, UI_AGENT_TIER_WRITE},
		{SM_CMD_KILL, UI_AGENT_TIER_WRITE},           {SM_CMD_CLOSE_WINDOW, UI_AGENT_TIER_WRITE},
		{SM_CMD_LIGHTING_APPLY, UI_AGENT_TIER_WRITE}, {SM_CMD_LIGHTING_SYNC_ALL, UI_AGENT_TIER_WRITE},
		{SM_CMD_LIGHTING_OFF, UI_AGENT_TIER_WRITE},   {SM_CMD_GO_TO_WINDOW, UI_AGENT_TIER_READ},
		{SM_CMD_GO_TO_PROCESS, UI_AGENT_TIER_READ},   {SM_CMD_SHOW, UI_AGENT_TIER_LAUNCH},
		{SM_CMD_REPORT_ISSUE, UI_AGENT_TIER_LAUNCH},  {SM_CMD_SUPPORT, UI_AGENT_TIER_LAUNCH},
		{SM_CMD_AUTHOR, UI_AGENT_TIER_LAUNCH},        {SM_CMD_EXIT, UI_AGENT_TIER_REFUSED},
		{SM_CMD_VIEW_STARTUP, UI_AGENT_TIER_WRITE},   {SM_CMD_VIEW_CLEANUP, UI_AGENT_TIER_WRITE},
		{SM_CMD_STARTUP_ENABLE, UI_AGENT_TIER_WRITE}, {SM_CMD_STARTUP_DISABLE, UI_AGENT_TIER_WRITE},
		{SM_CMD_CLEANUP_TICK, UI_AGENT_TIER_WRITE},   {SM_CMD_CLEANUP_RUN, UI_AGENT_TIER_WRITE},
		{SM_CMD_CLEANUP_CANCEL, UI_AGENT_TIER_WRITE}, {SM_CMD_KILL_TREE, UI_AGENT_TIER_WRITE},
		{SM_CMD_SUSPEND, UI_AGENT_TIER_WRITE},        {SM_CMD_RESUME, UI_AGENT_TIER_WRITE},
		{SM_CMD_COPY_PATH, UI_AGENT_TIER_WRITE},      {SM_CMD_COPY_COMMAND_LINE, UI_AGENT_TIER_WRITE},
		{SM_CMD_SEARCH_ONLINE, UI_AGENT_TIER_LAUNCH}, {SM_CMD_PRIORITY_LOW, UI_AGENT_TIER_WRITE},
		{SM_CMD_PRIORITY_HIGH, UI_AGENT_TIER_WRITE},  {SM_CMD_EFFICIENCY, UI_AGENT_TIER_WRITE},
		{SM_CMD_VIEW_COMPACT, UI_AGENT_TIER_WRITE},   {SM_CMD_RESTORE, UI_AGENT_TIER_WRITE},
		{SM_CMD_HIDE, UI_AGENT_TIER_WRITE},           {SM_CMD_TRAY, UI_AGENT_TIER_WRITE},
		{SM_CMD_TRAY_CPU, UI_AGENT_TIER_WRITE},       {SM_CMD_TRAY_HEAT, UI_AGENT_TIER_WRITE},
		{SM_CMD_ALERT_HEAT, UI_AGENT_TIER_WRITE},     {SM_CMD_ALERT_DISK, UI_AGENT_TIER_WRITE},
		{SM_CMD_EXPORT_LIST, UI_AGENT_TIER_WRITE},    {SM_CMD_EXPORT_SNAPSHOT, UI_AGENT_TIER_WRITE},
	};
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		for (size_t i = 0; i < sizeof expected / sizeof expected[0]; ++i)
		{
			DD_EXPECT_EQ_U64(t, expected[i].tier, a->commands[expected[i].command - 1].tier);
		}
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static dd_string shown_cell(const sm_table* table, size_t row, size_t cell)
{
	const sm_row* r = sm_table_shown_row(table, row);
	return r != NULL ? r->cells[cell] : dd_string_make(NULL, 0);
}

static bool command_enabled(const sm_app* a, uint32_t command)
{
	return (a->command_states[command - 1] & UI_COMMAND_DISABLED) == 0;
}

static dd_status press(uint32_t view, uint32_t id)
{
	return act(view, id, UI_DO_PRESS, 0, 0.0, dd_string_make(NULL, 0));
}

static dd_status choose_row(sm_app* a, uint32_t id, const sm_table* table, size_t row)
{
	return act(a->main_view.view.index, id, UI_DO_SELECT, sm_table_shown_row(table, row)->id, 0.0,
	           dd_string_make(NULL, 0));
}

/* What starts at sign-in: the fixture's three apps, turned off and on by button, key and command. */
static void test_startup_tab(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		const uint32_t view = a->main_view.view.index;
		ui_window* w = pf_window_ui(SM_WINDOW);
		uint64_t zeta = 0;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		send_key('6', PF_MOD_CTRL);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_STARTUP, (uint64_t)a->tab);
		if (!DD_EXPECT_EQ_U64(t, 3, sm_table_shown_count(&a->startup)))
		{
			DD_EXPECT_EQ_I64(t, 0, end(t));
			return;
		}
		DD_EXPECT(t, !command_enabled(a, SM_CMD_STARTUP_ENABLE) && !command_enabled(a, SM_CMD_STARTUP_DISABLE));

		DD_EXPECT_OK(t, act(view, SM_ID_STARTUP_FILTER, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr("zeta")));
		DD_EXPECT_EQ_U64(t, 1, sm_table_shown_count(&a->startup));
		DD_EXPECT_OK(t, choose_row(a, SM_ID_STARTUP, &a->startup, 0));
		zeta = a->startup.selected;
		DD_EXPECT_STR(t, "Enabled", shown_cell(&a->startup, 0, 1));
		DD_EXPECT(t, !command_enabled(a, SM_CMD_STARTUP_ENABLE) && command_enabled(a, SM_CMD_STARTUP_DISABLE));

		DD_EXPECT_OK(t, press(view, SM_ID_STARTUP_DISABLE));
		DD_EXPECT_STR(t, "Disabled", shown_cell(&a->startup, 0, 1));
		DD_EXPECT_EQ_U64(t, zeta, a->startup.selected);
		DD_EXPECT(t, command_enabled(a, SM_CMD_STARTUP_ENABLE) && !command_enabled(a, SM_CMD_STARTUP_DISABLE));
		DD_EXPECT_OK(t, press(view, SM_ID_STARTUP_REFRESH));
		DD_EXPECT_STR(t, "Disabled", shown_cell(&a->startup, 0, 1));
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_STARTUP_ENABLE, 0, UI_VIA_TEST));
		DD_EXPECT_STR(t, "Enabled", shown_cell(&a->startup, 0, 1));

		/* Not from another tab, whatever is selected here. */
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
		DD_EXPECT(t, !command_enabled(a, SM_CMD_STARTUP_DISABLE));
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static size_t cleanup_row(const sm_app* a, uint32_t place)
{
	size_t i = 0;
	while (i < sm_table_shown_count(&a->cleanup_table) &&
	       sm_table_shown_row(&a->cleanup_table, i)->data.cleanup != place)
	{
		++i;
	}
	return i;
}

/* A clean from start to finish: measure, tick, ask, think again, ask, clear, and what it then says. */
static void test_cleanup_tab(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		const sm_cleanup* c = &a->cleanup;
		const uint32_t view = a->main_view.view.index;
		ui_window* w = pf_window_ui(SM_WINDOW);
		const size_t last = c->count - 1;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT(t, !c->scanned); /* nothing is measured until the tab is opened */
		send_key('7', PF_MOD_CTRL);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_CLEANUP, (uint64_t)a->tab);
		DD_EXPECT(t,
		          c->running && !command_enabled(a, SM_CMD_CLEANUP_RUN) && command_enabled(a, SM_CMD_CLEANUP_CANCEL));
		DD_EXPECT_STR(t, "Measuring", shown_cell(&a->cleanup_table, 0, 2));

		sm_take_sample(a);
		DD_EXPECT(t,
		          !c->running && command_enabled(a, SM_CMD_CLEANUP_RUN) && !command_enabled(a, SM_CMD_CLEANUP_CANCEL));
		if (!DD_EXPECT_EQ_U64(t, c->count, sm_table_shown_count(&a->cleanup_table)))
		{
			DD_EXPECT_EQ_I64(t, 0, end(t));
			return;
		}
		DD_EXPECT_STR(t, "10.0 MB", shown_cell(&a->cleanup_table, cleanup_row(a, 0), 2));
		DD_EXPECT_STR(t, "10", shown_cell(&a->cleanup_table, cleanup_row(a, 0), 3));

		/* Nothing ticked, nothing to run. */
		for (size_t i = 0; i < c->count; ++i)
		{
			if (c->ticked[i])
			{
				DD_EXPECT_OK(t, choose_row(a, SM_ID_CLEANUP, &a->cleanup_table, cleanup_row(a, (uint32_t)i)));
				DD_EXPECT_OK(t, press(view, SM_ID_CLEANUP_TICK));
			}
			DD_EXPECT(t, !c->ticked[i]);
		}
		DD_EXPECT(t, !command_enabled(a, SM_CMD_CLEANUP_RUN));
		DD_EXPECT_STATUS(t, DD_ACCESS_DENIED, ui_command_run(w, SM_CMD_CLEANUP_RUN, 0, UI_VIA_TEST));
		DD_EXPECT(t, !a->dialog_open);

		/* The first and last places: the question names those two and no other. */
		DD_EXPECT_OK(t, choose_row(a, SM_ID_CLEANUP, &a->cleanup_table, cleanup_row(a, 0)));
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_CLEANUP_TICK, 0, UI_VIA_TEST));
		DD_EXPECT_OK(t, choose_row(a, SM_ID_CLEANUP, &a->cleanup_table, cleanup_row(a, (uint32_t)last)));
		DD_EXPECT_OK(t, press(view, SM_ID_CLEANUP_TICK));
		DD_EXPECT_STR(t, "Yes", shown_cell(&a->cleanup_table, cleanup_row(a, (uint32_t)last), 0));

		DD_EXPECT_OK(t, press(view, SM_ID_CLEANUP_RUN));
		DD_EXPECT(t, a->dialog_open);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_ASK_CLEAN, a->question.ask);
		DD_EXPECT_EQ_U64(t, 1 | (UINT64_C(1) << last), a->question.places);
		DD_EXPECT_OK(t, act(a->dialog_view.view.index, 0, UI_DO_DISMISS, 0, 0.0, dd_string_make(NULL, 0)));
		DD_EXPECT(t, pump_until(dialog_closed, NULL));
		DD_EXPECT(t, !c->running && !c->cleaned);
		DD_EXPECT_EQ_U64(t, 10, c->sizes[0].files);

		DD_EXPECT_OK(t, press(view, SM_ID_CLEANUP_RUN));
		send_key(PF_KEY_ENTER, 0); /* OK is the question's default */
		DD_EXPECT(t, pump_until(dialog_closed, NULL));
		if (c->running)
		{
			sm_take_sample(a);
		}
		DD_EXPECT(t, c->cleaned && !c->running);
		DD_EXPECT_EQ_U64(t, 1, c->sizes[0].files);
		DD_EXPECT_EQ_U64(t, 0, c->sizes[last].files);
		DD_EXPECT_EQ_U64(t, 20, c->sizes[1].files); /* not ticked, not touched */
		DD_EXPECT_EQ_U64(t, 1, c->skipped);
		DD_EXPECT_EQ_U64(t, ((last + 1) * 10 + 9) * 1024 * 1024, c->freed);
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* The value a named row of the details shows, or an empty string. */
static dd_string detail(const sm_app* a, const char* name)
{
	for (size_t i = 0; i < sm_table_shown_count(&a->details); ++i)
	{
		if (dd_string_eq(shown_cell(&a->details, i, 0), dd_string_cstr(name)))
		{
			return shown_cell(&a->details, i, 1);
		}
	}
	return dd_string_make(NULL, 0);
}

/* The selected process's details, and the commands that change it: each shows in the details and in what can be done
   next. Copying and searching are only checked to be on offer, for they reach the user's clipboard and browser. */
static void test_performance_peaks(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		const uint32_t view = a->main_view.view.index;
		const dd_string none = {0};
		const sm_point* point;
		uint64_t frames = 0;
		uint64_t key;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT(t, !command_enabled(a, SM_CMD_GO_TO_PROCESS));
		for (int i = 0; i < 4; ++i)
		{
			sm_take_sample(a);
		}
		point = sm_history_last(&a->history[SM_CHART_CPU][SM_RANGE_MINUTE]);
		if (DD_EXPECT(t, point != NULL && point->reading.leaders.count == 3))
		{
			const uint32_t busiest = point->reading.leaders.items[0].pid;
			key = point->key;
			DD_EXPECT(t, point->reading.leaders.items[0].value > 20.0);
			DD_EXPECT(t, strstr(point->reading.title, point->reading.leaders.items[0].name) != NULL);
			/* The one before was the other's doing. */
			DD_EXPECT(
				t, sm_history_find(&a->history[SM_CHART_CPU][SM_RANGE_MINUTE], key - 1)->reading.leaders.items[0].pid !=
					   busiest);

			act(view, SM_ID_CARD_CHART + SM_CHART_CPU, UI_DO_SELECT, key, 0.0, none);
			DD_EXPECT_EQ_U64(t, key, a->kept_point);
			DD_EXPECT(t, strstr(a->main_view.peak_text, point->reading.leaders.items[0].name) != NULL);
			sm_take_sample(a);
			DD_EXPECT_EQ_U64(t, key, a->kept_point);
			DD_EXPECT(t, command_enabled(a, SM_CMD_GO_TO_PROCESS));

			/* Another range lets it go. */
			act(view, SM_ID_RANGES, UI_DO_SELECT, SM_ID_RANGE + SM_RANGE_HOUR, 0.0, none);
			DD_EXPECT_EQ_U64(t, SM_RANGE_HOUR, a->range);
			DD_EXPECT_EQ_U64(t, 0, a->kept_point);
			DD_EXPECT(t, !command_enabled(a, SM_CMD_GO_TO_PROCESS));
			act(view, SM_ID_RANGES, UI_DO_SELECT, SM_ID_RANGE + SM_RANGE_MINUTE, 0.0, none);
			DD_EXPECT_EQ_U64(t, SM_RANGE_MINUTE, a->range);

			act(view, SM_ID_CARD_CHART + SM_CHART_CPU, UI_DO_SELECT, key, 0.0, none);
			DD_EXPECT(t, pump_until(frame_drawn, &frames));
			press(view, SM_ID_PEAK_PROCESS);
			DD_EXPECT_EQ_U64(t, SM_TAB_PROCESSES, a->tab);
			if (DD_EXPECT(t, sm_table_selected_row(&a->processes) != NULL))
			{
				DD_EXPECT_EQ_U64(t, busiest, sm_table_selected_row(&a->processes)->data.process.pid);
			}

			/* A later process of the same pid is not the one that was busy. */
			DD_EXPECT_OK(t, select_tab(a, SM_TAB_PERFORMANCE));
			act(view, SM_ID_CARD_CHART + SM_CHART_CPU, UI_DO_SELECT, key, 0.0, none);
			DD_EXPECT_EQ_U64(t, 0, a->kept_point);
			sm_keep_point(a, SM_CHART_CPU, key);
			for (uint32_t i = 0; i < a->history[SM_CHART_CPU][SM_RANGE_MINUTE].count; ++i)
			{
				sm_point* p = &a->history[SM_CHART_CPU][SM_RANGE_MINUTE].points[i];
				if (p->key == key)
				{
					p->reading.leaders.items[0].created += 1;
				}
			}
			press(view, SM_ID_PEAK_PROCESS);
			DD_EXPECT_EQ_U64(t, SM_TAB_PERFORMANCE, a->tab);
		}
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static void test_process_details(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		DD_EXPECT_EQ_U64(t, 0, sm_table_shown_count(&a->details));
		DD_EXPECT(t, (a->main_view.details_empty.label.control.flags & UI_HIDDEN) == 0);
		for (uint32_t id = SM_CMD_KILL_TREE; id <= SM_CMD_EFFICIENCY; ++id)
		{
			DD_EXPECT(t, !command_enabled(a, id));
		}

		choose_row(a, SM_ID_PROCESSES, &a->processes, 0);
		DD_EXPECT_STR(t, "41001", detail(a, "PID"));
		DD_EXPECT_STR(t, "FIXTURE\\user", detail(a, "User"));
		DD_EXPECT_STR(t, "Fixture Software", detail(a, "Publisher"));
		DD_EXPECT_STR(t, "Running", detail(a, "Status"));
		DD_EXPECT_STR(t, "Normal", detail(a, "Priority"));
		DD_EXPECT_STR(t, "12", detail(a, "Threads"));
		DD_EXPECT(t, detail(a, "Command line").len != 0 && detail(a, "Services").len == 0);
		DD_EXPECT(t, command_enabled(a, SM_CMD_COPY_PATH) && command_enabled(a, SM_CMD_COPY_COMMAND_LINE) &&
		                 command_enabled(a, SM_CMD_SEARCH_ONLINE));
		DD_EXPECT(t, command_enabled(a, SM_CMD_SUSPEND) && !command_enabled(a, SM_CMD_RESUME));
		DD_EXPECT(t, (a->command_states[SM_CMD_PRIORITY_NORMAL - 1] & UI_COMMAND_CHECKED) != 0);

		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_SUSPEND, 0, UI_VIA_TEST));
		DD_EXPECT_STR(t, "Suspended", detail(a, "Status"));
		DD_EXPECT(t, !command_enabled(a, SM_CMD_SUSPEND) && command_enabled(a, SM_CMD_RESUME));
		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_RESUME, 0, UI_VIA_TEST));
		DD_EXPECT_STR(t, "Running", detail(a, "Status"));

		static const char* const priorities[] = {"Low", "Below normal", "Normal", "Above normal", "High"};
		for (uint32_t i = 0; i < 5; ++i)
		{
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_PRIORITY_LOW + i, 0, UI_VIA_TEST));
			DD_EXPECT_STR(t, priorities[i], detail(a, "Priority"));
			DD_EXPECT(t, (a->command_states[SM_CMD_PRIORITY_LOW + i - 1] & UI_COMMAND_CHECKED) != 0);
		}
		DD_EXPECT(t, (a->command_states[SM_CMD_PRIORITY_NORMAL - 1] & UI_COMMAND_CHECKED) == 0);
		if (sm_has_efficiency_mode())
		{
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_EFFICIENCY, 0, UI_VIA_TEST));
			DD_EXPECT_STR(t, "On", detail(a, "Efficiency mode"));
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_EFFICIENCY, 0, UI_VIA_TEST));
			DD_EXPECT_STR(t, "Off", detail(a, "Efficiency mode"));
		}

		/* A child says what started it, and an unsigned program says so. */
		choose_row(a, SM_ID_PROCESSES, &a->processes, 1);
		DD_EXPECT(t, detail(a, "Started by").len != 0);
		DD_EXPECT_STR(t, "Not signed", detail(a, "Publisher"));
		choose_row(a, SM_ID_PROCESSES, &a->processes, 2);
		DD_EXPECT_STR(t, "Fixture Service", detail(a, "Services"));
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* Ending a tree asks first, naming how many go; Cancel ends none, and OK the process and what is under it. */
static void test_kill_tree(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		choose_row(a, SM_ID_PROCESSES, &a->processes, 0);

		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_KILL_TREE, 0, UI_VIA_TEST));
		DD_EXPECT(t, a->dialog_open);
		DD_EXPECT_EQ_U64(t, (uint64_t)SM_ASK_KILL_TREE, a->question.ask);
		DD_EXPECT_OK(t, act(a->dialog_view.view.index, 0, UI_DO_DISMISS, 0, 0.0, dd_string_make(NULL, 0)));
		DD_EXPECT(t, pump_until(dialog_closed, NULL));
		DD_EXPECT_EQ_U64(t, 3, sm_table_shown_count(&a->processes));

		DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_KILL_TREE, 0, UI_VIA_TEST));
		send_key(PF_KEY_ENTER, 0);
		DD_EXPECT(t, pump_until(dialog_closed, NULL));
		if (DD_EXPECT_EQ_U64(t, 1, sm_table_shown_count(&a->processes)))
		{
			DD_EXPECT_EQ_U64(t, 41002, sm_table_shown_row(&a->processes, 0)->data.process.pid);
		}
		DD_EXPECT(t, !a->message_open);
		DD_EXPECT_EQ_U64(t, 0, sm_table_shown_count(&a->details));
		DD_EXPECT(t, !command_enabled(a, SM_CMD_KILL_TREE));
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* Listening only leaves the one socket that waits; a connection, and its process's row, lead to the process; and the
   list is taken afresh by itself. */
static void test_network_tools(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		const uint32_t view = a->main_view.view.index;
		const dd_string none = dd_string_make(NULL, 0);
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
		const size_t all = sm_table_shown_count(&a->network);
		DD_EXPECT(t, !command_enabled(a, SM_CMD_GO_TO_PROCESS));

		DD_EXPECT_OK(t, act(view, SM_ID_NETWORK_LISTENING, UI_DO_TOGGLE, 0, 1.0, none));
		DD_EXPECT(t, a->listening_only);
		DD_EXPECT_EQ_U64(t, 2, sm_table_shown_count(&a->network));
		choose_row(a, SM_ID_NETWORK, &a->network, 1);
		DD_EXPECT(t, !command_enabled(a, SM_CMD_GO_TO_PROCESS)); /* its process is not known */
		DD_EXPECT_OK(t, act(view, SM_ID_NETWORK_LISTENING, UI_DO_TOGGLE, 0, 0.0, none));
		DD_EXPECT_EQ_U64(t, all, sm_table_shown_count(&a->network));

		for (size_t row = 0; row < 2; ++row)
		{
			DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
			choose_row(a, SM_ID_NETWORK, &a->network, row);
			DD_EXPECT(t, command_enabled(a, SM_CMD_GO_TO_PROCESS));
			DD_EXPECT_OK(t, press(view, SM_ID_NETWORK_PROCESS));
			DD_EXPECT_EQ_U64(t, (uint64_t)SM_TAB_PROCESSES, a->tab);
			const sm_row* process = sm_table_selected_row(&a->processes);
			DD_EXPECT(t, process != NULL && process->data.process.pid == 41001);
		}

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
		const uint64_t kept = sm_table_shown_row(&a->network, 1)->id;
		choose_row(a, SM_ID_NETWORK, &a->network, 1);
		a->network_samples = SM_NETWORK_SAMPLES - 1;
		sm_take_sample(a);
		DD_EXPECT_EQ_U64(t, 0, a->network_samples);
		DD_EXPECT_EQ_U64(t, kept, a->network.selected);
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* An agent's hidden window over the real computer neither measures it unasked nor clears it at all. */
static void test_cleanup_is_refused_unseen(dd_test* t)
{
	if (!begin_as(t, false))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		DD_EXPECT(t, a->unseen);
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_CLEANUP));
		DD_EXPECT(t, !a->cleanup.scanned && !a->cleanup.running);
		a->cleanup.ticked[0] = true;
		a->cleanup.known[0] = true;
		a->cleanup.sizes[0].files = 1;
		(void)sm_run_command(a, SM_CMD_CLEANUP_RUN, 0, 0);
		DD_EXPECT(t, a->question.ask != (uint32_t)SM_ASK_CLEAN);
		DD_EXPECT(t, !a->cleanup.running);
		if (a->dialog_open)
		{
			DD_EXPECT_OK(t, act(a->dialog_view.view.index, 0, UI_DO_DISMISS, 0, 0.0, dd_string_make(NULL, 0)));
			DD_EXPECT(t, pump_until(dialog_closed, NULL));
		}
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* What is kept comes back: every choice, a list's order and a column's width, and a device's look. The test's store is
   in memory, so the user's is neither read nor written. */
static void test_settings_come_back(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ld_rect heading;
		pf_placement place;
		sm_lighting_state look = {0};
		sm_lighting_state found = {0};
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT(t, !sm_keeps_settings(a));

		/* An empty store gives what a first run has. */
		DD_EXPECT_EQ_U64(t, SM_TAB_PERFORMANCE, sm_settings_load(a));
		DD_EXPECT(t, a->range == SM_RANGE_MINUTE && !a->listening_only && !a->tray.wanted && !a->tray.shows_heat &&
		                 !a->tray.alert_heat && !a->tray.alert_disk);
		sm_settings_place(SM_WINDOW, &place);
		DD_EXPECT(t, !place.valid);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		if (header_bounds(t, SM_ID_PROCESSES, "Memory", &heading))
		{
			click((heading.left + heading.right) / 2, (heading.top + heading.bottom) / 2);
		}
		DD_EXPECT_EQ_I64(t, SM_PROCESS_MEMORY, a->processes.sort_column);
		const bool ascending = a->processes.sort_ascending;
		ui_table_column* name = process_name_column(a);
		if (DD_EXPECT(t, name != NULL))
		{
			name->width = 333.0f;
		}
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_NETWORK));
		a->range = SM_RANGE_DAY;
		a->listening_only = true;
		a->tray = (sm_tray){.wanted = true, .shows_heat = true, .alert_heat = true, .alert_disk = true};
		a->lighting_reactive = SM_REACTIVE_GPU_LOAD;
		sm_settings_save(a);

		a->range = SM_RANGE_MINUTE;
		a->listening_only = false;
		memset(&a->tray, 0, sizeof a->tray);
		a->lighting_reactive = SM_REACTIVE_MANUAL;
		sm_table_sort(&a->processes, (dd_string){0}, SM_PROCESS_NAME, !ascending);
		if (name != NULL)
		{
			name->width = 90.0f;
		}
		DD_EXPECT_EQ_U64(t, SM_TAB_NETWORK, sm_settings_load(a));
		sm_views_load_lists(a, pf_settings());
		DD_EXPECT_EQ_U64(t, SM_RANGE_DAY, a->range);
		DD_EXPECT(t, a->listening_only && a->tray.wanted && a->tray.shows_heat && a->tray.alert_heat &&
		                 a->tray.alert_disk);
		DD_EXPECT_EQ_U64(t, UI_CHECK_ON, a->main_view.network_listening.value);
		DD_EXPECT_EQ_U64(t, SM_REACTIVE_GPU_LOAD, a->lighting_reactive);
		DD_EXPECT_EQ_I64(t, SM_PROCESS_MEMORY, a->processes.sort_column);
		DD_EXPECT(t, a->processes.sort_ascending == ascending);
		DD_EXPECT_NEAR(t, 333.0, (double)process_name_column(a)->width, 0.5);

		/* The place is one a window may be opened at again; the other window's is its own. */
		sm_settings_save_place(SM_WINDOW);
		sm_settings_place(SM_WINDOW, &place);
		DD_EXPECT(t, place.valid && place.bounds.right > place.bounds.left && place.bounds.bottom > place.bounds.top);
		sm_settings_place(SM_COMPACT_WINDOW, &place);
		DD_EXPECT(t, !place.valid);

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_LIGHTING));
		if (DD_EXPECT(t, sm_table_shown_count(&a->lighting) >= 2))
		{
			const sm_lighting_device* device = &sm_table_shown_row(&a->lighting, 0)->data.lighting;
			look = a->lighting_draft;
			look.color = (sm_rgb_color){.r = 1, .g = 2, .b = 3};
			look.speed = 4;
			DD_EXPECT(t, !sm_settings_load_lighting(device, &found));
			sm_settings_save_lighting(device, &look);
			DD_EXPECT(t, sm_settings_load_lighting(device, &found));
			DD_EXPECT(t, found.mode == look.mode && found.color.r == 1 && found.color.g == 2 && found.color.b == 3 &&
			                 found.speed == 4 && found.brightness == look.brightness);
			DD_EXPECT(t, !sm_settings_load_lighting(&sm_table_shown_row(&a->lighting, 1)->data.lighting, &found));
		}
		/* The run's own choices again, which its end acts on. */
		memset(&a->tray, 0, sizeof a->tray);
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

/* A store another version or a hand has written holds nothing that can be out of range. */
static void test_settings_refuse_nonsense(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		sys_settings* s = pf_settings();
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		const float width = process_name_column(a) != NULL ? process_name_column(a)->width : 0.0f;
		(void)sys_settings_set_u32(s, dd_string_cstr("view"), dd_string_cstr("tab"), 99);
		(void)sys_settings_set_u32(s, dd_string_cstr("view"), dd_string_cstr("range"), SM_RANGES);
		(void)sys_settings_set_i32(s, dd_string_cstr("lists"), dd_string_cstr("processes_sort_0"), 999);
		(void)sys_settings_set_u32(s, dd_string_cstr("lists"), dd_string_cstr("processes_width_0"), 4000000);
		(void)sys_settings_set_i32(s, dd_string_cstr("window"), dd_string_cstr("left"), 100);
		(void)sys_settings_set_i32(s, dd_string_cstr("window"), dd_string_cstr("top"), 0);
		(void)sys_settings_set_i32(s, dd_string_cstr("window"), dd_string_cstr("right"), 50);
		(void)sys_settings_set_i32(s, dd_string_cstr("window"), dd_string_cstr("bottom"), 10);
		DD_EXPECT_EQ_U64(t, SM_TAB_PERFORMANCE, sm_settings_load(a));
		DD_EXPECT_EQ_U64(t, SM_RANGE_MINUTE, a->range);
		const int32_t sorted = a->processes.sort_column;
		sm_views_load_lists(a, s);
		DD_EXPECT_EQ_I64(t, sorted, a->processes.sort_column);
		if (process_name_column(a) != NULL)
		{
			DD_EXPECT_NEAR(t, (double)width, (double)process_name_column(a)->width, 0.0);
		}
		pf_placement place;
		sm_settings_place(SM_WINDOW, &place);
		DD_EXPECT(t, !place.valid);
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static bool compact_drawn(sm_app* a, const void* ctx)
{
	pf_window_info info;
	(void)a;
	(void)ctx;
	return pf_window_get(SM_COMPACT_WINDOW, &info) == DD_OK && info.frames > 0;
}

static bool menu_opened(sm_app* a, const void* ctx)
{
	(void)a;
	return open_menu_commands(*(dd_test* const*)ctx) != 0;
}

static bool compact_gone(sm_app* a, const void* ctx)
{
	(void)ctx;
	return !a->compact_open && !pf_window_exists(SM_COMPACT_WINDOW);
}

/* The compact view shows the four charts and their values, follows the samples, and closes by its command, by Show
   SysMate, and with the main window. */
static void test_compact_view(dd_test* t)
{
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		const sm_compact_view* v = &a->compact_view;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT(t, !a->compact_open);
		send_key('M', PF_MOD_CTRL);
		DD_EXPECT(t, a->compact_open && pump_until(compact_drawn, NULL));
		DD_EXPECT(t, (a->command_states[SM_CMD_VIEW_COMPACT - 1] & UI_COMMAND_CHECKED) != 0);
		if (a->compact_open)
		{
			static const uint32_t charts[SM_COMPACT_CARDS] = {SM_CHART_CPU, SM_CHART_MEMORY, SM_CHART_GPU,
			                                                  SM_CHART_NETWORK};
			const ui_snapshot* snap = NULL;
			dd_pack pack = dd_pack_alloc(t->alloc);
			sm_take_sample(a);
			if (DD_EXPECT_OK(t, ui_window_snapshot(pf_window_ui(SM_COMPACT_WINDOW), &pack, &snap)))
			{
				for (size_t i = 0; i < SM_COMPACT_CARDS; ++i)
				{
					const ui_snapshot_node* value = find_node(snap, v->view.index, SM_ID_CARD_VALUE + charts[i]);
					const ui_snapshot_node* chart = find_node(snap, v->view.index, SM_ID_CARD_CHART + charts[i]);
					if (DD_EXPECT(t, value != NULL && chart != NULL))
					{
						DD_EXPECT_STR(t, a->main_view.cards[charts[i]].value_text,
						              ui_snapshot_string(snap, value->name));
						DD_EXPECT(t, value->width > 0 && chart->width > 100 && chart->height >= 20);
						DD_EXPECT(t, value->x + value->width <= 240 * 4 && chart->y > value->y);
					}
				}
				dd_block_free(&snap->block, t->alloc);
			}

			/* The commands that would act on a list out of sight do nothing here. */
			const sm_tab tab = a->tab;
			send_key_to(SM_COMPACT_WINDOW, '1' + SM_TAB_NETWORK, PF_MOD_CTRL);
			DD_EXPECT(t, a->compact_open);
			DD_EXPECT_EQ_U64(t, tab, a->tab);
			send_key_to(SM_COMPACT_WINDOW, 'M', PF_MOD_CTRL);
			DD_EXPECT(t, pump_until(compact_gone, NULL));
			DD_EXPECT(t, (a->command_states[SM_CMD_VIEW_COMPACT - 1] & UI_COMMAND_CHECKED) == 0);
			DD_EXPECT(t, pf_window_exists(SM_WINDOW));

			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_VIEW_COMPACT, 0, UI_VIA_TEST));
			DD_EXPECT(t, a->compact_open);
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_RESTORE, 0, UI_VIA_TEST));
			DD_EXPECT(t, pump_until(compact_gone, NULL));

			/* The tray's menu waits for the main window to come back. */
			{
				uint8_t bytes[12] = {(uint8_t)PF_TRAY_MENU};
				DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_VIEW_COMPACT, 0, UI_VIA_TEST));
				DD_EXPECT(t, a->compact_open);
				DD_EXPECT_OK(t, pf_post(&a->main_view.view, SM_POST_TRAY, a->main_view.view.generation,
				                        dd_view_u8_make(bytes, sizeof bytes)));
				DD_EXPECT(t, pump_until(compact_gone, NULL));
				DD_EXPECT(t, pump_until(menu_opened, &t) && !a->tray.menu_waits);
				send_key(PF_KEY_ESCAPE, 0);
				DD_EXPECT_EQ_U64(t, 0, open_menu_commands(t));
			}

			/* Left open: the main window's end takes it along. */
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_VIEW_COMPACT, 0, UI_VIA_TEST));
			DD_EXPECT(t, a->compact_open);
			DD_EXPECT_OK(t, pf_window_close(SM_WINDOW));
			DD_EXPECT(t, pump_until(compact_gone, NULL));
		}
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static size_t inked(const uint8_t* pixels, uint8_t blue, uint8_t green, uint8_t red)
{
	size_t n = 0;
	for (size_t i = 0; i < (size_t)SM_TRAY_SIZE * SM_TRAY_SIZE; ++i)
	{
		const uint8_t* p = pixels + i * 4;
		n += p[0] == blue && p[1] == green && p[2] == red ? 1u : 0u;
	}
	return n;
}

/* The icon's number: its digits' own pixels, and its colour by how high it is. */
static void test_tray_icon_drawn(dd_test* t)
{
	static uint8_t p[SM_TRAY_SIZE * SM_TRAY_SIZE * 4];
	const size_t square = 16; /* one of a digit's pixels, 4 by 4 */
	sm_tray_draw(1, true, false, p);
	DD_EXPECT_EQ_U64(t, 8 * square, inked(p, 0xFF, 0xFF, 0xFF));
	DD_EXPECT_EQ_U64(t, 255, p[3]);
	sm_tray_draw(74, true, false, p);
	DD_EXPECT_EQ_U64(t, (7 + 9) * square, inked(p, 0xFF, 0xFF, 0xFF));
	sm_tray_draw(75, true, false, p);
	DD_EXPECT_EQ_U64(t, (7 + 11) * square, inked(p, 0x30, 0xB4, 0xFF));
	sm_tray_draw(90, true, false, p);
	DD_EXPECT_EQ_U64(t, (12 + 12) * square, inked(p, 0x50, 0x60, 0xFF));
	/* Three digits are narrower: 3 by 4. */
	sm_tray_draw(100, true, false, p);
	DD_EXPECT_EQ_U64(t, (8 + 12 + 12) * 12, inked(p, 0x50, 0x60, 0xFF));
	/* A temperature is hot where the alert is. */
	sm_tray_draw(84, true, true, p);
	DD_EXPECT(t, inked(p, 0x30, 0xB4, 0xFF) != 0);
	sm_tray_draw(85, true, true, p);
	DD_EXPECT(t, inked(p, 0x50, 0x60, 0xFF) != 0);
	/* No reading is two dashes, whatever the value. */
	sm_tray_draw(99, false, true, p);
	DD_EXPECT_EQ_U64(t, 6 * square, inked(p, 0xFF, 0xFF, 0xFF));
}

static bool checked(const sm_app* a, uint32_t command)
{
	return (a->command_states[command - 1] & UI_COMMAND_CHECKED) != 0;
}

/* The options, and the alerts they turn on, from samples made up here. No icon is ever put on the tray by a run nobody
   sees, so nothing is sent. */
static void test_tray_options_and_alerts(dd_test* t)
{
	const uint64_t second = UINT64_C(1000000000);
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		ui_window* w = pf_window_ui(SM_WINDOW);
		char tip[128];
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT(t, !command_enabled(a, SM_CMD_HIDE) && !command_enabled(a, SM_CMD_TRAY_CPU));
		DD_EXPECT_EQ_U64(t, sm_has_tray(), command_enabled(a, SM_CMD_TRAY));
		if (sm_has_tray())
		{
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_TRAY, 0, UI_VIA_TEST));
			DD_EXPECT(t, a->tray.wanted && checked(a, SM_CMD_TRAY) && !a->tray.installed);
			DD_EXPECT(t, checked(a, SM_CMD_TRAY_CPU) && !checked(a, SM_CMD_TRAY_HEAT));
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_TRAY_HEAT, 0, UI_VIA_TEST));
			DD_EXPECT(t, a->tray.shows_heat && !checked(a, SM_CMD_TRAY_CPU) && checked(a, SM_CMD_TRAY_HEAT));
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_TRAY_CPU, 0, UI_VIA_TEST));
			DD_EXPECT(t, !a->tray.shows_heat);
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_TRAY, 0, UI_VIA_TEST));
			DD_EXPECT(t, !a->tray.wanted && !checked(a, SM_CMD_TRAY));
		}
		if (sm_has_tray() && sm_has_alerts())
		{
			/* An alert needs the icon, and goes with it. */
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_ALERT_HEAT, 0, UI_VIA_TEST));
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_ALERT_DISK, 0, UI_VIA_TEST));
			DD_EXPECT(t, checked(a, SM_CMD_ALERT_HEAT) && checked(a, SM_CMD_ALERT_DISK) && checked(a, SM_CMD_TRAY));
			DD_EXPECT_OK(t, ui_command_run(w, SM_CMD_TRAY, 0, UI_VIA_TEST));
			DD_EXPECT(t, !a->tray.alert_heat && !a->tray.alert_disk && !checked(a, SM_CMD_ALERT_DISK));
		}

		a->sample.gpu_temperature_c = 86.0;
		a->sample.disk_total_bytes = UINT64_C(500) << 30;
		a->sample.disk_free_bytes = UINT64_C(9) << 30;
		DD_EXPECT_EQ_U64(t, 0, sm_check_alerts(a, 0)); /* neither is asked for */
		a->tray.alert_heat = true;
		a->tray.alert_disk = true;
		DD_EXPECT_EQ_U64(t, SM_ALERT_DISK, sm_check_alerts(a, second));
		DD_EXPECT_EQ_U64(t, 0, sm_check_alerts(a, 30 * second));
		DD_EXPECT_EQ_U64(t, SM_ALERT_HEAT, sm_check_alerts(a, 31 * second));
		DD_EXPECT_EQ_U64(t, 0, sm_check_alerts(a, 90 * second));
		a->sample.disk_free_bytes = (UINT64_C(10) << 30) + 1;
		DD_EXPECT_EQ_U64(t, 0, sm_check_alerts(a, 91 * second));
		a->sample.disk_free_bytes = UINT64_C(9) << 30;
		DD_EXPECT_EQ_U64(t, 0, sm_check_alerts(a, 92 * second)); /* it never got clear */
		a->sample.disk_free_bytes = UINT64_C(12) << 30;
		DD_EXPECT_EQ_U64(t, 0, sm_check_alerts(a, 93 * second));
		a->sample.disk_free_bytes = UINT64_C(9) << 30;
		DD_EXPECT_EQ_U64(t, SM_ALERT_DISK, sm_check_alerts(a, 94 * second));

		a->sample.cpu_percent = 12.4;
		a->sample.memory_load = 51;
		a->sample.gpu_available = true;
		a->sample.gpu_percent = 30.0;
		sm_tray_tip(a, tip, sizeof tip);
		DD_EXPECT_STR(t,
		              "CPU 12%\nMemory 51%\nGPU 30%, 86 \xC2\xB0"
		              "C\n9.0 GB free",
		              dd_string_cstr(tip));
		a->sample.gpu_available = false;
		a->sample.gpu_temperature_c = 0.0;
		sm_tray_tip(a, tip, sizeof tip);
		DD_EXPECT_STR(t, "CPU 12%\nMemory 51%\n9.0 GB free", dd_string_cstr(tip));
		memset(&a->tray, 0, sizeof a->tray);
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static bool holds(dd_string text, const char* part)
{
	const size_t len = strlen(part);
	for (size_t i = 0; i + len <= text.len; ++i)
	{
		if (memcmp(text.p + i, part, len) == 0)
		{
			return true;
		}
	}
	return false;
}

static size_t lines_of(dd_string text)
{
	size_t n = 0;
	for (size_t i = 0; i < text.len; ++i)
	{
		n += text.p[i] == '\n' ? 1u : 0u;
	}
	return n;
}

/* Every list as CSV, the filter's rows only, and the snapshot, which leaves out what may be private; and the files. */
static void test_export(dd_test* t)
{
	static const sm_tab lists[] = {SM_TAB_PROCESSES, SM_TAB_NETWORK, SM_TAB_WINDOWS,
	                               SM_TAB_LIGHTING,  SM_TAB_STARTUP, SM_TAB_CLEANUP};
	if (!begin(t))
	{
		return;
	}
	{
		sm_app* a = sm_app_state();
		const uint32_t view = a->main_view.view.index;
		const dd_arena_mark mark = dd_arena_save(&a->scratch);
		dd_string text;
		DD_EXPECT(t, pump_until(frame_drawn, NULL));
		DD_EXPECT(t, !command_enabled(a, SM_CMD_EXPORT_LIST) && !command_enabled(a, SM_CMD_EXPORT_SNAPSHOT));
		DD_EXPECT_EQ_U64(t, 0, sm_list_csv(a, &a->scratch).len);
		for (size_t i = 0; i < sizeof lists / sizeof lists[0]; ++i)
		{
			DD_EXPECT_OK(t, select_tab(a, lists[i]));
			text = sm_list_csv(a, &a->scratch);
			/* A child window starts under a closed row. */
			const size_t hidden = lists[i] == SM_TAB_WINDOWS ? 1 : 0;
			DD_EXPECT_EQ_U64(t, sm_table_shown_count(sm_tab_table(a, a->tab)) - hidden + 1, lines_of(text));
			DD_EXPECT(t, holds(text, "\xEF\xBB\xBF") && sm_views_columns(lists[i]) >= 2);
		}

		DD_EXPECT_OK(t, select_tab(a, SM_TAB_STARTUP));
		DD_EXPECT_OK(t, act(view, SM_ID_STARTUP_FILTER, UI_DO_SET_TEXT, 0, 0.0, dd_string_cstr("zeta")));
		text = sm_list_csv(a, &a->scratch);
		DD_EXPECT_EQ_U64(t, 2, lines_of(text));
		DD_EXPECT(t, holds(text, "Enabled"));

		/* What is under a closed row is out of view, and out of the file. */
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_PROCESSES));
		const uint64_t parent = sm_table_shown_row(&a->processes, 0)->id;
		const size_t open_lines = lines_of(sm_list_csv(a, &a->scratch));
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES, UI_DO_COLLAPSE, parent, 0.0, dd_string_make(NULL, 0)));
		DD_EXPECT_EQ_U64(t, open_lines - 1, lines_of(sm_list_csv(a, &a->scratch)));
		DD_EXPECT_OK(t, act(view, SM_ID_PROCESSES, UI_DO_EXPAND, parent, 0.0, dd_string_make(NULL, 0)));

		/* Away from Processes, a process's CPU and disk use come from the last sample. */
		DD_EXPECT_OK(t, select_tab(a, SM_TAB_STARTUP));
		{
			sm_table listing = {0};
			sm_table_begin(&listing, a->alloc);
			sm_take_sample(a);
			sm_take_sample(a);
			DD_EXPECT(t, sm_read_listing(a, SM_LIST_PROCESSES, 0, &listing));
			sm_add_usage(a, &listing);
			for (size_t i = 0; i < listing.rows.count; ++i)
			{
				const sm_row* row = (const sm_row*)(const void*)listing.rows.items + i;
				DD_EXPECT(t, row->usage.cpu_percent >= 0.0 && row->usage.bytes_per_second >= 0.0);
				DD_EXPECT(t, holds(row->cells[SM_PROCESS_CPU], "%"));
			}
			sm_table_free(&listing);
		}

		text = sm_snapshot_text(a, &a->scratch);
		DD_EXPECT(t, holds(text, "\r\nPerformance\r\n") && holds(text, "\r\nCPU: ") && holds(text, "\r\nStartup\r\n") &&
		                 holds(text, "\r\nProcesses\r\n") && holds(text, "\r\nNetwork\r\n"));
		DD_EXPECT(t, holds(text, "41001") && holds(text, "41002"));
		DD_EXPECT(t, !holds(text, "Command line"));

		for (int snapshot = 0; snapshot < 2; ++snapshot)
		{
			static uint8_t storage[1024];
			static uint8_t path[1200];
			static uint8_t head[3];
			dd_string temp = {0};
			sys_file file;
			size_t done = 0;
			if (!DD_EXPECT_OK(t,
			                  sys_folder_path(SYS_FOLDER_TEMP, dd_slice_u8_make(storage, sizeof storage), &temp, NULL)))
			{
				break;
			}
			const int n = snprintf((char*)path, sizeof path, "%.*s/sys-mate-export-%u.txt", (int)temp.len,
			                       (const char*)temp.p, (unsigned)sys_process_id());
			const dd_string at = dd_string_make(path, (size_t)n);
			DD_EXPECT_OK(t, sm_export_to(a, snapshot != 0, at));
			if (DD_EXPECT_OK(t,
			                 sys_file_open(at,
			                               (sys_open_mode){.access = SYS_ACCESS_READ, .disposition = SYS_OPEN_EXISTING},
			                               &file, NULL)))
			{
				DD_EXPECT_OK(t, sys_file_read_at(&file, 0, dd_slice_u8_make(head, sizeof head), &done, NULL));
				DD_EXPECT_EQ_U64(t, 3, done);
				DD_EXPECT(t, (head[0] == 0xEF) == (snapshot == 0));
				sys_file_close(&file);
			}
			DD_EXPECT_OK(t, sys_path_delete(at, NULL));
			/* A place that cannot be written says so. */
			DD_EXPECT(t, sm_export_to(a, snapshot != 0, dd_string_cstr("")) != DD_OK);
		}
		dd_arena_restore(&a->scratch, mark);
		DD_EXPECT_EQ_I64(t, 0, end(t));
	}
}

static const dd_test_case ui_cases[] = {
	{"settings_come_back", test_settings_come_back},
	{"settings_refuse_nonsense", test_settings_refuse_nonsense},
	{"compact_view", test_compact_view},
	{"tray_icon_drawn", test_tray_icon_drawn},
	{"tray_options_and_alerts", test_tray_options_and_alerts},
	{"export", test_export},
	{"offscreen_startup_and_snapshot", test_offscreen_startup_and_snapshot},
	{"cpu_rendering", test_cpu_rendering},
	{"tabs_and_commands", test_tabs_and_commands},
	{"command_tiers", test_command_tiers},
	{"fixture_rows_and_sort", test_fixture_rows_and_sort},
	{"live_process_sort_and_resize", test_live_process_sort_and_resize},
	{"process_network_status", test_process_network_status},
	{"network_failed_text", test_network_failed_text},
	{"network_names", test_network_names},
	{"flat_application_menu", test_flat_application_menu},
	{"windows_tab_where_listed", test_windows_tab_where_listed},
	{"selection_and_refresh_identity", test_selection_and_refresh_identity},
	{"filter_utf8_and_input", test_filter_utf8_and_input},
	{"context_menu_and_dialog_cancel", test_context_menu_and_dialog_cancel},
	{"tree_collapse_expand", test_tree_collapse_expand},
	{"links_between_processes_and_windows", test_links_between_processes_and_windows},
	{"pick_window", test_pick_window},
	{"lighting_tab_and_sync", test_lighting_tab_and_sync},
	{"startup_tab", test_startup_tab},
	{"cleanup_tab", test_cleanup_tab},
	{"cleanup_is_refused_unseen", test_cleanup_is_refused_unseen},
	{"process_details", test_process_details},
	{"kill_tree", test_kill_tree},
	{"network_tools", test_network_tools},
	{"performance_peaks", test_performance_peaks},
	{"window_resize_and_close", test_window_resize_and_close},
};

const dd_test_suite sm_ui_suite = {"ui", ui_cases, sizeof ui_cases / sizeof ui_cases[0]};
