/* SysMate by Zac Walker
 *
 * SysMate's window: an illustrated tab strip with an application menu over six pages. Performance is a grid
 * of six cards, each a value, a line of detail and a chart of the last minute; Processes, Network and Windows are
 * tables bound to the model's rows, with a filter and the page's buttons under them; About is the product's
 * lines and the system's summary table. A question and a message are modal dialogs of their own. */

#include "app.h"

#include "libdesktop/sys/log.h"
#include "libdesktop/sys/resources.h"

#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum
{
	D_TEXT = 1,
	D_BUTTONS,
	D_OK,
	D_CANCEL,
	BUTTON_WIDTH = 130,
	FILTER_WIDTH = 216,
	CAPTION_GAP = 8,
	TITLE_WIDTH = 124,
	DRAG_WIDTH = 180,
	CARD_HEADER_GAP = 12
};

static dd_string cstr(const char* s)
{
	return dd_string_cstr(s);
}

/* ---- The definitions --------------------------------------------------------------------------------------------- */

/* clang-format off */
static const ui_def main_def[] = {
	{.kind = UI_COLUMN, .children = 2, .state = (uint32_t)offsetof(sm_main_view, root)},
	{.kind = UI_ROW, .children = 2, .pad_x = 12, .gap = 8, .align = UI_ALIGN_STRETCH,
	 .state = (uint32_t)offsetof(sm_main_view, app_header), .flags = UI_CAPTION},
	{.kind = UI_PICTURE, .id = SM_ID_APP_ICON, .width = SM_APP_ICON_SIZE, .height = SM_APP_ICON_SIZE,
	 .state = (uint32_t)offsetof(sm_main_view, app_icon), .flags = UI_DECORATIVE},
	{.kind = UI_COLUMN, .children = 2, .grow = 1, .align = UI_ALIGN_STRETCH,
	 .state = (uint32_t)offsetof(sm_main_view, header_stack)},
	{.kind = UI_ROW, .children = 4, .height = SM_APP_ICON_SIZE / 2, .gap = CAPTION_GAP,
	 .state = (uint32_t)offsetof(sm_main_view, caption)},
	{.kind = UI_LABEL, .id = SM_ID_APP_NAME, .width = TITLE_WIDTH, .pad_x = 10, .text = DD_STR("sys-mate"), .style = UI_TEXT_HEADING,
	 .state = (uint32_t)offsetof(sm_main_view, app_name)},
	{.kind = UI_SPACER, .grow = 1},
	{.kind = UI_BUTTON, .id = SM_ID_MENU, .width = 40, .height = 36, .state = (uint32_t)offsetof(sm_main_view, menu),
	 .text = DD_STR("Menu"), .icon = SM_ICON_MENU, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS | UI_TOOLTIP},
	{.kind = UI_ROW, .id = SM_ID_WINDOW_BUTTONS, .children = 4, .gap = 4, .align = UI_ALIGN_CENTRE,
	 .state = (uint32_t)offsetof(sm_main_view, window_buttons)},
	{.kind = UI_SEPARATOR, .height = 24, .state = (uint32_t)offsetof(sm_main_view, caption_separator)},
	{.kind = UI_BUTTON, .id = SM_ID_MINIMISE, .width = 40, .height = 36, .state = (uint32_t)offsetof(sm_main_view, minimise),
	 .icon = SM_ICON_MINIMISE, .command = UI_CMD_MINIMISE, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_MAXIMISE, .width = 40, .height = 36, .state = (uint32_t)offsetof(sm_main_view, maximise),
	 .icon = SM_ICON_MAXIMISE, .restore_icon = SM_ICON_RESTORE, .command = UI_CMD_MAXIMISE, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_CAPTION_CLOSE, .width = 40, .height = 36, .state = (uint32_t)offsetof(sm_main_view, caption_close),
	 .icon = SM_ICON_CLOSE, .command = UI_CMD_CLOSE, .style = UI_BUTTON_ICON, .flags = UI_NO_FOCUS},
	{.kind = UI_TABS, .id = SM_ID_TABS, .children = 8, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, tabs), .flags = UI_NO_FOCUS},
	{.kind = UI_LABEL, .id = SM_ID_TAB_PERFORMANCE, .text = DD_STR("Performance")},
	{.kind = UI_LABEL, .id = SM_ID_TAB_PROCESSES, .text = DD_STR("Processes")},
	{.kind = UI_LABEL, .id = SM_ID_TAB_NETWORK, .text = DD_STR("Network")},
	{.kind = UI_LABEL, .id = SM_ID_TAB_WINDOWS, .text = DD_STR("Windows")},
	{.kind = UI_LABEL, .id = SM_ID_TAB_LIGHTING, .text = DD_STR("Lighting")},
	{.kind = UI_LABEL, .id = SM_ID_TAB_STARTUP, .text = DD_STR("Startup")},
	{.kind = UI_LABEL, .id = SM_ID_TAB_CLEANUP, .text = DD_STR("Cleanup")},
	{.kind = UI_LABEL, .id = SM_ID_TAB_ABOUT, .text = DD_STR("About")},
	{.kind = UI_SWITCH, .id = SM_ID_PAGES, .children = 8, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, pages)},

	/* Performance: three cards across, two down. */
	{.kind = UI_COLUMN, .children = 3, .pad = 12, .gap = 12, .state = (uint32_t)offsetof(sm_main_view, performance)},

	{.kind = UI_ROW, .children = 3, .gap = 12, .align = UI_ALIGN_STRETCH, .state = (uint32_t)offsetof(sm_main_view, range_row)},
	{.kind = UI_TABS, .id = SM_ID_RANGES, .children = 4, .state = (uint32_t)offsetof(sm_main_view, ranges),
	 .text = DD_STR("Time shown"), .align = UI_ALIGN_CENTRE, .style = UI_TABS_SEGMENTED},
	{.kind = UI_LABEL, .id = SM_ID_RANGE + SM_RANGE_MINUTE, .text = DD_STR("1 min")},
	{.kind = UI_LABEL, .id = SM_ID_RANGE + SM_RANGE_TEN_MINUTES, .text = DD_STR("10 min")},
	{.kind = UI_LABEL, .id = SM_ID_RANGE + SM_RANGE_HOUR, .text = DD_STR("1 hour")},
	{.kind = UI_LABEL, .id = SM_ID_RANGE + SM_RANGE_DAY, .text = DD_STR("24 hours")},
	{.kind = UI_LABEL, .id = SM_ID_PEAK, .grow = 1, .align = UI_ALIGN_CENTRE, .state = (uint32_t)offsetof(sm_main_view, peak),
	 .buffer = (uint32_t)offsetof(sm_main_view, peak_text), .capacity = SM_TEXT_BYTES, .style = UI_TEXT_MUTED, .flags = UI_TOOLTIP},
	{.kind = UI_BUTTON, .id = SM_ID_PEAK_PROCESS, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, peak_process),
	 .text = DD_STR("Go to Process"), .command = SM_CMD_GO_TO_PROCESS, .flags = UI_NO_FOCUS},

	{.kind = UI_ROW, .children = 3, .grow = 1, .gap = 12, .state = (uint32_t)offsetof(sm_main_view, performance_rows[0])},
	{.kind = UI_COLUMN, .children = 4, .grow = 1, .align = UI_ALIGN_STRETCH, .pad = 10, .gap = 4,
	 .state = (uint32_t)offsetof(sm_main_view, cards[0].box), .flags = UI_PANEL | UI_BORDER},
	{.kind = UI_ROW, .children = 2, .gap = CARD_HEADER_GAP, .state = (uint32_t)offsetof(sm_main_view, cards[0].head)},
	{.kind = UI_LABEL, .grow = 1, .align = UI_ALIGN_CENTRE, .state = (uint32_t)offsetof(sm_main_view, cards[0].name), .text = DD_STR("CPU"), .style = UI_TEXT_STRONG},
	{.kind = UI_LABEL, .id = SM_ID_CARD_VALUE + 0, .state = (uint32_t)offsetof(sm_main_view, cards[0].value),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[0].value_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->value_text), .style = UI_TEXT_HEADING},
	{.kind = UI_LABEL, .id = SM_ID_CARD_DETAIL + 0, .state = (uint32_t)offsetof(sm_main_view, cards[0].detail),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[0].detail_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->detail_text), .style = UI_TEXT_MUTED, .flags = UI_TOOLTIP},
	{.kind = UI_CANVAS, .id = SM_ID_CORES, .height = 14, .state = (uint32_t)offsetof(sm_main_view, cores),
	 .text = DD_STR("Logical processors"), .flags = UI_TOOLTIP},
	{.kind = UI_CHART, .id = SM_ID_CARD_CHART + 0, .grow = 1, .min_height = 60, .state = (uint32_t)offsetof(sm_main_view, cards[0].chart),
	 .text = DD_STR("CPU"), .style = UI_CHART_AREA, .flags = UI_CHART_HIDE_AXES, .min = 0.0, .max = 100.0},

	{.kind = UI_COLUMN, .children = 3, .grow = 1, .align = UI_ALIGN_STRETCH, .pad = 10, .gap = 4,
	 .state = (uint32_t)offsetof(sm_main_view, cards[1].box), .flags = UI_PANEL | UI_BORDER},
	{.kind = UI_ROW, .children = 2, .gap = CARD_HEADER_GAP, .state = (uint32_t)offsetof(sm_main_view, cards[1].head)},
	{.kind = UI_LABEL, .grow = 1, .align = UI_ALIGN_CENTRE, .state = (uint32_t)offsetof(sm_main_view, cards[1].name), .text = DD_STR("Memory"), .style = UI_TEXT_STRONG},
	{.kind = UI_LABEL, .id = SM_ID_CARD_VALUE + 1, .state = (uint32_t)offsetof(sm_main_view, cards[1].value),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[1].value_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->value_text), .style = UI_TEXT_HEADING},
	{.kind = UI_LABEL, .id = SM_ID_CARD_DETAIL + 1, .state = (uint32_t)offsetof(sm_main_view, cards[1].detail),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[1].detail_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->detail_text), .style = UI_TEXT_MUTED, .flags = UI_TOOLTIP},
	{.kind = UI_CHART, .id = SM_ID_CARD_CHART + 1, .grow = 1, .min_height = 60, .state = (uint32_t)offsetof(sm_main_view, cards[1].chart),
	 .text = DD_STR("Memory"), .style = UI_CHART_AREA, .flags = UI_CHART_HIDE_AXES, .min = 0.0, .max = 100.0},

	{.kind = UI_COLUMN, .children = 3, .grow = 1, .align = UI_ALIGN_STRETCH, .pad = 10, .gap = 4,
	 .state = (uint32_t)offsetof(sm_main_view, cards[2].box), .flags = UI_PANEL | UI_BORDER},
	{.kind = UI_ROW, .children = 2, .gap = CARD_HEADER_GAP, .state = (uint32_t)offsetof(sm_main_view, cards[2].head)},
	{.kind = UI_LABEL, .grow = 1, .align = UI_ALIGN_CENTRE, .state = (uint32_t)offsetof(sm_main_view, cards[2].name), .text = DD_STR("Disk"), .style = UI_TEXT_STRONG},
	{.kind = UI_LABEL, .id = SM_ID_CARD_VALUE + 2, .state = (uint32_t)offsetof(sm_main_view, cards[2].value),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[2].value_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->value_text), .style = UI_TEXT_HEADING},
	{.kind = UI_LABEL, .id = SM_ID_CARD_DETAIL + 2, .state = (uint32_t)offsetof(sm_main_view, cards[2].detail),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[2].detail_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->detail_text), .style = UI_TEXT_MUTED, .flags = UI_TOOLTIP},
	{.kind = UI_CHART, .id = SM_ID_CARD_CHART + 2, .grow = 1, .min_height = 60, .state = (uint32_t)offsetof(sm_main_view, cards[2].chart),
	 .text = DD_STR("Disk"), .style = UI_CHART_AREA, .flags = UI_CHART_HIDE_AXES, .min = 0.0, .max = 100.0},

	{.kind = UI_ROW, .children = 3, .grow = 1, .gap = 12, .state = (uint32_t)offsetof(sm_main_view, performance_rows[1])},
	{.kind = UI_COLUMN, .children = 3, .grow = 1, .align = UI_ALIGN_STRETCH, .pad = 10, .gap = 4,
	 .state = (uint32_t)offsetof(sm_main_view, cards[3].box), .flags = UI_PANEL | UI_BORDER},
	{.kind = UI_ROW, .children = 2, .gap = CARD_HEADER_GAP, .state = (uint32_t)offsetof(sm_main_view, cards[3].head)},
	{.kind = UI_LABEL, .grow = 1, .align = UI_ALIGN_CENTRE, .state = (uint32_t)offsetof(sm_main_view, cards[3].name), .text = DD_STR("Network"), .style = UI_TEXT_STRONG},
	{.kind = UI_LABEL, .id = SM_ID_CARD_VALUE + 3, .state = (uint32_t)offsetof(sm_main_view, cards[3].value),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[3].value_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->value_text), .style = UI_TEXT_HEADING},
	{.kind = UI_LABEL, .id = SM_ID_CARD_DETAIL + 3, .state = (uint32_t)offsetof(sm_main_view, cards[3].detail),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[3].detail_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->detail_text), .style = UI_TEXT_MUTED, .flags = UI_TOOLTIP},
	{.kind = UI_CHART, .id = SM_ID_CARD_CHART + 3, .grow = 1, .min_height = 60, .state = (uint32_t)offsetof(sm_main_view, cards[3].chart),
	 .text = DD_STR("Network"), .style = UI_CHART_AREA, .flags = UI_CHART_HIDE_AXES, .min = 0.0, .max = 100.0},

	{.kind = UI_COLUMN, .children = 3, .grow = 1, .align = UI_ALIGN_STRETCH, .pad = 10, .gap = 4,
	 .state = (uint32_t)offsetof(sm_main_view, cards[4].box), .flags = UI_PANEL | UI_BORDER},
	{.kind = UI_ROW, .children = 2, .gap = CARD_HEADER_GAP, .state = (uint32_t)offsetof(sm_main_view, cards[4].head)},
	{.kind = UI_LABEL, .grow = 1, .align = UI_ALIGN_CENTRE, .state = (uint32_t)offsetof(sm_main_view, cards[4].name), .text = DD_STR("GPU"), .style = UI_TEXT_STRONG},
	{.kind = UI_LABEL, .id = SM_ID_CARD_VALUE + 4, .state = (uint32_t)offsetof(sm_main_view, cards[4].value),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[4].value_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->value_text), .style = UI_TEXT_HEADING},
	{.kind = UI_LABEL, .id = SM_ID_CARD_DETAIL + 4, .state = (uint32_t)offsetof(sm_main_view, cards[4].detail),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[4].detail_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->detail_text), .style = UI_TEXT_MUTED, .flags = UI_TOOLTIP},
	{.kind = UI_CHART, .id = SM_ID_CARD_CHART + 4, .grow = 1, .min_height = 60, .state = (uint32_t)offsetof(sm_main_view, cards[4].chart),
	 .text = DD_STR("GPU"), .style = UI_CHART_AREA, .flags = UI_CHART_HIDE_AXES, .min = 0.0, .max = 100.0},

	{.kind = UI_COLUMN, .children = 3, .grow = 1, .align = UI_ALIGN_STRETCH, .pad = 10, .gap = 4,
	 .state = (uint32_t)offsetof(sm_main_view, cards[5].box), .flags = UI_PANEL | UI_BORDER},
	{.kind = UI_ROW, .children = 2, .gap = CARD_HEADER_GAP, .state = (uint32_t)offsetof(sm_main_view, cards[5].head)},
	{.kind = UI_LABEL, .grow = 1, .align = UI_ALIGN_CENTRE, .state = (uint32_t)offsetof(sm_main_view, cards[5].name), .text = DD_STR("GPU Temp"), .style = UI_TEXT_STRONG},
	{.kind = UI_LABEL, .id = SM_ID_CARD_VALUE + 5, .state = (uint32_t)offsetof(sm_main_view, cards[5].value),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[5].value_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->value_text), .style = UI_TEXT_HEADING},
	{.kind = UI_LABEL, .id = SM_ID_CARD_DETAIL + 5, .state = (uint32_t)offsetof(sm_main_view, cards[5].detail),
	 .buffer = (uint32_t)offsetof(sm_main_view, cards[5].detail_text), .capacity = (uint32_t)sizeof(((sm_card*)0)->detail_text), .style = UI_TEXT_MUTED, .flags = UI_TOOLTIP},
	{.kind = UI_CHART, .id = SM_ID_CARD_CHART + 5, .grow = 1, .min_height = 60, .state = (uint32_t)offsetof(sm_main_view, cards[5].chart),
	 .text = DD_STR("GPU Temp"), .style = UI_CHART_AREA, .flags = UI_CHART_HIDE_AXES, .min = 0.0, .max = 150.0},

	/* Processes: an optional network notice, the process and module tables, then the filter and buttons. */
	{.kind = UI_COLUMN, .children = 3, .pad = 12, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, processes_page)},
	{.kind = UI_LABEL, .id = SM_ID_PROCESS_NETWORK_STATUS, .state = (uint32_t)offsetof(sm_main_view, process_network_status.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, process_network_status.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_ROW, .children = 2, .gap = 8, .grow = 1, .align = UI_ALIGN_STRETCH, .state = (uint32_t)offsetof(sm_main_view, processes_lists)},
	{.kind = UI_COLUMN, .children = 2, .grow = 2, .state = (uint32_t)offsetof(sm_main_view, processes_box)},
	{.kind = UI_TABLE, .id = SM_ID_PROCESSES, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, processes), .text = DD_STR("Processes")},
	{.kind = UI_LABEL, .id = SM_ID_PROCESSES_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, processes_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, processes_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_COLUMN, .children = 4, .gap = 8, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, modules_box)},
	{.kind = UI_TABLE, .id = SM_ID_PROCESS_DETAILS, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, details), .text = DD_STR("Details")},
	{.kind = UI_LABEL, .id = SM_ID_PROCESS_DETAILS_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, details_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, details_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_TABLE, .id = SM_ID_MODULES, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, modules), .text = DD_STR("Modules")},
	{.kind = UI_LABEL, .id = SM_ID_MODULES_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, modules_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, modules_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_ROW, .children = 2, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, processes_bar.row)},
	{.kind = UI_EDIT, .id = SM_ID_PROCESSES_FILTER, .width = FILTER_WIDTH, .state = (uint32_t)offsetof(sm_main_view, processes_bar.filter),
	 .buffer = (uint32_t)offsetof(sm_main_view, processes_bar.filter_text), .capacity = (uint32_t)sizeof(((sm_bar*)0)->filter_text),
	 .text = DD_STR("Filter"), .style = UI_EDIT_SEARCH},
	{.kind = UI_ROW, .children = 4, .grow = 1, .gap = 8, .align = UI_JUSTIFY_END, .flags = UI_WRAP},
	{.kind = UI_BUTTON, .id = SM_ID_PROCESSES_REFRESH, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, processes_bar.buttons[0]),
	 .text = DD_STR("Refresh"), .command = SM_CMD_REFRESH, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_PROCESSES_WINDOW, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, processes_bar.buttons[1]),
	 .text = DD_STR("Go to Window"), .command = SM_CMD_GO_TO_WINDOW, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_PROCESSES_SHOW, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, processes_bar.buttons[2]),
	 .buffer = (uint32_t)offsetof(sm_main_view, show_text), .capacity = (uint32_t)sizeof(((sm_main_view*)0)->show_text),
	 .command = SM_CMD_SHOW, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_PROCESSES_KILL, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, processes_bar.buttons[3]),
	 .text = DD_STR("Kill Process"), .command = SM_CMD_KILL, .flags = UI_NO_FOCUS},

	/* Network: the connections, over the filter, its checks and buttons. */
	{.kind = UI_COLUMN, .children = 3, .pad = 12, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, network_page)},
	{.kind = UI_TABLE, .id = SM_ID_NETWORK, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, network), .text = DD_STR("Connections")},
	{.kind = UI_LABEL, .id = SM_ID_NETWORK_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, network_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, network_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_ROW, .children = 5, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, network_bar.row)},
	{.kind = UI_EDIT, .id = SM_ID_NETWORK_FILTER, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, network_bar.filter),
	 .buffer = (uint32_t)offsetof(sm_main_view, network_bar.filter_text), .capacity = (uint32_t)sizeof(((sm_bar*)0)->filter_text),
	 .text = DD_STR("Filter"), .style = UI_EDIT_SEARCH},
	{.kind = UI_CHECK, .id = SM_ID_NETWORK_RESOLVE, .state = (uint32_t)offsetof(sm_main_view, network_resolve),
	 .text = DD_STR("Resolve names")},
	{.kind = UI_CHECK, .id = SM_ID_NETWORK_LISTENING, .state = (uint32_t)offsetof(sm_main_view, network_listening),
	 .text = DD_STR("Listening only")},
	{.kind = UI_BUTTON, .id = SM_ID_NETWORK_REFRESH, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, network_bar.buttons[0]),
	 .text = DD_STR("Refresh"), .command = SM_CMD_REFRESH, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_NETWORK_PROCESS, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, network_bar.buttons[1]),
	 .text = DD_STR("Go to Process"), .command = SM_CMD_GO_TO_PROCESS, .flags = UI_NO_FOCUS},

	/* Windows: the window tree and the selected window's properties side by side, over the filter and buttons. */
	{.kind = UI_COLUMN, .children = 3, .pad = 12, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, windows_page)},
	{.kind = UI_ROW, .children = 2, .gap = 8, .grow = 1, .align = UI_ALIGN_STRETCH, .state = (uint32_t)offsetof(sm_main_view, windows_lists)},
	{.kind = UI_COLUMN, .children = 2, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, windows_box)},
	{.kind = UI_TABLE, .id = SM_ID_WINDOWS, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, windows), .text = DD_STR("Windows")},
	{.kind = UI_LABEL, .id = SM_ID_WINDOWS_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, windows_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, windows_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_COLUMN, .children = 2, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, properties_box)},
	{.kind = UI_TABLE, .id = SM_ID_PROPERTIES, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, properties), .text = DD_STR("Window properties")},
	{.kind = UI_LABEL, .id = SM_ID_PROPERTIES_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, properties_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, properties_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_LABEL, .id = SM_ID_WINDOWS_FOUND, .state = (uint32_t)offsetof(sm_main_view, found),
	 .buffer = (uint32_t)offsetof(sm_main_view, found_text), .capacity = (uint32_t)sizeof(((sm_main_view*)0)->found_text),
	 .style = UI_TEXT_MUTED, .flags = UI_HIDDEN},
	{.kind = UI_ROW, .children = 2, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, windows_bar.row)},
	{.kind = UI_ROW, .children = 2, .width = FILTER_WIDTH, .gap = 8},
	{.kind = UI_CANVAS, .id = SM_ID_WINDOWS_FINDER, .width = 28, .height = 28, .state = (uint32_t)offsetof(sm_main_view, windows_finder),
	 .text = DD_STR("Find Window"), .flags = UI_NO_FOCUS | UI_TOOLTIP},
	{.kind = UI_EDIT, .id = SM_ID_WINDOWS_FILTER, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, windows_bar.filter),
	 .buffer = (uint32_t)offsetof(sm_main_view, windows_bar.filter_text), .capacity = (uint32_t)sizeof(((sm_bar*)0)->filter_text),
	 .text = DD_STR("Filter"), .style = UI_EDIT_SEARCH},
	{.kind = UI_ROW, .children = 4, .grow = 1, .gap = 8, .align = UI_JUSTIFY_END, .flags = UI_WRAP},
	{.kind = UI_BUTTON, .id = SM_ID_WINDOWS_REFRESH, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, windows_bar.buttons[0]),
	 .text = DD_STR("Refresh"), .command = SM_CMD_REFRESH, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_WINDOWS_PROCESS, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, windows_bar.buttons[1]),
	 .text = DD_STR("Go to Process"), .command = SM_CMD_GO_TO_PROCESS, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_WINDOWS_SHOW, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, windows_bar.buttons[2]),
	 .buffer = (uint32_t)offsetof(sm_main_view, show_text), .capacity = (uint32_t)sizeof(((sm_main_view*)0)->show_text),
	 .command = SM_CMD_SHOW, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_WINDOWS_CLOSE, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, windows_bar.buttons[3]),
	 .text = DD_STR("Close Window"), .command = SM_CMD_CLOSE_WINDOW, .flags = UI_NO_FOCUS},

	/* Lighting: detected devices on the left, studio controls on the right. */
	{.kind = UI_COLUMN, .children = 1, .pad = 12, .state = (uint32_t)offsetof(sm_main_view, lighting_page)},
	{.kind = UI_ROW, .children = 2, .grow = 1, .gap = 12, .align = UI_ALIGN_STRETCH,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_body)},
	{.kind = UI_COLUMN, .children = 3, .grow = 1, .gap = 8,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_list_box)},
	{.kind = UI_TABLE, .id = SM_ID_LIGHTING_DEVICES, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, lighting_devices),
	 .text = DD_STR("RGB Lighting Devices")},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_EMPTY, .grow = 1, .align = UI_ALIGN_CENTRE | UI_JUSTIFY_CENTRE,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, lighting_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .flags = UI_HIDDEN},
	{.kind = UI_BUTTON, .id = SM_ID_LIGHTING_RESCAN, .width = BUTTON_WIDTH,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_rescan), .text = DD_STR("Rescan"),
	 .command = SM_CMD_REFRESH, .flags = UI_NO_FOCUS},
	{.kind = UI_COLUMN, .children = 11, .grow = 1, .pad = 10, .gap = 5, .align = UI_ALIGN_STRETCH,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_studio), .flags = UI_PANEL | UI_BORDER},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_TITLE, .state = (uint32_t)offsetof(sm_main_view, lighting_title),
	 .buffer = (uint32_t)offsetof(sm_main_view, lighting_title_text),
	 .capacity = (uint32_t)sizeof(((sm_main_view*)0)->lighting_title_text), .style = UI_TEXT_HEADING},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_META, .state = (uint32_t)offsetof(sm_main_view, lighting_meta),
	 .buffer = (uint32_t)offsetof(sm_main_view, lighting_meta_text),
	 .capacity = (uint32_t)sizeof(((sm_main_view*)0)->lighting_meta_text), .style = UI_TEXT_MUTED},
	{.kind = UI_CANVAS, .id = SM_ID_LIGHTING_PALETTE, .height = 60,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_palette), .text = DD_STR("Quick Color Palette"),
	 .flags = UI_NO_FOCUS},
	{.kind = UI_ROW, .children = 2, .gap = 8,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_mode_row)},
	{.kind = UI_LABEL, .width = 120, .state = (uint32_t)offsetof(sm_main_view, lighting_mode_label),
	 .text = DD_STR("Effect Mode"), .style = UI_TEXT_STRONG},
	{.kind = UI_DROPDOWN, .id = SM_ID_LIGHTING_MODE, .grow = 1,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_mode), .text = DD_STR("Effect Mode")},
	{.kind = UI_ROW, .children = 3, .gap = 8,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_color_row)},
	{.kind = UI_LABEL, .width = 120, .state = (uint32_t)offsetof(sm_main_view, lighting_color_label),
	 .text = DD_STR("Color"), .style = UI_TEXT_STRONG},
	{.kind = UI_COLOR, .id = SM_ID_LIGHTING_COLOR, .width = 140,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_color), .text = DD_STR("Color Picker")},
	{.kind = UI_EDIT, .id = SM_ID_LIGHTING_HEX, .width = 104,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_hex),
	 .buffer = (uint32_t)offsetof(sm_main_view, lighting_hex_text),
	 .capacity = (uint32_t)sizeof(((sm_main_view*)0)->lighting_hex_text), .text = DD_STR("#00B4FF")},
	{.kind = UI_ROW, .children = 3, .gap = 8,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_brightness_row)},
	{.kind = UI_LABEL, .width = 120, .state = (uint32_t)offsetof(sm_main_view, lighting_brightness_label),
	 .text = DD_STR("Brightness"), .style = UI_TEXT_STRONG},
	{.kind = UI_SLIDER, .id = SM_ID_LIGHTING_BRIGHTNESS, .grow = 1,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_brightness), .text = DD_STR("Brightness"),
	 .min = 0.0, .max = 100.0, .step = 1.0},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_BRIGHTNESS_VALUE, .width = 64,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_brightness_value),
	 .buffer = (uint32_t)offsetof(sm_main_view, lighting_brightness_text),
	 .capacity = (uint32_t)sizeof(((sm_main_view*)0)->lighting_brightness_text), .style = UI_TEXT_MUTED},
	{.kind = UI_ROW, .id = SM_ID_LIGHTING_SPEED_ROW, .children = 3, .gap = 8,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_speed_row)},
	{.kind = UI_LABEL, .width = 120, .state = (uint32_t)offsetof(sm_main_view, lighting_speed_label),
	 .text = DD_STR("Speed"), .style = UI_TEXT_STRONG},
	{.kind = UI_SLIDER, .id = SM_ID_LIGHTING_SPEED, .grow = 1,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_speed), .text = DD_STR("Speed"),
	 .min = 1.0, .max = 5.0, .step = 1.0},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_SPEED_VALUE, .width = 64,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_speed_value),
	 .buffer = (uint32_t)offsetof(sm_main_view, lighting_speed_text),
	 .capacity = (uint32_t)sizeof(((sm_main_view*)0)->lighting_speed_text), .style = UI_TEXT_MUTED},
	{.kind = UI_ROW, .id = SM_ID_LIGHTING_FLAGS_ROW, .children = 2, .gap = 16,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_flags_row)},
	{.kind = UI_CHECK, .id = SM_ID_LIGHTING_RANDOM, .state = (uint32_t)offsetof(sm_main_view, lighting_random),
	 .text = DD_STR("Random Colors")},
	{.kind = UI_CHECK, .id = SM_ID_LIGHTING_DIRECTION, .state = (uint32_t)offsetof(sm_main_view, lighting_direction),
	 .text = DD_STR("Reverse Direction")},
	{.kind = UI_ROW, .children = 2, .gap = 8,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_reactive_row)},
	{.kind = UI_LABEL, .width = 120, .state = (uint32_t)offsetof(sm_main_view, lighting_reactive_label),
	 .text = DD_STR("Telemetry Sync"), .style = UI_TEXT_STRONG},
	{.kind = UI_DROPDOWN, .id = SM_ID_LIGHTING_REACTIVE, .children = 3, .grow = 1,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_reactive), .text = DD_STR("Telemetry Sync")},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_REACTIVE_MANUAL, .text = DD_STR("Manual")},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_REACTIVE_CPU, .text = DD_STR("CPU Load")},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_REACTIVE_GPU, .text = DD_STR("GPU Load")},
	{.kind = UI_LABEL, .id = SM_ID_LIGHTING_STATUS, .state = (uint32_t)offsetof(sm_main_view, lighting_status),
	 .buffer = (uint32_t)offsetof(sm_main_view, lighting_status_text),
	 .capacity = (uint32_t)sizeof(((sm_main_view*)0)->lighting_status_text), .style = UI_TEXT_MUTED},
	{.kind = UI_ROW, .children = 2, .gap = 8, .flags = UI_WRAP, .align = UI_JUSTIFY_END, .state = (uint32_t)offsetof(sm_main_view, lighting_actions)},
	{.kind = UI_BUTTON, .id = SM_ID_LIGHTING_SYNC, .width = BUTTON_WIDTH,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_sync), .text = DD_STR("Apply to All"),
	 .command = SM_CMD_LIGHTING_SYNC_ALL, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_LIGHTING_APPLY, .width = 116,
	 .state = (uint32_t)offsetof(sm_main_view, lighting_apply), .text = DD_STR("Apply to Device"),
	 .command = SM_CMD_LIGHTING_APPLY, .flags = UI_NO_FOCUS | UI_PRIMARY},

	/* Startup: what runs at sign-in, over the filter and the buttons. */
	{.kind = UI_COLUMN, .children = 3, .pad = 12, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, startup_page)},
	{.kind = UI_TABLE, .id = SM_ID_STARTUP, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, startup), .text = DD_STR("Startup apps")},
	{.kind = UI_LABEL, .id = SM_ID_STARTUP_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, startup_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, startup_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_ROW, .children = 4, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, startup_bar.row)},
	{.kind = UI_EDIT, .id = SM_ID_STARTUP_FILTER, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, startup_bar.filter),
	 .buffer = (uint32_t)offsetof(sm_main_view, startup_bar.filter_text), .capacity = (uint32_t)sizeof(((sm_bar*)0)->filter_text),
	 .text = DD_STR("Filter"), .style = UI_EDIT_SEARCH},
	{.kind = UI_BUTTON, .id = SM_ID_STARTUP_REFRESH, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, startup_bar.buttons[0]),
	 .text = DD_STR("Refresh"), .command = SM_CMD_REFRESH, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_STARTUP_ENABLE, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, startup_bar.buttons[1]),
	 .text = DD_STR("Enable"), .command = SM_CMD_STARTUP_ENABLE, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_STARTUP_DISABLE, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, startup_bar.buttons[2]),
	 .text = DD_STR("Disable"), .command = SM_CMD_STARTUP_DISABLE, .flags = UI_NO_FOCUS},

	/* Cleanup: the drive's space, the places that can be cleared, and the buttons. */
	{.kind = UI_COLUMN, .children = 4, .pad = 12, .gap = 8, .state = (uint32_t)offsetof(sm_main_view, cleanup_page)},
	{.kind = UI_LABEL, .id = SM_ID_CLEANUP_STATUS, .state = (uint32_t)offsetof(sm_main_view, cleanup_status),
	 .buffer = (uint32_t)offsetof(sm_main_view, cleanup_status_text), .capacity = (uint32_t)sizeof(((sm_main_view*)0)->cleanup_status_text)},
	{.kind = UI_TABLE, .id = SM_ID_CLEANUP, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, cleanup), .text = DD_STR("Places to clean up")},
	{.kind = UI_LABEL, .id = SM_ID_CLEANUP_EMPTY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, cleanup_empty.label),
	 .buffer = (uint32_t)offsetof(sm_main_view, cleanup_empty.text), .capacity = (uint32_t)sizeof(((sm_empty*)0)->text),
	 .style = UI_TEXT_MUTED, .align = UI_JUSTIFY_CENTRE | UI_ALIGN_CENTRE, .flags = UI_HIDDEN | UI_WRAP},
	{.kind = UI_ROW, .children = 4, .gap = 8, .flags = UI_WRAP, .align = UI_JUSTIFY_END, .state = (uint32_t)offsetof(sm_main_view, cleanup_bar.row)},
	{.kind = UI_BUTTON, .id = SM_ID_CLEANUP_REFRESH, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, cleanup_bar.buttons[0]),
	 .text = DD_STR("Refresh"), .command = SM_CMD_REFRESH, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_CLEANUP_TICK, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, cleanup_bar.buttons[1]),
	 .text = DD_STR("Tick or Untick"), .command = SM_CMD_CLEANUP_TICK, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_CLEANUP_CANCEL, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, cleanup_bar.buttons[2]),
	 .text = DD_STR("Cancel"), .command = SM_CMD_CLEANUP_CANCEL, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_CLEANUP_RUN, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, cleanup_bar.buttons[3]),
	 .text = DD_STR("Clean Up..."), .command = SM_CMD_CLEANUP_RUN, .flags = UI_NO_FOCUS | UI_PRIMARY},

	/* About: the product's lines, a rule, the summary, and the page's buttons. */
	{.kind = UI_COLUMN, .children = 4, .pad = 28, .gap = 12, .state = (uint32_t)offsetof(sm_main_view, about_page)},
	{.kind = UI_COLUMN, .children = 3, .gap = 2, .state = (uint32_t)offsetof(sm_main_view, about_titles)},
	{.kind = UI_LABEL, .id = SM_ID_ABOUT_NAME, .state = (uint32_t)offsetof(sm_main_view, about_name), .text = DD_STR("SysMate"),
	 .style = UI_TEXT_MEGA},
	{.kind = UI_LABEL, .id = SM_ID_ABOUT_VERSION, .state = (uint32_t)offsetof(sm_main_view, about_version),
	 .text = DD_STR("Version 2.1 - System Information Utility"), .style = UI_TEXT_HEADING},
	{.kind = UI_BUTTON, .id = SM_ID_ABOUT_COPYRIGHT, .state = (uint32_t)offsetof(sm_main_view, about_copyright),
	 .text = DD_STR("Copyright (C) 2002 Zac Walker"), .style = UI_BUTTON_LINK, .align = UI_ALIGN_START, .command = SM_CMD_AUTHOR},
	{.kind = UI_SEPARATOR, .state = (uint32_t)offsetof(sm_main_view, about_rule)},
	{.kind = UI_TABLE, .id = SM_ID_SUMMARY, .grow = 1, .state = (uint32_t)offsetof(sm_main_view, summary), .text = DD_STR("System summary")},
	{.kind = UI_ROW, .children = 4, .gap = 8, .flags = UI_WRAP, .align = UI_JUSTIFY_END, .state = (uint32_t)offsetof(sm_main_view, about_bar.row)},
	{.kind = UI_BUTTON, .id = SM_ID_ABOUT_REFRESH, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, about_bar.buttons[0]),
	 .text = DD_STR("Refresh"), .command = SM_CMD_REFRESH, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_ABOUT_COPY, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, about_bar.buttons[1]),
	 .text = DD_STR("Copy to Clipboard"), .command = SM_CMD_COPY_ABOUT, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_ABOUT_SUPPORT, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, about_bar.buttons[3]),
	 .text = DD_STR("Support"), .command = SM_CMD_SUPPORT, .flags = UI_NO_FOCUS},
	{.kind = UI_BUTTON, .id = SM_ID_ABOUT_REPORT, .width = BUTTON_WIDTH, .state = (uint32_t)offsetof(sm_main_view, about_bar.buttons[2]),
	 .text = DD_STR("Report an Issue"), .command = SM_CMD_REPORT_ISSUE, .flags = UI_NO_FOCUS},
};
/* clang-format on */

