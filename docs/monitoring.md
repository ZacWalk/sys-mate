# Monitoring and controls

What each of SysMate's tabs shows, where each figure comes from on Windows, Linux and macOS, and the keys that drive
them. An agent's tools are in [mcp.md](mcp.md).

## Performance

SysMate samples each chart once a second on the main thread. **1 min**, **10 min**, **1 hour** and
**24 hours** choose how far back the charts go. The minute has a point for each second; the longer ranges have one for
each 5 seconds, 30 seconds or 10 minutes. Each point is the highest reading in its step, so a short spike still shows.
The history is held in memory: it fills while SysMate runs and is not kept between runs. The network scale starts at
1 MiB/s, rises to 1.2 times any reading above it and never falls. GPU load and temperature are independent of
each other and of how SysMate renders. GPU Temp shows the hottest reported GPU on a 0–150 °C scale, or `n/a`
when no driver reports a usable temperature.

| Chart | Windows | Linux | macOS |
| --- | --- | --- | --- |
| CPU | PDH `\Processor(_Total)\% Processor Time` | `/proc/stat` | `host_statistics`' CPU load ticks |
| Memory | `GlobalMemoryStatusEx` | `MemTotal` and `MemAvailable` in `/proc/meminfo` | `host_statistics64`: free, inactive, speculative and purgeable pages are available |
| Disk | PDH `\PhysicalDisk(_Total)\% Disk Time` | the busiest disk's busy time, from `/proc/diskstats` | not measured: 0 |
| Network | PDH `\Network Interface(*)\Bytes Total/sec`, less the loopback adapters | `/proc/net/dev`, less the loopback | the interface records of `sysctl` `NET_RT_IFLIST2`, with 64-bit byte counts, less the loopback |
| GPU | PDH `\GPU Engine(*)\Utilization Percentage`: each engine type's instances summed, the busiest type taken | `gpu_busy_percent` of the first card in `/sys/class/drm` that has it, which amdgpu provides; elsewhere `n/a` | not measured: `n/a` |
| GPU Temp | Windows display driver performance data (`KMTQAITYPE_ADAPTERPERFDATA`), in tenths of a degree Celsius | `device/hwmon/hwmon*/temp1_input` on DRM cards, in thousandths of a degree Celsius | not measured: `n/a` |

Point at a chart to read a point, or click to keep it. The line then gives its time, its reading and up to three
processes that used the most at that moment, and **Go to Process** shows the busiest. CPU, memory and disk always have
their processes. Network, GPU and GPU Temp have them only for moments when the Processes tab was open, since
measuring those for each process costs more; GPU Temp names the processes using the GPU most.

The CPU card has a bar for each logical processor. The disk card shows the read and write rates, the network card the
receive and send rates, and the GPU card its memory, where the system reports them.

The disk card also gives the used, free and total space of the system drive, which is `/` on Linux and macOS.

Every rate and share is taken over the time since its baseline, and only over an interval of at least a quarter second.
A reading sooner than that keeps the baseline, so a sample straight after start-up, or a refresh that comes fast, never
turns a moment's work into a spike or a clamp at 100%. A cumulative counter that moved back is a 32-bit wrap where it
was in the upper half of that range and is now in the lower half; otherwise it was reset, and counts nothing. macOS
reads each interface's 64-bit byte counts from the routing table, interface by interface, so its totals do not wrap at
4 GiB.

The agent's `handle_count` comes from PDH `\Process(_Total)\Handle Count` on Windows, `/proc/sys/fs/file-nr`
on Linux (open file descriptions) and `kern.num_files` on macOS.

## Processes

The Processes tab lists the processes with their memory, CPU, disk, GPU and network use. It refreshes once a second
while it is open, but not while a column is being resized or the list is pressed, dragged or scrolled by its bar,
since binding new rows would cancel the gesture. `n/a` means a counter is unavailable or SysMate may not read it. A
rate also needs two readings of the same process, so a new process shows `n/a` at first, and so does every process on
the tab's first refresh. A refresh less than a quarter second after the last keeps the rates its rows showed. If the
list cannot be read, or SysMate runs out of memory building it, the tab shows **The process list could not be read** or
**The list could not be shown** and no rows, never part of the list.

| Column | Windows | Linux | macOS |
| --- | --- | --- | --- |
| Memory | the private working set, from `GetProcessMemoryInfo` | the resident set, from `/proc/<pid>/stat` | the resident set, from `proc_pidinfo` |
| CPU | `GetProcessTimes` | `/proc/<pid>/stat` | `proc_pid_rusage` |
| Disk I/O | `GetProcessIoCounters` | `read_bytes` and `write_bytes` in `/proc/<pid>/io` | `proc_pid_rusage`'s disk bytes |
| GPU | the process's `pid_` instances of PDH `\GPU Engine(*)` | DRM engine time in `/proc/<pid>/fdinfo` | not measured |
| Network | an ETW trace of TCP and UDP | TCP sockets, through `sock_diag` | not measured |

