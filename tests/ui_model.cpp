#include "ui_model.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
	int failures = 0;
	int checks = 0;

	void check(const bool condition, const char* description)
	{
		++checks;
		if (!condition)
		{
			++failures;
			std::printf("FAIL: %s\n", description);
		}
	}
}

int main()
{
	using namespace sysmate::ui;

	const auto process_layout = make_layout({1000, 650}, 1.0, tab_id::processes);
	check(process_layout.tabs.height() == 30, "tab height");
	check(process_layout.bottom_bar.height() == 34, "bottom bar height");
	check(process_layout.page.top == 30 && process_layout.page.bottom == 616, "page bounds");
	check(process_layout.filter_visible, "filter visible for process tab");
	check(process_layout.buttons.size() == 3, "process action count");
	check(tab_at(process_layout, {100, 10}) == 0, "first tab hit");
	check(tab_at(process_layout, {999, 10}) == 4, "last tab hit");
	check(button_at(process_layout,
	                process_layout.buttons[1].contains({0, 0})
	                    ? point{}
	                    : point{process_layout.buttons[1].left + 1, process_layout.buttons[1].top + 1}) == 1,
	      "button hit");
	const auto wide_layout = make_layout({1000, 650}, 1.0, tab_id::processes, 200);
	check(wide_layout.buttons[0].width() == 200 && wide_layout.buttons[2].right == process_layout.buttons[2].right,
	      "buttons widen to their labels from the right edge");
	check(make_layout({1000, 650}, 1.0, tab_id::processes, 100).buttons[0].width() == 130,
	      "buttons keep their usual width for shorter labels");
	// A label taller than the usual button - the dialog font and its padding at 125% - grows the bar to hold it.
	const auto tall_layout = make_layout({800, 560}, 1.25, tab_id::processes, 0, 40);
	check(tall_layout.buttons[0].height() == 40 && tall_layout.filter.height() == 40 &&
	          tall_layout.buttons[0].top >= tall_layout.bottom_bar.top &&
	          tall_layout.buttons[0].bottom <= tall_layout.bottom_bar.bottom &&
	          tall_layout.page.bottom == tall_layout.bottom_bar.top,
	      "buttons as tall as their labels need stay inside a taller bottom bar");

	check(compare_cells("9", "10") < 0, "numeric sort");
	check(compare_cells("5.7 MB", "27.0 MB") < 0, "numeric suffix sort");
	check(compare_cells("7-dummy.exe", "nan-dummy.exe") < 0, "non-finite names are text");
	check(compare_cells("agency.exe", "AGENCY.EXE") == 0, "case-insensitive text sort");

	basic_table_model<int> model;
	model.set_rows({
		{10, {"bravo.exe", "20"}, 1},
		{20, {"alpha.exe", "5"}, 2},
	});
	model.select_id(10);
	model.sort_by(0, true);
	check(model.rows()[0].id == 20 && model.rows()[0].data == 2, "sort changes row order and keeps value payload");
	check(model.selected_id() == 10 && model.selected_row() && model.selected_row()->data == 1,
	      "sort preserves selected identity and payload");
	model.set_filter("alpha");
	check(model.rows().size() == 1 && model.rows()[0].id == 20 && model.rows()[0].data == 2,
	      "filter matches any row cell");
	check(model.selected_id() == 0, "filter clears hidden selection");
	model.set_filter({});
	model.select_id(20);
	model.move_selection(1);
	check(model.selected_id() == 10 && model.selected_row() && model.selected_row()->data == 1,
	      "keyboard navigation follows visible order");

	table_model plain_model;
	plain_model.set_rows({
		{1, {"Title", "SysMate"}},
		{2, {"Class", "Main"}},
	});
	plain_model.select_id(2);
	check(plain_model.selected_row() && plain_model.selected_row()->cells[1] == "Main",
	      "default table_model works without a row payload");

	focus_model focus;
	focus.advance(false, true);
	check(focus.target == focus_target::filter, "tab focuses filter");
	focus.advance(false, true);
	check(focus.target == focus_target::table, "tab focuses table");
	focus.advance(true, true);
	check(focus.target == focus_target::filter, "reverse tab returns to filter");

	header_drag_state drag;
	drag.begin(2, 100);
	check(drag.active() && drag.move(112) == 12, "header drag tracks delta");
	drag.capture_changed();
	check(!drag.active() && drag.move(120) == 0, "capture loss cancels header drag");

	std::printf("ui_model: %d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