/* A message: its text and OK, which Enter and Escape press. */
static const ui_def message_def[] = {
	{.kind = UI_COLUMN, .children = 2, .pad = 16, .gap = 12, .state = (uint32_t)offsetof(sm_dialog_view, root)},
	{.kind = UI_LABEL,
     .id = D_TEXT,
     .state = (uint32_t)offsetof(sm_dialog_view, text),
     .buffer = (uint32_t)offsetof(sm_dialog_view, text_buf),
     .capacity = (uint32_t)sizeof(((sm_dialog_view*)0)->text_buf),
     .flags = UI_WRAP | UI_SELECTABLE},
	{.kind = UI_ROW,
     .id = D_BUTTONS,
     .children = 1,
     .align = UI_JUSTIFY_END,
     .state = (uint32_t)offsetof(sm_dialog_view, buttons)},
	{.kind = UI_BUTTON,
     .id = D_OK,
     .width = 88,
     .state = (uint32_t)offsetof(sm_dialog_view, ok),
     .text = DD_STR("OK"),
     .flags = UI_PRIMARY | UI_CANCEL},
};

/* A question: OK does what it asks, Cancel and Escape do not. */
static const ui_def confirm_def[] = {
	{.kind = UI_COLUMN, .children = 2, .pad = 16, .gap = 12, .state = (uint32_t)offsetof(sm_dialog_view, root)},
	{.kind = UI_LABEL,
     .id = D_TEXT,
     .state = (uint32_t)offsetof(sm_dialog_view, text),
     .buffer = (uint32_t)offsetof(sm_dialog_view, text_buf),
     .capacity = (uint32_t)sizeof(((sm_dialog_view*)0)->text_buf),
     .flags = UI_WRAP | UI_SELECTABLE},
	{.kind = UI_ROW,
     .id = D_BUTTONS,
     .children = 2,
     .gap = 8,
     .align = UI_JUSTIFY_END,
     .state = (uint32_t)offsetof(sm_dialog_view, buttons)},
	{.kind = UI_BUTTON,
     .id = D_OK,
     .width = 88,
     .state = (uint32_t)offsetof(sm_dialog_view, ok),
     .text = DD_STR("OK"),
     .flags = UI_PRIMARY},
	{.kind = UI_BUTTON,
     .id = D_CANCEL,
     .width = 88,
     .state = (uint32_t)offsetof(sm_dialog_view, cancel),
     .text = DD_STR("Cancel"),
     .flags = UI_CANCEL},
};

