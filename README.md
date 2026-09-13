# SysMate

[![Build](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml/badge.svg)](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml)

A lightweight system information utility for Windows, Linux and macOS: live
performance charts, processes, network connections, top-level windows and a
system summary, on [libdesktop](https://github.com/ZacWalk/libdesktop), with
its monitoring in a backend for each system: Win32 on Windows, `/proc`, `/sys`
and the C library on Linux, and `sysctl`, Mach host statistics, IOKit,
`libproc`, `getifaddrs` and CoreGraphics on macOS.

![SysMate's Performance tab: CPU, memory, disk, network, GPU and handle charts after a minute of sampling](screenshot.png)

## Features

- **Performance** — CPU, memory, disk, network, GPU and handle charts with a
  minute of history, sampled every second. Network and handles scale to the peak
  seen, and throughput is in real units, not a percentage.
- **Processes** — name, PID and working set (Toolhelp32), and the selected
  process's modules; Show in Explorer and Kill Process.
- **Network** — TCP and UDP connections over IPv4 and IPv6 (IP Helper), with
  protocol, addresses, state and owning process.
- **Windows** — visible top-level windows with title, class, PID and handle, and
  the selected one's rectangle, size and styles; Show in Explorer and Close Window.
- **About** — OS build, architecture, processor, GPU, RAM, system drive and
  uptime, copied to the clipboard in one action.

Every list sorts by its column headers, filters as you type on the text of any
column, offers Copy first in its context menu, and works from the keyboard:
<kbd>F5</kbd> refreshes, <kbd>Ctrl</kbd>+<kbd>F</kbd> goes to the filter and
<kbd>Ctrl</kbd>+<kbd>1</kbd>–<kbd>5</kbd> to a tab. The UI is per-monitor DPI
aware.

On Linux the same tabs show what the kernel reports cheaply: CPU from
`/proc/stat`, memory from `/proc/meminfo`, the busiest disk from
`/proc/diskstats`, network from `/proc/net/dev`, and open file descriptions
(`/proc/sys/fs/file-nr`) as handles; GPU load only where the driver reports it
(amdgpu), and the GPU's driver and PCI id for its name. Processes come from
`/proc`, a process's modules are the files mapped into it, and connections from
`/proc/net` - modules, and a connection's process, only for this user's
processes. Show in Explorer is Show in File Manager, which opens the folder with
nothing selected; Kill Process sends SIGKILL. The system drive is `/`, and About
reads `/etc/os-release` and `uname`. Wayland keeps each client's windows to
itself, so the Windows tab says it cannot list them and offers no actions.

`sys-mate-64 -mcp` serves SysMate over MCP ([docs/mcp.md](docs/mcp.md) and
[libdesktop's docs/mcp.md](https://github.com/ZacWalk/libdesktop/blob/main/docs/mcp.md))
with read-only tools for performance, processes/modules, network sockets,
windows and system summary (usable in a session or standalone via `-tool:`).

## Building

### Windows

Visual Studio with the Desktop C++ workload; `dd.ps1` finds it and the CMake and Ninja it ships.
libdesktop builds at the revision pinned in `cmake\dd-dependencies.json`, or from
a sibling `..\libdesktop` checkout.

```powershell
.\dd.ps1 build             # both configurations
.\dd.ps1 test -L sys-mate  # the headless suite (-L headless: the same)
.\dd.ps1 run               # build Release, then wait for the app to exit
```

Binaries land in `exe\` as `sys-mate-64.exe`, with a `d` suffix for Debug. The
suite runs in both configurations, shows no window and prints each harness's
counts: table sorting, the UI model's layout, filtering, selection and focus, a
monitoring smoke check, UTF-8 typing and the clipboard in a real `ui::edit`, the
app itself driven offscreen (`--test-offscreen`, `--test-ui`, which fail nonzero
on a failed check or an unfinished script), `sys_mate_agent`, libdesktop's
smoke test of the agent session, and `sys_mate_mcp`, SysMate's own tools in a
session and through `-tool:`.
`ctest --preset debug -L headless -V --no-tests=error` reruns it without
building (`release` for Release).

### Linux and macOS

Linux (x64, GCC 13+, CMake 3.21+, Ninja and libdesktop's Linux dependencies —
[its platform documentation](https://github.com/ZacWalk/libdesktop/blob/main/docs/platform.md#using-it))
and macOS (Xcode Command Line Tools, CMake and Ninja) build with `./dd` or
CMake's presets (`linux-debug`, `linux-release`, `macos-debug`, `macos-release`):

```sh
cmake --preset linux-debug                  # or linux-release / macos-debug / macos-release
cmake --build --preset linux-debug
ctest --preset linux-debug -L sys-mate      # the same suite, offscreen
./build/linux-debug/sys-mate-64d            # sys-mate-64 in Release
```

The executable stays in the build tree. The offscreen and agent tests run on
SDL's offscreen video driver, with settings folders of their own. Under WSL,
build from the Linux file system: configure with `-B ~/.cache/sys-mate/linux-debug`,
then use `cmake --build` and `ctest --test-dir` on that directory. X11 shows
`src/res/app-icon.bmp` as the window's icon; Wayland takes it from a desktop
launcher, which SysMate does not install.

### Icon

`python tools\generate_icon.py` regenerates `src\res\sys-mate.ico` (nine sizes),
the PNG About shows, `src\res\app-icon.icns` (macOS), and
`src\res\app-icon.bmp`, Linux's window icon; `--check` verifies without writing,
and `--output tmp\icon-128.png --size 128` exports another size. It needs only
Python 3.9+ and the vendored `tools\iconlib.py`.

## Documentation

- [docs/mcp.md](docs/mcp.md) — registering and driving SysMate as an MCP server.
- [AGENTS.md](AGENTS.md) — conventions for contributors and coding agents.

## License

MIT — see [LICENSE](LICENSE). The executable includes
[libdesktop](https://github.com/ZacWalk/libdesktop), which is licensed under the
Mozilla Public License 2.0: anyone distributing the executable must tell its
recipients where to get libdesktop's source code, including any changes made to
it. `tools/iconlib.py` is vendored from libdesktop under the same licence.

Copyright (c) 2002+ Zac Walker
