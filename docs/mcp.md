# SysMate MCP server

`sys-mate-64 -mcp` serves SysMate over the Model Context Protocol (MCP) on stdin
and stdout so an agent can inspect live CPU, memory, disk, network, GPU and
handle performance, query running processes and their loaded modules/DLLs, check
listening TCP/UDP ports, enumerate top-level desktop windows, read and set RGB
lighting and read the hardware/OS summary. All the system tools except
`system_lighting_set` are read-only and also work from the command line with
`-tool:<name>`. The shared protocol, switches, generic window
tools and Python client belong to
[libdesktop's docs/mcp.md](../../libdesktop/docs/mcp.md).

## Configuration

Register the release build as a stdio MCP server: `exe\sys-mate-64.exe` on Windows,
`build/linux-release/sys-mate-64` on Linux, `build/macos-release/sys-mate-64.app/Contents/MacOS/sys-mate-64` on macOS.
Read-only monitoring requires **no** extra `-mcp-allow` tiers; add `capture` only if you want screenshots of the
charts. A `snapshot` of Performance includes the GPU Temp chart in degrees Celsius, or `n/a` if unavailable.

**VS Code (`.vscode/mcp.json`):**

```json
{
  "servers": {
    "sys-mate": {
      "type": "stdio",
      "command": "C:\\path\\to\\sys-mate-64.exe",
      "args": ["-mcp", "-mcp-allow:capture"]
    }
  }
}
```

**GitHub Copilot CLI (`%USERPROFILE%\.copilot\mcp-config.json`), Claude Desktop or Cursor:**

```json
{
  "mcpServers": {
    "sys-mate": {
      "type": "stdio",
      "command": "C:\\path\\to\\sys-mate-64.exe",
      "args": ["-mcp", "-mcp-allow:capture"]
    }
  }
}
```

## Permission tiers

| Tier | Allows in SysMate |
|------|-------------------|
| (none) | `status`, `diagnostics`, `help`, `list_windows`, `snapshot`, `wait_until_idle`, `log_read`, `job_wait`, `job_cancel`, `system_performance`, `system_processes`, `system_network`, `system_windows`, `system_lighting`, `system_info` |
| `write` | `act`, `press`, `set_text`, `run_command` (Refresh, switching tabs, Focus Filter, Copy, Copy to Clipboard, Kill Process, and the commands in [the next table](#commands-that-need-write); on Windows alone `view_windows`, `view_lighting`, Close Window, `lighting_apply`, `lighting_sync_all` and `lighting_off`), `system_lighting_set`, `keys`, `type_text`, `resize_window`, `window_command` |
| `capture` | `screenshot` |
| `launch` | `help_author` (zacwalk.com), `help_support` (SysMate's GitHub issue tracker), `help_report_an_issue` (new issue form) and `row_show` (Show in Explorer, Finder or File Manager: a process's or module's file, or a window's process) and `process_search_online` (a web search for the process's name); all run through `run_command` or a press, so need `write` too |
| Refused | `file_exit` (left to a user watching `-mcp-ui:visible`; close stdin to end the session) |

`run_command` for `process_go_to_window` and `window_go_to_process` needs no tier of their own: those links between a
process, its windows and its connections only move the view, so a `write` session may follow them.

### Commands that need `write`

| Area | Commands |
|------|----------|
| Processes | `process_kill_tree`, `process_suspend`, `process_resume`, `process_priority_low`, `process_priority_below_normal`, `process_priority_normal`, `process_priority_above_normal`, `process_priority_high`, `process_copy_path`, `process_copy_command_line`; on Windows alone `process_efficiency` |
| Startup | `view_startup`, `startup_enable`, `startup_disable` |
| Cleanup | `view_cleanup`, `cleanup_tick`, `cleanup_run`, `cleanup_cancel` |
| Window and tray | `view_compact`, `window_restore`, `window_hide`, `options_tray`, `options_tray_cpu`, `options_tray_gpu_temperature`, `options_alert_gpu_heat`, `options_alert_disk_space` |
| Files | `file_export_list`, `file_save_snapshot` |

A session out of sight, which is the default, measures no cleanup places by itself, is refused `cleanup_run`, cannot
export or show a tray icon, and neither reads nor saves the user's settings. Use `-mcp-ui:visible` for those. Startup
and Cleanup have no tool of their own: run `view_startup` or `view_cleanup`, then `snapshot`.

## Application tools

| Tool | Tier | Window needed | Purpose |
|------|------|---------------|---------|
| `system_performance` | (none) | No | Current CPU %, memory bytes/load, disk activity %, system drive used/free/total, network bytes/s, GPU %, handle count and hardware info |
| `system_processes` | (none) | No | Running processes with optional `filter`, `sort` (`memory`, `name`, `pid`), `limit`, and optional `pid` to list loaded modules/DLLs |
| `system_network` | (none) | No | Active TCP/UDP sockets with protocol, local/remote address, state, PID and process name, filtered by `filter`, at most `limit` |
| `system_windows` | (none) | No | Visible top-level windows with title, class, PID, TID, handle, rect and styles (Windows alone; elsewhere `supported` is `false` and the list is empty) |
| `system_lighting` | (none) | No | Detected RGB devices, status, color and supported modes (Windows alone; elsewhere `supported` is `false` and the list is empty) |
| `system_lighting_set` | `write` | For LampArray | Updates mode, hex color (`#RRGGBB`), brightness, speed, direction, `random_color`, `sync_all` or telemetry `reactive_source` (`manual`, `cpu`, `gpu`) on supported RGB devices |
| `system_info` | (none) | No | The About tab's summary as labels and values: computer, OS, architecture, CPU, GPU, RAM, system drive and, on Windows and Linux, user and uptime |

`act`, `press` and `set_text` also return SysMate's `view` state: the active `tab`, structured `performance` readings on
the Performance tab, `devices` and `reactive_source` on Lighting, `summary` on About, and `filter`, `rows`, `selected`
and `items` on Processes, Network, Windows, Startup and Cleanup.
Processes, Network and Windows are trees: their `rows` and `items` count and list only the rows in view, leaving out those
under a closed row, and the text indents each row two spaces a level. Network groups connections by owner;
`system_network` returns a flat list of numeric endpoints without requesting DNS lookups. `system_windows` lists the top-level windows
alone, where the Windows tab also shows their child windows. The Windows tab's finder follows the system's pointer,
so an agent's press on it does nothing; `system_windows` lists the top-level windows in the tab.
On Windows, `system_processes` reports and sorts by the whole working set (`working_set_bytes`), where the Processes
tab shows the private working set. A process whose working set could not be read has `working_set_bytes` `null` and
`memory` `"n/a"`, and sorts after every process with a reading. When you pass `pid`, use a positive 32-bit unsigned
integer. The result includes `modules_available`; `false` means the modules could not be read, rather than a successful
empty list.

`system_processes`, `system_network` and `system_windows` return at most `limit` items, and fewer where more would not
fit in one answer's 256 KiB of structured content. `total` counts every match, `returned` the items listed, and
`truncated` is `true` where the list stopped short of `limit` for room; narrow `filter` or lower `limit` to see the rest.
With `pid`, `modules_returned` and `modules_truncated` say the same of `modules`.

Windows searches for LampArrays asynchronously; repeat `system_lighting` in the same session if the first call
doesn't list them yet. The USB devices are read in the background as well: until a device's state is read, its `status`
says `Reading device state...`, so repeat `system_lighting` for it. `system_lighting_set` is refused, with nothing
written, while a device it would change is being read for the first time. Listing devices does not acquire lighting control.
To change a LampArray, use a visible
session (`-mcp-ui:visible`) and let Windows grant the foreground window control. The first write may be pending:
`updated` counts completed writes, and the device's `status` says whether to check `system_lighting` again.
For LampArray and [RGB Fusion](monitoring.md#rgb-lighting), the returned color is a starting or last applied color,
not device readback. The brightness input of 0–8 scales to 0–100, and `static` and `off` are the supported modes.
When `sync_all` only succeeds on some devices, `updated` counts successful writes and `status` explains individual failures.
`system_lighting_set` checks every argument and every named device's new state before writing anything, so a call
rejected for a bad mode, color or device changes nothing. Where a named device then fails to take its state, the call
is an error, the other devices still take theirs, `failed` counts the failed writes and `reactive_source` is left as it
was.

## Example workflows

**Find what is listening on a port or using the most RAM:**

- Call `system_network` (`filter="LISTEN"`) to see every listening TCP port and its owning process/PID.
- Call `system_processes` (`sort="memory", limit=10`) to find top memory consumers, then call `system_processes` (`pid=<pid>`) to list a process's loaded modules.

**One-shot CLI queries without a session:**

```powershell
& .\exe\sys-mate-64.exe -tool:system_info 2>&1 | Out-Host
& .\exe\sys-mate-64.exe -tool:system_processes sort=memory limit=5 2>&1 | Out-Host
& .\exe\sys-mate-64.exe -tool:system_network filter=LISTEN 2>&1 | Out-Host
```

## Testing

```powershell
.\dd.ps1 test -L headless               # the C suites (sys-mate-model, sys-mate-monitoring, sys-mate-lighting,
                                        # sys-mate-cleanup, sys-mate-ui), dd-h, sys_mate_alloc_sites, sys_mate_agent and sys_mate_mcp
```

`sys_mate_agent` runs libdesktop's smoke test of the agent session, and `sys_mate_mcp`
([tests/test_mcp_session.py](../tests/test_mcp_session.py)) exercises the read-only system tools in an MCP session and
verifies standalone `-tool:` execution.