static const ui_slot window_slots[] = {
	{.slot = SM_SLOT_MAIN, .dock = UI_FILL},
};

/* ---- The fields -------------------------------------------------------------------------------------------------- */

/* Every list binds sm_row: its key and state, then its cells in order, so a heading's field is the cell's index + 2. A
   tree's depth comes after its cells. */
enum
{
	FIRST_CELL_FIELD = 2
};

static const ui_field process_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[SM_PROCESS_NAME]),
     .text = DD_STR("Name"),
     .width = 178,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[SM_PROCESS_MEMORY]),
     .text = DD_STR("Memory"),
     .width = 95,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[SM_PROCESS_CPU]),
     .text = DD_STR("CPU"),
     .width = 65,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[SM_PROCESS_DISK]),
     .text = DD_STR("Disk I/O"),
     .width = 110,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[SM_PROCESS_GPU]),
     .text = DD_STR("GPU"),
     .width = 65,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[SM_PROCESS_NETWORK]),
     .text = DD_STR("Network"),
     .width = 105,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
	{.use = UI_USE_DEPTH, .type = UI_TYPE_U32, .at = (uint32_t)offsetof(sm_row, depth)},
};

static const ui_field module_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Name"),
     .width = 145,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Path"),
     .width = 300,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[2]),
     .text = DD_STR("Size"),
     .width = 80,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
};

