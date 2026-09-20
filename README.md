# SysMate

[![Build](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml/badge.svg)](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml)

SysMate is a lightweight system monitor for Windows, Linux and macOS, written in C17 on
[libdesktop](../libdesktop/README.md). It shows live resource usage, running processes and their modules, network
connections, desktop windows and system information.

![SysMate on Windows showing six live charts on the Performance tab](screenshot.png)

## Tabs

- **Performance**: one minute of CPU, memory, disk, network, GPU and handle history, sampled every second.
- **Processes**: memory and live CPU, disk I/O, GPU and network usage, each process under the one that started it.
  Select a process to see its modules.
- **Network**: TCP and UDP sockets over IPv4 and IPv6, with addresses, state and owning process where available.
- **Windows**: on Windows alone, the visible top-level windows with their child windows beneath them, their
  properties, and closing a top-level one. Drag the finder onto any window to select it. **Go to Window** and
  **Go to Process** move between a process and its windows.
- **Lighting**: on Windows alone, native USB HID RGB lighting control for compatible keyboards (EVision V1 / Sonix,
  including SPC Gear GK530 Tournament) and wireless mice (Xenta 1D57, including Rapture Cobra Wireless), with quick-pick
  palette, full color picker, effect/brightness/speed controls, cross-device **Sync All**, and optional CPU/GPU load
  telemetry sync.
- **About**: the computer, OS, CPU, GPU, RAM and system drive, and on Windows and Linux the user and uptime, with a
  copyable system summary.

Click a column heading to sort, drag its right edge to resize, or right-click a row for its actions. The **...** button
opens the app menu. See [monitoring and controls](docs/monitoring.md) for shortcuts and platform-specific counters.

## Building

**Release status:** this source needs a `libdesktop` checkout beside `sys-mate` that holds libdesktop's C API, which
CMake builds in place of the pin (`DD_SIBLINGS`, on by default). The pin in
[cmake/dd-dependencies.json](cmake/dd-dependencies.json), `b5d080a`, names a libdesktop revision without that API, so
CI and a clone without the sibling cannot build this source until a revision with it is published and pinned. Check
a new pin from a fresh build directory with `-DDD_SIBLINGS=OFF`.

### Windows

Visual Studio with the "Desktop development with C++" workload. `dd.ps1` finds it and the CMake and Ninja it ships.

```powershell
.\dd.ps1 build                # build Debug and Release
.\dd.ps1 test -L headless      # the suite, in both configurations
.\dd.ps1 run                  # build Release and launch
```

Binaries land in `exe\` as `sys-mate-64.exe`, with a `d` suffix for Debug.

### Linux and macOS

Linux (x64, GCC 13 or later, CMake 3.21 or later, Ninja) and macOS (Xcode Command Line Tools, CMake and Ninja) build
with `./dd` or CMake presets:

```sh
./dd build                    # build Debug and Release
./dd test -L headless          # the suite, offscreen
./dd run                      # build Release and launch
```

The executable stays in the build tree. Under WSL, build from the Linux file system.

SysMate renders on the CPU by default. Add `-gpu` to `run` or to the executable to prefer hardware rendering.

## Documentation

- [MCP and command line](docs/mcp.md): use `-mcp` for a session or `-tool:<name>` for a one-shot read-only query.
- [Developer guide](AGENTS.md): source layout, headless tests and sanitizer builds.

## License

MIT; see [LICENSE](LICENSE). The executable includes [libdesktop](https://github.com/ZacWalk/libdesktop), which is
licensed under the Mozilla Public License 2.0: anyone distributing the executable must tell its recipients where to get
libdesktop's source code, including any changes made to it. `tools/iconlib.py` is vendored from libdesktop under the
same licence.

Copyright (c) 2002+ Zac Walker
