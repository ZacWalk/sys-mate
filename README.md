# SysMate

[![Build](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml/badge.svg)](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml)

A lightweight Windows system information utility: live performance charts,
processes, network connections, top-level windows and a system summary. It is
built on [libdesktop](https://github.com/ZacWalk/libdesktop), with its
monitoring in an explicit Win32 backend.

![SysMate screenshot](screenshot.png)

## Features

- **Performance** — real-time charts for CPU, memory, disk, network, GPU and
  handle counts, with a 60-sample scrolling history updated every second.
  Network and handle charts auto-scale against the peak seen, and throughput is
  reported in real units rather than a percentage of an arbitrary ceiling.
- **Processes** — name, PID and working-set memory via Toolhelp32, with the
  module list for the selected process. Show in Explorer or kill from the
  context menu.
- **Network** — active TCP and UDP connections over IPv4 and IPv6 via the IP
  Helper API, with protocol, addresses, state and owning process.
- **Windows** — visible top-level windows with title, class, PID and handle, plus
  a detail pane showing rect, size and styles.
- **About** — OS build, architecture, processor, GPU, RAM, system drive and
  uptime, copyable to the clipboard in one action.

Every list sorts by clicking a column header, filters as you type on the text of
any column, and is fully keyboard accessible. The UI is per-monitor DPI aware and
rescales when dragged between monitors.

<kbd>F5</kbd> refreshes, <kbd>Ctrl</kbd>+<kbd>F</kbd> focuses the filter box, and
<kbd>Ctrl</kbd>+<kbd>1</kbd>–<kbd>5</kbd> jump between tabs.

## Building

Requires Windows x64 and Visual Studio with the Desktop C++ workload. The
vendored [dd](https://github.com/ZacWalk/dd) runtime locates Visual Studio
and uses the CMake and Ninja that ship with it. libdesktop is fetched at its
pinned revision, or taken from a sibling `..\libdesktop` checkout when present.

```powershell
.\dd.ps1 build                  # both configurations
.\dd.ps1 test --label sys-mate  # build and run the headless suite
.\dd.ps1 test --label headless  # the same no-visible-UI gate, with console check counts
.\dd.ps1 launch                 # build Release, then start the app
```

Binaries land in `exe\` as `sys-mate-64.exe`, with a `d` suffix for Debug.

The labelled suite runs in both configurations and shows no window: table sort
order, the UI model's layout, filtering, selection and focus, a native
monitoring smoke check, UTF-8 typing and clipboard in a real `ui::edit`, and
the app itself driven offscreen (`--test-offscreen`, `--test-ui`) with its
production views. An unfiltered `.\dd.ps1 test` also opens the app's window.

Both labels print each harness's actual counts, including successful runs.
The app's offscreen modes also fail nonzero if a check fails or the script
does not finish. After building,
`ctest --preset debug -L headless -V --no-tests=error` reruns without rebuilding;
use `release` for Release.

### Icon

`python tools\generate_icon.py` regenerates `src\res\sys-mate.ico` in nine
desktop sizes and the PNG used by About, from the processor-and-activity vectors.
Add `--check` to verify without writing, or `--output tmp\icon-128.png --size 128`
to export another size. Python 3.9+'s standard library and the vendored
`tools\iconlib.py` are sufficient; no sibling checkout or graphics package is needed.

## Documentation

[AGENTS.md](AGENTS.md) — conventions for contributors and coding agents.

## License

MIT — see [LICENSE](LICENSE). The executable includes
[libdesktop](https://github.com/ZacWalk/libdesktop), which is licensed under the
Mozilla Public License 2.0: anyone distributing the executable must tell its
recipients where to get libdesktop's source code, including any changes made to
it. `tools/iconlib.py` is vendored from libdesktop under the same licence.

Copyright (c) 2002+ Zac Walker