static const ui_field connection_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Process / Protocol"),
     .width = 180,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Local Address"),
     .width = 190,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[2]),
     .text = DD_STR("Remote Address"),
     .width = 190,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[3]),
     .text = DD_STR("State"),
     .width = 110,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[4]),
     .text = DD_STR("PID"),
     .width = 70,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[5]),
     .text = DD_STR("Remote Name"),
     .width = 160,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_DEPTH, .type = UI_TYPE_U32, .at = (uint32_t)offsetof(sm_row, depth)},
};

static const ui_field window_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Title"),
     .width = 150,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Class"),
     .width = 150,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[2]),
     .text = DD_STR("PID"),
     .width = 70,
     .flags = UI_FIELD_RIGHT | UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[3]),
     .text = DD_STR("Handle"),
     .width = 100,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_DEPTH, .type = UI_TYPE_U32, .at = (uint32_t)offsetof(sm_row, depth)},
};

static const ui_field property_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Property"),
     .width = 175,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Value"),
     .width = 260,
     .flags = UI_FIELD_SORT},
};

static const ui_field summary_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Property"),
     .width = 220,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Value"),
     .width = 500,
     .flags = UI_FIELD_SORT},
};

static const ui_field lighting_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_TITLE,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Device"),
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Type"),
     .width = 84,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[2]),
     .text = DD_STR("Mode"),
     .width = 82,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[3]),
     .text = DD_STR("Color"),
     .width = 94,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_ICON, .type = UI_TYPE_U32, .at = (uint32_t)offsetof(sm_row, icon)},
};

static const ui_field startup_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Name"),
     .width = 190,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Status"),
     .width = 80,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[2]),
     .text = DD_STR("Location"),
     .width = 170,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[3]),
     .text = DD_STR("Command"),
     .width = 400,
     .flags = UI_FIELD_SORT},
};

static const ui_field cleanup_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_row, id)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = (uint32_t)offsetof(sm_row, state)},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[0]),
     .text = DD_STR("Clear"),
     .width = 60,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[1]),
     .text = DD_STR("Name"),
     .width = 200,
     .flags = UI_FIELD_SORT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[2]),
     .text = DD_STR("Size"),
     .width = 90,
     .flags = UI_FIELD_SORT | UI_FIELD_RIGHT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[3]),
     .text = DD_STR("Files"),
     .width = 80,
     .flags = UI_FIELD_SORT | UI_FIELD_RIGHT},
	{.use = UI_USE_COLUMN,
     .type = UI_TYPE_STRING,
     .at = (uint32_t)offsetof(sm_row, cells[4]),
     .text = DD_STR("What Clearing It Means"),
     .width = 440,
     .flags = UI_FIELD_SORT},
};

static const ui_field lighting_mode_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_lighting_mode_info, key)},
	{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = (uint32_t)offsetof(sm_lighting_mode_info, label)},
};

/* Each chart's series in their own colours: one, but for the network's two. */
#define POINT_KEY {.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = (uint32_t)offsetof(sm_point, key)}
#define POINT_TITLE                                                                                                    \
	{.use = UI_USE_TITLE,                                                                                              \
	 .type = UI_TYPE_CHARS,                                                                                            \
	 .at = (uint32_t)offsetof(sm_point, reading.title),                                                                \
	 .size = SM_READING_BYTES}
static const ui_field chart_fields[SM_CHARTS][4] = {
	{POINT_KEY,
     POINT_TITLE,
     {.use = UI_USE_VALUE,
      .type = UI_TYPE_F64,
      .at = (uint32_t)offsetof(sm_point, reading.value),
      .text = DD_STR("CPU"),
      .digits = 1,
      .color = 0xFFFFB400}},
	{POINT_KEY,
     POINT_TITLE,
     {.use = UI_USE_VALUE,
      .type = UI_TYPE_F64,
      .at = (uint32_t)offsetof(sm_point, reading.value),
      .text = DD_STR("Memory"),
      .digits = 1,
      .color = 0xFFFF00B4}},
	{POINT_KEY,
     POINT_TITLE,
     {.use = UI_USE_VALUE,
      .type = UI_TYPE_F64,
      .at = (uint32_t)offsetof(sm_point, reading.value),
      .text = DD_STR("Disk"),
      .digits = 1,
      .color = 0xFF64C800}},
	{POINT_KEY,
     POINT_TITLE,
     {.use = UI_USE_VALUE,
      .type = UI_TYPE_F64,
      .at = (uint32_t)offsetof(sm_point, reading.value),
      .text = DD_STR("Down MB/s"),
      .digits = 2,
      .color = 0xFF00B4FF},
     {.use = UI_USE_VALUE,
      .type = UI_TYPE_F64,
      .at = (uint32_t)offsetof(sm_point, reading.second),
      .text = DD_STR("Up MB/s"),
      .digits = 2,
      .color = 0xFFFF8C3C}},
	{POINT_KEY,
     POINT_TITLE,
     {.use = UI_USE_VALUE,
      .type = UI_TYPE_F64,
      .at = (uint32_t)offsetof(sm_point, reading.value),
      .text = DD_STR("GPU"),
      .digits = 1,
      .color = 0xFF5050FF}},
	{POINT_KEY,
     POINT_TITLE,
     {.use = UI_USE_VALUE,
      .type = UI_TYPE_F64,
      .at = (uint32_t)offsetof(sm_point, reading.value),
      .text = DD_STR("GPU Temp"),
      .digits = 1,
      .color = 0xFFDCDC64}},
};

/* ---- The lists --------------------------------------------------------------------------------------------------- */

/* What a list control shows: its table, fields, empty label and row menu. */
typedef struct sm_list_view
{
	const char* key; /* its name in the settings */
	uint32_t id;
	uint32_t empty;
	uint32_t menu;
	uint32_t field_count;
	const ui_field* fields;
	sm_tab tab;
	uint32_t filtered; /* the tab's filter applies to it */
} sm_list_view;

static const sm_list_view list_views[] = {
	{"processes", SM_ID_PROCESSES, SM_ID_PROCESSES_EMPTY, SM_MENU_PROCESS_ROW,
     sizeof process_fields / sizeof process_fields[0], process_fields, SM_TAB_PROCESSES, 1},
	{"modules", SM_ID_MODULES, SM_ID_MODULES_EMPTY, SM_MENU_MODULE_ROW, sizeof module_fields / sizeof module_fields[0],
     module_fields, SM_TAB_PROCESSES, 0},
	{"details", SM_ID_PROCESS_DETAILS, SM_ID_PROCESS_DETAILS_EMPTY, SM_MENU_PLAIN_ROW,
     sizeof property_fields / sizeof property_fields[0], property_fields, SM_TAB_PROCESSES, 0},
	{"network", SM_ID_NETWORK, SM_ID_NETWORK_EMPTY, SM_MENU_NETWORK_ROW,
     sizeof connection_fields / sizeof connection_fields[0], connection_fields, SM_TAB_NETWORK, 1},
	{"windows", SM_ID_WINDOWS, SM_ID_WINDOWS_EMPTY, SM_MENU_WINDOW_ROW, sizeof window_fields / sizeof window_fields[0],
     window_fields, SM_TAB_WINDOWS, 1},
	{"properties", SM_ID_PROPERTIES, SM_ID_PROPERTIES_EMPTY, SM_MENU_PLAIN_ROW,
     sizeof property_fields / sizeof property_fields[0], property_fields, SM_TAB_WINDOWS, 0},
	{"lighting", SM_ID_LIGHTING_DEVICES, SM_ID_LIGHTING_EMPTY, SM_MENU_LIGHTING_ROW,
     sizeof lighting_fields / sizeof lighting_fields[0], lighting_fields, SM_TAB_LIGHTING, 0},
	{"startup", SM_ID_STARTUP, SM_ID_STARTUP_EMPTY, SM_MENU_STARTUP_ROW,
     sizeof startup_fields / sizeof startup_fields[0], startup_fields, SM_TAB_STARTUP, 1},
	{"cleanup", SM_ID_CLEANUP, SM_ID_CLEANUP_EMPTY, SM_MENU_CLEANUP_ROW,
     sizeof cleanup_fields / sizeof cleanup_fields[0], cleanup_fields, SM_TAB_CLEANUP, 0},
	{"summary", SM_ID_SUMMARY, 0, 0, sizeof summary_fields / sizeof summary_fields[0], summary_fields, SM_TAB_ABOUT, 0},
};

enum
{
	LIST_VIEWS = sizeof list_views / sizeof list_views[0],
	LEAST_COLUMN = 16, /* a remembered width outside these is not one the user set */
	MOST_COLUMN = 4000
};

static const sm_list_view* list_view_of(uint32_t id)
{
	size_t i;
	for (i = 0; i < LIST_VIEWS; ++i)
	{
		if (list_views[i].id == id)
		{
			return &list_views[i];
		}
	}
	return NULL;
}

static sm_table* table_of(sm_app* a, uint32_t id)
{
	switch (id)
	{
	case SM_ID_PROCESSES: return &a->processes;
	case SM_ID_MODULES: return &a->modules;
	case SM_ID_PROCESS_DETAILS: return &a->details;
	case SM_ID_NETWORK: return &a->network;
	case SM_ID_WINDOWS: return &a->windows;
	case SM_ID_PROPERTIES: return &a->properties;
	case SM_ID_LIGHTING_DEVICES: return &a->lighting;
	case SM_ID_STARTUP: return &a->startup;
	case SM_ID_CLEANUP: return &a->cleanup_table;
	case SM_ID_SUMMARY: return &a->summary_table;
	default: return NULL;
	}
}

static ui_table_state* table_state_of(sm_main_view* v, uint32_t id)
{
	switch (id)
	{
	case SM_ID_PROCESSES: return &v->processes;
	case SM_ID_MODULES: return &v->modules;
	case SM_ID_PROCESS_DETAILS: return &v->details;
	case SM_ID_NETWORK: return &v->network;
	case SM_ID_WINDOWS: return &v->windows;
	case SM_ID_PROPERTIES: return &v->properties;
	case SM_ID_LIGHTING_DEVICES: return &v->lighting_devices;
	case SM_ID_STARTUP: return &v->startup;
	case SM_ID_CLEANUP: return &v->cleanup;
	case SM_ID_SUMMARY: return &v->summary;
	default: return NULL;
	}
}

static bool main_shown(sm_app* a)
{
	return a->views_open && ui_view_shown(&a->main_view.view);
}

/* The text a list says when it shows nothing: why it is empty where its read or its build failed. */
static dd_string empty_text(sm_app* a, uint32_t id)
{
	const sm_table* t = table_of(a, id);
	const bool failed = t != NULL && t->failed;
	switch (id)
	{
	case SM_ID_PROCESSES:
		if (a->processes_failed)
		{
			return cstr("The process list could not be read");
		}
		break;
	case SM_ID_NETWORK:
		if (a->network_failed)
		{
			return cstr("The connection list could not be read");
		}
		if (!failed && a->listening_only)
		{
			return cstr("No matching items");
		}
		break;
	case SM_ID_WINDOWS:
		if (a->windows_failed)
		{
			return cstr("The window list could not be read");
		}
		break;
	case SM_ID_STARTUP:
		if (a->startup_failed)
		{
			return cstr("The startup apps could not be read");
		}
		break;
	case SM_ID_MODULES:
		if (sm_table_selected_row(&a->processes) == NULL)
		{
			return cstr("Select a process to list its modules");
		}
		return a->modules_unavailable ? cstr("Modules unavailable") : cstr("Empty");
	case SM_ID_PROCESS_DETAILS:
		return failed ? cstr("The details could not be shown") : cstr("Select a process to see its details");
	case SM_ID_PROPERTIES:
		return failed ? cstr("The properties could not be shown") : cstr("Select a window to see its properties");
	case SM_ID_LIGHTING_DEVICES:
		return failed ? cstr("The devices could not be shown") : cstr("No compatible RGB devices detected");
	default: break;
	}
	if (failed)
	{
		return cstr("The list could not be shown");
	}
	{
		const sm_list_view* lv = list_view_of(id);
		const bool filtered = lv != NULL && lv->filtered != 0 && sm_filter_of(a, lv->tab).len != 0;
		return filtered ? cstr("No matching items") : cstr("Empty");
	}
}

/* The table's rows bound to its control, the selected one marked, a tree's open rows marked, and its empty text shown
   where none show. */
void sm_views_rebind_list(sm_app* a, uint32_t id)
{
	sm_main_view* v = &a->main_view;
	const sm_list_view* lv = list_view_of(id);
	sm_table* t = table_of(a, id);
	const sm_expansion* set;
	ui_binding b;
	size_t i;
	bool empty;
	if (lv == NULL || t == NULL || !main_shown(a))
	{
		return;
	}
	set = t->tree ? sm_tree_of(a, t) : NULL;
	for (i = 0; i < t->rows.count; ++i)
	{
		sm_row* row = (sm_row*)(t->rows.items + i * sizeof(sm_row));
		uint8_t state = t->selected != 0 && row->id == t->selected ? (uint8_t)UI_ITEM_SELECTED : (uint8_t)0;
		if (set != NULL && sm_expansion_is_open(set, row->id))
		{
			state |= (uint8_t)UI_ITEM_EXPANDED;
		}
		row->state = state;
	}
	empty = t->shown.count == 0;
	memset(&b, 0, sizeof b);
	b.fields = lv->fields;
	b.field_count = lv->field_count;
	b.stride = (uint32_t)sizeof(sm_row);
	/* A null order is every record: where none matches, none is bound. */
	if (!empty)
	{
		b.records = t->rows.items;
		b.count = (uint32_t)t->rows.count;
		b.order = (const uint32_t*)t->shown.items;
		b.order_count = (uint32_t)t->shown.count;
	}
	(void)ui_bind(&v->view, id, b);
	if (lv->empty != 0)
	{
		if (empty)
		{
			(void)ui_set_text(&v->view, lv->empty, empty_text(a, id));
		}
		ui_show(&v->view, id, !empty);
		ui_show(&v->view, lv->empty, empty);
	}
}

