// The platform-neutral half of native_monitoring.h, which both systems' backends share.

#include "byte_format.h"
#include "native_monitoring_backend.h"

#include <algorithm>
#include <format>
#include <string_view>

namespace sysmate::native
{
	namespace
	{
		int folded_compare(const std::string_view left, const std::string_view right)
		{
			const auto fold = [](const unsigned char c) -> unsigned char
			{
				return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
			};
			const auto count = std::min(left.size(), right.size());
			for (size_t i = 0; i < count; ++i)
			{
				const auto l = fold(static_cast<unsigned char>(left[i]));
				const auto r = fold(static_cast<unsigned char>(right[i]));
				if (l < r) return -1;
				if (l > r) return 1;
			}
			return left.size() < right.size() ? -1 : left.size() > right.size() ? 1 : 0;
		}
	}

	performance_monitor::performance_monitor() : _sampler(make_performance_sampler())
	{
	}

	performance_monitor::~performance_monitor() = default;
	performance_monitor::performance_monitor(performance_monitor&&) noexcept = default;
	performance_monitor& performance_monitor::operator=(performance_monitor&&) noexcept = default;

	bool performance_monitor::initialize()
	{
		return _sampler->initialize();
	}

	const hardware_info& performance_monitor::hardware() const
	{
		return _sampler->hardware;
	}

	performance_sample performance_monitor::sample()
	{
		return _sampler->sample();
	}

	void sort_processes(std::vector<process_info>& processes)
	{
		std::ranges::sort(processes, [](const process_info& left, const process_info& right)
		{
			const auto name_order = folded_compare(left.name, right.name);
			if (name_order != 0) return name_order < 0;
			return left.pid < right.pid;
		});
	}

	void add_disk_rows(std::vector<std::pair<std::string, std::string>>& rows, const hardware_info& hardware)
	{
		if (hardware.disk_total_bytes == 0) return;
		rows.emplace_back(std::format("Disk {}: Total", hardware.system_drive),
		                  format_bytes(hardware.disk_total_bytes));
		rows.emplace_back(std::format("Disk {}: Free", hardware.system_drive), format_bytes(hardware.disk_free_bytes));
	}
}
