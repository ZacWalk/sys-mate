// SysMate application shell.
//
// SysMate is a ui::shell application: libdesktop owns the native window and
// its placement, input dispatch, the menu bar and its accelerators, DPI and
// the frame loop. The monitoring backend remains the only Windows-facing part
// of the application.

#include "libdesktop/ui.h"
#include "libdesktop/ui/compose.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/elements.h"
#include "libdesktop/ui/input_manager.h"
#include "libdesktop/ui/shell.h"
#include "libdesktop/ui/tab_view.h"
#include "libdesktop/ui/test_support.h"
#include "libdesktop/ui/views.h"

#include "byte_format.h"
#include "chart.h"
#include "native_monitoring.h"
#include "ui_model.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <format>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace
{
	using sysmate::format_bytes;
	using sysmate::format_rate;
	using sysmate::native::module_info;
	using sysmate::native::network_connection;
	using sysmate::native::process_info;
	using sysmate::native::window_info;
	using sysmate::ui::tab_id;
	using row_payload = std::variant<std::monostate, process_info, module_info, network_connection, window_info>;
	using table_row = sysmate::ui::basic_row<row_payload>;

	constexpr int chart_count = 6;
	constexpr std::string_view tab_names[] = {"Performance", "Processes", "Network", "Windows", "About"};
	// The ids of the View menu's commands that show each tab.
	constexpr std::string_view tab_command_ids[] = {"view_performance", "view_processes", "view_network",
	                                                "view_windows", "view_about"};
	constexpr std::string_view chart_names[] = {"CPU", "Memory", "Disk", "Network", "GPU", "Handles"};
	// What the pane beside a list says while nothing in the list is chosen, and where a process's modules cannot be
	// read.
	constexpr const char* select_process_text = "Select a process to list its modules";
	constexpr const char* select_window_text = "Select a window to see its properties";
	constexpr const char* modules_unavailable_text = "Modules unavailable (access denied)";

	std::string format_hex(const uint32_t value)
	{
		return std::format("0x{:08X}", value);
	}

	uint64_t hash_text(const std::string_view text)
	{
		uint64_t hash = 14695981039346656037ull;
		for (const auto byte : text)
		{
			hash ^= static_cast<unsigned char>(byte);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	uint64_t process_identity(const process_info& process)
	{
		return hash_text(std::format("{}:{}", process.pid, process.created));
	}

	uint64_t network_identity(const network_connection& connection)
	{
		return hash_text(std::format("{}|{}|{}|{}|{}|{}", connection.protocol, connection.local_address,
		                             connection.remote_address, connection.state, connection.pid,
		                             connection.process_name));
	}

	uint64_t window_identity(const window_info& window)
	{
		return window.window_id;
	}

	uint64_t module_identity(const std::string_view path, const uint64_t size)
	{
		return hash_text(std::format("{}:{}", path, size));
	}

	class sysmate_theme final : public ui::view_theme
	{
	public:
		void set_dpi(const double scale)
		{
			dpi_scale = scale > 0.0 ? scale : 1.0;
			list_font_height = std::max(8, sysmate::ui::scale(13, dpi_scale));
			text_font_height = list_font_height;
			list_font = {"Calibri", list_font_height};
			edit_font = {"Calibri", list_font_height};
			text_font = {"Consolas", list_font_height};
			padding_x = sysmate::ui::scale(6, dpi_scale);
			padding_y = sysmate::ui::scale(3, dpi_scale);
			indent = sysmate::ui::scale(16, dpi_scale);
			list_top_pad = sysmate::ui::scale(2, dpi_scale);
			list_scroll_pad = sysmate::ui::scale(4, dpi_scale);

			window_background = core::rgba(30, 30, 30);
			tool_background = core::rgba(42, 42, 46);
			text = core::rgba(225, 225, 225);
			dim_text = core::rgba(165, 165, 170);
			group_text = core::rgba(225, 195, 80);
			line = core::rgba(80, 120, 180);
			match_highlight = core::rgba(0, 100, 180);
			header_background = core::rgba(50, 50, 56);
			handle = core::rgba(55, 55, 62);
			handle_hover = core::rgba(70, 70, 78);
			handle_tracking = core::rgba(0, 100, 180);
			focus_handle = core::rgba(0, 120, 210);
		}
	};

	class performance_element final : public ui::element
	{
		std::function<void(render::draw_context&, core::recti)> _paint;

	public:
		explicit performance_element(std::function<void(render::draw_context&, core::recti)> paint) :
			_paint(std::move(paint))
		{
			padding(0);
			margin(0);
		}

		core::sizei measure(render::measure_context&, const int width_limit) const override { return {width_limit, 0}; }

		void render(render::draw_context& dc, const core::pointi offset) const override
		{
			if (_paint) _paint(dc, bounds.offset(offset));
		}
	};

	class about_element final : public ui::element
	{
		sysmate_theme& _theme;
		std::vector<std::pair<std::string, std::string>> _rows;
		core::surface_ptr _icon;
		int _scroll_position = 0;
		int _content_height = 0;
		std::function<void()> _changed;

		int scale(const int value) const { return sysmate::ui::scale(value, _theme.dpi_scale); }

		void update_scroll() const
		{
			// The mutable scroll position is updated by wheel/layout; painting only clamps it.
			const_cast<about_element*>(this)->_scroll_position = std::clamp(_scroll_position, 0,
			                                                                std::max(0, _content_height -
			                                                                                bounds.height()));
		}

		void draw_text(render::draw_context& dc, const std::string_view text, const render::font_face font,
		               const core::color32 color, const core::recti rect) const
		{
			if (text.empty() || rect.is_empty()) return;
			dc.draw_text(text, rect, font, render::text_style::single_line, core::color(color, dc.colors.alpha),
			             core::color(0, 0, 0, 0));
		}

	public:
		about_element(sysmate_theme& theme, std::function<void()> changed) : _theme(theme), _changed(std::move(changed))
		{
			padding(0);
			margin(0);
			const auto data = platform::embedded_resource_data("sys-mate.png");
			if (!data.empty()) _icon = platform::load_image_memory(data);
		}

		void set_rows(std::vector<std::pair<std::string, std::string>> rows)
		{
			_rows = std::move(rows);
			_content_height = scale(28) * 2 + scale(46 + 28 + 36 + 20) + static_cast<int>(_rows.size()) * scale(26);
			update_scroll();
			if (_changed) _changed();
		}

		[[nodiscard]] const std::vector<std::pair<std::string, std::string>>& rows() const { return _rows; }

		bool wheel(const core::pointi loc, const core::pointi element_offset, const int delta) override
		{
			const auto area = bounds.offset(element_offset);
			if (!area.contains(loc) || _content_height <= area.height()) return false;
			const auto before = _scroll_position;
			_scroll_position = std::clamp(_scroll_position - delta / 2, 0,
			                              std::max(0, _content_height - area.height()));
			if (_scroll_position != before && _changed) _changed();
			return true;
		}

		bool key_down(const platform::key key)
		{
			const auto maximum = std::max(0, _content_height - bounds.height());
			if (maximum == 0) return false;
			const auto page = std::max(1, bounds.height() - scale(24));
			int next = _scroll_position;
			if (key == platform::key::up) next -= scale(26);
			else if (key == platform::key::down) next += scale(26);
			else if (key == platform::key::page_up) next -= page;
			else if (key == platform::key::page_down) next += page;
			else if (key == platform::key::home) next = 0;
			else if (key == platform::key::end) next = maximum;
			else return false;
			next = std::clamp(next, 0, maximum);
			if (next == _scroll_position) return true;
			_scroll_position = next;
			if (_changed) _changed();
			return true;
		}

		core::sizei measure(render::measure_context&, const int width_limit) const override { return {width_limit, 0}; }

		void render(render::draw_context& dc, const core::pointi offset) const override
		{
			const auto area = bounds.offset(offset);
			dc.draw_rect(area, core::color(_theme.window_background, dc.colors.alpha));
			update_scroll();
			render::scoped_clip clip(dc, area);

			const auto left = area.left + scale(28);
			const auto right = area.right - scale(28);
			int y = area.top + scale(28) - _scroll_position;
			if (_icon)
				render::draw_surface(dc, _icon, {left, y, left + scale(64), y + scale(64)}, 1.0f,
				                     render::texture_sampler::point);

			const auto text_left = left + scale(64 + 16);
			const auto title_font = render::make_font({"Calibri", scale(32)});
			const auto subtitle_font = render::make_font({"Calibri", scale(18)});
			const auto body_font = render::make_font(_theme.list_font);
			draw_text(dc, "SysMate", title_font, _theme.text, {text_left, y, right, y + scale(42)});
			y += scale(46);
			draw_text(dc, "Version 2.0 - System Information Utility", subtitle_font, _theme.dim_text,
			          {text_left, y, right, y + scale(24)});
			y += scale(28);
			draw_text(dc, "Copyright (C) 2002 Zac Walker", body_font, _theme.dim_text,
			          {text_left, y, right, y + scale(20)});
			y += scale(36);
			dc.draw_rect({left, y, right, y + scale(1)}, core::color(_theme.handle, dc.colors.alpha));
			y += scale(20);

			const auto label_width = scale(170);
			const auto value_left = left + scale(180);
			for (const auto& [label, value] : _rows)
			{
				draw_text(dc, label, body_font, _theme.dim_text,

				          {left, y, left + label_width, y + scale(22)});
				draw_text(dc, value, body_font, _theme.text, {value_left, y, right, y + scale(22)});
				y += scale(26);
			}

			if (_content_height > area.height())
			{
				const auto width = std::max(3, scale(8));
				const auto track = core::recti(area.right - width, area.top, area.right, area.bottom);
				const auto thumb_height = std::max(scale(24), track.height() * area.height() / _content_height);
				const auto travel = std::max(0, track.height() - thumb_height);
				const auto thumb_top = track.top +
				                       (_scroll_position * travel / std::max(1, _content_height - area.height()));
				dc.draw_rect(track, core::color(_theme.handle, dc.colors.alpha * 0.35f));
				dc.draw_rounded_rect({track.left, thumb_top, track.right, thumb_top + thumb_height},
				                     core::color(_theme.handle_hover, dc.colors.alpha), dc.padding1);
			}
		}
	};

	class table_view final : public ui::list_view
	{
		sysmate::ui::basic_table_model<row_payload> _model;
		std::string _empty_text = "Empty";
		sysmate::ui::header_drag_state _drag;
		std::function<void(const row_payload&)> _on_selection;
		std::function<std::vector<ui::command_ptr>(const row_payload&)> _popup;

		void rebuild_items()
		{
			const auto selected = _model.selected_id();
			const auto& rows = _model.rows();
			_items.clear();
			_items.reserve(rows.size());
			int selected_index = -1;
			for (size_t i = 0; i < rows.size(); ++i)
			{
				const auto& model_row = rows[i];
				auto item = std::make_shared<ui::list_item>();
				item->text = model_row.cells.empty() ? std::string() : model_row.cells.front();
				for (const auto& cell : model_row.cells) item->cells.emplace_back(cell);
				_items.push_back(std::move(item));
				if (selected != 0 && model_row.id == selected) selected_index = static_cast<int>(i);
			}

			_selected_item.reset();
			_selected_index = -1;
			_anchor_index = -1;
			if (selected_index >= 0) set_selected(selected_index);
			layout_list();
		}

		void select_position(const int index)
		{
			if (_items.empty()) return;
			const auto clamped = std::clamp(index, 0, static_cast<int>(_items.size()) - 1);
			set_selected(clamped);
			const auto& row = _model.rows()[static_cast<size_t>(clamped)];
			_model.select_id(row.id);
			ensure_visible(_items[clamped]);
			invalidate();
			if (_on_selection)
			{
				const auto payload = row.data;
				_on_selection(payload);
			}
		}

		int edge_column(const int x) const
		{
			const auto rects = column_rects(_view_extent.cx);
			const auto hit_zone = std::max(3, sysmate::ui::scale(4, _theme.dpi_scale));
			for (int i = 0; i + 1 < static_cast<int>(rects.size()); ++i)
				if (std::abs(x - rects[i].right) <= hit_zone) return i;
			return -1;
		}

	public:
		table_view(sysmate_theme& theme, std::vector<ui::list_column> columns) : ui::list_view(theme)
		{
			set_columns(std::move(columns));
		}

		void set_rows(std::vector<table_row> rows)
		{
			_model.set_rows(std::move(rows));
			rebuild_items();
			if (_view_extent.cx > 0) layout_list();
			invalidate();
		}

		void set_filter(std::string filter)
		{
			_model.set_filter(std::move(filter));
			rebuild_items();
			if (_view_extent.cx > 0) layout_list();
			invalidate();
		}

		void set_empty_text(std::string text) { _empty_text = std::move(text); }
		[[nodiscard]] row_payload selected_data() const
		{
			const auto* row = _model.selected_row();
			return row ? row->data : row_payload{};
		}
		[[nodiscard]] uint64_t selected_id() const { return _model.selected_id(); }
		[[nodiscard]] const std::string& filter() const { return _model.filter(); }
		// The rows shown, in their order, and the one selected; null for none.
		[[nodiscard]] const std::vector<table_row>& rows() const { return _model.rows(); }
		[[nodiscard]] const table_row* selected_row() const { return _model.selected_row(); }

		bool select_first_for_test()
		{
			if (_items.empty()) return false;
			select_position(0);
			return true;
		}

		[[nodiscard]] int row_count_for_test() const { return static_cast<int>(_items.size()); }
		[[nodiscard]] row_payload payload_for_test(const int index) const
		{
			const auto& rows = _model.rows();
			if (index < 0 || index >= static_cast<int>(rows.size())) return {};
			return rows[static_cast<size_t>(index)].data;
		}
		[[nodiscard]] bool header_drag_active_for_test() const { return _drag.active(); }

		void set_on_selection(std::function<void(const row_payload&)> callback) { _on_selection = std::move(callback); }
		void set_popup(std::function<std::vector<ui::command_ptr>(const row_payload&)> callback)
		{
			_popup = std::move(callback);
		}

		std::vector<ui::command_ptr> default_popup_menu() override
		{
			// The list's own Copy comes first, as on every list, then what the row offers.
			auto commands = ui::list_view::default_popup_menu();
			if (!_popup) return commands;
			const auto actions = _popup(selected_data());
			if (actions.empty()) return commands;
			commands.push_back(nullptr);
			commands.insert(commands.end(), actions.begin(), actions.end());
			return commands;
		}

		void paint(render::draw_context& dc, const bool focused) const override
		{
			ui::list_view::paint(dc, focused);
			if (!_items.empty()) return;
			const auto face = render::make_font(_theme.list_font);
			const auto size = dc.measure_text(_empty_text, face, render::text_style::single_line, _view_extent.cx,
			                                  _view_extent.cy);
			const auto top = _header_height + std::max(0, (_view_extent.cy - _header_height - size.cy) / 2);
			dc.draw_text(_empty_text,
			             {std::max(0, (_view_extent.cx - size.cx) / 2), top, _view_extent.cx, top + size.cy}, face,
			             render::text_style::single_line, core::color(_theme.dim_text, dc.colors.alpha),
			             core::color(_theme.tool_background, dc.colors.alpha));
		}

		bool on_event(const ui::control_event& event) override
		{
			return ui::dispatch_or(event, [this](const ui::control_event& e) { return ui::list_view::on_event(e); },
			                       [this](const ui::key_event& e) -> bool
			{
				if (e.key == platform::key::home || e.key == platform::key::end || e.key == platform::key::page_up ||
				    e.key == platform::key::page_down)
				{
					if (_items.empty()) return true;
					const auto row_height = std::max(1, _font_extent.cy + _theme.padding_y * 2);
					const auto page = std::max(1, _view_extent.cy / row_height);
					if (e.key == platform::key::home) select_position(0);
					else if (e.key == platform::key::end) select_position(static_cast<int>(_items.size()) - 1);
					else
					{
						const auto delta = e.key == platform::key::page_up ? -page : page;
						const auto current = selected_index();
						select_position(current < 0 ? (delta < 0 ? 0 : page) : current + delta);
					}
					return true;
				}
				return ui::list_view::on_event(e);
			},
			                       [this](const ui::pointer_down_event& e)
			{
				if (e.loc.y < _header_height)
				{
					if (const auto column = edge_column(e.loc.x); column >= 0)
					{
						take_focus(false);
						_drag.begin(column, e.loc.x);
						if (host()) host()->capture_pointer(true);
						return;
					}
				}
				ui::list_view::on_event(e);
			},
			                       [this](const ui::pointer_move_event& e)
			{
				if (_drag.active())
				{
					if (!e.captured)
					{
						_drag.capture_changed();
						return;
					}
					const auto delta = _drag.move(e.loc.x);
					if (delta != 0)
					{
						_columns[_drag.column].weight = std::max(sysmate::ui::scale(30, _theme.dpi_scale),
						                                         _columns[_drag.column].weight + delta);
						layout_list();
					}
					return;
				}
				ui::list_view::on_event(e);
			}, [this](const ui::pointer_up_event& e)
			{
				if (_drag.active())
				{
					_drag.capture_changed();
					if (host()) host()->capture_pointer(false);
					invalidate();
					return;
				}
				ui::list_view::on_event(e);
			});
		}

		platform::cursor cursor_at(const core::pointi loc) const override
		{
			if (loc.y < _header_height && edge_column(loc.x) >= 0) return platform::cursor::left_right;
			return ui::list_view::cursor_at(loc);
		}

	protected:
		void on_sort_changed(const int column, const bool ascending) override
		{
			_model.sort_by(column, ascending);
			rebuild_items();
			if (_view_extent.cx > 0) layout_list();
		}

		void on_item_selected(const ui::list_item_ptr& item, const bool) override
		{
			row_payload payload;
			const auto it = std::find(_items.begin(), _items.end(), item);
			if (it != _items.end())
			{
				const auto& row = _model.rows()[static_cast<size_t>(it - _items.begin())];
				_model.select_id(row.id);
				payload = row.data;
			}
			else _model.select_id(0);
			if (_on_selection) _on_selection(payload);
		}
	};

	// The window's content, which owns each of its parts: the tab strip, the filter box, every tab's page and the
	// buttons under the lists. The application reaches a part through its dashboard() when it uses it. Empty until
	// start fills it at the window's scale.
	class dashboard_element final : public ui::element
	{
	public:
		ui::tab_strip_ptr tabs;
		ui::edit_ptr filter_edit;
		std::unique_ptr<performance_element> performance;
		std::unique_ptr<table_view> process_view;
		std::unique_ptr<table_view> module_view;
		std::unique_ptr<table_view> network_view;
		std::unique_ptr<table_view> window_view;
		std::unique_ptr<table_view> property_view;
		std::unique_ptr<about_element> about;
		std::array<ui::button_ptr, 3> action_buttons;
		std::function<void(render::measure_context&, core::recti)> layout_children;
		std::function<void()> on_destroy;
		core::color32 background = core::rgb(30, 30, 30);

		dashboard_element()
		{
			padding(0);
			margin(0);
		}

		~dashboard_element() override
		{
			if (on_destroy) on_destroy();
		}

		core::sizei measure(render::measure_context&, const int width_limit) const override { return {width_limit, 0}; }

		void layout(render::measure_context& mc, const core::recti bounds_in) override
		{
			bounds = bounds_in;
			if (layout_children) layout_children(mc, bounds);
		}

		void render(render::draw_context& dc, const core::pointi offset) const override
		{
			dc.draw_rect(bounds.offset(offset), core::color(background, dc.colors.alpha));
			visit_children([&](const ui::element& part)
			{
				if (part.is_visible()) part.render(dc, offset);
			});
		}

		// In the order Tab takes the keyboard through them.
		void visit_children(core::function_ref<void(ui::element&)> visit) const override
		{
			ui::element* const parts[] =
				{tabs.get(),        filter_edit.get(),       performance.get(),       process_view.get(),
			     module_view.get(), network_view.get(),      window_view.get(),       property_view.get(),
			     about.get(),       action_buttons[0].get(), action_buttons[1].get(), action_buttons[2].get()};
			for (auto* const part : parts)
				if (part) visit(*part);
		}
	};

	class sysmate_app final : public ui::shell
	{
		sysmate_theme _theme;
		bool _root_destroyed = false;
		ui::command_ptr _focus_filter_command;
		ui::command_ptr _exit_command;
		ui::command_ptr _issue_command;

		sysmate::native::performance_monitor _monitor;
		sysmate::native::hardware_info _hardware;
		sysmate::native::performance_sample _sample;
		std::array<std::deque<float>, chart_count> _history;
		std::array<Chart, chart_count> _charts;
		std::array<core::surface_ptr, chart_count> _chart_surfaces;
		double _network_peak = 1024.0 * 1024.0;
		uint64_t _handle_peak = 10000;

		tab_id _tab = tab_id::performance;
		std::array<std::string, sysmate::ui::tab_count> _filters;

		bool _offscreen_test = false;
		bool _ui_test = false;
		bool _ui_test_done = false;
		int _offscreen_step = 0;
		uint64_t _offscreen_selected = 0;
		bool _offscreen_ok = true;
		int _test_checks = 0;
		int _test_failures = 0;
		std::vector<process_info> _ui_process_fixture;
		std::vector<network_connection> _ui_network_fixture;
		std::vector<window_info> _ui_window_fixture;
		double _last_sample = 0.0;
		bool _sampled_once = false;
		double _dpi_scale = 1.0;
		// Declared last so guarded UI/command callbacks disarm before any app state tears down.
		platform::ui_scope _scope;

		[[nodiscard]] bool has_filter() const
		{
			return _tab == tab_id::processes || _tab == tab_id::network || _tab == tab_id::windows;
		}

		[[nodiscard]] core::recti offset_rect(const sysmate::ui::rect& rect, const core::pointi origin) const
		{
			return {rect.left + origin.x, rect.top + origin.y, rect.right + origin.x, rect.bottom + origin.y};
		}

		// A command and its id, which names it to agents and tests; a row made for one showing of a menu has none.
		ui::command_ptr command(std::string_view id, std::string_view text, std::function<void()> invoke,
		                        std::initializer_list<platform::keyboard_accelerator_t> accelerators = {})
		{
			auto result = std::make_shared<ui::command>();
			result->id = id;
			result->text = text;
			result->invoke = _scope.guard(std::move(invoke));
			result->accelerators.assign(accelerators.begin(), accelerators.end());
			return result;
		}

		// The content, which owns the views: null before init has made it and once final_exit has let it go.
		[[nodiscard]] dashboard_element* dashboard() const { return static_cast<dashboard_element*>(content()); }

		void initialize_ui_fixture()
		{
			if (!_ui_test) return;
			process_info first;
			first.pid = 41001;
			first.created = 1001;
			first.name = "zeta-\xC3\xA9.exe";
			first.path = "C:\\fixture\\zeta.exe";
			first.working_set = 20 * 1024 * 1024;
			process_info second;
			second.pid = 41002;
			second.created = 1002;
			second.name = "alpha-\xE7\x8C\xAB.exe";
			second.path = "C:\\fixture\\alpha.exe";
			second.working_set = 5 * 1024 * 1024;
			_ui_process_fixture = {first, second};

			network_connection connection;
			connection.protocol = "TCP";
			connection.local_address = "127.0.0.1:41001";
			connection.remote_address = "127.0.0.1:443";
			connection.state = "ESTABLISHED";
			connection.pid = first.pid;
			connection.process_name = first.name;
			_ui_network_fixture = {std::move(connection)};

			window_info window;
			window.window_id = 0x1234;
			window.title = "Fixture Window";
			window.class_name = "SysMateFixture";
			window.pid = first.pid;
			window.tid = 41003;
			window.bounds = {10, 20, 410, 320};
			window.style = 0x10;
			window.extended_style = 0x20;
			_ui_window_fixture = {std::move(window)};
		}

		void refresh_processes()
		{
			std::vector<table_row> rows;
			const auto add = [&rows](process_info process)
			{
				const auto id = process_identity(process);
				std::vector<std::string> cells = {process.name, std::format("{}", process.pid),
				                                  format_bytes(process.working_set)};
				rows.push_back({id, std::move(cells), std::move(process)});
			};
			if (_ui_test)
			{
				for (const auto& process : _ui_process_fixture) add(process);
			}
			else
			{
				for (auto& process : sysmate::native::snapshot_processes()) add(std::move(process));
			}
			auto& view = *dashboard()->process_view;
			view.set_empty_text(_filters[1].empty() ? "Empty" : "No matching items");
			view.set_filter(_filters[1]);
			view.set_rows(std::move(rows));
			process_selected(view.selected_data());
		}

		void refresh_modules(const uint32_t pid)
		{
			std::vector<table_row> rows;
			for (auto& module : sysmate::native::snapshot_modules(pid))
			{
				const auto id = module_identity(module.path, module.size);
				std::vector<std::string> cells = {module.name, module.path, format_bytes(module.size)};
				rows.push_back({id, std::move(cells), std::move(module)});
			}
			auto& view = *dashboard()->module_view;
			view.set_empty_text(modules_unavailable_text);
			view.set_rows(std::move(rows));
		}

		void refresh_network()
		{
			std::vector<table_row> rows;
			const auto add = [&rows](network_connection connection)
			{
				const auto id = network_identity(connection);
				std::vector<std::string> cells = {connection.protocol,
				                                  connection.local_address,
				                                  connection.remote_address,
				                                  connection.state,
				                                  std::format("{}", connection.pid),
				                                  connection.process_name};
				rows.push_back({id, std::move(cells), std::move(connection)});
			};
			if (_ui_test)
			{
				for (const auto& connection : _ui_network_fixture) add(connection);
			}
			else
			{
				for (auto& connection : sysmate::native::snapshot_network()) add(std::move(connection));
			}
			auto& view = *dashboard()->network_view;
			view.set_empty_text(_filters[2].empty() ? "Empty" : "No matching items");
			view.set_filter(_filters[2]);
			view.set_rows(std::move(rows));
		}

		void refresh_windows()
		{
			std::vector<table_row> rows;
			const auto add = [&rows](window_info window)
			{
				const auto id = window_identity(window);
				std::vector<std::string> cells = {window.title.empty() ? window.class_name : window.title,
				                                  window.class_name, std::format("{}", window.pid),
				                                  std::format("0x{:X}", window.window_id)};
				rows.push_back({id, std::move(cells), std::move(window)});
			};
			if (_ui_test)
			{
				for (const auto& window : _ui_window_fixture) add(window);
			}
			else
			{
				for (auto& window : sysmate::native::snapshot_windows()) add(std::move(window));
			}
			auto& view = *dashboard()->window_view;
			view.set_empty_text(!sysmate::native::lists_windows() ? "This system does not list other programs' windows"
			                    : _filters[3].empty()             ? "Empty"
			                                                      : "No matching items");
			view.set_filter(_filters[3]);
			view.set_rows(std::move(rows));
			window_selected(view.selected_data());
		}

		void refresh_about() { dashboard()->about->set_rows(sysmate::native::collect_system_summary(_hardware)); }

		void refresh_current()
		{
			switch (_tab)
			{
			case tab_id::performance: frame().invalidate(); break;
			case tab_id::processes: refresh_processes(); break;
			case tab_id::network: refresh_network(); break;
			case tab_id::windows: refresh_windows(); break;
			case tab_id::about: refresh_about(); break;
			}
		}

		void process_selected(const row_payload& payload)
		{
			if (const auto* process = std::get_if<process_info>(&payload)) refresh_modules(process->pid);
			else
			{
				auto& view = *dashboard()->module_view;
				view.set_empty_text(select_process_text);
				view.set_rows({});
			}
		}

		void window_selected(const row_payload& payload)
		{
			std::vector<table_row> rows;
			const auto* window = std::get_if<window_info>(&payload);
			auto& view = *dashboard()->property_view;
			view.set_empty_text(sysmate::native::lists_windows() ? select_window_text : "");
			if (window)
			{
				const auto add = [&rows](std::string name, std::string value)
				{
					rows.push_back({hash_text(name), {std::move(name), std::move(value)}, {}});
				};
				add("Title", window->title);
				add("Class", window->class_name);
				add("PID", std::format("{}", window->pid));
				add("Thread ID", std::format("{}", window->tid));
				add("Handle", std::format("0x{:X}", window->window_id));
				add("Rect", std::format("{}, {}, {}, {}", window->bounds.left, window->bounds.top, window->bounds.right,
				                        window->bounds.bottom));
				add("Size", std::format("{} x {}", window->bounds.right - window->bounds.left,
				                        window->bounds.bottom - window->bounds.top));
				add("Style", format_hex(window->style));
				add("ExStyle", format_hex(window->extended_style));
			}
			view.set_rows(std::move(rows));
		}

		void show_error(const std::string_view text)
		{
			platform::message_box(nullptr, text, "SysMate",
			                      {platform::message_box_buttons::ok, platform::message_box_icon::warning});
		}

		void show_process(const process_info& process)
		{
			if (process.path.empty())
			{
				show_error("The process path is unavailable.");
				return;
			}
			std::string error;
			if (!sysmate::native::show_process_in_explorer(process, error)) show_error(error);
		}

		void kill_process(const process_info& process)
		{
			const auto answer = platform::message_box(
				nullptr,
				std::format("Terminate {} (PID {})?\n\nUnsaved work in this process will be lost.", process.name,
			                process.pid),
				"SysMate", {platform::message_box_buttons::ok_cancel, platform::message_box_icon::warning});
			if (answer != platform::message_box_result::ok) return;
			std::string error;
			if (!sysmate::native::terminate_process(process, error)) show_error(error);
			refresh_processes();
		}

		void show_module(const module_info& module)
		{
			if (module.path.empty()) return;
			process_info process;
			process.path = module.path;
			std::string error;
			if (!sysmate::native::show_process_in_explorer(process, error)) show_error(error);
		}

		void show_window_process(const window_info& window)
		{
			std::string error;
			if (!sysmate::native::show_window_process_in_explorer(window, error)) show_error(error);
		}

		void close_window(const window_info& window)
		{
			const auto title = window.title.empty() ? window.class_name : window.title;
			const auto answer = platform::message_box(nullptr, std::format("Close \"{}\"?", title), "SysMate",
			                                          {platform::message_box_buttons::ok_cancel,
			                                           platform::message_box_icon::warning});
			if (answer != platform::message_box_result::ok) return;
			std::string error;
			if (!sysmate::native::close_window(window, error)) show_error(error);
		}

		void copy_about()
		{
			const auto rows = sysmate::native::collect_system_summary(_hardware);
			std::string text = "SysMate - System Information\r\n================================\r\n";
			for (const auto& [label, value] : rows) text += std::format("{}: {}\r\n", label, value);
			if (!platform::set_clipboard(text)) show_error("The clipboard is unavailable.");
		}

		void report_issue()
		{
			std::string error;
			if (!sysmate::native::open_issue_url(error)) show_error(error);
		}

		std::vector<ui::command_ptr> popup_for_process(const row_payload& payload)
		{
			const auto* process = std::get_if<process_info>(&payload);
			if (!process) return {};
			auto show = command({}, std::format("Show in {}", sysmate::native::file_browser_name()),
			                    [this, value = *process] { show_process(value); });
			show->enable = !process->path.empty();
			return {std::move(show), command({}, "Kill Process", [this, value = *process] { kill_process(value); })};
		}

		std::vector<ui::command_ptr> popup_for_module(const row_payload& payload)
		{
			const auto* module = std::get_if<module_info>(&payload);
			if (!module) return {};
			return {command({}, std::format("Show in {}", sysmate::native::file_browser_name()),
			                [this, value = *module] { show_module(value); })};
		}

		std::vector<ui::command_ptr> popup_for_window(const row_payload& payload)
		{
			const auto* window = std::get_if<window_info>(&payload);
			if (!window) return {};
			return {command({}, std::format("Show in {}", sysmate::native::file_browser_name()),
			                [this, value = *window] { show_window_process(value); }),
			        command({}, "Close Window", [this, value = *window] { close_window(value); })};
		}

		void action(const int index)
		{
			const auto& d = *dashboard();
			switch (_tab)
			{
			case tab_id::processes:
				if (index == 0) refresh_processes();
				else if (const auto selected = d.process_view->selected_data();
				         const auto* process = std::get_if<process_info>(&selected))
				{
					if (index == 1) show_process(*process);
					else if (index == 2) kill_process(*process);
				}
				break;
			case tab_id::network:
				if (index == 0) refresh_network();
				break;
			case tab_id::windows:
				if (index == 0) refresh_windows();
				else if (const auto selected = d.window_view->selected_data();
				         const auto* window = std::get_if<window_info>(&selected))
				{
					if (index == 1) show_window_process(*window);
					else if (index == 2) close_window(*window);
				}
				break;
			case tab_id::about:
				if (index == 0) refresh_about();
				else if (index == 1) copy_about();
				else if (index == 2) report_issue();
				break;
			case tab_id::performance: break;
			}
		}

		void update_visibility()
		{
			auto& d = *dashboard();
			const auto process = _tab == tab_id::processes;
			const auto network = _tab == tab_id::network;
			const auto windows = _tab == tab_id::windows;
			const auto about = _tab == tab_id::about;
			d.performance->is_visible(_tab == tab_id::performance);
			d.process_view->is_visible(process);
			d.module_view->is_visible(process);
			d.network_view->is_visible(network);
			d.window_view->is_visible(windows);
			d.property_view->is_visible(windows);
			d.about->is_visible(about);
			d.filter_edit->is_visible(has_filter());
			if (_focus_filter_command) _focus_filter_command->enable = has_filter();
			d.tabs->select(static_cast<int>(_tab));

			// The same words as the rows' context menus, and Refresh first wherever it is offered.
			const auto show_in = std::format("Show in {}", sysmate::native::file_browser_name());
			// clang-format off
			const std::array<std::array<std::string_view, 3>, 5> labels = {{
				{{"", "", ""}},
				{{"Refresh", show_in, "Kill Process"}},
				{{"Refresh", "", ""}},
				{{"Refresh", show_in, "Close Window"}},
				{{"Refresh", "Copy to Clipboard", "Report an Issue"}}}};
			// clang-format on
			auto current_labels = labels[static_cast<size_t>(_tab)];
			// Where the system lists no other programs' windows, the Windows tab has nothing to act on.
			if (_tab == tab_id::windows && !sysmate::native::lists_windows()) current_labels = {};
			for (size_t i = 0; i < d.action_buttons.size(); ++i)
			{
				d.action_buttons[i]->text(current_labels[i]);
				d.action_buttons[i]->is_visible(!current_labels[i].empty());
			}
		}

		void focus_current_page()
		{
			const auto& d = *dashboard();
			switch (_tab)
			{
			case tab_id::processes: d.process_view->focus(); break;
			case tab_id::network: d.network_view->focus(); break;
			case tab_id::windows: d.window_view->focus(); break;
			case tab_id::performance:
			case tab_id::about: frame().focus(); break;
			}
		}

		void switch_tab(const int index)
		{
			if (index < 0 || index >= sysmate::ui::tab_count) return;
			const auto next = static_cast<tab_id>(index);
			if (next == _tab) return;
			auto& filter_edit = *dashboard()->filter_edit;
			if (has_filter()) _filters[static_cast<size_t>(_tab)] = filter_edit.text();
			_tab = next;
			filter_edit.text(_filters[static_cast<size_t>(_tab)]);
			update_visibility();
			frame().layout();
			refresh_current();
			focus_current_page();
		}

		void layout_root(render::measure_context& mc, const core::recti bounds)
		{
			auto& d = *dashboard();
			// The buttons grow where the system's UI font sets a label larger than their usual size.
			int label_width = 0;
			int label_height = 0;
			for (const auto& button : d.action_buttons)
			{
				if (!button->is_visible()) continue;
				const auto natural = button->measure(mc, bounds.width());
				label_width = std::max(label_width, natural.cx);
				label_height = std::max(label_height, natural.cy);
			}
			const auto l = sysmate::ui::make_layout({bounds.width(), bounds.height()}, _theme.dpi_scale, _tab,
			                                        label_width, label_height);
			const auto origin = bounds.top_left();
			d.tabs->layout(mc, offset_rect(l.tabs, origin));

			d.performance->layout(mc, offset_rect(l.page, origin));
			d.process_view->layout(mc, offset_rect(l.primary_pane, origin));
			d.module_view->layout(mc, offset_rect(l.secondary_pane, origin));
			d.network_view->layout(mc, offset_rect(l.page, origin));
			d.window_view->layout(mc, offset_rect(l.primary_pane, origin));
			d.property_view->layout(mc, offset_rect(l.secondary_pane, origin));
			d.about->layout(mc, offset_rect(l.page, origin));
			d.filter_edit->layout(mc, offset_rect(l.filter, origin));
			for (size_t i = 0; i < d.action_buttons.size() && i < l.buttons.size(); ++i)
				d.action_buttons[i]->layout(mc, offset_rect(l.buttons[i], origin));
			for (size_t i = l.buttons.size(); i < d.action_buttons.size(); ++i)
				d.action_buttons[i]->layout(mc, {0, 0, 0, 0});
		}

		// What a chart's heading says it reads now.
		[[nodiscard]] std::string chart_value(const int i) const
		{
			if (i == 3) return format_rate(_sample.network_bytes_per_second);
			if (i == 5) return std::format("{}", _sample.handle_count);
			if (i == 4 && !_sample.gpu_available) return "n/a";
			const auto latest = _history[i].empty() ? 0.0f : _history[i].back();
			return std::format("{:.1f}%", latest);
		}

		void paint_performance(render::draw_context& dc, const core::recti bounds)
		{
			dc.draw_rect(bounds, core::color(_theme.window_background, dc.colors.alpha));
			const auto scale = _theme.dpi_scale;
			const auto pad = sysmate::ui::scale(4, scale);
			const auto spacing = sysmate::ui::scale(8, scale);
			const auto columns = bounds.width() > sysmate::ui::scale(500, scale) ? 2 : 1;
			const auto rows = (chart_count + columns - 1) / columns;
			const auto chart_width = bounds.width() / columns - spacing;
			const auto chart_height = bounds.height() / rows - spacing;
			if (chart_width < sysmate::ui::scale(50, scale) || chart_height < sysmate::ui::scale(30, scale)) return;

			const auto text_margin = sysmate::ui::scale(16, scale);
			const auto text_top = sysmate::ui::scale(8, scale);
			const auto text_bottom = sysmate::ui::scale(34, scale);
			const auto detail_bottom = sysmate::ui::scale(50, scale);
			const auto value_margin = sysmate::ui::scale(160, scale);
			const auto face = render::make_font(_theme.list_font);
			// clang-format off
			static constexpr ChartColor palette[chart_count][2] = {
				{{0, 180, 255}, {0, 120, 200}}, {{180, 0, 255}, {140, 0, 200}},
				{{0, 200, 100}, {0, 150, 80}}, {{255, 180, 0}, {200, 140, 0}},
				{{255, 80, 80}, {200, 50, 50}}, {{100, 220, 220}, {60, 170, 170}}};
			// clang-format on

			for (int i = 0; i < chart_count; ++i)
			{
				const auto column = i % columns;
				const auto row = i / columns;
				const auto x = bounds.left + pad + column * (chart_width + spacing);
				const auto y = bounds.top + pad + row * (chart_height + spacing);
				auto& chart = _charts[i];
				chart.resize(chart_width, chart_height);
				ChartStyle style;
				style.lineColor = palette[i][0];
				style.fillColor = palette[i][1];
				chart.set_style(style);
				chart.set_margin(sysmate::ui::scale(8, scale));
				chart.set_data(_history[i]);
				chart.render();
				if (!_chart_surfaces[i]) _chart_surfaces[i] = std::make_shared<core::surface>();
				if (_chart_surfaces[i]->assign(core::packed_view(chart.pixels().data(), chart.width(), chart.height(),
				                                                 core::pixel_format::bgra8)))
					render::draw_surface(dc, _chart_surfaces[i], {x, y, x + chart_width, y + chart_height}, 1.0f,
					                     render::texture_sampler::point);

				const auto text_color = core::color(_theme.text, dc.colors.alpha);
				const auto dim_color = core::color(_theme.dim_text, dc.colors.alpha);
				dc.draw_text(chart_names[i],
				             {x + text_margin, y + text_top, x + chart_width - spacing, y + text_bottom}, face,
				             render::text_style::single_line, text_color, core::color(0, 0, 0, 0));
				dc.draw_text(chart_value(i),
				             {x + chart_width - value_margin, y + text_top, x + chart_width - text_margin,
				              y + text_bottom},
				             face, render::text_style::single_line_far, text_color, core::color(0, 0, 0, 0));

				std::string detail;
				switch (i)
				{
				case 0:
					detail = _hardware.cpu_name.empty()
					             ? std::format("{} logical cores @ {:.2f} GHz", _hardware.logical_cores,
					                           _hardware.cpu_mhz / 1000.0)
					             : std::format("{}  ({} cores @ {:.2f} GHz)", _hardware.cpu_name,
					                           _hardware.logical_cores, _hardware.cpu_mhz / 1000.0);
					break;
				case 1:
					detail = std::format("Used {} / {}  (Available {})",
					                     format_bytes(_sample.memory_total_bytes - _sample.memory_available_bytes),
					                     format_bytes(_sample.memory_total_bytes),
					                     format_bytes(_sample.memory_available_bytes));
					break;
				case 2:
					detail = std::format("{}:  Used {} / {}  (Free {})", _hardware.system_drive,
					                     format_bytes(_sample.disk_total_bytes - _sample.disk_free_bytes),
					                     format_bytes(_sample.disk_total_bytes), format_bytes(_sample.disk_free_bytes));
					break;
				case 3: detail = "Scale " + format_rate(_network_peak) + " (peak seen)"; break;
				case 4:
					detail = _sample.gpu_available
					             ? (_hardware.gpu_name.empty() ? "Busiest engine" : _hardware.gpu_name)
					             : (_hardware.gpu_name.empty() ? "GPU counters unavailable" : _hardware.gpu_name);
					break;
				case 5: detail = "Total system handles"; break;
				default: break;
				}
				if (!detail.empty())
					dc.draw_text(detail,
					             {x + text_margin, y + text_bottom, x + chart_width - spacing, y + detail_bottom}, face,
					             render::text_style::single_line, dim_color, core::color(0, 0, 0, 0));
			}
		}

		void sample_performance()
		{
			_sample = _monitor.sample();
			if (_sample.network_bytes_per_second > _network_peak)
				_network_peak = _sample.network_bytes_per_second * 1.2;
			if (_sample.handle_count > _handle_peak) _handle_peak = static_cast<uint64_t>(_sample.handle_count * 1.2);
			const std::array<float, chart_count> values = {
				static_cast<float>(std::clamp(_sample.cpu_percent, 0.0, 100.0)),
				static_cast<float>(_sample.memory_load),
				static_cast<float>(std::clamp(_sample.disk_percent, 0.0, 100.0)),
				static_cast<float>(std::clamp(_sample.network_bytes_per_second / _network_peak * 100.0, 0.0, 100.0)),
				static_cast<float>(std::clamp(_sample.gpu_percent, 0.0, 100.0)),
				static_cast<float>(
					std::clamp(static_cast<double>(_sample.handle_count) / std::max<uint64_t>(1, _handle_peak) * 100.0,
			                   0.0, 100.0)),
			};
			for (int i = 0; i < chart_count; ++i)
			{
				_history[i].push_back(values[i]);
				while (_history[i].size() > 60) _history[i].pop_front();
			}
			frame().invalidate();
		}

		void offscreen_check(const bool condition, const std::string_view message)
		{
			++_test_checks;
			if (!condition)
			{
				_offscreen_ok = false;
				++_test_failures;
			}
			platform::write_stdout(std::format("offscreen: {} {}\n", condition ? "PASS" : "FAIL", message));
		}

		void run_offscreen_step()
		{
			const auto& d = *dashboard();
			switch (_offscreen_step++)
			{
			case 0:
				switch_tab(static_cast<int>(tab_id::processes));
				offscreen_check(d.process_view->select_first_for_test(), "process selection is reachable");
				_offscreen_selected = d.process_view->selected_id();
				break;
			case 1:
				refresh_processes();
				offscreen_check(_offscreen_selected != 0 && d.process_view->selected_id() == _offscreen_selected,
				                "selection identity survives refresh");
				break;
			case 2:
				switch_tab(static_cast<int>(tab_id::network));
				offscreen_check(d.network_view != nullptr, "network view survives tab switch");
				break;
			case 3:
				switch_tab(static_cast<int>(tab_id::windows));
				offscreen_check(d.window_view != nullptr, "window view survives tab switch");
				break;
			case 4:
				switch_tab(static_cast<int>(tab_id::about));
				offscreen_check(d.about != nullptr, "about view survives tab switch");
				break;
			case 5:
				switch_tab(static_cast<int>(tab_id::performance));
				offscreen_check(d.performance != nullptr, "chart view survives tab switch");
				break;
			default:
				platform::write_stdout(std::format("offscreen: lifecycle {}\n", _offscreen_ok ? "passed" : "FAILED"));
				window().close();
				_offscreen_step = -1;
				break;
			}
		}

		void ui_test_check(const bool condition, const std::string_view message)
		{
			++_test_checks;
			if (!condition)
			{
				_offscreen_ok = false;
				++_test_failures;
			}
			platform::write_stdout(std::format("ui-test: {} {}\n", condition ? "PASS" : "FAIL", message));
		}

		void run_ui_test()
		{
			auto& d = *dashboard();
			auto& processes = *d.process_view;
			auto& filter = *d.filter_edit;
			switch_tab(static_cast<int>(tab_id::processes));
			ui_test_check(processes.bounds.width() > 0 && processes.bounds.height() > 0,
			              "real process client geometry");
			ui_test_check(processes.row_count_for_test() == 2, "deterministic fixture rows");

			ui::test::fake_draw_context draw;
			processes.paint(draw, false);
			ui_test_check(!draw.texts.empty() && !draw.fills.empty(), "actual list view records drawing");

			processes.send_event(ui::pointer_down_event{{.loc = {10, 2}, .keys = {}}});
			const auto sorted_payload = processes.payload_for_test(0);
			const auto* sorted = std::get_if<process_info>(&sorted_payload);
			ui_test_check(sorted && sorted->pid == 41002, "actual header click sorts fixture rows");

			ui_test_check(processes.select_first_for_test(), "actual list selection callback");
			const auto selected_payload = processes.selected_data();
			const auto selected_id = processes.selected_id();
			refresh_processes();
			ui_test_check(selected_id != 0 && processes.selected_id() == selected_id &&
			                  processes.selected_data() == selected_payload,
			              "refresh preserves payload identity");

			const auto columns = processes.column_rects(processes.bounds.width());
			if (!columns.empty())
			{
				processes.send_event(ui::pointer_down_event{{.loc = {columns.front().right, 2}, .keys = {}}});
				ui_test_check(processes.header_drag_active_for_test(), "header drag captures");
				processes.send_event(
					ui::pointer_move_event{{.loc = {columns.front().right + 10, 2}, .keys = {}, .captured = false}});
				ui_test_check(!processes.header_drag_active_for_test(), "capture loss cancels header drag");
			}

			// An offscreen window never takes the keyboard, so the focus is the control its input manager holds.
			const auto input = filter.input();
			filter.text({});
			filter.focus();
			filter.send_event(ui::text_event{"\xC3\xA9"});
			filter.send_event(ui::text_event{"\xE7\x8C\xAB"});
			ui_test_check(filter.text() == "\xC3\xA9\xE7\x8C\xAB", "real filter accepts UTF-8 input");
			ui_test_check(input && input->focused() == &filter, "filter takes focus");

			filter.send_event(ui::key_event{platform::key::a, {true, false, false}});
			filter.send_event(ui::text_event{"x"});
			ui_test_check(filter.text() == "x", "filter Ctrl+A selects UTF-8 text");

			filter.text("\xC3\xA9\xE7\x8C\xAB");
			filter.send_event(ui::key_event{platform::key::a, {true, false, false}});
			filter.send_event(ui::key_event{platform::key::c, {true, false, false}});
			const auto clipboard = platform::clipboard_text();
			filter.text({});
			filter.send_event(ui::key_event{platform::key::v, {true, false, false}});
			ui_test_check(!clipboard || filter.text() == "\xC3\xA9\xE7\x8C\xAB",
			              "real filter Ctrl+A clipboard round trip");

			// Tab goes as the frame sends it: to the application, which leaves it, then to the controls.
			const auto tab = [this, &input]
			{
				return !key_down(platform::key::tab, {}) && input && input->key_down(platform::key::tab, {});
			};
			ui_test_check(tab() && input->focused() == &processes, "filter Tab routes focus to table");
			ui_test_check(tab() && input->focused() == d.module_view.get(), "table Tab routes focus to modules");
			ui_test_check(tab() && input->focused() == d.action_buttons[0].get(),
			              "modules Tab routes focus to actions");

			// The tabs are a strip worked as a person works it: a press on a tab shows its page, and the arrows on the
			// strip move along the tabs, round from the last to the first.
			const auto press = [this](const core::pointi at)
			{
				ui::send_pointer(frame(), platform::pointer_action::down, platform::pointer_button::left, at);
				ui::send_pointer(frame(), platform::pointer_action::up, platform::pointer_button::left, at);
			};
			auto& tabs = *d.tabs;
			press(tabs.tab_bounds(static_cast<int>(tab_id::network)).center());
			ui_test_check(_tab == tab_id::network && d.network_view->is_visible(), "a press on a tab shows its page");
			tabs.focus();
			ui::send_key(frame(), platform::key::right);
			ui_test_check(_tab == tab_id::windows && tabs.selected() == static_cast<int>(tab_id::windows),
			              "Right on the tabs shows the next page");
			tabs.focus();
			ui::send_key(frame(), platform::key::end);
			tabs.focus();
			ui::send_key(frame(), platform::key::right);
			ui_test_check(_tab == tab_id::performance, "and goes round from the last to the first");
			switch_tab(static_cast<int>(tab_id::processes));

			ui::test::fake_measure_context zero_metrics;
			d.layout(zero_metrics, {0, 0, 0, 0});
			ui_test_check(true, "zero-extent layout is handled");
			frame().layout();

			platform::write_stdout(std::format("ui-test: lifecycle {}\n", _offscreen_ok ? "passed" : "FAILED"));
			window().close();
			_ui_test_done = true;
		}

		ui::edit_ptr make_filter_edit(const std::string_view text)
		{
			ui::edit_styles styles;
			styles.font = render::make_font(_theme.edit_font);
			styles.rounded_corners = false;
			styles.cue = "Filter";
			auto edit = ui::text_input(text,
			                           _scope.guard(
										   [this](const std::string& value)
			{
				_filters[static_cast<size_t>(_tab)] = value;
				refresh_current();
			}),
			                           styles);
			edit->set_background(_theme.tool_background);
			edit->traits.forwards_unhandled_keys = true;
			return edit;
		}

		void rebuild_filter_edit()
		{
			auto& filter_edit = dashboard()->filter_edit;
			const auto was_focused = filter_edit->has_focus();
			filter_edit = make_filter_edit(filter_edit->text());
			if (was_focused) filter_edit->focus();
		}

		// The tabs share the strip, the one chosen lit in the handle's colour with a line of blue along its top, and
		// their titles in the list's font, which follows the scale.
		ui::tab_styles tab_styles() const
		{
			ui::tab_styles styles;
			styles.look = ui::tab_look::page;
			styles.fill = true;
			styles.top_inset = 0;
			styles.font = render::make_font(_theme.list_font);
			styles.page = _theme.handle;
			styles.accent = core::rgb(0, 150, 230);
			styles.text = _theme.text;
			styles.dim_text = _theme.dim_text;
			styles.hover = _theme.header_background;
			return styles;
		}

		void build_ui()
		{
			auto& d = *dashboard();
			const std::vector<std::string> titles(std::begin(tab_names), std::end(tab_names));
			ui::tab_events events;
			events.selected = _scope.guard([this](const int index) { switch_tab(index); });
			d.tabs = ui::make_tab_strip(titles, static_cast<int>(_tab), std::move(events), tab_styles());
			d.filter_edit = make_filter_edit({});

			// clang-format off
			d.process_view = std::make_unique<table_view>(_theme, std::vector<ui::list_column>{
				{"Name", 200}, {"PID", 70, true}, {"Memory", 100, true}});
			d.module_view = std::make_unique<table_view>(_theme, std::vector<ui::list_column>{
				{"Module", 180}, {"Path", 300}, {"Size", 80, true}});
			d.network_view = std::make_unique<table_view>(_theme, std::vector<ui::list_column>{
				{"Proto", 60}, {"Local Address", 190}, {"Remote Address", 190},
				{"State", 110}, {"PID", 70, true}, {"Process", 160}});
			d.window_view = std::make_unique<table_view>(_theme, std::vector<ui::list_column>{
				{"Title", 250}, {"Class", 150}, {"PID", 70, true}, {"Handle", 100}});
			d.property_view = std::make_unique<table_view>(_theme, std::vector<ui::list_column>{
				{"Property", 120}, {"Value", 300}});
			// clang-format on
			d.module_view->set_empty_text(select_process_text);

			// All installed UI callbacks go through _scope so they disarm before sysmate_app tears down.
			d.process_view->set_on_selection(_scope.guard([this](const row_payload& data) { process_selected(data); }));
			d.process_view->set_popup(
				_scope.guard([this](const row_payload& data) { return popup_for_process(data); }));
			d.module_view->set_popup(_scope.guard([this](const row_payload& data) { return popup_for_module(data); }));
			d.window_view->set_on_selection(_scope.guard([this](const row_payload& data) { window_selected(data); }));
			d.window_view->set_popup(_scope.guard([this](const row_payload& data) { return popup_for_window(data); }));

			d.performance = std::make_unique<performance_element>(
				_scope.guard([this](render::draw_context& dc, core::recti bounds) { paint_performance(dc, bounds); }));
			d.about = std::make_unique<about_element>(_theme, _scope.guard([this] { frame().invalidate(); }));
			for (size_t i = 0; i < d.action_buttons.size(); ++i)
				d.action_buttons[i] = ui::push_button("", _scope.guard([this, i] { action(static_cast<int>(i)); }));
			d.layout_children = _scope.guard([this](render::measure_context& mc, const core::recti bounds)
			{ layout_root(mc, bounds); });
			update_visibility();
		}

	public:
		sysmate_app() : shell(make_options()) {}

		static ui::shell_options make_options()
		{
			// The window's colours are the theme's, which are the same at every scale.
			sysmate_theme theme;
			theme.set_dpi(1.0);
			ui::shell_options options;
			options.title = "SysMate";
			options.client_size = {1000, 650};
			options.minimum_client = {560, 400};
			options.gpu = true;
			options.colors = render::color_style{theme.window_background, theme.text, theme.focus_handle};
			return options;
		}

		bool parse_command_line(const std::string_view command_line) override
		{
			_offscreen_test = command_line.contains("--test-offscreen") || command_line.contains("/test-offscreen");
			_ui_test = command_line.contains("--test-ui") || command_line.contains("/test-ui");
			initial_options().offscreen = _offscreen_test || _ui_test;
			const bool console = serve_agent(command_line);
			if (agent()) add_agent_tools(*agent());
			return console;
		}

		core::mcp::server_info agent_info() override
		{
			return {.name = "SysMate",
			        .version = "2.0.0",
			        .instructions =
			            "SysMate is a live system monitor for Windows, Linux and macOS. Use system_performance for "
			            "CPU/memory/disk/network/GPU/handles readings, system_processes to list/sort/filter running "
			            "processes and inspect a process's loaded modules, system_network to inspect active TCP/UDP "
			            "sockets and listening ports, system_windows to list top-level desktop windows and their "
			            "properties, and system_info for hardware and OS summary. All five tools are read-only and "
			            "also work standalone with -tool:<name>."};
		}

		std::vector<std::pair<std::string, std::string>> agent_help() override
		{
			return {
				{"overview",
			     "System inspection in SysMate over MCP:\n"
			     "- system_performance returns CPU %, memory used/available/total, disk free/total, network "
			     "throughput, GPU % and handle count (plus recent chart history when the window is running).\n"
			     "- system_processes lists running processes filtered by name/path/PID and sorted by memory, name "
			     "or pid; pass pid to also list that process's loaded modules/DLLs.\n"
			     "- system_network lists active TCP/UDP connections and listening sockets, optionally filtered by "
			     "port, address, state (e.g. LISTEN), process name or PID.\n"
			     "- system_windows lists visible top-level windows with title, class, PID, TID, handle, rect and "
			     "styles (Windows).\n"
			     "- system_info returns OS, CPU, GPU, memory, disk and uptime summary.\n"
			     "- command_run view_performance / view_processes / view_network / view_windows / view_about switches "
			     "tabs before screenshot."},
			};
		}

		void add_telemetry_agent_tools(ui::agent_host& host)
		{
			{
				core::mcp::tool t;
				t.name = "system_performance";
				t.title = "Sample system performance metrics";
				t.description =
					"Returns current CPU %, memory load and bytes, system drive usage, network throughput, GPU % "
					"and handle count, plus hardware details and recent 1-second chart history when the window is "
					"running.";
				t.input_schema = R"json({"type":"object","additionalProperties":false})json";
				t.annotations.read_only = true;
				t.handler = [this, &host](const core::mcp::call_ptr& call)
				{
					sysmate::native::performance_sample s = _sample;
					sysmate::native::hardware_info hw = _hardware;
					if (hw.logical_cores == 0)
					{
						_monitor.initialize();
						hw = _monitor.hardware();
						s = _monitor.sample();
					}
					else if (!host.has_window() || s.memory_total_bytes == 0)
					{
						s = _monitor.sample();
					}

					const uint64_t mem_used = s.memory_total_bytes >= s.memory_available_bytes
					                              ? s.memory_total_bytes - s.memory_available_bytes
					                              : 0;
					const uint64_t disk_used = s.disk_total_bytes >= s.disk_free_bytes
					                               ? s.disk_total_bytes - s.disk_free_bytes
					                               : 0;

					core::json::writer json;
					json.object()
						.number("cpu_percent", std::round(s.cpu_percent * 10.0) / 10.0)
						.text("cpu_name", hw.cpu_name)
						.integer("logical_cores", hw.logical_cores)
						.integer("cpu_mhz", hw.cpu_mhz)
						.integer("memory_load_percent", s.memory_load)
						.integer("memory_used_bytes", static_cast<int64_t>(mem_used))
						.integer("memory_available_bytes", static_cast<int64_t>(s.memory_available_bytes))
						.integer("memory_total_bytes", static_cast<int64_t>(s.memory_total_bytes))
						.number("disk_percent", std::round(s.disk_percent * 10.0) / 10.0)
						.integer("disk_used_bytes", static_cast<int64_t>(disk_used))
						.integer("disk_free_bytes", static_cast<int64_t>(s.disk_free_bytes))
						.integer("disk_total_bytes", static_cast<int64_t>(s.disk_total_bytes))
						.number("network_bytes_per_second", s.network_bytes_per_second)
						.boolean("gpu_available", s.gpu_available)
						.number("gpu_percent", std::round(s.gpu_percent * 10.0) / 10.0)
						.text("gpu_name", hw.gpu_name)
						.integer("handle_count", static_cast<int64_t>(s.handle_count))
						.end_object();

					auto text = std::format(
						"CPU {:.1f}% ({} cores), Memory {}% ({} / {}), Disk {:.1f}% (free {}), Network {}, GPU {}, "
						"Handles {}",
						s.cpu_percent, hw.logical_cores, s.memory_load, format_bytes(mem_used),
						format_bytes(s.memory_total_bytes), s.disk_percent, format_bytes(s.disk_free_bytes),
						format_rate(s.network_bytes_per_second),
						s.gpu_available ? std::format("{:.1f}%", s.gpu_percent) : std::string("n/a"), s.handle_count);
					call->finish(core::mcp::structured_result(std::move(text), json.str()));
				};
				host.add(std::move(t), ui::agent_tier::read, false);
			}

			{
				core::mcp::tool t;
				t.name = "system_info";
				t.title = "Read hardware and OS summary";
				t.description =
					"Returns the system summary from SysMate's About tab: OS build, architecture, CPU, GPU, memory, "
					"system drive and uptime.";
				t.input_schema = R"json({"type":"object","additionalProperties":false})json";
				t.annotations.read_only = true;
				t.annotations.idempotent = true;
				t.handler = [this](const core::mcp::call_ptr& call)
				{
					sysmate::native::hardware_info hw = _hardware;
					if (hw.logical_cores == 0)
					{
						_monitor.initialize();
						hw = _monitor.hardware();
					}
					const auto rows = sysmate::native::collect_system_summary(hw);
					core::json::writer json;
					json.object().key("summary").object();
					std::string text = "System summary:";
					for (const auto& [label, value] : rows)
					{
						json.text(label, value);
						text += std::format("\n  {}: {}", label, value);
					}
					json.end_object().end_object();
					call->finish(core::mcp::structured_result(std::move(text), json.str()));
				};
				host.add(std::move(t), ui::agent_tier::read, false);
			}
		}

		void add_inventory_agent_tools(ui::agent_host& host)
		{
			{
				core::mcp::tool t;
				t.name = "system_processes";
				t.title = "List running processes and modules";
				t.description =
					"Lists running processes with name, PID, path and working-set memory, optionally filtered by "
					"substring (filter) and sorted by memory (default), name or pid. Pass pid to inspect a specific "
					"process and its loaded modules/DLLs.";
				t.input_schema =
					R"json({"type":"object","properties":{"filter":{"type":"string","description":"Case-insensitive filter on process name, path or PID"},"pid":{"type":"integer","minimum":0,"description":"Specific PID to inspect with its loaded modules"},"sort":{"type":"string","enum":["memory","name","pid"],"description":"Sort order (default memory descending)"},"limit":{"type":"integer","minimum":1,"maximum":1000,"description":"Maximum processes to return (default 50)"}},"additionalProperties":false})json";
				t.annotations.read_only = true;
				t.handler = [](const core::mcp::call_ptr& call)
				{
					const auto filter = call->text("filter");
					const auto sort_by = call->text("sort", "memory");
					const size_t limit = static_cast<size_t>(call->number("limit").value_or(50));
					const bool has_pid = call->has("pid");
					const uint32_t target_pid = has_pid ? static_cast<uint32_t>(*call->number("pid")) : 0;

					auto procs = sysmate::native::snapshot_processes();
					std::erase_if(procs, [&](const process_info& p)
					{
						if (has_pid && p.pid != target_pid) return true;
						if (filter.empty()) return false;
						const auto pid_str = std::to_string(p.pid);
						return core::ifind(p.name, filter) == std::string_view::npos &&
						       core::ifind(p.path, filter) == std::string_view::npos &&
						       pid_str.find(filter) == std::string::npos;
					});

					if (sort_by == "name")
					{
						std::ranges::sort(procs, [](const process_info& a, const process_info& b)
						{ return core::icmp(a.name, b.name) < 0; });
					}
					else if (sort_by == "pid")
					{
						std::ranges::sort(procs,
						                  [](const process_info& a, const process_info& b) { return a.pid < b.pid; });
					}
					else
					{
						std::ranges::sort(procs, [](const process_info& a, const process_info& b)
						{ return a.working_set > b.working_set; });
					}

					core::json::writer json;
					json.object().integer("total", static_cast<int64_t>(procs.size())).key("processes").array();
					std::string text = std::format("{} matching processes (showing {}):", procs.size(),
					                               std::min(procs.size(), limit));
					for (size_t i = 0; i < procs.size() && i < limit; ++i)
					{
						const auto& p = procs[i];
						json.object()
							.text("name", p.name)
							.integer("pid", p.pid)
							.integer("working_set_bytes", static_cast<int64_t>(p.working_set))
							.text("memory", format_bytes(p.working_set))
							.text("path", p.path)
							.end_object();
						text += std::format("\n  {} (PID {}): {}", p.name, p.pid, format_bytes(p.working_set));
					}
					json.end_array();

					if (has_pid)
					{
						const auto mods = sysmate::native::snapshot_modules(target_pid);
						json.key("modules").array();
						for (const auto& m : mods)
						{
							json.object()
								.text("name", m.name)
								.text("path", m.path)
								.integer("size_bytes", static_cast<int64_t>(m.size))
								.end_object();
						}
						json.end_array();
						text += std::format("\nModules ({}): {}", mods.size(),
						                    mods.empty() ? modules_unavailable_text : "listed in structuredContent");
					}
					json.end_object();
					call->finish(core::mcp::structured_result(std::move(text), json.str()));
				};
				host.add(std::move(t), ui::agent_tier::read, false);
			}

			{
				core::mcp::tool t;
				t.name = "system_network";
				t.title = "List active network connections and ports";
				t.description =
					"Lists active TCP and UDP sockets (IPv4 and IPv6) with protocol, local/remote address, state, "
					"PID and owning process name. Filter by port, state (e.g. LISTEN), address, protocol or process.";
				t.input_schema =
					R"json({"type":"object","properties":{"filter":{"type":"string","description":"Case-insensitive filter on protocol, address, port, state, PID or process name"},"limit":{"type":"integer","minimum":1,"maximum":2000,"description":"Maximum connections to return (default 100)"}},"additionalProperties":false})json";
				t.annotations.read_only = true;
				t.handler = [](const core::mcp::call_ptr& call)
				{
					const auto filter = call->text("filter");
					const size_t limit = static_cast<size_t>(call->number("limit").value_or(100));
					auto conns = sysmate::native::snapshot_network();
					if (!filter.empty())
					{
						std::erase_if(conns, [&filter](const network_connection& c)
						{
							const auto pid_str = std::to_string(c.pid);
							return core::ifind(c.protocol, filter) == std::string_view::npos &&
							       core::ifind(c.local_address, filter) == std::string_view::npos &&
							       core::ifind(c.remote_address, filter) == std::string_view::npos &&
							       core::ifind(c.state, filter) == std::string_view::npos &&
							       core::ifind(c.process_name, filter) == std::string_view::npos &&
							       pid_str.find(filter) == std::string::npos;
						});
					}

					core::json::writer json;
					json.object().integer("total", static_cast<int64_t>(conns.size())).key("connections").array();
					std::string text = std::format("{} connections (showing {}):", conns.size(),
					                               std::min(conns.size(), limit));
					for (size_t i = 0; i < conns.size() && i < limit; ++i)
					{
						const auto& c = conns[i];
						json.object()
							.text("protocol", c.protocol)
							.text("local", c.local_address)
							.text("remote", c.remote_address)
							.text("state", c.state)
							.integer("pid", c.pid)
							.text("process", c.process_name)
							.end_object();
						text += std::format("\n  {} {} -> {} [{}] {} ({})", c.protocol, c.local_address,
						                    c.remote_address, c.state, c.process_name, c.pid);
					}
					json.end_array().end_object();
					call->finish(core::mcp::structured_result(std::move(text), json.str()));
				};
				host.add(std::move(t), ui::agent_tier::read, false);
			}

			{
				core::mcp::tool t;
				t.name = "system_windows";
				t.title = "List visible top-level windows";
				t.description =
					"Lists visible top-level desktop windows with title, class name, PID, TID, handle, bounding "
					"rectangle and styles (available where the OS exposes other apps' windows).";
				t.input_schema =
					R"json({"type":"object","properties":{"filter":{"type":"string","description":"Case-insensitive filter on title, class name or PID"},"limit":{"type":"integer","minimum":1,"maximum":1000,"description":"Maximum windows to return (default 100)"}},"additionalProperties":false})json";
				t.annotations.read_only = true;
				t.handler = [](const core::mcp::call_ptr& call)
				{
					const auto filter = call->text("filter");
					const size_t limit = static_cast<size_t>(call->number("limit").value_or(100));
					const bool supported = sysmate::native::lists_windows();
					auto wins = supported ? sysmate::native::snapshot_windows() : std::vector<window_info>{};
					if (!filter.empty())
					{
						std::erase_if(wins, [&filter](const window_info& w)
						{
							const auto pid_str = std::to_string(w.pid);
							return core::ifind(w.title, filter) == std::string_view::npos &&
							       core::ifind(w.class_name, filter) == std::string_view::npos &&
							       pid_str.find(filter) == std::string::npos;
						});
					}

					core::json::writer json;
					json.object()
						.boolean("supported", supported)
						.integer("total", static_cast<int64_t>(wins.size()))
						.key("windows")
						.array();
					std::string text = supported
					                       ? std::format("{} windows (showing {}):", wins.size(),
					                                     std::min(wins.size(), limit))
					                       : std::string("Top-level window listing is unavailable on this platform.");
					for (size_t i = 0; i < wins.size() && i < limit; ++i)
					{
						const auto& w = wins[i];
						json.object()
							.text("title", w.title)
							.text("class", w.class_name)
							.integer("pid", w.pid)
							.integer("tid", w.tid)
							.text("handle", std::format("0x{:X}", w.window_id))
							.integer("left", w.bounds.left)
							.integer("top", w.bounds.top)
							.integer("width", w.bounds.right - w.bounds.left)
							.integer("height", w.bounds.bottom - w.bounds.top)
							.text("style", format_hex(w.style))
							.text("ex_style", format_hex(w.extended_style))
							.end_object();
						text += std::format("\n  \"{}\" [{}] PID {} ({}x{})", w.title, w.class_name, w.pid,
						                    w.bounds.right - w.bounds.left, w.bounds.bottom - w.bounds.top);
					}
					json.end_array().end_object();
					call->finish(core::mcp::structured_result(std::move(text), json.str()));
				};
				host.add(std::move(t), ui::agent_tier::read, false);
			}
		}

		void add_agent_tools(ui::agent_host& host)
		{
			add_telemetry_agent_tools(host);
			add_inventory_agent_tools(host);
		}

		std::vector<ui::agent_command> agent_commands() override
		{
			auto commands = shell::agent_commands();
			for (auto& c : commands)
			{
				if (c.command == _exit_command)
				{
					// Exit stays the watching user's way to close the window.
					c.need = ui::agent_tier::refused;
					c.why = "ends the session: close the session's input instead";
					c.user_may_run = true;
				}
				else if (c.command == _issue_command)
				{
					c.need = ui::agent_tier::launch;
					c.why = "opens a web page on the user's desktop";
				}
			}
			return commands;
		}

		// What the window shows, for ui_state: the tab, and on a list its filter, its rows and the one selected. The
		// charts' readings change every second, so the text alone says them.
		std::string agent_view(core::json::writer& json, const size_t listed) override
		{
			// Nothing is shown before start has made the views.
			const auto* d = dashboard();
			if (!d || !d->about) return {};
			const auto tab = tab_names[static_cast<size_t>(_tab)];
			json.text("tab", tab);
			auto text = std::format("The {} tab", tab);
			const auto join = [](const std::vector<std::string>& cells)
			{
				std::string joined;
				for (const auto& cell : cells) joined += (joined.empty() ? "" : " | ") + cell;
				return joined;
			};

			if (_tab == tab_id::performance)
			{
				json.key("performance")
					.object()
					.number("cpu_percent", std::round(_sample.cpu_percent * 10.0) / 10.0)
					.integer("memory_load_percent", _sample.memory_load)
					.number("disk_percent", std::round(_sample.disk_percent * 10.0) / 10.0)
					.number("network_bytes_per_second", _sample.network_bytes_per_second)
					.boolean("gpu_available", _sample.gpu_available)
					.number("gpu_percent", std::round(_sample.gpu_percent * 10.0) / 10.0)
					.integer("handle_count", static_cast<int64_t>(_sample.handle_count))
					.end_object();
				for (int i = 0; i < chart_count; ++i)
					text += std::format("{} {} {}", i == 0 ? ":" : ",", chart_names[i], chart_value(i));
				return text;
			}

			if (_tab == tab_id::about)
			{
				json.key("summary").array();
				for (const auto& [label, value] : d->about->rows())
				{
					json.text(std::format("{}: {}", label, value));
					text += std::format("\n  {}: {}", label, value);
				}
				json.end_array();
				return text;
			}

			const auto& table = _tab == tab_id::processes ? *d->process_view
			                    : _tab == tab_id::network ? *d->network_view
			                                              : *d->window_view;
			const auto& rows = table.rows();
			json.text("filter", table.filter());
			json.integer("rows", static_cast<int64_t>(rows.size()));
			text += std::format(": {} rows", rows.size());
			if (!table.filter().empty()) text += std::format(" matching \"{}\"", table.filter());
			if (const auto* selected = table.selected_row())
			{
				json.text("selected", join(selected->cells));
				text += "\nSelected: " + join(selected->cells);
			}
			json.key("items").array();
			for (size_t i = 0; i < rows.size() && i < listed; ++i)
			{
				json.text(join(rows[i].cells));
				text += "\n  " + join(rows[i].cells);
			}
			json.end_array();
			return text;
		}

		// The filter box and the lists, by what they hold: ui_controls names them so.
		bool agent_describe(const ui::element& e, ui::agent_element& description) override
		{
			const auto* d = dashboard();
			if (!d) return false;
			const std::pair<const ui::element*, const char*> named[] = {{d->filter_edit.get(), "Filter"},
			                                                            {d->process_view.get(), "Processes"},
			                                                            {d->module_view.get(), "Modules"},
			                                                            {d->network_view.get(), "Connections"},
			                                                            {d->window_view.get(), "Windows"},
			                                                            {d->property_view.get(), "Properties"}};
			for (const auto& [element, label] : named)
			{
				if (!element || &e != element) continue;
				description.label = label;
				return true;
			}
			return false;
		}

		std::vector<ui::command_ptr> make_menus() override
		{
			auto refresh = command("file_refresh", "&Refresh", [this] {
				refresh_current();
			}, {{platform::key::f5, 0}, {platform::key::r, platform::keyboard_accelerator_t::primary}});
			auto quit = command("file_exit", "E&xit", [this] { window().close(); });
			_exit_command = quit;
			auto file = std::make_shared<ui::command>();
			file->text = "&File";
			file->menu = [refresh, quit]
			{
				return std::vector<ui::command_ptr>{refresh, nullptr, quit};
			};

			std::vector<ui::command_ptr> tabs;
			for (int i = 0; i < sysmate::ui::tab_count; ++i)
			{
				const auto tab_key = static_cast<platform::key>(std::to_underlying(platform::key::d1) + i);
				auto item = command(tab_command_ids[i], tab_names[i], [this, i] { switch_tab(i); },
				                    {{tab_key, platform::keyboard_accelerator_t::primary}});
				tabs.push_back(std::move(item));
			}
			auto next = command("view_next_tab", "Next Tab", [this] { switch_tab((static_cast<int>(_tab) + 1) % 5); },
			                    {{platform::key::tab, platform::keyboard_accelerator_t::control}});
			next->accelerators.push_back({platform::key::page_down, platform::keyboard_accelerator_t::control});
			auto previous = command("view_previous_tab", "Previous Tab",
			                        [this] { switch_tab((static_cast<int>(_tab) + 4) % 5); },
			                        {{platform::key::tab, platform::keyboard_accelerator_t::control |
			                                                  platform::keyboard_accelerator_t::shift}});
			previous->accelerators.push_back({platform::key::page_up, platform::keyboard_accelerator_t::control});
			auto focus_filter = command("view_focus_filter", "Focus Filter", [this]
			{
				const auto* d = dashboard();
				if (has_filter() && d && d->filter_edit)
				{
					d->filter_edit->focus();
					d->filter_edit->select_all();
				}
			}, {{platform::key::f, platform::keyboard_accelerator_t::primary}});
			_focus_filter_command = focus_filter;
			focus_filter->enable = has_filter();
			tabs.push_back(nullptr);
			tabs.push_back(std::move(next));
			tabs.push_back(std::move(previous));
			tabs.push_back(std::move(focus_filter));
			auto view = std::make_shared<ui::command>();
			view->text = "&View";
			view->menu = [tabs]
			{
				return tabs;
			};

			auto issue = command("help_report_an_issue", "Report an Issue", [this] { report_issue(); });
			_issue_command = issue;
			auto help = std::make_shared<ui::command>();
			help->text = "&Help";
			help->menu = [issue]
			{
				return std::vector<ui::command_ptr>{issue};
			};
			return {std::move(file), std::move(view), std::move(help)};
		}

		ui::element_ptr make_content() override
		{
			// Filled by start, once the window's scale is known.
			auto root = std::make_unique<dashboard_element>();
			root->on_destroy = _scope.guard([this] { _root_destroyed = true; });
			return root;
		}

		bool start(std::string_view) override
		{
			_dpi_scale = frame().scale_factor();
			_theme.set_dpi(_dpi_scale);
			for (auto& history : _history) history.assign(60, 0.0f);
			_monitor.initialize();
			_hardware = _monitor.hardware();
			build_ui();

			const auto summary = sysmate::native::collect_system_summary(_hardware);
			const auto computer = std::find_if(summary.begin(), summary.end(),
			                                   [](const auto& item) { return item.first == "Computer Name"; });
			window().title(computer == summary.end() ? "SysMate" : "SysMate - " + computer->second);
			frame().layout();
			initialize_ui_fixture();
			refresh_current();
			platform::set_frame_delay(std::chrono::milliseconds(50));
			return true;
		}

		ui::focus_mode focus_mode() const override
		{
			const auto* d = dashboard();
			return d && d->filter_edit && d->filter_edit->has_focus() ? ui::focus_mode::text_edit
			                                                          : ui::focus_mode::view;
		}

		bool key(const platform::key key, const platform::key_state keys) override
		{
			const auto* d = dashboard();
			return _tab == tab_id::about && d && d->about && !keys.control && d->about->key_down(key);
		}

		bool on_event(const ui::frame_event& event) override
		{
			return ui::dispatch_or(event, [this](const ui::frame_event& e) { return shell::on_event(e); },
			                       [this](const ui::dpi_changed_event&)
			{
				// Before start there is nothing to rescale; start makes the views at the window's scale.
				auto* const d = dashboard();
				if (!d || !d->filter_edit) return;
				const auto scale = frame().scale_factor();
				if (std::abs(scale - _dpi_scale) < 0.001) return;
				_dpi_scale = scale;
				_theme.set_dpi(scale);
				d->tabs->styles(tab_styles());
				// Edit owns its font face, so it must be recreated; list views refresh
				// their cached face through control::scale_changed before this callback.
				rebuild_filter_edit();
				update_visibility();
				frame().options_changed();
				frame().invalidate();
			});
		}

		void frame_tick() override
		{
			const auto now = core::now();
			if (!_sampled_once || now - _last_sample >= 1.0)
			{
				_sampled_once = true;
				_last_sample = now;
				sample_performance();
			}
			if (_ui_test && !_ui_test_done) run_ui_test();
			else if (_offscreen_test && _offscreen_step >= 0) run_offscreen_step();
		}

		void final_exit() override
		{
			platform::set_frame_delay(std::chrono::milliseconds(0));
			shell::final_exit();
			if (_ui_test)
			{
				ui_test_check(_root_destroyed, "root released after close");
				platform::write_stdout(
					std::format("ui-test: root released {}\n", _root_destroyed ? "passed" : "FAILED"));
			}
			if (_offscreen_test || _ui_test)
				platform::write_stdout(std::format("sys-mate: {} checks, {} failed\n", _test_checks, _test_failures));
		}

		int test_exit_code() const
		{
			if (!_offscreen_test && !_ui_test) return 0;
			const bool completed = _ui_test ? _ui_test_done : _offscreen_step == -1;
			return completed && _test_checks > 0 && _offscreen_ok ? 0 : 1;
		}
	};
}

int main(int argc, char** argv)
{
	core::set_app_name("sys-mate");
	// Everything the application makes goes before it does, so what it hands its views and commands refers to it.
	sysmate_app app;
	const auto result = platform::run(app, argc, argv);
	return result != 0 ? result : app.test_exit_code();
}