void sm_views_rebind(sm_app* a, sm_tab tab)
{
	switch (tab)
	{
	case SM_TAB_PERFORMANCE: break;
	case SM_TAB_PROCESSES:
		sm_views_rebind_list(a, SM_ID_PROCESSES);
		sm_views_rebind_list(a, SM_ID_PROCESS_DETAILS);
		sm_views_rebind_list(a, SM_ID_MODULES);
		break;
	case SM_TAB_NETWORK: sm_views_rebind_list(a, SM_ID_NETWORK); break;
	case SM_TAB_WINDOWS:
		sm_views_rebind_list(a, SM_ID_WINDOWS);
		sm_views_rebind_list(a, SM_ID_PROPERTIES);
		break;
	case SM_TAB_LIGHTING: sm_views_rebind_list(a, SM_ID_LIGHTING_DEVICES); break;
	case SM_TAB_STARTUP: sm_views_rebind_list(a, SM_ID_STARTUP); break;
	case SM_TAB_CLEANUP: sm_views_rebind_list(a, SM_ID_CLEANUP); break;
	case SM_TAB_ABOUT: sm_views_rebind_list(a, SM_ID_SUMMARY); break;
	}
}

void sm_views_cleanup_status(sm_app* a, dd_string text)
{
	if (main_shown(a))
	{
		(void)ui_set_text(&a->main_view.view, SM_ID_CLEANUP_STATUS, text);
	}
}

void sm_views_process_network_status(sm_app* a, const dd_error* error)
{
	sm_main_view* v = &a->main_view;
	if (!main_shown(a))
	{
		return;
	}
	dd_string text = {0};
	if (error->status == DD_ACCESS_DENIED)
	{
		text = cstr("Windows blocked process network monitoring. Run SysMate as administrator to see network usage.");
	}
	else if (error->status != DD_OK)
	{
		text = cstr(error->text);
	}
	if (!dd_string_eq(text, cstr(v->process_network_status.text)))
	{
		(void)ui_set_text(&v->view, SM_ID_PROCESS_NETWORK_STATUS, text);
		ui_show(&v->view, SM_ID_PROCESS_NETWORK_STATUS, text.len != 0);
	}
}

static ui_color pack_rgb(const sm_rgb_color color)
{
	return (ui_color)(UINT32_C(0xFF000000) | ((uint32_t)color.b << 16) | ((uint32_t)color.g << 8) | (uint32_t)color.r);
}

static sm_rgb_color unpack_rgb(const ui_color color)
{
	return (sm_rgb_color){(uint8_t)(color & 0xFFu), (uint8_t)((color >> 8) & 0xFFu), (uint8_t)((color >> 16) & 0xFFu),
	                      0};
}

void sm_views_sync_lighting(sm_app* a)
{
	sm_main_view* v = &a->main_view;
	const sm_row* selected = sm_table_selected_row(&a->lighting);
	char buf[SM_TEXT_BYTES];
	int n;
	if (!main_shown(a))
	{
		return;
	}
	v->lighting_reactive.value = SM_ID_LIGHTING_REACTIVE_MANUAL + (uint32_t)a->lighting_reactive;
	ui_update(&v->view, SM_ID_LIGHTING_REACTIVE);
	(void)ui_set_text(&v->view, SM_ID_LIGHTING_STATUS, cstr(a->lighting_status));

	if (selected == NULL || !a->lighting_has_draft)
	{
		ui_binding empty_bind;
		memset(&empty_bind, 0, sizeof empty_bind);
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_TITLE, cstr("No RGB Device Selected"));
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_META, cstr("Connect a compatible RGB device and click Rescan."));
		if (v->lighting_modes_bound != 0)
		{
			(void)ui_bind(&v->view, SM_ID_LIGHTING_MODE, empty_bind);
			v->lighting_modes_bound = 0;
		}
		ui_enable(&v->view, SM_ID_LIGHTING_MODE, false);
		ui_enable(&v->view, SM_ID_LIGHTING_COLOR, false);
		ui_enable(&v->view, SM_ID_LIGHTING_HEX, false);
		ui_enable(&v->view, SM_ID_LIGHTING_BRIGHTNESS, false);
		ui_enable(&v->view, SM_ID_LIGHTING_SPEED, false);
		ui_enable(&v->view, SM_ID_LIGHTING_RANDOM, false);
		ui_enable(&v->view, SM_ID_LIGHTING_DIRECTION, false);
		ui_show(&v->view, SM_ID_LIGHTING_SPEED_ROW, false);
		ui_show(&v->view, SM_ID_LIGHTING_FLAGS_ROW, false);
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_HEX, cstr(""));
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_BRIGHTNESS_VALUE, cstr("n/a"));
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_SPEED_VALUE, cstr("n/a"));
		ui_update(&v->view, SM_ID_LIGHTING_PALETTE);
		return;
	}

	{
		const sm_lighting_device* dev = &selected->data.lighting;
		const sm_lighting_state* st = &a->lighting_draft;
		size_t mode_count = 0;
		const sm_lighting_mode_info* modes = sm_lighting_modes(dev->protocol, &mode_count);
		const sm_lighting_mode_info* cur = sm_lighting_find_mode_code(dev->protocol, st->mode);
		const dd_string proto = sm_lighting_protocol_label(dev->protocol);
		ui_binding mb;
		char hex[8];
		const size_t hex_len = sm_rgb_format_hex(st->color, hex);
		const double max_b = dev->max_brightness > 0 ? (double)dev->max_brightness : 1.0;
		const double pct = (double)st->brightness / max_b * 100.0;
		const bool uses_color = cur == NULL || cur->uses_color;
		const bool uses_speed = cur != NULL && cur->uses_speed;
		const bool supports_random = dev->supports_random_color && cur != NULL && cur->supports_random;
		const bool supports_dir = dev->supports_direction && cur != NULL && cur->supports_direction;

		(void)ui_set_text(&v->view, SM_ID_LIGHTING_TITLE, dev->name);
		n = snprintf(buf, sizeof buf, "%.*s  |  %.*s", (int)proto.len, (const char*)proto.p, (int)dev->status_text.len,
		             (const char*)dev->status_text.p);
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_META,
		                  dd_string_make((const uint8_t*)buf, n > 0 && (size_t)n < sizeof buf ? (size_t)n : 0));

		/* The mode list is bound again only when the device's protocol changes: rebinding on every slider or colour
		   tick would relayout the dropdown and close its popup. The choice follows the draft by key. */
		v->lighting_mode.key = (uint64_t)st->mode + 1u;
		if (v->lighting_modes_bound != (uint32_t)dev->protocol + 1u)
		{
			memset(&mb, 0, sizeof mb);
			if (mode_count > sizeof v->lighting_modes / sizeof v->lighting_modes[0])
			{
				mode_count = sizeof v->lighting_modes / sizeof v->lighting_modes[0];
			}
			if (modes != NULL && mode_count != 0)
			{
				memcpy(v->lighting_modes, modes, mode_count * sizeof(sm_lighting_mode_info));
			}
			mb.fields = lighting_mode_fields;
			mb.field_count = sizeof lighting_mode_fields / sizeof lighting_mode_fields[0];
			mb.records = v->lighting_modes;
			mb.count = (uint32_t)mode_count;
			mb.stride = (uint32_t)sizeof(sm_lighting_mode_info);
			(void)ui_bind(&v->view, SM_ID_LIGHTING_MODE, mb);
			v->lighting_modes_bound = (uint32_t)dev->protocol + 1u;
		}
		else
		{
			ui_update(&v->view, SM_ID_LIGHTING_MODE);
		}
		ui_enable(&v->view, SM_ID_LIGHTING_MODE, true);

		v->lighting_color.value = pack_rgb(st->color);
		ui_update(&v->view, SM_ID_LIGHTING_COLOR);
		ui_enable(&v->view, SM_ID_LIGHTING_COLOR, uses_color);
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_HEX, dd_string_make((const uint8_t*)hex, hex_len));
		ui_enable(&v->view, SM_ID_LIGHTING_HEX, uses_color);

		v->lighting_brightness.value = pct;
		ui_update(&v->view, SM_ID_LIGHTING_BRIGHTNESS);
		ui_enable(&v->view, SM_ID_LIGHTING_BRIGHTNESS, dev->max_brightness > dev->min_brightness);
		n = snprintf(buf, sizeof buf, "%.0f%%", pct);
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_BRIGHTNESS_VALUE,
		                  dd_string_make((const uint8_t*)buf, n > 0 && (size_t)n < sizeof buf ? (size_t)n : 0));

		v->lighting_speed.value = (double)st->speed;
		ui_update(&v->view, SM_ID_LIGHTING_SPEED);
		ui_enable(&v->view, SM_ID_LIGHTING_SPEED, uses_speed);
		ui_show(&v->view, SM_ID_LIGHTING_SPEED_ROW, dev->max_speed != 0);
		n = snprintf(buf, sizeof buf, "%u / %u", (unsigned)st->speed, (unsigned)dev->max_speed);
		(void)ui_set_text(&v->view, SM_ID_LIGHTING_SPEED_VALUE,
		                  dd_string_make((const uint8_t*)buf, n > 0 && (size_t)n < sizeof buf ? (size_t)n : 0));

		v->lighting_random.value = st->random_color ? (uint8_t)UI_CHECK_ON : (uint8_t)UI_CHECK_OFF;
		ui_update(&v->view, SM_ID_LIGHTING_RANDOM);
		ui_enable(&v->view, SM_ID_LIGHTING_RANDOM, supports_random);

		v->lighting_direction.value = st->direction != 0 ? (uint8_t)UI_CHECK_ON : (uint8_t)UI_CHECK_OFF;
		ui_update(&v->view, SM_ID_LIGHTING_DIRECTION);
		ui_enable(&v->view, SM_ID_LIGHTING_DIRECTION, supports_dir);
		ui_show(&v->view, SM_ID_LIGHTING_FLAGS_ROW, dev->supports_random_color || dev->supports_direction);

		ui_update(&v->view, SM_ID_LIGHTING_PALETTE);
	}
}

/* Opens every row above a tree's selected row: whether any was closed. Bounded by the rows, whatever their links. */
static bool open_above_selected(sm_app* a, const sm_table* t, sm_expansion* set)
{
	const sm_row* row = sm_table_find(t, t->selected);
	bool opened = false;
	if (row == NULL)
	{
		return false;
	}
	for (size_t steps = 0; row->parent != SM_NO_PARENT && row->parent < t->rows.count && steps < t->rows.count; ++steps)
	{
		const sm_row* up = (const sm_row*)t->rows.items + row->parent;
		if (!sm_expansion_is_open(set, up->id) && sm_expansion_set(set, a->alloc, up->id, true))
		{
			opened = true;
		}
		row = up;
	}
	return opened;
}

/* A tree's selected row shown: the rows above it opened, and the list scrolled to it, where any was closed. */
static void reveal_selected(sm_app* a, uint32_t id)
{
	sm_table* t = table_of(a, id);
	sm_expansion* set = t != NULL && t->tree ? sm_tree_of(a, t) : NULL;
	if (set == NULL || t->selected == 0 || !open_above_selected(a, t, set))
	{
		return;
	}
	sm_views_rebind_list(a, id);
	if (main_shown(a))
	{
		ui_reveal(&a->main_view.view, id, t->selected);
	}
}

void sm_views_reveal(sm_app* a, uint32_t id)
{
	sm_main_view* v = &a->main_view;
	sm_table* t = table_of(a, id);
	ui_table_state* state = table_state_of(v, id);
	sm_expansion* set;
	if (t == NULL || state == NULL || t->selected == 0 || !main_shown(a))
	{
		return;
	}
	set = t->tree ? sm_tree_of(a, t) : NULL;
	if (set != NULL)
	{
		(void)open_above_selected(a, t, set);
	}
	sm_views_rebind_list(a, id);
	state->items.focus = t->selected;
	state->items.anchor = t->selected;
	ui_reveal(&v->view, id, t->selected);
	(void)ui_focus(&v->view, id);
}

/* ---- The cards --------------------------------------------------------------------------------------------------- */

void sm_views_show_chart(sm_app* a, ui_view* view, sm_card* card, sm_chart chart, sm_range range)
{
	const dd_arena_mark mark = dd_arena_save(&a->scratch);
	sm_history* history = &a->history[chart][range];
	ui_binding b;
	memset(&b, 0, sizeof b);
	b.fields = chart_fields[chart];
	b.field_count = chart == SM_CHART_NETWORK ? 4 : 3;
	b.records = history->points;
	b.count = history->count;
	b.stride = (uint32_t)sizeof(sm_point);
	b.ring_first = history->first;
	if (chart == SM_CHART_GPU_TEMP && a->sample.gpu_temperature_c == 0.0)
	{
		b.count = 0;
		b.ring_first = 0;
	}
	if (chart == SM_CHART_NETWORK)
	{
		card->chart.y_max = a->network_peak / (1024.0 * 1024.0);
	}
	(void)ui_bind(view, SM_ID_CARD_CHART + (uint32_t)chart, b);
	(void)ui_set_text(view, SM_ID_CARD_VALUE + (uint32_t)chart, sm_chart_value(a, chart, true, &a->scratch));
	dd_arena_restore(&a->scratch, mark);
}

void sm_views_sampled(sm_app* a)
{
	sm_main_view* v = &a->main_view;
	dd_arena_mark mark;
	uint32_t c;
	if (!main_shown(a))
	{
		return;
	}
	mark = dd_arena_save(&a->scratch);
	for (c = 0; c < SM_CHARTS; ++c)
	{
		sm_views_show_chart(a, &v->view, &v->cards[c], (sm_chart)c, a->range);
		(void)ui_set_text(&v->view, SM_ID_CARD_DETAIL + c, sm_chart_detail(a, (sm_chart)c, &a->scratch));
	}
	{
		sm_chart chart;
		const sm_point* point = sm_shown_point(a, &chart);
		(void)ui_set_text(&v->view, SM_ID_PEAK,
		                  point != NULL ? sm_point_text(a, chart, point, &a->scratch)
		                                : cstr("Click a peak to see which processes were busiest"));
	}
	v->ranges.selected = SM_ID_RANGE + (uint32_t)a->range;
	ui_update(&v->view, SM_ID_RANGES);
	ui_update(&v->view, SM_ID_CORES);
	dd_arena_restore(&a->scratch, mark);
}

