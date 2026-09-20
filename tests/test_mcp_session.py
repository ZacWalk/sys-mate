#!/usr/bin/env python3
"""End-to-end headless MCP session test for SysMate: exercises system_performance, system_processes (including
modules for current PID), system_network, system_windows, system_info, and standalone -tool:system_info."""

import json
import os
import subprocess
import sys

sys.dont_write_bytecode = True


def main():
    if len(sys.argv) < 3:
        print("usage: test_mcp_session.py <libdesktop_tools_dir> <sys_mate_exe>", file=sys.stderr)
        return 2

    tools_dir, exe = sys.argv[1], sys.argv[2]
    sys.path.insert(0, tools_dir)
    from mcp_client import McpError, Session, ToolError  # noqa: E402

    failures = []

    def check(ok, what):
        print(("PASS  " if ok else "FAIL  ") + what, flush=True)
        if not ok:
            failures.append(what)

    try:
        # Read-only session (no write tier needed).
        with Session(exe, allow="capture", timeout=60) as session:
            info = session.server.get("serverInfo", {})
            check(info.get("name") == "SysMate", f"serverInfo names SysMate ({info.get('name')})")
            check("system_processes" in session.server.get("instructions", ""), "instructions describe SysMate tools")

            tools = set(session.tools())
            expected = {
                "system_performance",
                "system_processes",
                "system_network",
                "system_windows",
                "system_lighting",
                "system_info",
            }
            check(expected.issubset(tools), f"SysMate tools offered ({sorted(expected & tools)})")

            perf = session.call("system_performance", {}, check=True)["structuredContent"]
            check(perf.get("logical_cores", 0) > 0 and perf.get("memory_total_bytes", 0) > 0,
                  f"system_performance reports CPU cores ({perf.get('logical_cores')}) and memory")

            procs = session.call("system_processes", {"sort": "memory", "limit": 10}, check=True)["structuredContent"]
            check(procs.get("total", 0) > 0 and len(procs.get("processes", [])) > 0,
                  f"system_processes lists processes ({procs.get('total')})")

            my_pid = os.getpid()
            mine = session.call("system_processes", {"pid": my_pid}, check=True)["structuredContent"]
            check(len(mine.get("processes", [])) == 1 and isinstance(mine.get("modules"), list)
                  and mine.get("modules_available") is True,
                  f"system_processes(pid={my_pid}) inspects current process and modules ({len(mine.get('modules', []))})")

            for invalid_pid in (0, 1.5, 2**32):
                result = session.call("system_processes", {"pid": invalid_pid})
                check(result.get("isError") is True, f"system_processes rejects PID {invalid_pid}")

            if sys.platform == "win32":
                system = session.call("system_processes", {"pid": 4}, check=True)["structuredContent"]
                check(len(system.get("processes", [])) == 1 and system.get("modules") == []
                      and system.get("modules_available") is False,
                      "Windows System process modules are unavailable, not an empty successful listing")

            net = session.call("system_network", {"limit": 20}, check=True)["structuredContent"]
            check(isinstance(net.get("connections"), list), f"system_network returns connections ({net.get('total')})")

            for tool, key, limit in (("system_processes", "processes", 1000), ("system_network", "connections", 2000),
                                     ("system_windows", "windows", 1000)):
                full = session.call(tool, {"limit": limit}, check=True).get("structuredContent", {})
                listed = full.get(key)
                whole = isinstance(listed, list) and len(listed) == min(full.get("total", 0), limit)
                cut = isinstance(listed, list) and full.get("truncated") is True
                check(isinstance(listed, list) and full.get("returned") == len(listed) and (whole or cut),
                      f"{tool} at its largest limit keeps its structured content ({full.get('returned')} of "
                      f"{full.get('total')})")

            wins = session.call("system_windows", {"limit": 20}, check=True)["structuredContent"]
            check(isinstance(wins.get("windows"), list), f"system_windows returns windows ({wins.get('total')})")
            check(wins.get("supported") is (sys.platform == "win32"),
                  f"system_windows is supported on Windows alone (supported={wins.get('supported')})")

            lights = session.call("system_lighting", {}, check=True)["structuredContent"]
            check(isinstance(lights.get("devices"), list), f"system_lighting returns devices ({lights.get('total')})")
            check(lights.get("supported") is (sys.platform == "win32"),
                  f"system_lighting is supported on Windows alone (supported={lights.get('supported')})")

            si = session.call("system_info", {}, check=True)["structuredContent"]
            summary = si.get("summary", {})
            check(len(summary) >= 3, f"system_info returns summary ({len(summary)} fields)")
            check(all("\x00" not in str(v) for v in summary.values()),
                  "system_info summary values contain no NUL bytes")

            snap = session.call("snapshot", {}, check=True)["structuredContent"]
            nodes = snap.get("nodes", [])
            check(len(nodes) > 0 and any(n.get("role") == "chart" for n in nodes),
                  f"snapshot lists controls including charts on Performance tab ({len(nodes)})")

            code = session.close()
            check(code == 0, f"session closes cleanly (exit code {code})")

        # Session with write tier exercises act() and the application view hook.
        with Session(exe, allow="write", timeout=60) as session:
            session.call("wait_until_idle", {"timeout_ms": 10000}, check=True)
            acted = session.call("act", {"view": "main", "id": 1, "action": "select", "value": 3},
                                 check=True)["structuredContent"]
            check(acted.get("ok") and acted.get("view", {}).get("tab") == "Processes",
                  "act selects Processes tab and reports view state")
            acted = session.call("act", {"view": "main", "id": 1, "action": "select", "value": 2},
                                 check=True)["structuredContent"]
            check(acted.get("ok") and "performance" in acted.get("view", {}),
                  "act returns to Performance tab and view hook includes performance object")
            code = session.close()
            check(code == 0, f"write session closes cleanly (exit code {code})")

        # Standalone -tool: invocation without starting a window.
        run = subprocess.run([exe, "-tool:system_info"], capture_output=True, text=True, timeout=30)
        parsed = json.loads(run.stdout) if run.returncode == 0 and run.stdout.strip() else {}
        check(run.returncode == 0 and "summary" in parsed, f"-tool:system_info runs standalone (exit {run.returncode})")
    except (McpError, ToolError, ValueError, OSError, subprocess.SubprocessError) as e:
        check(False, f"SysMate MCP session ran: {e}")

    print(f"{len(failures)} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
