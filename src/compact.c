/* SysMate by Zac Walker
 *
 * The compact view: a small window over the others with the processor, memory, GPU and network charts, in the main
 * window's place while it shows. Closing it brings the main window back. */

#include "app.h"

#include <stddef.h>
#include <string.h>

static const uint32_t compact_charts[SM_COMPACT_CARDS] = {SM_CHART_CPU, SM_CHART_MEMORY, SM_CHART_GPU,
                                                          SM_CHART_NETWORK};

#define COMPACT_CARD(i, title, at, top)                                                                                \
	{.kind = UI_COLUMN,                                                                                                \
	 .children = 2,                                                                                                    \
	 .grow = 1,                                                                                                        \
	 .align = UI_ALIGN_STRETCH,                                                                                        \
	 .pad = 6,                                                                                                         \
	 .gap = 2,                                                                                                         \
	 .state = (uint32_t)offsetof(sm_compact_view, cards[i].box),                                                       \
	 .flags = UI_PANEL | UI_BORDER},                                                                                   \
		{.kind = UI_ROW, .children = 2, .gap = 6, .state = (uint32_t)offsetof(sm_compact_view, cards[i].head)},        \
		{.kind = UI_LABEL,                                                                                             \
	     .grow = 1,                                                                                                    \
	     .align = UI_ALIGN_CENTRE,                                                                                     \
	     .text = DD_STR(title),                                                                                        \
	     .style = UI_TEXT_MUTED,                                                                                       \
	     .state = (uint32_t)offsetof(sm_compact_view, cards[i].name)},                                                 \
		{.kind = UI_LABEL,                                                                                             \
	     .id = SM_ID_CARD_VALUE + (at),                                                                                \
	     .state = (uint32_t)offsetof(sm_compact_view, cards[i].value),                                                 \
	     .buffer = (uint32_t)offsetof(sm_compact_view, cards[i].value_text),                                           \
	     .capacity = (uint32_t)sizeof(((sm_card*)0)->value_text),                                                      \
	     .style = UI_TEXT_STRONG},                                                                                     \
	{                                                                                                                  \
		.kind = UI_CHART, .id = SM_ID_CARD_CHART + (at), .grow = 1, .min_height = 20,                                  \
		.state = (uint32_t)offsetof(sm_compact_view, cards[i].chart), .text = DD_STR(title), .style = UI_CHART_AREA,   \
		.flags = UI_CHART_HIDE_AXES, .min = 0.0, .max = (top)                                                          \
	}

static const ui_def compact_def[] = {
	{.kind = UI_COLUMN,
     .children = SM_COMPACT_CARDS,
     .pad = 6,
     .gap = 6,
     .align = UI_ALIGN_STRETCH,
     .state = (uint32_t)offsetof(sm_compact_view, root)},
	COMPACT_CARD(0, "CPU", SM_CHART_CPU, 100.0),
	COMPACT_CARD(1, "Memory", SM_CHART_MEMORY, 100.0),
	COMPACT_CARD(2, "GPU", SM_CHART_GPU, 100.0),
	COMPACT_CARD(3, "Network", SM_CHART_NETWORK, 100.0),
};

static const ui_slot compact_slots[] = {{.slot = SM_SLOT_MAIN, .dock = UI_FILL}};

void sm_compact_sampled(sm_app* a)
{
	size_t i;
	if (!a->compact_open || !ui_view_shown(&a->compact_view.view))
	{
		return;
	}
	for (i = 0; i < SM_COMPACT_CARDS; ++i)
	{
		sm_views_show_chart(a, &a->compact_view.view, &a->compact_view.cards[i], (sm_chart)compact_charts[i],
		                    SM_RANGE_MINUTE);
	}
}

/* The commands that make sense here: the rest would act on lists that are out of sight. */
static bool belongs(uint32_t command)
{
	return command == SM_CMD_VIEW_COMPACT || command == SM_CMD_RESTORE || command == SM_CMD_EXIT;
}

static uint32_t compact_heard(void* ctx, ui_view* view, const ui_event* e, ui_reply* reply)
{
	sm_app* a = (sm_app*)ctx;
	(void)view;
	(void)reply;
	switch (e->type)
	{
	case UI_EV_OPENED: sm_compact_sampled(a); return UI_DONE;
	case UI_EV_COMMAND:
		if (belongs(e->id))
		{
			(void)sm_run_command(a, e->id, 0, 0);
		}
		return UI_DONE;
	case UI_EV_CLOSED:
		a->compact_open = false;
		if (sm_keeps_settings(a))
		{
			sm_settings_save_place(SM_COMPACT_WINDOW);
		}
		if (a->views_open)
		{
			if (!a->unseen)
			{
				(void)pf_window_command(SM_WINDOW, PF_CMD_SHOW);
				(void)pf_window_command(SM_WINDOW, PF_CMD_ACTIVATE);
			}
			sm_update_commands(a);
			sm_tray_compact_closed(a);
		}
		return UI_DONE;
	default: return UI_DEFAULT;
	}
}

dd_status sm_compact_show(sm_app* a)
{
	sm_compact_view* v = &a->compact_view;
	pf_window_desc desc;
	dd_status status;
	ui_window* w;
	size_t i;
	if (pf_window_exists(SM_COMPACT_WINDOW))
	{
		return pf_window_command(SM_COMPACT_WINDOW, PF_CMD_ACTIVATE);
	}
	memset(&desc, 0, sizeof desc);
	desc.title = dd_string_cstr("SysMate");
	desc.size.width = 240;
	desc.size.height = 320;
	desc.min_size.width = 160;
	desc.min_size.height = 240;
	if (a->unseen)
	{
		desc.flags = (uint32_t)PF_WINDOW_OFFSCREEN;
	}
	else if (sm_keeps_settings(a))
	{
		sm_settings_place(SM_COMPACT_WINDOW, &desc.placement);
	}
	status = pf_window_open(SM_COMPACT_WINDOW, &desc);
	if (status != DD_OK)
	{
		return status;
	}
	(void)pf_window_set_dark_caption(SM_COMPACT_WINDOW, true);
	w = pf_window_ui(SM_COMPACT_WINDOW);
	memset(v, 0, sizeof *v);
	for (i = 0; i < SM_COMPACT_CARDS; ++i)
	{
		v->cards[i].chart.follow = 1;
	}
	v->view.def = compact_def;
	v->view.count = (uint32_t)(sizeof compact_def / sizeof compact_def[0]);
	v->view.size = (uint32_t)sizeof *v;
	v->view.name = dd_string_cstr("compact");
	ui_window_set_slots(w, (ui_slot_list){compact_slots, sizeof compact_slots / sizeof compact_slots[0]});
	a->compact_open = true;
	status = ui_window_set_view(w, SM_SLOT_MAIN, &v->view, compact_heard, a);
	if (status != DD_OK)
	{
		a->compact_open = false;
		(void)pf_window_close(SM_COMPACT_WINDOW);
		return status;
	}
	if (!a->unseen)
	{
		sm_window_keep_on_top(pf_window_native(SM_COMPACT_WINDOW));
		(void)pf_window_command(SM_WINDOW, PF_CMD_HIDE);
	}
	sm_compact_sampled(a);
	sm_update_commands(a);
	return DD_OK;
}
