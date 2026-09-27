# SysMate

SysMate is a system monitor for Windows x64, Linux and macOS: a C17 application, prefix `sm_`, on
[libdesktop](../libdesktop/README.md)'s platform and views. The workspace's shared rules are in
[dd's docs](../dd/README.md); this file holds what is particular to SysMate.

## Commands

Run from the repository root: `.\dd.ps1 <command>` in PowerShell on Windows, `./dd <command>` on Linux and macOS.

| Task | Command |
| --- | --- |
| Build Debug and Release | `.\dd.ps1 build` (`debug` or `release` for one) |
| Test, headless | `.\dd.ps1 test-debug` (`test-release`, `test` for both); later arguments go to `ctest` |
| One CTest test | `.\dd.ps1 test-debug -R sys-mate-model`, or `ctest --preset debug -R <name>` once built |
| One case | `build\debug\sys_mate_testsd.exe --data tests model.process_rates` (`--list` names them all) |
| Sanitizers | `.\dd.ps1 asan` (AddressSanitizer, with UBSan on Linux) |
| Format | `.\dd.ps1 fmt` (formats `src` and `tests`) |
| Run | `.\dd.ps1 run`: CPU rendering; `-gpu` selects a GPU automatically; `run-cpu` is `run -cpu` |
| Delete the build trees | `.\dd.ps1 clean` |
| Load MSVC into this shell | `.\dd.ps1 env` (Windows only) |
| Regenerate the icons | `python tools\generate_icon.py` (`--check` compares without writing) |

On Linux and macOS the presets are `linux-*` and `macos-*`, the runner is `build/linux-debug/sys_mate_testsd`
(`macos-debug` on macOS), and the executable stays in the build tree. On Windows it is `exe\sys-mate-64.exe`
(`sys-mate-64d.exe` for Debug). CI runs `.\dd.ps1 test-release` on Windows alone.

## Layout

- `src/app.c` owns sampling and table refresh; `src/views.c` binds the views; `src/model.c` owns tree order and rates.
- `src/settings.c`, `tray.c`, `compact.c` and `export.c` own what is remembered, the tray icon and its notifications,
  the compact view, and the CSV and snapshot. `src/native_cleanup.c` and `native_*_startup.c` serve Cleanup and Startup.
- `src/main.c` runs `-test` or `-fixtures` offscreen without saving; `-fixtures` supplies records instead of sampling.
- `src/native.h` is the OS seam; [design.md](docs/design.md#where-this-lives) maps Windows ETW.
- `src/agent.c` owns the `system_*` tools, `overview` topic and `view` hook ([mcp.md](docs/mcp.md)).
- `tests/` registers `model`, `monitoring`, `lighting`, `cleanup` and `ui` as `sys-mate-<suite>`; `ui` starts the app
  with `-fixtures`.
- `src/res/` holds the tab artwork and 6502 application icons generated from `tools/tab-art.jpeg` by
  `tools/generate_icon.py`. Only regeneration and `--check` need Pillow and NumPy.

## Rules

- **One state**: keep the application in the static `sm_app` (`app.c`, reached through `sm_app_state()`), and each
  backend's in its own static (`monitor`; `network` in `native_win_network.c`), reached only through `native.h`.
- **Replace a table whole**: move the old one out (`take_old_table` in `app.c`), build and bind the new, then free
  the old; `ui_bind` lays the view out again, and no control may hold a freed arena.
- **Hold a row by ID**, never pointer: use `sm_table_find` after refresh. `sm_expansion` keeps exceptions to the tree
  default; `sm_expansion_keep` trims IDs not present in the refreshed process or window tree.
- **Give scratch back**: take a mark on `scratch` (`agent_arena` in `agent.c`) and restore it before returning.
- **Copy what a question is about** into `sm_question` (`app.h`): a refresh frees the table it came from while the
  dialog is open.
- **Answer in words**: an action returns `NULL` or the literal message the user is told (`native.h`; `report` in
  `app.c` shows it), and a list that cannot be read says so in its empty text (`empty_text` in `views.c`).
- **Choose each command's agent tier** in `command_table_init` (`app.c`); one left unset is `UI_AGENT_TIER_READ`.
- **The UI thread owns sampling:** `SM_TIMER_SAMPLE` refreshes visible Processes unless a click or drag is under
  way. `system_*` tools use separate `sm_read_listing` tables without usage counters or ETW.
- **A run nobody sees leaves no trace**: read and save settings only where `sm_keeps_settings`, and show a tray icon,
  export or clean up only where the run is not `unseen`.
- **Windows ETW**: follow the consumer's start, stop and shared-state rules in [docs/design.md](docs/design.md).
- Follow dd's shared [memory, thread, view and test rules](../dd/README.md#the-documents).

## Boundaries

- **Always:** keep [docs/mcp.md](docs/mcp.md) in step with `agent.c` and `command_table_init`, and
  [docs/monitoring.md](docs/monitoring.md) with what each counter measures.
- **Ask first:** changing `include/dd.h` or `tests/dd_test.h`, which are dd's
  ([dd-h.md](../dd/docs/dd-h.md#changing-it)); the libdesktop pin in `cmake/dd-dependencies.json`; a tool's name,
  arguments or result fields; what `network_lock` guards.
- **Never:** edit `src/res/` by hand; change `draw` in `tools/generate_icon.py` and run it.
- **Never:** call the operating system outside the `native_*` files
  ([c.md](../dd/docs/c.md#the-operating-system-and-fenced-files)); declare the call in `native.h` and give every
  backend, one per platform and chosen in `CMakeLists.txt`, its version.
- **Never:** let an agent end the run; keep `file_exit` refused, since the end of the client's input ends a session
  ([libdesktop's mcp.md](../libdesktop/docs/mcp.md#what-a-session-may-do)).
- **Never:** free or reset what the consumer reads while it runs; go through `sm_process_sampling_stop`.
- **Never:** clean up, change a startup app or act on a process of the user's in a test: use fixtures, a temporary
  folder or a child process the test starts.
- **Never:** press the window finder with pointer input in a test (`pf_window_input`): it searches the real desktop
  and frames a window on it. Press it as an agent (`ui_window_input`, `UI_VIA_AGENT`), which it ignores, as
  `ui.pick_window` does, and call `sm_pick_window` for the rest.

## Before finishing

1. Build: `.\dd.ps1 build`. Warnings are errors.
2. Test what the change touches: its suite (`.\dd.ps1 test-debug -R sys-mate-monitoring`) or one case with the
   runner; then the full headless run, `.\dd.ps1 test`.
3. Sanitizers, which CI does not run: `.\dd.ps1 asan -L headless`. Then format: `.\dd.ps1 fmt`.
4. `sys_mate_agent` and `sys_mate_mcp` (where CMake finds Python 3.9 or later) run in the full test. After an icon
   change, `python tools\generate_icon.py --check`; after an ETW change, `monitoring.process_network_loopback` as
   administrator (it skips where Windows denies the trace).
5. Report the commands you ran, what failed, and the platforms you did not check.

## Documents

| Read | When |
| --- | --- |
| [docs/design.md](docs/design.md) | before changing the ETW consumer, lighting I/O, Cleanup or another background worker |
| [docs/monitoring.md](docs/monitoring.md) | before changing a counter, a rate, a tab's columns or a shortcut |
| [docs/mcp.md](docs/mcp.md) | before changing a tool, a command's tier or the `view` hook |
| [../libdesktop/docs/ui.md](../libdesktop/docs/ui.md) | before changing a view, a binding, a command or a menu |
| [../libdesktop/docs/platform.md](../libdesktop/docs/platform.md) | before changing the run, the window or a service |
| [../libdesktop/docs/mcp.md](../libdesktop/docs/mcp.md) | before changing agent mode: the session, tiers and tools |
| [../dd/docs/apps.md](../dd/docs/apps.md) | before changing how the views, commands and agent mode fit together |
| [../dd/docs/memory.md](../dd/docs/memory.md) | before allocating, or handing data to another thread |
| [../dd/docs/threads.md](../dd/docs/threads.md) | before touching the ETW thread or adding background work |
| [../dd/docs/testing.md](../dd/docs/testing.md) | before adding or changing a test |
| [../dd/docs/build.md](../dd/docs/build.md) | before changing CMake, the presets or a dependency |
