#pragma once

// Sizes and rates as SysMate's lists, charts and system summary show them: the largest binary unit from B to PB
// that leaves at least 1, whole bytes and one decimal place above them - 512 B, 1.5 KB, 27.0 MB, 3.2 MB/s - and
// always a point for the decimal. Not libdesktop's platform::format_size, which moves to the next unit at a fifth of
// it (0.3 GB), drops a .0 and writes the user's decimal separator: a column sorts by its leading number
// (ui_model.h's compare_cells), which that would scramble.

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace sysmate
{
	namespace detail
	{
		inline std::string format_scaled(double value, const std::string_view suffix)
		{
			static constexpr std::array<std::string_view, 6> units = {"B", "KB", "MB", "GB", "TB", "PB"};
			size_t unit = 0;
			while (value >= 1024.0 && unit + 1 < units.size())
			{
				value /= 1024.0;
				++unit;
			}
			return unit == 0 ? std::format("{:.0f} {}{}", value, units[unit], suffix)
			                 : std::format("{:.1f} {}{}", value, units[unit], suffix);
		}
	}

	inline std::string format_bytes(const uint64_t bytes)
	{
		return detail::format_scaled(static_cast<double>(bytes), {});
	}

	inline std::string format_rate(const double bytes_per_second)
	{
		return detail::format_scaled(std::max(0.0, bytes_per_second), "/s");
	}
}