CPU is a share of all the logical processors together, so one busy thread on eight logical processors shows 12.5%.
Disk I/O is bytes read and written a second; on Windows `GetProcessIoCounters` counts all of a process's I/O, not only
its disk's. GPU is the busiest engine's share, not the sum of the engines working at once. A size or rate column sorts
by its value, so 9 KB comes before 10 MB; values that are equal fall back to their text.

The list is a tree: each process sits under the process that started it, and a column's sort orders the roots and
each process's children among themselves. A process whose parent has exited is a root, and so is one whose parent's
id now belongs to a process started after it, since an exited process's id is given to the next. The processes
are open at first; a process closed by its chevron, or by <kbd>Left</kbd> or <kbd>-</kbd>, stays closed through
refreshes. A filter shows each process it matches with the processes above it, and opens them, and selecting a hidden
process opens the rows above it too.

On Windows, Memory is the private working set: the RAM that belongs to the process alone. Windows reports it on
Windows 10 or 11 22H2 with the September 2023 cumulative update; elsewhere the column shows `n/a`. Linux and macOS show
the resident set.

Network is bytes sent and received a second. On Windows, SysMate runs an ETW trace while the Processes tab is open: it
starts at the tab's first refresh, and stops when another tab is chosen or SysMate exits. The trace takes the kernel
network provider's TCP and UDP events; where Windows denies that provider, it takes the TCP/IP provider's, and matches
each TCP connection to its process. When Windows denies the trace, the tab says to run SysMate as administrator; a trace
that fails to start for another reason is tried again every ten seconds while the tab is open. Linux counts the TCP
sockets in SysMate's own network namespace that are open at both readings, and not UDP. SysMate reads no per-process
network counter on macOS.

Selecting a process lists its modules: on Windows its loaded modules, from a Toolhelp snapshot, and on Linux and macOS
the files mapped into its memory, from `/proc/<pid>/maps` and `proc_pidinfo`. **Modules unavailable** means SysMate
could not read the list; **Empty** means it read an empty list. On Linux, what SysMate may read in `/proc`
decides whose modules and sockets it sees.

Above the modules are the process's details: what started it, its user, signer, status, start time, priority, efficiency
mode, threads, handles, services, path and command line, as far as the system tells them. A process SysMate may not open
says **Protected, or no longer running**; running SysMate as administrator shows more. The user and the signer are
looked up in the background and can appear a moment later.

**Show in Explorer**, **Show in Finder** or **Show in File Manager** reveals a process's or module's file; on Linux it
opens the containing folder. Where the file cannot be revealed the tab says **The file could not be shown.**, and a
module with no path says **The module's path is unavailable.** **Copy**, on each row's menu, puts the row on the
clipboard, its cells separated by tabs.
**Kill Process** asks first, then checks the process's start time, so that a process that has since taken its id is
never ended: Windows calls `TerminateProcess`, and Linux and macOS send `SIGKILL`, Linux through a pidfd where the
kernel has them. The other actions on a process make the same check:

| Action | What it does |
| --- | --- |
| **Kill Process Tree** | Asks, then ends the process and everything it started, but never SysMate itself |
| **Suspend** and **Resume** | Stops the process where it is, and lets it go on |
| **Priority** | From **Low** to **High**. Linux and macOS usually let only an administrator raise it |
| **Efficiency Mode** | On Windows alone, lets the process use less power, at the cost of speed |

**Copy Path** and **Copy Command Line** put it on the clipboard, and **Search Online** opens a DuckDuckGo search for the
process's name in your browser.

## Network connections

The Network tab lists the TCP and UDP endpoints and the process that owns each: on Windows from `GetExtendedTcpTable`
and `GetExtendedUdpTable`, on Linux from `/proc/net/tcp`, `tcp6`, `udp` and `udp6`, each matched to a process through
the sockets in its `/proc/<pid>/fd`, and on macOS from each process's socket descriptors. It is read when the tab is
chosen and on Refresh. If it cannot be read, the tab shows no rows and says **The connection list could not be read**.

Connections are grouped by process name and PID. Groups start open and remember their state through Refresh.
Filter by process, PID, protocol, address, port, state or resolved name to show matching connections with their owners.

**Listening only** shows just the sockets waiting for a connection. **Go to Process** shows a connection's process in
the Processes tab.

