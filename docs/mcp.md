# SysMate MCP server

`sys-mate-64 -mcp` serves SysMate over the Model Context Protocol (MCP) on stdin
and stdout so an agent can inspect live CPU, memory, disk, network, GPU and
handle performance, query running processes and their loaded modules/DLLs, check
listening TCP/UDP ports, enumerate top-level desktop windows and read the
hardware/OS summary. All five system tools are read-only and also work from the
command line with `-tool:<name>`. The shared protocol, switches, generic window
tools and Python client belong to
[libdesktop's docs/mcp.md](https://github.com/ZacWalk/libdesktop/blob/main/docs/mcp.md).

## Configuration

Register `sys-mate-64.exe` (or `./build/linux-release/sys-mate-64` on
Linux/macOS) as a stdio MCP server. Read-only monitoring requires **no** extra
`-mcp-allow` tiers; add `capture` only if you want screenshots of the charts.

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
| (none) | `status`, `help`, `ui_state`, `ui_controls`, `command_list`, `command_run` (Refresh, switching tabs, Focus Filter), `system_performance`, `system_processes`, `system_network`, `system_windows`, `system_info`, `diagnostics`, `log_read` |
| `write` | `ui_act`, `ui_input` (needed to press Kill Process, Close Window or Copy to Clipboard buttons) |
| `capture` | `screenshot` |
| `launch` | `help_report_an_issue` (opening the issue URL in the browser) |
| Refused | `file_exit` (left to a user watching `-mcp-ui:visible`; close stdin to end the session) |

## Application tools

| Tool | Tier | Window needed | Purpose |
|------|------|---------------|---------|
| `system_performance` | `read` | No | Current CPU %, memory bytes/load, disk free/total, network bytes/s, GPU %, handle count and hardware info |
| `system_processes` | `read` | No | Running processes with optional `filter`, `sort` (`memory`, `name`, `pid`), `limit`, and optional `pid` to list loaded modules/DLLs |
| `system_network` | `read` | No | Active TCP/UDP sockets with protocol, local/remote address, state, PID and process name, filtered by `filter` |
| `system_windows` | `read` | No | Visible top-level windows with title, class, PID, TID, handle, rect and styles (Windows) |
| `system_info` | `read` | No | OS build, architecture, CPU, GPU, RAM, system drive and uptime |

`ui_state` reports the active `tab`, structured `performance` readings on the
Performance tab, `summary` on About, and `filter`, `rows`, `selected` and
`items` on Processes, Network and Windows.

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
.\dd.ps1 test -L headless               # runs unit, offscreen, ui, sys_mate_agent and sys_mate_mcp
```

`sys_mate_agent` runs libdesktop's smoke test and `sys_mate_mcp`
([tests/test_mcp_session.py](../tests/test_mcp_session.py)) exercises all five
system tools in an MCP session and verifies standalone `-tool:` execution.