/* ---- The tabs ---------------------------------------------------------------------------------------------------- */

uint32_t sm_tab_control(sm_tab tab)
{
	switch (tab)
	{
	case SM_TAB_PERFORMANCE: return SM_ID_TAB_PERFORMANCE;
	case SM_TAB_PROCESSES: return SM_ID_TAB_PROCESSES;
	case SM_TAB_NETWORK: return SM_ID_TAB_NETWORK;
	case SM_TAB_WINDOWS: return SM_ID_TAB_WINDOWS;
	case SM_TAB_LIGHTING: return SM_ID_TAB_LIGHTING;
	case SM_TAB_STARTUP: return SM_ID_TAB_STARTUP;
	case SM_TAB_CLEANUP: return SM_ID_TAB_CLEANUP;
	case SM_TAB_ABOUT: return SM_ID_TAB_ABOUT;
	}
	return SM_ID_TAB_PERFORMANCE;
}

static bool tab_of_control(int64_t id, sm_tab* tab)
{
	uint32_t t;
	for (t = 0; t < SM_TAB_COUNT; ++t)
	{
		if ((int64_t)sm_tab_control((sm_tab)t) == id)
		{
			*tab = (sm_tab)t;
			return true;
		}
	}
	return false;
}

static uint32_t filter_of_tab(sm_tab tab)
{
	switch (tab)
	{
	case SM_TAB_PROCESSES: return SM_ID_PROCESSES_FILTER;
	case SM_TAB_NETWORK: return SM_ID_NETWORK_FILTER;
	case SM_TAB_WINDOWS: return SM_ID_WINDOWS_FILTER;
	case SM_TAB_STARTUP: return SM_ID_STARTUP_FILTER;
	case SM_TAB_CLEANUP:
	case SM_TAB_PERFORMANCE:
	case SM_TAB_LIGHTING:
	case SM_TAB_ABOUT: break;
	}
	return 0;
}

static bool tab_of_filter(uint32_t id, sm_tab* tab)
{
	switch (id)
	{
	case SM_ID_PROCESSES_FILTER: *tab = SM_TAB_PROCESSES; return true;
	case SM_ID_NETWORK_FILTER: *tab = SM_TAB_NETWORK; return true;
	case SM_ID_WINDOWS_FILTER: *tab = SM_TAB_WINDOWS; return true;
	case SM_ID_STARTUP_FILTER: *tab = SM_TAB_STARTUP; return true;
	default: return false;
	}
}

void sm_views_show_tab(sm_app* a)
{
	sm_main_view* v = &a->main_view;
	v->tabs.selected = sm_tab_control(a->tab);
	v->pages.shown = (uint32_t)a->tab;
	if (!main_shown(a))
	{
		return;
	}
	ui_update(&v->view, SM_ID_TABS);
	ui_update(&v->view, SM_ID_APP_ICON);
	ui_update(&v->view, SM_ID_PAGES);
	if (a->tab == SM_TAB_PERFORMANCE)
	{
		sm_views_sampled(a);
	}
}

void sm_views_focus_filter(sm_app* a)
{
	const uint32_t id = filter_of_tab(a->tab);
	if (id != 0 && main_shown(a))
	{
		(void)ui_focus(&a->main_view.view, id);
	}
}

/* Empties tab's filter, and its box with it. Setting the box's text raises no change, so the filter is set here. */
void sm_views_clear_filter(sm_app* a, sm_tab tab)
{
	const uint32_t id = filter_of_tab(tab);
	if (id != 0 && a->views_open)
	{
		(void)ui_set_text(&a->main_view.view, id, dd_string_make(NULL, 0));
	}
	sm_set_filter(a, tab, dd_string_make(NULL, 0));
}

/* ---- The dialogs ------------------------------------------------------------------------------------------------- */

/* Copies text into buf, cut to fit at a whole UTF-8 character. */
static void copy_text(char* buf, size_t cap, dd_string text)
{
	size_t n = text.len < cap - 1 ? text.len : cap - 1;
	if (n < text.len)
	{
		while (n != 0 && (text.p[n] & 0xC0) == 0x80)
		{
			--n;
		}
	}
	if (n != 0)
	{
		memcpy(buf, text.p, n);
	}
	buf[n] = 0;
}

static dd_status show_dialog(sm_app* a, sm_dialog_view* v, const ui_def* def, uint32_t count, const char* name,
                             ui_view_fn* fn, dd_string title, dd_string text)
{
	ui_window* w = pf_window_ui(SM_WINDOW);
	ui_dialog_desc desc;
	if (w == NULL || !a->views_open)
	{
		return DD_INVALID_ARGUMENT;
	}
	memset(v, 0, sizeof *v);
	copy_text(v->text_buf, sizeof v->text_buf, text);
	v->view.def = def;
	v->view.count = count;
	v->view.size = (uint32_t)sizeof *v;
	v->view.name = cstr(name);
	memset(&desc, 0, sizeof desc);
	desc.title = title;
	desc.size.width = 460.0f;
	desc.flags = UI_DIALOG_MODAL;
	return ui_dialog_show(w, &v->view, fn, a, &desc);
}

static uint32_t message_heard(void* ctx, ui_view* view, const ui_event* e, ui_reply* reply)
{
	sm_app* a = (sm_app*)ctx;
	(void)reply;
	switch (e->type)
	{
	case UI_EV_PRESS:
		if (e->id == D_OK)
		{
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_CLOSED: a->message_open = false; return UI_DONE;
	default: return UI_DEFAULT;
	}
}

void sm_views_message(sm_app* a, dd_string title, dd_string text)
{
	sm_dialog_view* v = &a->message_view;
	if (a->message_open && ui_view_shown(&v->view))
	{
		copy_text(v->text_buf, sizeof v->text_buf, text);
		ui_update(&v->view, D_TEXT);
		return;
	}
	if (show_dialog(a, v, message_def, (uint32_t)(sizeof message_def / sizeof message_def[0]), "message", message_heard,
	                title, text) == DD_OK)
	{
		a->message_open = true;
	}
}

/* OK closes the question and marks it answered; what it asks is done once it has closed, so that a message about it
   shows over the window rather than over the question. */
static uint32_t ask_heard(void* ctx, ui_view* view, const ui_event* e, ui_reply* reply)
{
	sm_app* a = (sm_app*)ctx;
	(void)reply;
	switch (e->type)
	{
	case UI_EV_PRESS:
		if (e->id == D_OK || e->id == D_CANCEL)
		{
			a->answered = e->id == D_OK;
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_CLOSED:
		a->dialog_open = false;
		if (a->answered)
		{
			a->answered = false;
			sm_answered(a);
		}
		else
		{
			a->question.ask = (uint32_t)SM_ASK_NONE;
		}
		return UI_DONE;
	default: return UI_DEFAULT;
	}
}

void sm_views_ask(sm_app* a, dd_string title, dd_string text)
{
	if (a->dialog_open)
	{
		return;
	}
	a->answered = false;
	if (show_dialog(a, &a->dialog_view, confirm_def, (uint32_t)(sizeof confirm_def / sizeof confirm_def[0]), "question",
	                ask_heard, title, text) == DD_OK)
	{
		a->dialog_open = true;
	}
	else
	{
		a->question.ask = (uint32_t)SM_ASK_NONE;
	}
}

/* ---- What the lists remember -------------------------------------------------------------------------------------- */

static const sm_list_view* first_list_of(sm_tab tab)
{
	size_t i;
	for (i = 0; i < LIST_VIEWS; ++i)
	{
		if (list_views[i].tab == tab)
		{
			return &list_views[i];
		}
	}
	return NULL;
}

static bool is_column(const sm_list_view* lv, uint32_t field)
{
	return field >= FIRST_CELL_FIELD && field < lv->field_count &&
	       (lv->fields[field].use == UI_USE_COLUMN || lv->fields[field].use == UI_USE_TITLE);
}

uint32_t sm_views_columns(sm_tab tab)
{
	const sm_list_view* lv = first_list_of(tab);
	uint32_t n = 0;
	while (lv != NULL && is_column(lv, FIRST_CELL_FIELD + n))
	{
		n += 1;
	}
	return n;
}

dd_string sm_views_heading(sm_tab tab, uint32_t column)
{
	const sm_list_view* lv = first_list_of(tab);
	return lv != NULL && is_column(lv, FIRST_CELL_FIELD + column) ? lv->fields[FIRST_CELL_FIELD + column].text
	                                                              : cstr("");
}

static dd_string list_setting(const sm_list_view* lv, const char* what, uint32_t column, char* text, size_t cap)
{
	(void)snprintf(text, cap, "%s_%s_%u", lv->key, what, (unsigned)column);
	return cstr(text);
}

void sm_views_save_lists(sm_app* a, sys_settings* s)
{
	size_t i;
	for (i = 0; i < LIST_VIEWS; ++i)
	{
		const sm_list_view* lv = &list_views[i];
		const ui_table_state* state = table_state_of(&a->main_view, lv->id);
		const sm_table* t = table_of(a, lv->id);
		uint32_t field;
		char name[64];
		if (state == NULL || t == NULL)
		{
			continue;
		}
		(void)sys_settings_set_i32(s, cstr("lists"), list_setting(lv, "sort", 0, name, sizeof name), t->sort_column);
		(void)sys_settings_set_bool(s, cstr("lists"), list_setting(lv, "descending", 0, name, sizeof name),
		                            state->descending != 0);
		for (field = FIRST_CELL_FIELD; field < lv->field_count; ++field)
		{
			uint32_t width = 0;
			size_t c;
			for (c = 0; c < UI_TABLE_COLUMNS; ++c)
			{
				if (state->columns[c].field == lv->fields[field].at + 1u && state->columns[c].width > 0.0f)
				{
					width = (uint32_t)(state->columns[c].width + 0.5f);
				}
			}
			(void)sys_settings_set_u32(s, cstr("lists"),
			                           list_setting(lv, "width", field - FIRST_CELL_FIELD, name, sizeof name), width);
		}
	}
}

void sm_views_load_lists(sm_app* a, const sys_settings* s)
{
	sm_main_view* v = &a->main_view;
	size_t i;
	for (i = 0; i < LIST_VIEWS; ++i)
	{
		const sm_list_view* lv = &list_views[i];
		ui_table_state* state = table_state_of(v, lv->id);
		sm_table* t = table_of(a, lv->id);
		int32_t column = -1;
		uint32_t field;
		char name[64];
		if (state == NULL || t == NULL)
		{
			continue;
		}
		if (sys_settings_get_i32(s, cstr("lists"), list_setting(lv, "sort", 0, name, sizeof name), &column) &&
		    column >= 0 && column < (int32_t)lv->field_count && is_column(lv, FIRST_CELL_FIELD + (uint32_t)column))
		{
			bool descending = false;
			(void)sys_settings_get_bool(s, cstr("lists"), list_setting(lv, "descending", 0, name, sizeof name),
			                            &descending);
			sm_table_sort(t, lv->filtered != 0 ? sm_filter_of(a, lv->tab) : cstr(""), column, !descending);
			state->sorted_by = lv->fields[FIRST_CELL_FIELD + (uint32_t)column].at + 1u;
			state->descending = (uint8_t)descending;
		}
		for (field = FIRST_CELL_FIELD; field < lv->field_count; ++field)
		{
			uint32_t width = 0;
			if (sys_settings_get_u32(s, cstr("lists"),
			                         list_setting(lv, "width", field - FIRST_CELL_FIELD, name, sizeof name), &width) &&
			    width >= LEAST_COLUMN && width <= MOST_COLUMN)
			{
				ui_table_column* kept = ui_table_column_of(state, lv->fields[field].at);
				if (kept != NULL)
				{
					kept->width = (float)width;
				}
			}
		}
		sm_views_rebind_list(a, lv->id);
		ui_update(&v->view, lv->id);
	}
	v->network_listening.value = a->listening_only ? UI_CHECK_ON : UI_CHECK_OFF;
	ui_update(&v->view, SM_ID_NETWORK_LISTENING);
}

/* ---- The main view's events -------------------------------------------------------------------------------------- */

static void main_opened(sm_app* a, sm_main_view* v)
{
	size_t i;
	ui_show(&v->view, SM_ID_WINDOW_BUTTONS, (pf_capabilities() & PF_CAP_DRAWN_CAPTION) != 0);
	/* Windows and Lighting are hidden on platforms that do not support them unless -fixtures is set. */
	v->tabs.hidden = (sm_shows_windows(a) ? 0u : (1u << SM_TAB_WINDOWS)) |
	                 (sm_shows_lighting(a) ? 0u : (1u << SM_TAB_LIGHTING));
	ui_update(&v->view, SM_ID_TABS);
	ui_show(&v->view, SM_ID_WINDOWS_CLOSE, sm_can_close_windows());
	ui_show(&v->view, SM_ID_WINDOWS_FINDER, sm_can_find_windows());
	ui_show(&v->view, SM_ID_PROCESSES_WINDOW, sm_shows_windows(a));
	for (i = 0; i < LIST_VIEWS; ++i)
	{
		sm_views_rebind_list(a, list_views[i].id);
	}
	sm_views_sync_lighting(a);
	sm_views_sampled(a);
	(void)ui_view_timer(&v->view, SM_TIMER_SAMPLE, SM_SAMPLE_MS);
}

/* A row's selection: the process's modules and the window's properties follow it. */
static void selected(sm_app* a, uint32_t id, const ui_selection* s)
{
	const uint64_t key = s->count != 0 ? s->focus : 0;
	sm_table* t = table_of(a, id);
	switch (id)
	{
	case SM_ID_PROCESSES:
		sm_select_process(a, key);
		reveal_selected(a, id);
		break;
	case SM_ID_WINDOWS:
		sm_select_window(a, key);
		reveal_selected(a, id);
		break;
	case SM_ID_LIGHTING_DEVICES: sm_select_lighting(a, key); break;
	default:
		if (t != NULL)
		{
			(void)sm_table_select(t, key);
			reveal_selected(a, id);
			sm_update_commands(a);
		}
		break;
	}
}

/* A tree's row opened or closed: remembered through refreshes, and the control told again where the memory differs. */
static void toggled(sm_app* a, uint32_t id, uint64_t key, bool open)
{
	sm_table* t = table_of(a, id);
	sm_expansion* set = t != NULL && t->tree ? sm_tree_of(a, t) : NULL;
	const sm_row* row;
	bool remembered;
	if (set == NULL)
	{
		return;
	}
	remembered = sm_expansion_set(set, a->alloc, key, open);
	row = sm_table_find(t, key);
	if (!remembered || (row != NULL && ((row->state & UI_ITEM_EXPANDED) != 0) != sm_expansion_is_open(set, key)))
	{
		sm_views_rebind_list(a, id);
	}
}

static void sorted(sm_app* a, sm_main_view* v, uint32_t id, const ui_sort* s)
{
	const sm_list_view* lv = list_view_of(id);
	sm_table* t = table_of(a, id);
	ui_table_state* state = table_state_of(v, id);
	if (lv == NULL || t == NULL || state == NULL || s->field < FIRST_CELL_FIELD || s->field >= lv->field_count ||
	    (lv->fields[s->field].use != UI_USE_COLUMN && lv->fields[s->field].use != UI_USE_TITLE))
	{
		return;
	}
	const int32_t column = (int32_t)(s->field - FIRST_CELL_FIELD);
	const bool descending = id == SM_ID_PROCESSES && column >= SM_PROCESS_CPU && column != t->sort_column
	                            ? true
	                            : s->descending != 0;
	sm_table_sort(t, lv->filtered != 0 ? sm_filter_of(a, lv->tab) : dd_string_make(NULL, 0), column, !descending);
	state->sorted_by = lv->fields[s->field].at + 1u;
	state->descending = (uint8_t)descending;
	sm_views_rebind_list(a, id);
	ui_update(&v->view, id);
}

static void show_app_menu(sm_main_view* v)
{
	const ld_rectf b = v->menu.control.bounds;
	if (ui_menu_show(&v->view, SM_MENU_MAIN, SM_ID_MENU, 0, (ld_pointf){b.x, b.y + b.height}) != DD_OK)
	{
		sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("menu"), cstr("The application menu could not be opened."));
	}
}

/* A row's menu: the row selected first, as a click on it would, then its list's menu where the pointer is. */
static void context(sm_app* a, sm_main_view* v, const ui_event* e)
{
	const sm_list_view* lv = list_view_of(e->id);
	sm_table* t = table_of(a, e->id);
	if (lv == NULL || lv->menu == 0 || t == NULL || e->item == 0 || sm_table_find(t, e->item) == NULL)
	{
		return;
	}
	if (t->selected != e->item)
	{
		ui_selection s;
		memset(&s, 0, sizeof s);
		s.focus = e->item;
		s.anchor = e->item;
		s.count = 1;
		selected(a, e->id, &s);
		sm_views_rebind_list(a, e->id);
	}
	v->menu_control = e->id;
	v->menu_item = e->item;
	(void)ui_menu_show(&v->view, lv->menu, e->id, e->item, e->in.point);
}

/* Copy where a list has the keyboard: its selected row, as Copy on its menu. */
static bool copy_focused_row(sm_app* a, sm_main_view* v)
{
	const uint32_t id = v->view.focus != 0 ? v->view.focus : v->focused;
	sm_table* t = table_of(a, id);
	if (t == NULL || sm_table_selected_row(t) == NULL)
	{
		return false;
	}
	return sm_run_command(a, SM_CMD_COPY_ROW, t->selected, id);
}

static uint32_t picture(sm_app* a, ui_reply* reply)
{
	static const dd_string names[SM_TAB_COUNT] = {[SM_TAB_PERFORMANCE] = DD_STR("sys-mate.png"),
	                                              [SM_TAB_PROCESSES] = DD_STR("processes.png"),
	                                              [SM_TAB_NETWORK] = DD_STR("network.png"),
	                                              [SM_TAB_WINDOWS] = DD_STR("windows.png"),
	                                              [SM_TAB_LIGHTING] = DD_STR("lighting.png"),
	                                              [SM_TAB_STARTUP] = DD_STR("startup.png"),
	                                              [SM_TAB_CLEANUP] = DD_STR("cleanup.png"),
	                                              [SM_TAB_ABOUT] = DD_STR("about.png")};
	const sm_tab tab = a->tab;
	draw_texture_ref* texture = &a->tab_texture[tab];
	ld_size* size = &a->tab_image_size[tab];
	if (texture->generation == 0 && size->width == 0)
	{
		dd_pack pack = dd_pack_alloc(a->alloc);
		const dd_arena_mark mark = dd_arena_save(&a->scratch);
		const pf_image_block* image = NULL;
		const dd_view_u8 data = sys_resource_bytes(names[tab]);
		if (pf_image_load_memory(data, NULL, &pack, &a->scratch, &image) == DD_OK && image != NULL)
		{
			if (pf_image_success(image) && draw_textures_put(pf_textures(), pf_image_view(image), texture) == DD_OK)
			{
				size->width = (int32_t)image->width;
				size->height = (int32_t)image->height;
			}
			dd_block_free(&image->header, a->alloc);
		}
		dd_arena_restore(&a->scratch, mark);
		if (texture->generation == 0)
		{
			size->width = -1; /* Don't retry a failed resource on every paint. */
			sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("Cannot load tab artwork"), names[tab]);
		}
	}
	if (texture->generation == 0)
	{
		return UI_DEFAULT;
	}
	ui_reply_picture(reply, *texture, *size);
	return UI_ANSWERED;
}

