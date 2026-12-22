# Monitoring and controls

What each of SysMate's tabs shows, where each figure comes from on Windows, Linux and macOS, and the keys that drive
them. An agent's tools are in [mcp.md](mcp.md).

## Performance

SysMate samples the whole system's CPU, physical memory, disk, network, GPU and handles once a second, on the main
thread's timer, and keeps the last minute of each. A card's header gives its percentage to a whole number, or the
network's rate or the handle count, and its plot fills the card without axes. Network and handles have no fixed
maximum: their scales start at 1 MiB/s and 10,000, each rises to 1.2 times any reading above it, and neither falls.
The GPU chart measures the system's GPU, whichever way SysMate itself renders.

| Chart | Windows | Linux | macOS |
| --- | --- | --- | --- |
| CPU | PDH `\Processor(_Total)\% Processor Time` | `/proc/stat` | `host_statistics`' CPU load ticks |
| Memory | `GlobalMemoryStatusEx` | `MemTotal` and `MemAvailable` in `/proc/meminfo` | `host_statistics64`: free, inactive, speculative and purgeable pages are available |
| Disk | PDH `\PhysicalDisk(_Total)\% Disk Time` | the busiest disk's busy time, from `/proc/diskstats` | not measured: 0 |
| Network | PDH `\Network Interface(*)\Bytes Total/sec` | `/proc/net/dev`, less the loopback | `getifaddrs`, less the loopback |
| GPU | PDH `\GPU Engine(*)\Utilization Percentage`: each engine type's instances summed, the busiest type taken | `gpu_busy_percent` of the first card in `/sys/class/drm` that has it, which amdgpu provides; elsewhere `n/a` | not measured: `n/a` |
| Handles | PDH `\Process(_Total)\Handle Count` | open file descriptions, from `/proc/sys/fs/file-nr` | `kern.num_files` |

The disk card also gives the used, free and total space of the system drive, which is `/` on Linux and macOS.

## Processes

The Processes tab lists the processes with their memory, CPU, disk, GPU and network use. It refreshes once a second
while it is open, but not while a column is being resized or the list is pressed, dragged or scrolled by its bar,
since binding new rows would cancel the gesture. `n/a` means a counter is unavailable or SysMate may not read it. A
rate also needs two readings of the same process, so a new process shows `n/a` at first, and so does every process on
the tab's first refresh.

| Column | Windows | Linux | macOS |
| --- | --- | --- | --- |
| Memory | the private working set, from `GetProcessMemoryInfo` | the resident set, from `/proc/<pid>/stat` | the resident set, from `proc_pidinfo` |
| CPU | `GetProcessTimes` | `/proc/<pid>/stat` | `proc_pid_rusage` |
| Disk I/O | `GetProcessIoCounters` | `read_bytes` and `write_bytes` in `/proc/<pid>/io` | `proc_pid_rusage`'s disk bytes |
| GPU | the process's `pid_` instances of PDH `\GPU Engine(*)` | DRM engine time in `/proc/<pid>/fdinfo` | not measured |
| Network | an ETW trace of TCP and UDP | TCP sockets, through `sock_diag` | not measured |

CPU is a share of all the logical processors together, so one busy thread on eight logical processors shows 12.5%.
Disk I/O is bytes read and written a second; on Windows `GetProcessIoCounters` counts all of a process's I/O, not only
its disk's. GPU is the busiest engine's share, not the sum of the engines working at once.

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

**Show in Explorer**, **Show in Finder** or **Show in File Manager** reveals a process's or module's file; on Linux it
opens the containing folder. **Copy**, on each row's menu, puts the row on the clipboard, its cells separated by tabs.
**Kill Process** asks first, then checks the process's start time, so that a process that has since taken its id is
never ended: Windows calls `TerminateProcess`, and Linux and macOS send `SIGKILL`, Linux through a pidfd where the
kernel has them.

## Network connections

The Network tab lists the TCP and UDP endpoints and the process that owns each: on Windows from `GetExtendedTcpTable`
and `GetExtendedUdpTable`, on Linux from `/proc/net/tcp`, `tcp6`, `udp` and `udp6`, each matched to a process through
the sockets in its `/proc/<pid>/fd`, and on macOS from each process's socket descriptors. It is read when the tab is
chosen and on Refresh. If it cannot be read, the tab shows no rows and says **The connection list could not be read**.

## Desktop windows

The Windows tab is there on Windows alone, where it lists the visible top-level windows, each with its visible child
windows in a tree beneath it; it is read when the tab is chosen and on Refresh, and a window list that cannot be read shows
no rows and says **The window list could not be read**. The windows are closed at first, and
open and close as the processes do. Linux and macOS do not list other programs' windows: there the tab, its command
and its <kbd>Ctrl</kbd>+<kbd>4</kbd> are gone, and tab cycling passes over it. Selecting a window lists its title,
class, process and thread ids, handle, parent, owner, bounds, size and styles. **Show in Explorer** reveals the owning
process's file. **Close Window** asks first, then posts `WM_CLOSE` only if the handle names a top-level window of the
listed process and thread; a child window cannot be closed, since `WM_CLOSE` would destroy it inside its application.
`-fixtures` keeps the tab on every system, with a fixture window and its child, for the tests.