**Resolve names** is off by default. It asks the system resolver for remote IPv4 and IPv6 names, which can send
those addresses to your DNS provider. Numeric addresses stay visible. The tab looks up at most 128 distinct peers
per listing, two at a time in the background. It skips sockets without a peer and reuses successful and failed
lookups for five minutes across refreshes. A blank Remote Name means no name is available yet or none was found.
Leaving Network or clearing the checkbox stops new lookups; requests already running can finish.

## Desktop windows

The Windows tab is there on Windows alone, where it lists the visible top-level windows, each with its visible child
windows in a tree beneath it; it is read when the tab is chosen and on Refresh, and a window list that cannot be read shows
no rows and says **The window list could not be read**. The windows are closed at first, and
open and close as the processes do. Linux and macOS do not list other programs' windows: there the tab, its command
and its <kbd>Ctrl</kbd>+<kbd>4</kbd> are gone, and tab cycling passes over it. Selecting a window lists its title,
class, process and thread ids, handle, parent, owner, bounds, size and styles. **Show in Explorer** reveals the owning
process's file, or says **The owning process's file could not be shown.** **Close Window** asks first, then posts
`WM_CLOSE` only if the handle names a top-level window of the listed process and thread; a child window cannot be
closed, since `WM_CLOSE` would destroy it inside its application.
`-fixtures` keeps the tab on every system, with a fixture window and its child, for the tests.

**Go to Window**, on a process's row menu and the Processes tab's bar, shows the Windows tab with the process's first
top-level window selected, or its first child window where it has no top-level one. **Go to Process**, on a window's,
shows the Processes tab with the window's process selected. Either takes its list afresh, clears the filter where it
hides the row, opens the rows above it and puts the list's cursor on it; where there is no row to go to, as for a
process with no visible window, it says so and leaves the tab as it was. **Go to Window** is there only where the
Windows tab is.

**The finder**, the target at the left of the Windows tab's bar, picks a window off the desktop as Spy++'s does.
Press it and drag: a frame marks the window under the pointer, the deepest child window there, disabled controls
included, and the bar gives its handle, class and title. Let go to select the window, as a link selects its row. The
finder passes over SysMate's own windows, and where the list does not have the window, as one that has since hidden
itself, it says so and keeps the selection. It follows the mouse, a pen or a finger alone: no key or agent starts it.

## RGB lighting

The Windows Lighting tab supports HID LampArray devices through Windows Dynamic Lighting, plus direct USB HID for
compatible EVision V1 / Sonix keyboards (e.g. SPC Gear GK530 Tournament), Xenta 1D57 mice (e.g. Rapture Cobra
Wireless), and Gigabyte RGB Fusion 2.0 motherboards with supported ITE USB controllers. SysMate ships no RGB driver
or vendor SDK. Some devices, including some Logitech models, need their manufacturer's driver to expose a LampArray.

Selecting a device, rescanning, or picking a palette color leaves its lights unchanged. **Rescan** refreshes the
device list and reads each device's state again. **Apply to Device** sends the previewed settings to the selected device; **Apply to All** uses them
across compatible devices. To turn the lights off, choose **Off** in **Effect Mode** and apply it, or use
**Turn Off** in the device's context menu. Effects from other devices fall back to solid color on LampArray and
RGB Fusion devices.
Speed, random color and direction appear only where supported. CPU/GPU telemetry sync is a separate opt-in mode
that changes lights automatically using four load bands with ±3% hysteresis.

Windows controls when SysMate can write to a LampArray. Use **Settings > Personalization > Dynamic Lighting** on
Windows 11 to enable it, and keep SysMate in the foreground for control. SysMate only requests control when you
apply a change or enable telemetry sync. It shows the last color it applied, not the color set by another app;
before an apply, the picker shows a starting color.

The USB keyboards, mice and RGB Fusion boards are read and written on one background thread, a request at a time, so
the window never waits on them. A device's status shows **Reading device state...** while its state is read and
**Applying lighting...** while a change is sent; then it says what happened. A failed read or change names its reason
there, and the status line counts the devices that could not take a change. A device takes no change until its state has
been read once, and the preview then shows that state. A result that a newer request for the same
device has overtaken is dropped. Where a device cannot be opened, it is unavailable and says why; a later refresh tries it
again, two seconds or more after the last try.

