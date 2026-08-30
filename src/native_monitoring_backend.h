#pragma once

// What each system's backend - native_monitoring.cpp on Windows, native_monitoring_linux.cpp on Linux - gives the
// platform-neutral half of native_monitoring.h in native_monitoring_common.cpp, and what that half gives back.

#include "native_monitoring.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sysmate::native
{
	// A system's counters, which performance_monitor forwards to.
	struct performance_sampler
	{
		virtual ~performance_sampler() = default;
		virtual bool initialize() = 0;
		virtual performance_sample sample() = 0;

		hardware_info hardware;
	};

	[[nodiscard]] std::unique_ptr<performance_sampler> make_performance_sampler();

	// The order snapshot_processes answers in: by name, ignoring ASCII case, then by PID.
	void sort_processes(std::vector<process_info>& processes);

	// collect_system_summary's rows for the system drive, worded alike on every system.
	void add_disk_rows(std::vector<std::pair<std::string, std::string>>& rows, const hardware_info& hardware);
}