static void main_closed(sm_app* a)
{
	if (sm_keeps_settings(a))
	{
		sm_settings_save_place(SM_WINDOW);
		sm_settings_save(a);
	}
	a->views_open = false;
	if (pf_window_exists(SM_COMPACT_WINDOW))
	{
		(void)pf_window_close(SM_COMPACT_WINDOW);
	}
	sm_finder_stop();
	a->main_view.finding = false;
	a->main_view.found_id = 0;
	for (size_t i = 0; i < SM_TAB_COUNT; ++i)
	{
		if (a->tab_texture[i].generation != 0)
		{
			draw_textures_remove(pf_textures(), a->tab_texture[i]);
		}
	}
	memset(a->tab_texture, 0, sizeof a->tab_texture);
	memset(a->tab_image_size, 0, sizeof a->tab_image_size);
}

/* ---- The window finder ------------------------------------------------------------------------------------------- */

/* Spy++'s target: a ring and its cross, the ring alone and in the accent while it is dragged - the target is out on the
   screen then, framing the window under the pointer. */
static void finder_paint(const sm_app* a, const sm_main_view* v, const ui_paint_event* p)
{
	const float scale = p->scale;
	const float cx = (float)(p->pixels.left + p->pixels.right) * 0.5f;
	const float cy = (float)(p->pixels.top + p->pixels.bottom) * 0.5f;
	const float radius = 7.0f * scale;
	const float width = 1.5f * scale;
	const draw_color colour = ui_color_draw(v->finding ? a->theme.accent : a->theme.text);
	const ld_rect ring = {(int32_t)(cx - radius), (int32_t)(cy - radius), (int32_t)(cx + radius),
	                      (int32_t)(cy + radius)};
	draw_list_ellipse(p->rec, ring, width, colour);
	if (!v->finding)
	{
		const float arm = 11.0f * scale;
		draw_list_line(p->rec, (ld_pointf){cx - arm, cy}, (ld_pointf){cx + arm, cy}, width, colour);
		draw_list_line(p->rec, (ld_pointf){cx, cy - arm}, (ld_pointf){cx, cy + arm}, width, colour);
	}
}

/* The window under the pointer, framed on screen and named beside the finder as the Windows list names it: its handle,
   its class and its title. */
static void finder_track(sm_main_view* v)
{
	uint8_t text[1024];
	char line[sizeof text + 64];
	sm_window w;
	const uint64_t id = sm_finder_track(&w, dd_slice_u8_make(text, sizeof text));
	size_t len = 0;
	if (id == v->found_id)
	{
		return;
	}
	v->found_id = id;
	if (id != 0)
	{
		const char* class_name = w.class_name.len != 0 ? (const char*)w.class_name.p : "";
		const int n = w.title.len != 0
		                  ? snprintf(line, sizeof line, "0x%" PRIX64 "  %.*s  \"%.*s\"", id, (int)w.class_name.len,
		                             class_name, (int)w.title.len, (const char*)w.title.p)
		                  : snprintf(line, sizeof line, "0x%" PRIX64 "  %.*s", id, (int)w.class_name.len, class_name);
		if (n > 0)
		{
			len = (size_t)n < sizeof line ? (size_t)n : sizeof line - 1;
		}
	}
	(void)ui_set_text(&v->view, SM_ID_WINDOWS_FOUND, dd_string_make((const uint8_t*)line, len));
	ui_show(&v->view, SM_ID_WINDOWS_FOUND, len != 0);
}

static void finder_end(sm_main_view* v)
{
	sm_finder_stop();
	v->finding = false;
	v->found_id = 0;
	(void)ui_set_text(&v->view, SM_ID_WINDOWS_FOUND, dd_string_make(NULL, 0));
	ui_show(&v->view, SM_ID_WINDOWS_FOUND, false);
	ui_update(&v->view, SM_ID_WINDOWS_FINDER);
}

/* A left press from the pointer or a touch starts the find - an agent's press does nothing - and its release picks the
   window under it. Any release ends it, as the canvas gives the pointer up at any release; the system taking the pointer
   ends it unpicked. */
static uint32_t finder_pointer(sm_app* a, sm_main_view* v, const ui_input* in)
{
	uint64_t id;
	switch (in->kind)
	{
	case UI_IN_POINTER_DOWN:
		if (v->finding || in->button != UI_POINTER_LEFT || (in->via != UI_VIA_POINTER && in->via != UI_VIA_TOUCH))
		{
			return UI_DEFAULT;
		}
		v->finding = true;
		v->found_id = 0;
		ui_update(&v->view, SM_ID_WINDOWS_FINDER);
		finder_track(v);
		return UI_DONE;
	case UI_IN_POINTER_MOVE:
		if (!v->finding)
		{
			return UI_DEFAULT;
		}
		finder_track(v);
		return UI_DONE;
	case UI_IN_POINTER_UP:
	case UI_IN_CAPTURE_LOST:
		if (!v->finding)
		{
			return UI_DEFAULT;
		}
		if (in->kind == UI_IN_POINTER_UP && in->button == UI_POINTER_LEFT)
		{
			finder_track(v);
			id = v->found_id;
		}
		else
		{
			id = 0;
		}
		finder_end(v);
		if (id != 0)
		{
			sm_pick_window(a, id);
		}
		return UI_DONE;
	default: return UI_DEFAULT;
	}
}

/* ---- The lighting palette canvas --------------------------------------------------------------------------------- */

static void palette_swatch_rect(float width, float height, size_t index, ld_rectf* out)
{
	const float preview_h = 12.0f;
	const float top_gap = 6.0f;
	const float gap = 5.0f;
	const float cols = 8.0f;
	const float rows = 2.0f;
	const float grid_y = preview_h + top_gap;
	const float grid_h = height > grid_y ? height - grid_y : 0.0f;
	const float cell_w = width > gap * (cols - 1.0f) ? (width - gap * (cols - 1.0f)) / cols : 0.0f;
	const float cell_h = grid_h > gap * (rows - 1.0f) ? (grid_h - gap * (rows - 1.0f)) / rows : 0.0f;
	const float col = (float)(index % 8);
	const float row = (float)(index / 8);
	out->x = col * (cell_w + gap);
	out->y = grid_y + row * (cell_h + gap);
	out->width = cell_w;
	out->height = cell_h;
}

static void palette_paint(const sm_app* a, const ui_paint_event* p)
{
	const float scale = p->scale;
	const float x0 = (float)p->pixels.left;
	const float y0 = (float)p->pixels.top;
	const float w_dip = (float)(p->pixels.right - p->pixels.left) / scale;
	const float h_dip = (float)(p->pixels.bottom - p->pixels.top) / scale;
	size_t count = 0;
	const sm_rgb_color* palette = sm_lighting_palette(&count);
	const bool active = a->lighting_has_draft && sm_table_selected_row(&a->lighting) != NULL;
	const sm_rgb_color draft = active ? a->lighting_draft.color : (sm_rgb_color){60, 60, 68, 0};
	const int32_t radius = (int32_t)(4.0f * scale + 0.5f);
	const ld_rect bar = {(int32_t)x0, (int32_t)y0, p->pixels.right, (int32_t)(y0 + 12.0f * scale)};
	size_t i;

	draw_list_fill_rounded_rect(p->rec, bar, radius, ui_color_draw(pack_rgb(draft)));
	draw_list_stroke_rounded_rect(p->rec, bar, radius, 1.0f * scale, ui_color_draw(a->theme.border));

	for (i = 0; i < count; ++i)
	{
		ld_rectf r;
		ld_rect px;
		bool selected_swatch;
		palette_swatch_rect(w_dip, h_dip, i, &r);
		px.left = (int32_t)(x0 + r.x * scale);
		px.top = (int32_t)(y0 + r.y * scale);
		px.right = (int32_t)(x0 + (r.x + r.width) * scale);
		px.bottom = (int32_t)(y0 + (r.y + r.height) * scale);
		draw_list_fill_rounded_rect(p->rec, px, radius, ui_color_draw(pack_rgb(palette[i])));
		selected_swatch = active && palette[i].r == draft.r && palette[i].g == draft.g && palette[i].b == draft.b;
		draw_list_stroke_rounded_rect(p->rec, px, radius, (selected_swatch ? 2.0f : 1.0f) * scale,
		                              ui_color_draw(selected_swatch ? UINT32_C(0xFFFFFFFF) : a->theme.border));
	}
}