**Motherboard and case lights.** SysMate detects the USB lighting controller, not the motherboard's model name.
Supported [RGB Fusion 2.0](https://github.com/liquidctl/liquidctl/blob/main/docs/gigabyte-rgb-fusion2-guide.md)
controllers are ITE `048D:5702` and `048D:8297` with the matching lighting interface. The motherboard appears
as one device with solid color, brightness and off. Case lights connected to its RGB/ARGB headers or a hub in
motherboard-sync mode can follow the board. SysMate does not save to controller firmware or read back its color,
and does not control individual headers, separate controllers such as an NZXT USB hub, or RGB RAM through this
backend. A separate device can still be controlled if it exposes a compatible LampArray.

## Startup apps

The Startup tab lists the apps registered to start when you sign in. **Enable** and **Disable** turn an entry on or off
without deleting it. Services and scheduled tasks are not listed.

| System | Entries come from | Where an entry is turned off |
| --- | --- | --- |
| Windows | the `Run` registry keys and the Startup folders, yours and every user's | the `StartupApproved` keys, as Task Manager does |
| Linux | XDG autostart `.desktop` files: yours and `/etc/xdg/autostart` | your own copy of the file |
| macOS | your LaunchAgents and the computer's | `launchctl disable` |

On Windows, changing an entry that starts for every user needs administrator rights.

## Cleanup

The Cleanup tab measures the places below when it is first shown, and again on Refresh. Tick the ones to clear and
choose **Clean Up**: SysMate names them and their size, and asks before it deletes anything. The files are deleted for
good, not moved to the Recycle Bin. Measuring and deleting run in the background, and **Cancel** stops them.

| Place | Systems | Ticked at first | Files kept |
| --- | --- | --- | --- |
| Your temporary files | Windows | Yes | from the last day |
| Windows temporary files; clearing them all needs administrator rights | Windows | Yes | from the last day |
| Thumbnails, and icons on Windows | Windows, Linux | Yes | from the last hour |
| Graphics shader caches | Windows, Linux | Yes | from the last hour |
| App logs | macOS | Yes | from the last week |
| Crash dumps and reports | Windows | No | from the last hour |
| Web browser caches: Chrome, Edge and Firefox, with Brave on Windows and macOS, Safari on macOS and Chromium on Linux | All | No | from the last hour; sign-ins, history and cookies are never touched |
| Desktop app caches: Discord, Slack and Visual Studio Code | Windows | No | from the last hour |
| Developer package caches: npm, pip, Yarn, Go and Cargo, with NuGet on Windows and Homebrew on macOS | All | No | from the last hour |
| Recycle Bin or Trash | All | No | none |

A file in use is skipped, so close a browser or an app first to clear more of its cache. Links are never followed, and
only the Trash's are deleted. The place's own folder stays. A place that turns out to be a drive's root, or to hold one
of your own folders, is refused, and so is a `TEMP` with no folder called `Temp` or `Tmp` in its path.

## Compact view

**Compact View** takes the main window's place with a small one that stays above other windows and charts the last
minute of CPU, memory, GPU and network. Close it to get the main window back. Some Wayland desktops do not keep it on
top.

## Tray icon and notifications

**Options** in the app menu has these. All are off at first, and all need a system tray.

- **Show Tray Icon** draws the CPU usage or the GPU temperature as a number, amber from 75 and red from 90% or 85 °C.
  **Hide to Tray** then hides the window. Closing the window still exits SysMate.
- **Notify When GPU Is Hot** tells you when the GPU has been at 85 °C or more for 30 seconds, and again only after it
  has cooled to 80 °C.
- **Notify When Disk Is Nearly Full** tells you when the system drive has 10 GB or less free, and again only after it
  has had more than 11 GB.

The notifications come from the icon: turning one on shows the icon, and turning the icon off turns both off. SysMate
has to be running, and does not start itself.

## Export

**Export List** saves the current tab's list as CSV: the rows in view, in their order. Filtered rows and those under a
closed row are left out. A cell that a spreadsheet would run as a formula gets a `'` in front.

**Save Snapshot** saves a text file with the current readings, startup apps, processes and connections. GPU and network
use by process are in it only when it is saved from the Processes tab, where they are measured. It leaves out processes'
command lines and window titles, but still names your apps and the addresses you are connected to, so read it before you
share it.

## What SysMate remembers

SysMate keeps the last tab and chart range, **Listening only**, the options, where its windows were, each list's sort
and column widths, and the lighting you last applied. That lighting is only offered in the picker: a device changes when
you choose **Apply**, or when telemetry sync, which resumes if it was on, changes it. A `-test` or `-fixtures` run, and
an agent's session out of sight, neither read nor save any of this.

## Shortcuts

| Shortcut | Action |
| --- | --- |
| <kbd>Menu</kbd> or <kbd>Shift</kbd>+<kbd>F10</kbd> | Open the app menu |
| <kbd>F5</kbd> or <kbd>Ctrl</kbd>+<kbd>R</kbd> | Read the current tab again; Performance samples itself |
| <kbd>Ctrl</kbd>+<kbd>1</kbd> through <kbd>Ctrl</kbd>+<kbd>8</kbd> | Performance, Processes, Network, Windows (Windows alone), Lighting (Windows alone), Startup, Cleanup, About |
| <kbd>Ctrl</kbd>+<kbd>M</kbd> | Open or close the compact view |
| <kbd>Ctrl</kbd>+<kbd>Tab</kbd> or <kbd>Ctrl</kbd>+<kbd>Page Down</kbd> | Next tab |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>Tab</kbd> or <kbd>Ctrl</kbd>+<kbd>Page Up</kbd> | Previous tab |
| <kbd>Ctrl</kbd>+<kbd>F</kbd> | Focus the current tab's filter, on Processes, Network, Windows and Startup |
| <kbd>Right</kbd>, <kbd>Left</kbd>, <kbd>+</kbd> and <kbd>-</kbd> | Open or close the selected process or window, or move to its first child or its parent |
| <kbd>Ctrl</kbd>+<kbd>C</kbd> or <kbd>Ctrl</kbd>+<kbd>Insert</kbd> | Copy the focused list's selected row |

## Where this lives

- [src/app.c](../src/app.c): `sm_take_sample` takes each second's sample, keeps the history and refreshes the
  Processes tab; `sm_chart_value` and `sm_chart_detail` word the cards; `refresh_processes`, `sm_refresh_modules`,
  `sm_refresh_network` and `sm_refresh_windows` read the lists; `show_tab` stops the Windows network trace when the
  Processes tab is left, and `go_to` when a link to it finds no process; `go_to` and `link_target` follow Go to Window
  and Go to Process, and `sm_pick_window` the finder; `command_table_init` holds the commands and their keys;
  `ask_kill`, `ask_close` and `sm_answered` ask and act; `sm_tree_of` and `open_above_matches` keep the trees' open
  rows.
- [src/model.c](../src/model.c): `sm_process_rates` makes the per-process rates from two readings;
  `sm_counter_delta` and `sm_counter_rate` make every counter's rate; `sm_cell_number` and `sm_compare_cells` order the
  cells; `sm_table_finish` links a tree table's rows to their parents, cutting any loop, and lists them depth first, or
  fails the table where the arena refuses it; the `sm_expansion` functions remember which rows are open.
- [src/views.c](../src/views.c): the cards' charts, `main_heard`'s timer and menu keys, `copy_focused_row`,
  `empty_text`, `sm_views_process_network_status`, the trees' `reveal_selected` and `toggled`, the links'
  `sm_views_reveal` and `sm_views_clear_filter`, and the finder's `finder_pointer` and `finder_track`.
- [src/settings.c](../src/settings.c), [src/tray.c](../src/tray.c), [src/compact.c](../src/compact.c) and
  [src/export.c](../src/export.c): what is remembered, the tray icon and its notifications, the compact view, and the
  CSV and snapshot.
- [src/native_cleanup.c](../src/native_cleanup.c): each system's places to clean up, their measuring and deleting.
  [src/native_win_startup.c](../src/native_win_startup.c), [src/native_linux_startup.c](../src/native_linux_startup.c)
  and [src/native_macos_startup.c](../src/native_macos_startup.c) read and change the startup apps, and
  [src/native_win_process.c](../src/native_win_process.c) gives a process's details and acts on it on Windows.
- [src/native.h](../src/native.h): what each platform provides. [src/native_win.c](../src/native_win.c),
  [src/native_linux.c](../src/native_linux.c) and [src/native_macos.c](../src/native_macos.c) provide it, each with
  its `sm_monitor_sample`, `sm_terminate_process` and `sm_close_window`.
- [src/native_win_network.c](../src/native_win_network.c): the Windows network trace, its consumer thread and
  `sm_process_sampling_stop`. [AGENTS.md](../AGENTS.md#rules) says who owns what crosses that thread.
- [src/native_win_finder.c](../src/native_win_finder.c): the finder's search under the pointer and its frame,
  `sm_finder_track` and `sm_finder_stop`; the other backends say they cannot find windows.
- [src/native_win_lighting.c](../src/native_win_lighting.c): Windows HID discovery, the background strand that does each
  read and change, and the requests' currency that drops an overtaken result. The platform-neutral codecs are in
  [src/native_common.c](../src/native_common.c), and `native_linux.c` and `native_macos.c` have stubs.
- [src/native_win_lamparray.c](../src/native_win_lamparray.c): asynchronous Windows LampArray connections and color.
