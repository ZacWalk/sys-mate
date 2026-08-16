#include "native_monitoring.h"

#include <cstdio>

int main()
{
	int failures = 0;
	int checks = 0;
	const auto check = [&](const bool condition, const char* text)
	{
		++checks;
		if (!condition)
		{
			++failures;
			std::printf("FAIL: %s\n", text);
		}
	};

	sysmate::native::performance_monitor monitor;
	monitor.initialize();
	check(monitor.hardware().logical_cores > 0, "hardware reports logical cores");
	(void)monitor.sample();

	const auto processes = sysmate::native::snapshot_processes();
	check(!processes.empty(), "process snapshot is available");
	for (const auto& process : processes)
	{
		check(process.pid != 0, "process identities exclude the idle pseudo-process");
		if (process.pid != 0) break;
	}

	const auto windows = sysmate::native::snapshot_windows();
	if (!windows.empty())
	{
		check(windows.front().window_id != 0, "window identities are nonzero");
		check(windows.front().pid != 0, "window owners are reported");
	}

	std::printf("monitoring: %d checks, %d failed (%zu processes, %zu windows)\n", checks, failures, processes.size(),
	            windows.size());
	return failures == 0 ? 0 : 1;
}