**Go to Window**, on a process's row menu and the Processes tab's bar, shows the Windows tab with the process's first
top-level window selected, or its first child window where it has no top-level one. **Go to Process**, on a window's,
shows the Processes tab with the window's process selected. Either takes its list afresh, clears the filter where it
hides the row, opens the rows above it and puts the list's cursor on it; where there is no row to go to, as for a
process with no visible window, it says so and leaves the tab as it was. Both are there only where the Windows tab is.

**The finder**, the target at the left of the Windows tab's bar, picks a window off the desktop as Spy++'s does.
Press it and drag: a frame marks the window under the pointer, the deepest child window there, disabled controls
included, and the bar gives its handle, class and title. Let go to select the window, as a link selects its row. The
finder passes over SysMate's own windows, and where the list does not have the window, as one that has since hidden
itself, it says so and keeps the selection. It follows the mouse, a pen or a finger alone: no key or agent starts it.

## Peripheral RGB lighting

The Lighting tab is there on Windows alone (and with `-fixtures` on every system for the tests), providing direct USB
HID RGB control for EVision V1 / Sonix keyboards (e.g. SPC Gear GK530 Tournament, `VID 0x0C45 PID 0x8508`,
`UsagePage 0xFF1C Usage 0x0092`, never touching the `MI_00` ISP bootloader) and Xenta 1D57 wireless mice (e.g. Rapture
Cobra Wireless, `VID 0x1D57 PID 0xFA61`, `UsagePage 0x000B`, read-modify-write preserving sleep and debounce timers).
Users can select a device, pick a quick palette swatch or custom HSV/hex color, choose an effect mode, adjust
brightness and speed, toggle random color or reverse direction, sync the style across all connected peripherals via
**Sync All**, or enable live CPU/GPU telemetry-reactive lighting (four load bands with ±3% hysteresis).

## Shortcuts

| Shortcut | Action |
| --- | --- |
| <kbd>Menu</kbd> or <kbd>Shift</kbd>+<kbd>F10</kbd> | Open the app menu |
| <kbd>F5</kbd> or <kbd>Ctrl</kbd>+<kbd>R</kbd> | Read the current tab again; Performance samples itself |
| <kbd>Ctrl</kbd>+<kbd>1</kbd> through <kbd>Ctrl</kbd>+<kbd>6</kbd> | Performance, Processes, Network, Windows (Windows alone), Lighting (Windows alone), About |
| <kbd>Ctrl</kbd>+<kbd>Tab</kbd> or <kbd>Ctrl</kbd>+<kbd>Page Down</kbd> | Next tab |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>Tab</kbd> or <kbd>Ctrl</kbd>+<kbd>Page Up</kbd> | Previous tab |
| <kbd>Ctrl</kbd>+<kbd>F</kbd> | Focus the current tab's filter, on Processes, Network and Windows |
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
  `sm_table_finish` links a tree table's rows to their parents, cutting any loop, and lists them depth first; the
  `sm_expansion` functions remember which rows are open.
- [src/views.c](../src/views.c): the cards' charts, `main_heard`'s timer and menu keys, `copy_focused_row`,
  `empty_text`, `sm_views_process_network_status`, the trees' `reveal_selected` and `toggled`, the links'
  `sm_views_reveal` and `sm_views_clear_filter`, and the finder's `finder_pointer` and `finder_track`.
- [src/native.h](../src/native.h): what each platform provides. [src/native_win.c](../src/native_win.c),
  [src/native_linux.c](../src/native_linux.c) and [src/native_macos.c](../src/native_macos.c) provide it, each with
  its `sm_monitor_sample`, `sm_terminate_process` and `sm_close_window`.
- [src/native_win_network.c](../src/native_win_network.c): the Windows network trace, its consumer thread and
  `sm_process_sampling_stop`. [AGENTS.md](../AGENTS.md#rules) says who owns what crosses that thread.
- [src/native_win_finder.c](../src/native_win_finder.c): the finder's search under the pointer and its frame,
  `sm_finder_track` and `sm_finder_stop`; the other backends say they cannot find windows.
- [src/native_win_lighting.c](../src/native_win_lighting.c): Windows USB HID RGB peripheral discovery and protocol I/O
  (EVision V1 keyboards and Xenta 1D57 wireless mice); platform-neutral codecs live in
  [src/native_common.c](../src/native_common.c) and non-Windows stubs in `native_linux.c` / `native_macos.c`.
