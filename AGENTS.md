# Copilot Instructions for SysMate

SysMate is a system information utility for Windows x64 and Linux on
libdesktop's `core`, `platform`, `render` and `ui` libraries.
[README.md](README.md) covers its features, building and tests.

## Layout

- `src/main.cpp` is the whole UI: a `ui::shell` application — its menus and
  the element tree under the shell's menu bar: tabs, filter box, lists, charts
  and the About view — and its agent mode
  ([libdesktop's docs/agent.md](https://github.com/ZacWalk/libdesktop/blob/main/docs/agent.md)),
  where Exit is refused, Report an Issue needs `launch`, `ui_state` names the
  tab, the filter and the rows shown, and `ui_controls` names the filter and the
  lists by what they hold.
- `src/native_monitoring.h` is the system as the UI sees it: UTF-8 records and
  integer identities. `src/native_monitoring.cpp` is the only Windows code:
  PDH, Toolhelp, IP Helper, window enumeration, and process and window actions;
  what opens Explorer or the issue page goes through libdesktop's shell, which
  an agent session's tiers hold to.
  `src/native_monitoring_linux.cpp` implements the same header from `/proc`,
  `/sys` and the C library; CMake builds one or the other. Each gives its
  sampler to `src/native_monitoring_common.cpp`, the platform-neutral half both
  share, through `src/native_monitoring_backend.h`. Linux lists no other
  programs' windows, which `lists_windows()` tells the UI, and
  `file_browser_name()` names what Show in opens on each system.
- `src/byte_format.h` writes sizes and rates as the lists, charts and summary
  show them.
- `src/ui_model.h` is standard C++ only — layout, hit testing, sorting,
  filtering, row identity and focus — so `tests/` can check it headlessly.
- `src/chart.h` is SysMate's anti-aliased chart rasterizer; its bitmaps are
  presented with `render::draw_surface`.

## Build and test

- Verify with `.\dd.ps1 test --label sys-mate` and read the test output, not
  just the exit code. Do not run an unfiltered `.\dd.ps1 test` unless a human
  explicitly asks for a visible UI check.
- dd builds no GUI application on Linux. There verify with CMake's
  `linux-debug` and `linux-release` presets and `ctest --preset <preset> -L
  sys-mate`, whose offscreen runs use SDL's offscreen driver and show nothing.
- `dd.ps1` and `.dd/` are vendored [dd](https://github.com/ZacWalk/dd), with
  hashes in [docs/dd-upstream.json](docs/dd-upstream.json); do not edit them.
  Project settings are in `dd.psd1`; libdesktop is pinned in
  `cmake/dd-dependencies.json`, which names the sibling `..\libdesktop` checkout
  built in its place when present.
- `.clang-format` is the layout: tabs, Allman braces, 120 columns. Hand-aligned
  tables are fenced with `// clang-format off` and `on`. `.\dd.ps1 fmt` applies
  it to `include`, `src` and `tests` only (all of SysMate's C++), and finds
  clang-format only on PATH; Visual Studio installs one in
  `VC\Tools\Llvm\x64\bin`.
- SysMate's targets build without warnings, at `/W4` with MSVC and
  `-Wall -Wextra` with GCC, and `.clang-tidy` names the bug-finding and
  performance checks the code is kept clean against; a deliberate exception is
  a `NOLINT(check): reason` comment.

## UI and platform rules

- Keep window creation and placement, timers, focus, capture, menus, keyboard
  and mouse routing, drawing and DPI handling in libdesktop's `ui::shell` and
  the app's overrides of it. Do not add a raw Win32 window procedure or a
  private handle facade, and never hold an `HWND`, `HDC` or PDH handle in the
  UI.
- Use libdesktop's clipboard, dialog, settings and shell services, not SDK
  calls, in the UI. `ui::list_view` supplies table scrolling, selection,
  keyboard navigation, column headers and popup menus, and `ui::edit` the
  filter box; SysMate's rows and chart stay in the app because they describe
  monitoring data, not a generic desktop capability.
- Every refresh preserves row identity while the same process or window is
  still present. A sorted row index is never a domain identity.
- Filtering matches every displayed cell. Sorting uses
  `sysmate::ui::compare_cells`, which must remain a strict weak ordering for
  finite numbers, non-finite-looking names and ordinary text.
- All pixel measurements belong in `ui_model.h`'s layout or are scaled with
  the current `view_theme::dpi_scale`; the buttons and the bar under the lists
  grow to what their labels measure. A DPI change refreshes cached fonts,
  scroll geometry and child layout.
- Preserve all five tabs, the chart palette and area renderer, filters,
  sorting, scrolling, selection, context actions, keyboard navigation and
  per-tab filter state. A list's context menu starts with its Copy, and a
  button names an action as its row's menu does. Do not weaken tests or delete
  behavior to make a build pass.