/* A bar for each logical processor, as tall as it is busy. */
static void cores_paint(const sm_app* a, const ui_paint_event* p)
{
	const uint32_t count = a->sample.core_count < SM_MAX_CORES ? a->sample.core_count : SM_MAX_CORES;
	const int32_t width = p->pixels.right - p->pixels.left;
	const int32_t height = p->pixels.bottom - p->pixels.top;
	for (uint32_t i = 0; i < count; ++i)
	{
		ld_rect bar = {p->pixels.left + (int32_t)((int64_t)width * i / count), p->pixels.top,
		               p->pixels.left + (int32_t)((int64_t)width * (i + 1) / count), p->pixels.bottom};
		if (bar.right - bar.left > 2)
		{
			bar.right -= 1;
		}
		draw_list_fill_rect(p->rec, bar,
		                    ui_color_draw((chart_fields[SM_CHART_CPU][2].color & UINT32_C(0xFFFFFF)) |
		                                  UINT32_C(0x40000000)));
		bar.top = bar.bottom - (int32_t)((int64_t)height * a->sample.core_percent[i] / 100);
		if (bar.top < bar.bottom)
		{
			draw_list_fill_rect(p->rec, bar, ui_color_draw(chart_fields[SM_CHART_CPU][2].color));
		}
	}
}

static uint32_t palette_pointer(sm_app* a, const sm_main_view* v, const ui_input* in)
{
	const ld_rectf b = v->lighting_palette.control.bounds;
	const sm_row* selected = sm_table_selected_row(&a->lighting);
	size_t count = 0;
	const sm_rgb_color* palette = sm_lighting_palette(&count);
	size_t i;
	if (in->kind != UI_IN_POINTER_DOWN || in->button != UI_POINTER_LEFT || !a->lighting_has_draft || selected == NULL)
	{
		return UI_DEFAULT;
	}
	{
		const float lx = in->at.x;
		const float ly = in->at.y;
		for (i = 0; i < count; ++i)
		{
			ld_rectf r;
			palette_swatch_rect(b.width, b.height, i, &r);
			if (lx >= r.x && lx <= r.x + r.width && ly >= r.y && ly <= r.y + r.height)
			{
				sm_lighting_pick_color(a, palette[i]);
				return UI_DONE;
			}
		}
	}
	return UI_DEFAULT;
}

static uint32_t main_heard(void* ctx, ui_view* view, const ui_event* e, ui_reply* reply)
{
	sm_app* a = (sm_app*)ctx;
	sm_main_view* v = (sm_main_view*)view;
	sm_tab tab;
	switch (e->type)
	{
	case UI_EV_OPENED: main_opened(a, v); return UI_DONE;
	case UI_EV_RESIZED:
		/* The caption buttons are optional on platforms with a native title bar. */
		ui_show(view, SM_ID_APP_NAME,
		        v->menu.control.bounds.x - v->caption.control.bounds.x >= TITLE_WIDTH + DRAG_WIDTH + 2 * CAPTION_GAP);
		return UI_DONE;
	case UI_EV_CLOSED: main_closed(a); return UI_DONE;
	case UI_EV_POSTED:
		if (e->in.posted.token == SM_POST_TRAY)
		{
			sm_tray_heard(a, e->in.posted.payload);
			return UI_DONE;
		}
		if (e->in.posted.token == SM_POST_LIST || e->in.posted.token == SM_POST_SNAPSHOT)
		{
			sm_export_heard(a, e->in.posted.token == SM_POST_SNAPSHOT, e->in.posted.payload);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_PRESS:
		if (e->id == SM_ID_MENU)
		{
			show_app_menu(v);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_KEY:
		if (e->in.input.kind == UI_IN_KEY_DOWN &&
		    (e->in.input.key == UI_KEY_APPS ||
		     (e->in.input.key == UI_KEY_F1 + 9 && (e->in.input.mods & UI_MOD_MASK) == UI_MOD_SHIFT)))
		{
			show_app_menu(v);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_TIMER:
		if (e->id == SM_TIMER_SAMPLE)
		{
			sm_take_sample(a);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_FOCUS:
		v->focused = e->in.value != 0 ? e->id : 0;
		if (table_of(a, v->focused) != NULL)
		{
			v->last_list = v->focused;
		}
		return UI_DEFAULT;
	case UI_EV_SELECT:
		if (e->id == SM_ID_TABS)
		{
			if (tab_of_control(e->in.value, &tab))
			{
				sm_switch_tab(a, tab);
			}
			return UI_DONE;
		}
		if (e->id == SM_ID_RANGES)
		{
			if (e->in.value >= SM_ID_RANGE && e->in.value < SM_ID_RANGE + SM_RANGES)
			{
				sm_set_range(a, (sm_range)(e->in.value - SM_ID_RANGE));
			}
			return UI_DONE;
		}
		if (e->id >= SM_ID_CARD_CHART && e->id < SM_ID_CARD_CHART + SM_CHARTS)
		{
			sm_keep_point(a, (sm_chart)(e->id - SM_ID_CARD_CHART), e->item);
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_MODE && a->lighting_has_draft && e->item > 0)
		{
			sm_lighting_set_draft_mode(a, (uint8_t)(e->item - 1u));
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_REACTIVE && e->in.value >= SM_ID_LIGHTING_REACTIVE_MANUAL &&
		    e->in.value <= SM_ID_LIGHTING_REACTIVE_GPU)
		{
			sm_lighting_set_reactive(a, (sm_reactive_source)(e->in.value - SM_ID_LIGHTING_REACTIVE_MANUAL));
			return UI_DONE;
		}
		if (table_of(a, e->id) != NULL)
		{
			v->last_list = e->id;
			selected(a, e->id, &e->in.selection);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_TOGGLE:
		if (e->id == SM_ID_NETWORK_RESOLVE)
		{
			sm_resolve_names(a, e->in.value != 0);
			v->network_resolve.value = a->dns.enabled ? UI_CHECK_ON : UI_CHECK_OFF;
			ui_update(&v->view, SM_ID_NETWORK_RESOLVE);
			return UI_DONE;
		}
		if (e->id == SM_ID_NETWORK_LISTENING)
		{
			sm_show_listening(a, e->in.value != 0);
			v->network_listening.value = a->listening_only ? UI_CHECK_ON : UI_CHECK_OFF;
			ui_update(&v->view, SM_ID_NETWORK_LISTENING);
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_RANDOM && a->lighting_has_draft)
		{
			a->lighting_draft.random_color = e->in.value != 0;
			sm_views_sync_lighting(a);
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_DIRECTION && a->lighting_has_draft)
		{
			a->lighting_draft.direction = (uint8_t)(e->in.value != 0 ? 1 : 0);
			sm_views_sync_lighting(a);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_OPEN:
		return e->id == SM_ID_CLEANUP && sm_run_command(a, SM_CMD_CLEANUP_TICK, e->item, e->id) ? UI_DONE : UI_DEFAULT;
	case UI_EV_SORT: sorted(a, v, e->id, &e->in.sort); return UI_DONE;
	case UI_EV_EXPAND:
	case UI_EV_COLLAPSE:
	{
		const sm_table* t = table_of(a, e->id);
		if (t == NULL || !t->tree || sm_tree_of(a, t) == NULL)
		{
			return UI_DEFAULT;
		}
		toggled(a, e->id, e->item, e->type == UI_EV_EXPAND);
		return UI_DONE;
	}
	case UI_EV_CHANGE:
		if (tab_of_filter(e->id, &tab))
		{
			sm_set_filter(a, tab, e->in.text);
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_COLOR && a->lighting_has_draft)
		{
			a->lighting_draft.color = unpack_rgb((ui_color)(uint32_t)e->in.value);
			a->lighting_draft.random_color = false;
			sm_views_sync_lighting(a);
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_HEX && a->lighting_has_draft)
		{
			sm_rgb_color parsed;
			if (sm_rgb_parse_hex(e->in.text, &parsed))
			{
				a->lighting_draft.color = parsed;
				a->lighting_draft.random_color = false;
				v->lighting_color.value = pack_rgb(parsed);
				ui_update(&v->view, SM_ID_LIGHTING_COLOR);
				ui_update(&v->view, SM_ID_LIGHTING_PALETTE);
			}
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_BRIGHTNESS && a->lighting_has_draft)
		{
			const sm_row* sel = sm_table_selected_row(&a->lighting);
			if (sel != NULL)
			{
				const sm_lighting_device* dev = &sel->data.lighting;
				long val = lround(e->in.number / 100.0 * (double)dev->max_brightness);
				if (val < (long)dev->min_brightness)
				{
					val = (long)dev->min_brightness;
				}
				if (val > (long)dev->max_brightness)
				{
					val = (long)dev->max_brightness;
				}
				a->lighting_draft.brightness = (uint8_t)val;
				sm_views_sync_lighting(a);
			}
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_SPEED && a->lighting_has_draft)
		{
			long val = lround(e->in.number);
			a->lighting_draft.speed = (uint8_t)(val < 1 ? 1 : val > 5 ? 5 : val);
			sm_views_sync_lighting(a);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_COMMIT:
		if (e->id == SM_ID_LIGHTING_HEX && a->lighting_has_draft)
		{
			sm_rgb_color parsed;
			if (sm_rgb_parse_hex(e->in.text, &parsed))
			{
				a->lighting_draft.color = parsed;
				a->lighting_draft.random_color = false;
			}
			sm_views_sync_lighting(a);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_CONTEXT:
		if (e->via == UI_VIA_KEY)
		{
			show_app_menu(v);
		}
		else
		{
			context(a, v, e);
		}
		return UI_DONE;
	case UI_EV_COMMAND:
		if (e->id == UI_CMD_CONTEXT_MENU && e->via == UI_VIA_KEY)
		{
			show_app_menu(v);
			return UI_DONE;
		}
		if (e->id == UI_CMD_COPY)
		{
			return copy_focused_row(a, v) ? UI_DONE : UI_DEFAULT;
		}
		return sm_run_command(a, e->id, e->item, (uint32_t)e->in.value) ? UI_DONE : UI_DEFAULT;
	case UI_Q_PICTURE: return e->id == SM_ID_APP_ICON ? picture(a, reply) : UI_DEFAULT;
	case UI_EV_POINTER:
		if (e->id == SM_ID_WINDOWS_FINDER)
		{
			return finder_pointer(a, v, &e->in.input);
		}
		if (e->id == SM_ID_LIGHTING_PALETTE)
		{
			return palette_pointer(a, v, &e->in.input);
		}
		return UI_DEFAULT;
	case UI_EV_PAINT:
		if (e->id == SM_ID_WINDOWS_FINDER)
		{
			finder_paint(a, v, &e->in.paint);
			return UI_DONE;
		}
		if (e->id == SM_ID_CORES)
		{
			cores_paint(a, &e->in.paint);
			return UI_DONE;
		}
		if (e->id == SM_ID_LIGHTING_PALETTE)
		{
			palette_paint(a, &e->in.paint);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_Q_TOOLTIP:
		if (e->id == SM_ID_PEAK)
		{
			(void)ui_reply_text(reply, cstr(v->peak_text));
			return UI_ANSWERED;
		}
		if (e->id >= SM_ID_CARD_DETAIL && e->id < SM_ID_CARD_DETAIL + SM_CHARTS)
		{
			(void)ui_reply_text(reply, cstr(v->cards[e->id - SM_ID_CARD_DETAIL].detail_text));
			return UI_ANSWERED;
		}
		if (e->id == SM_ID_CORES)
		{
			const dd_arena_mark mark = dd_arena_save(&a->scratch);
			(void)ui_reply_text(reply, sm_cores_text(a, &a->scratch));
			dd_arena_restore(&a->scratch, mark);
			return UI_ANSWERED;
		}
		if (e->id == SM_ID_WINDOWS_FINDER)
		{
			(void)ui_reply_text(reply, cstr("Find Window: drag the target onto a window to select it in the list"));
			return UI_ANSWERED;
		}
		return UI_DEFAULT;
	default: return UI_DEFAULT;
	}
}

/* ---- Showing them ------------------------------------------------------------------------------------------------ */

static dd_status show_view(sm_app* a, ui_window* w, uint32_t slot, ui_view* view, const ui_def* def, uint32_t count,
                           uint32_t size, const char* name, ui_view_fn* fn)
{
	view->def = def;
	view->count = count;
	view->size = size;
	view->name = cstr(name);
	return ui_window_set_view(w, slot, view, fn, a);
}

dd_status sm_views_open(sm_app* a, ui_window* w)
{
	sm_main_view* v = &a->main_view;
	dd_status status;
	uint32_t c;
	if (w == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	ui_window_set_slots(w, (ui_slot_list){window_slots, sizeof window_slots / sizeof window_slots[0]});
	v->tabs.selected = sm_tab_control(a->tab);
	v->pages.shown = (uint32_t)a->tab;
	(void)snprintf(v->show_text, sizeof v->show_text, "%s", a->show_command_text);
	for (c = 0; c < SM_CHARTS; ++c)
	{
		v->cards[c].chart.follow = 1;
	}
	v->windows_finder.wants = (uint32_t)UI_CANVAS_POINTER;
	v->windows_finder.cursor = (uint32_t)UI_CURSOR_CROSS;
	v->lighting_palette.wants = (uint32_t)UI_CANVAS_POINTER;
	v->lighting_palette.cursor = (uint32_t)UI_CURSOR_LINK;
	a->views_open = true;
	status = show_view(a, w, SM_SLOT_MAIN, &v->view, main_def, (uint32_t)(sizeof main_def / sizeof main_def[0]),
	                   (uint32_t)sizeof *v, "main", main_heard);
	if (status == DD_OK)
	{
		ui_window_set_focus(w, &v->view);
	}
	else
	{
		a->views_open = false;
	}
	return status;
}
