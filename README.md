# SysMate

[![Build](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml/badge.svg)](https://github.com/ZacWalk/sys-mate/actions/workflows/build.yml)

SysMate is a lightweight system monitor for Windows, Linux and macOS, written in C17 on
[libdesktop](../libdesktop/README.md). It shows live resource usage and what caused a spike,
running processes, network connections and desktop windows, manages startup apps, and clears temporary files and caches.

![SysMate on Windows with the 6502 artwork, chart ranges from 1 minute to 24 hours, and live CPU, memory, disk, network, GPU and GPU temperature charts](screenshot.png)

## Tabs

| Tab | What you can do |
|:---:|---|
| <img src="src/res/sys-mate.png" width="80" alt=""><br>**Performance** | Watch CPU, memory, disk, network, GPU load and GPU temperature over the last minute, 10 minutes, hour or 24 hours. Click a peak to see which processes were busiest. SysMate reads GPU temperature from existing drivers without installing drivers or hooks. Unavailable readings show `n/a`. |
| <img src="src/res/processes.png" width="80" alt=""><br>**Processes** | Follow the process tree and check memory, CPU, disk I/O, GPU and network usage. Select a process for its details and modules. Kill it or its whole tree, suspend it, change its priority or search for it online. |
| <img src="src/res/network.png" width="80" alt=""><br>**Network** | Browse IPv4 and IPv6 sockets by process, or only the listening ones, and go to the process that owns one. **Resolve names** is off by default. Turning it on uses reverse DNS and may send remote IP addresses to your DNS provider. |
| <img src="src/res/windows.png" width="80" alt=""><br>**Windows** | On Windows, inspect parent and child windows, view their properties or close a top-level window. Drag the finder onto a window to select it. Use **Go to Process** and **Go to Window** to switch between the two views. |
| <img src="src/res/lighting.png" width="80" alt=""><br>**Lighting** | On Windows, adjust color, brightness and effects on [supported lighting devices](docs/monitoring.md#rgb-lighting) and sync them across devices. |
| <img src="src/res/startup.png" width="80" alt=""><br>**Startup** | See the apps that start when you sign in, and turn them on or off. |
| <img src="src/res/cleanup.png" width="80" alt=""><br>**Cleanup** | See how much space [temporary files, caches, crash dumps and the Recycle Bin](docs/monitoring.md#cleanup) take, and clear the ones you tick. SysMate asks first, then deletes the files for good. |
| <img src="src/res/about.png" width="80" alt=""><br>**About** | Copy a summary of your computer, OS, CPU, GPU, RAM and system drive, plus user and uptime on Windows and Linux. **Support** opens [SysMate's issue tracker](https://github.com/ZacWalk/sys-mate/issues); **Report an Issue** opens a new issue form. |

Drag the artwork or the empty space above the tabs to move the window. The **...** button beside the window controls
opens the app menu. Click a column heading to sort, drag its right edge to resize, or right-click a row for its actions.

The app menu also has:

- **Compact View**: a small window with four charts that stays above the others.
- **Options**: a tray icon with the CPU usage or GPU temperature, and notifications when the GPU is hot or the disk is
  nearly full.
- **Export List** and **Save Snapshot**: the current list as CSV, or the state of the computer as text.

See [monitoring and controls](docs/monitoring.md) for shortcuts, details and platform-specific counters.

## Building

CMake uses a sibling `libdesktop` checkout when available. To use the revision pinned in
[cmake/dd-dependencies.json](cmake/dd-dependencies.json) instead, configure with `-DDD_SIBLINGS=OFF`.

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

Copyright (c) 2002+ [Zac Walker](https://zacwalk.com/)
