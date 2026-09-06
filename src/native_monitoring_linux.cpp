// SysMate's Linux monitoring: what /proc, /sys and the C library report cheaply. Linux has no list of
// other programs' top-level windows to give - Wayland keeps each client's windows to itself - so the
// window list is empty and its actions say so.

#include "byte_format.h"
#include "native_monitoring_backend.h"

#include "libdesktop/platform.h"

#include <arpa/inet.h>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pwd.h>
#include <signal.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sysmate::native
{
	namespace
	{
		// A whole file of /proc or /sys, which give no size: read until it ends.
		std::optional<std::string> read_text(const std::string& path)
		{
			const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
			if (fd < 0) return std::nullopt;
			std::string text;
			std::array<char, 4096> buffer{};
			for (;;)
			{
				const auto count = read(fd, buffer.data(), buffer.size());
				if (count < 0 && errno == EINTR) continue;
				if (count < 0)
				{
					close(fd);
					return std::nullopt;
				}
				if (count == 0) break;
				text.append(buffer.data(), static_cast<size_t>(count));
			}
			close(fd);
			return text;
		}

		std::string read_link(const std::string& path)
		{
			std::string target(256, '\0');
			for (;;)
			{
				const auto length = readlink(path.c_str(), target.data(), target.size());
				if (length < 0) return {};
				if (static_cast<size_t>(length) < target.size())
				{
					target.resize(static_cast<size_t>(length));
					return target;
				}
				target.resize(target.size() * 2);
			}
		}

		std::string_view trim(std::string_view text)
		{
			const auto first = text.find_first_not_of(" \t\r\n");
			if (first == std::string_view::npos) return {};
			const auto last = text.find_last_not_of(" \t\r\n");
			return text.substr(first, last - first + 1);
		}

		std::vector<std::string_view> split_lines(const std::string_view text)
		{
			std::vector<std::string_view> lines;
			size_t start = 0;
			while (start < text.size())
			{
				auto end = text.find('\n', start);
				if (end == std::string_view::npos) end = text.size();
				lines.push_back(text.substr(start, end - start));
				start = end + 1;
			}
			return lines;
		}

		std::vector<std::string_view> split_words(const std::string_view text)
		{
			std::vector<std::string_view> words;
			size_t start = 0;
			while (start < text.size())
			{
				start = text.find_first_not_of(" \t", start);
				if (start == std::string_view::npos) break;
				auto end = text.find_first_of(" \t", start);
				if (end == std::string_view::npos) end = text.size();
				words.push_back(text.substr(start, end - start));
				start = end;
			}
			return words;
		}

		std::optional<uint64_t> parse_u64(const std::string_view text, const int base = 10)
		{
			uint64_t value = 0;
			const auto result = std::from_chars(text.data(), text.data() + text.size(), value, base);
			if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return std::nullopt;
			return value;
		}

		// The value of a "name: value" or "name = value" line, as /proc/cpuinfo, /proc/meminfo and os-release
		// write them.
		std::optional<std::string_view> field(const std::string_view text, const std::string_view name,
		                                      const char separator)
		{
			for (const auto line : split_lines(text))
			{
				const auto at = line.find(separator);
				if (at == std::string_view::npos || trim(line.substr(0, at)) != name) continue;
				return trim(line.substr(at + 1));
			}
			return std::nullopt;
		}

		// /proc/meminfo's kB, in bytes.
		uint64_t meminfo_bytes(const std::string_view meminfo, const std::string_view name)
		{
			const auto value = field(meminfo, name, ':');
			if (!value) return 0;
			const auto words = split_words(*value);
			const auto kib = words.empty() ? std::nullopt : parse_u64(words.front());
			return kib ? *kib * 1024 : 0;
		}

		std::string_view base_name(const std::string_view path)
		{
			const auto slash = path.rfind('/');
			return slash == std::string_view::npos ? path : path.substr(slash + 1);
		}

		std::vector<uint32_t> process_ids()
		{
			std::vector<uint32_t> result;
			DIR* const proc = opendir("/proc");
			if (!proc) return result;
			while (const dirent* const entry = readdir(proc))
				if (const auto pid = parse_u64(entry->d_name); pid && *pid > 0 && *pid <= UINT32_MAX)
					result.push_back(static_cast<uint32_t>(*pid));
			closedir(proc);
			std::ranges::sort(result);
			return result;
		}

		// /proc/<pid>/stat: the name in parentheses, which may hold either, then the fields after it, the
		// process state first.
		struct process_stat
		{
			std::string name;
			uint64_t start_time = 0;
			uint64_t resident_pages = 0;
		};

		std::optional<process_stat> read_stat(const uint32_t pid)
		{
			const auto text = read_text(std::format("/proc/{}/stat", pid));
			if (!text) return std::nullopt;
			const auto open_paren = text->find('(');
			const auto close_paren = text->rfind(')');
			if (open_paren == std::string::npos || close_paren == std::string::npos || close_paren < open_paren)
				return std::nullopt;
			const auto fields = split_words(std::string_view(*text).substr(close_paren + 1));
			// Fields 22, the start time in clock ticks since boot, and 24, the resident set in pages.
			if (fields.size() < 22) return std::nullopt;
			process_stat stat;
			stat.name = text->substr(open_paren + 1, close_paren - open_paren - 1);
			stat.start_time = parse_u64(fields[19]).value_or(0);
			stat.resident_pages = parse_u64(fields[21]).value_or(0);
			return stat;
		}

		// The program's file name where its executable can be read, as Windows lists one, else the kernel's
		// short name for it. That keeps 15 bytes, so a name of that length is the command line's first word
		// where that begins with it, as it does unless the program rewrote its arguments.
		std::string process_name(const uint32_t pid, const std::string& path, const std::string& short_name)
		{
			if (!path.empty()) return std::string(base_name(path));
			constexpr size_t kernel_name_length = 15;
			if (short_name.size() != kernel_name_length) return short_name;
			const auto command_line = read_text(std::format("/proc/{}/cmdline", pid));
			if (!command_line) return short_name;
			const auto program = base_name(std::string_view(*command_line).substr(0, command_line->find('\0')));
			return program.starts_with(short_name) ? std::string(program) : short_name;
		}

		std::string executable_path(const uint32_t pid)
		{
			return read_link(std::format("/proc/{}/exe", pid));
		}

		struct cpu_times
		{
			uint64_t busy = 0;
			uint64_t total = 0;
		};

		std::optional<cpu_times> read_cpu_times()
		{
			const auto stat = read_text("/proc/stat");
			if (!stat) return std::nullopt;
			const auto lines = split_lines(*stat);
			if (lines.empty()) return std::nullopt;
			const auto words = split_words(lines.front());
			// cpu user nice system idle iowait irq softirq steal: guest time is in user already.
			if (words.size() < 9 || words[0] != "cpu") return std::nullopt;
			cpu_times times;
			for (size_t i = 1; i <= 8; ++i)
			{
				const auto value = parse_u64(words[i]).value_or(0);
				times.total += value;
				if (i != 4 && i != 5) times.busy += value;
			}
			return times;
		}

		// Whole disks - those /sys/block lists - but not the loop, RAM and mapper devices made of others.
		std::map<std::string, uint64_t, std::less<>> read_disk_busy_ms()
		{
			std::map<std::string, uint64_t, std::less<>> result;
			const auto stats = read_text("/proc/diskstats");
			if (!stats) return result;
			for (const auto line : split_lines(*stats))
			{
				const auto words = split_words(line);
				if (words.size() < 13) continue;
				const auto name = words[2];
				if (name.starts_with("loop") || name.starts_with("ram") || name.starts_with("zram") ||
				    name.starts_with("dm-") || name.starts_with("md") || name.starts_with("sr"))
					continue;
				if (access(std::format("/sys/block/{}", name).c_str(), F_OK) != 0) continue;
				if (const auto busy = parse_u64(words[12])) result.emplace(name, *busy);
			}
			return result;
		}

		// Bytes received and sent by every interface but the loopback.
		std::optional<uint64_t> read_network_bytes()
		{
			const auto dev = read_text("/proc/net/dev");
			if (!dev) return std::nullopt;
			uint64_t total = 0;
			for (const auto line : split_lines(*dev))
			{
				const auto colon = line.find(':');
				if (colon == std::string_view::npos || trim(line.substr(0, colon)) == "lo") continue;
				const auto words = split_words(line.substr(colon + 1));
				if (words.size() < 9) continue;
				total += parse_u64(words[0]).value_or(0) + parse_u64(words[8]).value_or(0);
			}
			return total;
		}

		struct disk_space
		{
			uint64_t total = 0;
			uint64_t free = 0;
		};

		std::optional<disk_space> root_disk_space()
		{
			struct statvfs root = {};
			if (statvfs("/", &root) != 0) return std::nullopt;
			return disk_space{static_cast<uint64_t>(root.f_blocks) * root.f_frsize,
			                  static_cast<uint64_t>(root.f_bfree) * root.f_frsize};
		}

		// A GPU's name where its driver reports one - NVIDIA's in /proc - else its driver and PCI id.
		std::string gpu_name()
		{
			if (DIR* const gpus = opendir("/proc/driver/nvidia/gpus"))
			{
				std::string name;
				while (const dirent* const entry = readdir(gpus))
				{
					if (entry->d_name[0] == '.') continue;
					const auto information = read_text(
						std::format("/proc/driver/nvidia/gpus/{}/information", entry->d_name));
					if (const auto model = information ? field(*information, "Model", ':') : std::nullopt)
					{
						name = *model;
						break;
					}
				}
				closedir(gpus);
				if (!name.empty()) return name;
			}
			for (int card = 0; card < 8; ++card)
			{
				const auto uevent = read_text(std::format("/sys/class/drm/card{}/device/uevent", card));
				if (!uevent) continue;
				const auto driver = field(*uevent, "DRIVER", '=');
				const auto pci = field(*uevent, "PCI_ID", '=');
				// A virtual device, such as WSL's, has neither a PCI id nor a device-tree node.
				if (!driver || (!pci && !field(*uevent, "OF_NAME", '='))) continue;
				return pci ? std::format("{} ({})", *driver, *pci) : std::string(*driver);
			}
			return {};
		}

		// amdgpu reports how busy its engines are; other drivers keep it to their own tools.
		std::string gpu_busy_path()
		{
			for (int card = 0; card < 8; ++card)
			{
				auto path = std::format("/sys/class/drm/card{}/device/gpu_busy_percent", card);
				if (access(path.c_str(), R_OK) == 0) return path;
			}
			return {};
		}

		const char* tcp_state(const uint64_t state)
		{
			switch (state)
			{
			case 0x01: return "ESTABLISHED";
			case 0x02: return "SYN_SENT";
			case 0x03: return "SYN_RCVD";
			case 0x04: return "FIN_WAIT1";
			case 0x05: return "FIN_WAIT2";
			case 0x06: return "TIME_WAIT";
			case 0x07: return "CLOSED";
			case 0x08: return "CLOSE_WAIT";
			case 0x09: return "LAST_ACK";
			case 0x0A: return "LISTENING";
			case 0x0B: return "CLOSING";
			case 0x0C: return "SYN_RCVD";
			default: return "?";
			}
		}

		// "0100007F:0016" as /proc/net/tcp writes an address: the address's words as the kernel holds them,
		// each in hexadecimal, then the port.
		std::optional<std::string> format_address(const std::string_view text, const bool ipv6, bool& unspecified)
		{
			const auto colon = text.find(':');
			if (colon == std::string_view::npos) return std::nullopt;
			const auto hex = text.substr(0, colon);
			const auto port = parse_u64(text.substr(colon + 1), 16);
			if (!port || hex.size() != (ipv6 ? 32u : 8u)) return std::nullopt;

			std::array<uint32_t, 4> words{};
			for (size_t i = 0; i < hex.size() / 8; ++i)
			{
				const auto word = parse_u64(hex.substr(i * 8, 8), 16);
				if (!word) return std::nullopt;
				words[i] = static_cast<uint32_t>(*word);
			}
			unspecified = std::ranges::all_of(words, [](const uint32_t word) { return word == 0; }) && *port == 0;

			std::array<char, INET6_ADDRSTRLEN> ip{};
			if (ipv6)
			{
				in6_addr address{};
				std::memcpy(&address, words.data(), sizeof(address));
				if (!inet_ntop(AF_INET6, &address, ip.data(), static_cast<socklen_t>(ip.size()))) return std::nullopt;
				return std::format("[{}]:{}", ip.data(), *port);
			}
			in_addr address{};
			std::memcpy(&address, words.data(), sizeof(address));
			if (!inet_ntop(AF_INET, &address, ip.data(), static_cast<socklen_t>(ip.size()))) return std::nullopt;
			return std::format("{}:{}", ip.data(), *port);
		}

		// The process holding each socket, by inode, among those whose descriptors this user can read.
		std::unordered_map<uint64_t, uint32_t> socket_owners()
		{
			std::unordered_map<uint64_t, uint32_t> owners;
			constexpr std::string_view prefix = "socket:[";
			for (const auto pid : process_ids())
			{
				const auto folder = std::format("/proc/{}/fd", pid);
				DIR* const descriptors = opendir(folder.c_str());
				if (!descriptors) continue;
				while (const dirent* const entry = readdir(descriptors))
				{
					if (entry->d_name[0] == '.') continue;
					const auto target = read_link(std::format("{}/{}", folder, entry->d_name));
					if (!target.starts_with(prefix) || !target.ends_with(']')) continue;
					const auto inode = parse_u64(
						std::string_view(target).substr(prefix.size(), target.size() - prefix.size() - 1));
					if (inode) owners.emplace(*inode, pid);
				}
				closedir(descriptors);
			}
			return owners;
		}
	}

	struct performance_monitor::impl
	{
		hardware_info hardware;
		bool initialized = false;
		std::optional<cpu_times> cpu;
		std::map<std::string, uint64_t, std::less<>> disk_busy_ms;
		std::optional<uint64_t> network_bytes;
		std::chrono::steady_clock::time_point sampled;
		std::string gpu_busy;

		void collect_hardware()
		{
			if (const auto cpuinfo = read_text("/proc/cpuinfo"))
			{
				// x86 names the processor's model; Arm boards often name only the machine.
				for (const auto name : {"model name", "Model", "Hardware"})
					if (const auto value = field(*cpuinfo, name, ':'); value && !value->empty())
					{
						hardware.cpu_name = *value;
						break;
					}
				if (const auto mhz = field(*cpuinfo, "cpu MHz", ':'))
				{
					double value = 0.0;
					if (std::from_chars(mhz->data(), mhz->data() + mhz->size(), value).ec == std::errc{})
						hardware.cpu_mhz = static_cast<uint32_t>(std::lround(value));
				}
			}
			// The rated speed where cpufreq knows it, as Windows reports, rather than the moment's.
			for (const auto* const path : {"/sys/devices/system/cpu/cpu0/cpufreq/base_frequency",
			                               "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"})
				if (const auto text = read_text(path))
					if (const auto khz = parse_u64(trim(*text)); khz && *khz > 0)
					{
						hardware.cpu_mhz = static_cast<uint32_t>(*khz / 1000);
						break;
					}

			const auto cores = sysconf(_SC_NPROCESSORS_ONLN);
			hardware.logical_cores = cores > 0 ? static_cast<uint32_t>(cores) : 0;
			hardware.gpu_name = gpu_name();
			hardware.system_drive = '/';
			if (const auto space = root_disk_space())
			{
				hardware.disk_total_bytes = space->total;
				hardware.disk_free_bytes = space->free;
			}
		}

		bool initialize()
		{
			if (initialized) return true;
			collect_hardware();
			gpu_busy = gpu_busy_path();
			cpu = read_cpu_times();
			disk_busy_ms = read_disk_busy_ms();
			network_bytes = read_network_bytes();
			sampled = std::chrono::steady_clock::now();
			initialized = true;
			return cpu.has_value();
		}

		performance_sample sample()
		{
			if (!initialized) initialize();
			performance_sample result;
			const auto now = std::chrono::steady_clock::now();
			const double seconds = std::chrono::duration<double>(now - sampled).count();
			sampled = now;

			if (const auto times = read_cpu_times())
			{
				if (cpu && times->total > cpu->total)
					result.cpu_percent = static_cast<double>(times->busy - std::min(times->busy, cpu->busy)) * 100.0 /
					                     static_cast<double>(times->total - cpu->total);
				cpu = times;
			}

			// The busiest disk's share of the time it was doing I/O.
			auto disks = read_disk_busy_ms();
			if (seconds > 0.0)
				for (const auto& [name, busy] : disks)
					if (const auto previous = disk_busy_ms.find(name);
					    previous != disk_busy_ms.end() && busy >= previous->second)
						result.disk_percent = std::max(result.disk_percent,
						                               static_cast<double>(busy - previous->second) / (seconds * 10.0));
			disk_busy_ms = std::move(disks);

			if (const auto bytes = read_network_bytes())
			{
				if (network_bytes && *bytes >= *network_bytes && seconds > 0.0)
					result.network_bytes_per_second = static_cast<double>(*bytes - *network_bytes) / seconds;
				network_bytes = bytes;
			}

			if (!gpu_busy.empty())
				if (const auto text = read_text(gpu_busy))
					if (const auto busy = parse_u64(trim(*text)))
					{
						result.gpu_available = true;
						result.gpu_percent = std::clamp(static_cast<double>(*busy), 0.0, 100.0);
					}

			// The kernel's open file descriptions are its handles: file-nr is allocated, unused, maximum.
			if (const auto files = read_text("/proc/sys/fs/file-nr"))
				if (const auto words = split_words(trim(*files)); !words.empty())
					result.handle_count = parse_u64(words.front()).value_or(0);

			if (const auto meminfo = read_text("/proc/meminfo"))
			{
				result.memory_total_bytes = meminfo_bytes(*meminfo, "MemTotal");
				result.memory_available_bytes = meminfo_bytes(*meminfo, "MemAvailable");
				if (result.memory_total_bytes > 0)
					result.memory_load = static_cast<uint32_t>(
						(result.memory_total_bytes -
					     std::min(result.memory_available_bytes, result.memory_total_bytes)) *
						100 / result.memory_total_bytes);
			}

			if (const auto space = root_disk_space())
			{
				result.disk_total_bytes = space->total;
				result.disk_free_bytes = space->free;
				hardware.disk_total_bytes = space->total;
				hardware.disk_free_bytes = space->free;
			}
			return result;
		}
	};

	performance_monitor::performance_monitor() : _impl(std::make_unique<impl>())
	{
	}
	performance_monitor::~performance_monitor() = default;
	performance_monitor::performance_monitor(performance_monitor&&) noexcept = default;
	performance_monitor& performance_monitor::operator=(performance_monitor&&) noexcept = default;
	bool performance_monitor::initialize()
	{
		return _impl->initialize();
	}
	const hardware_info& performance_monitor::hardware() const
	{
		return _impl->hardware;
	}
	performance_sample performance_monitor::sample()
	{
		return _impl->sample();
	}

	std::vector<process_info> snapshot_processes()
	{
		std::vector<process_info> result;
		const auto page_size = static_cast<uint64_t>(std::max(0L, sysconf(_SC_PAGESIZE)));
		for (const auto pid : process_ids())
		{
			const auto stat = read_stat(pid);
			if (!stat) continue;
			process_info process;
			process.pid = pid;
			process.created = stat->start_time;
			process.path = executable_path(pid);
			process.name = process_name(pid, process.path, stat->name);
			process.working_set = stat->resident_pages * page_size;
			result.push_back(std::move(process));
		}

		sort_processes(result);
		return result;
	}

	std::vector<module_info> snapshot_modules(const uint32_t pid)
	{
		// Each file mapped into the process, from the lowest address it is mapped at to the highest, in the order
		// the map first reaches it: the executable, then the libraries.
		std::vector<module_info> result;
		const auto maps = read_text(std::format("/proc/{}/maps", pid));
		if (!maps) return result;
		std::unordered_map<std::string_view, size_t> index;
		std::vector<std::pair<uint64_t, uint64_t>> spans;
		for (const auto line : split_lines(*maps))
		{
			const auto words = split_words(line);
			if (words.size() < 6 || !words[5].starts_with('/')) continue;
			// A path holding spaces is split into words; it runs from the sixth to the end of the line.
			const auto path = line.substr(static_cast<size_t>(words[5].data() - line.data()));
			const auto dash = words[0].find('-');
			if (dash == std::string_view::npos) continue;
			const auto start = parse_u64(words[0].substr(0, dash), 16);
			const auto end = parse_u64(words[0].substr(dash + 1), 16);
			if (!start || !end || *end < *start) continue;
			const auto [found, inserted] = index.try_emplace(path, result.size());
			if (inserted)
			{
				result.push_back({std::string(base_name(path)), std::string(path), 0});
				spans.emplace_back(*start, *end);
			}
			else
			{
				auto& span = spans[found->second];
				span.first = std::min(span.first, *start);
				span.second = std::max(span.second, *end);
			}
		}
		for (size_t i = 0; i < result.size(); ++i) result[i].size = spans[i].second - spans[i].first;
		return result;
	}

	std::vector<network_connection> snapshot_network()
	{
		std::vector<network_connection> result;
		const auto owners = socket_owners();
		std::unordered_map<uint32_t, std::string> names;
		const auto owner_name = [&names](const uint32_t pid) -> const std::string&
		{
			auto [found, inserted] = names.try_emplace(pid);
			if (inserted)
			{
				const auto stat = read_stat(pid);
				found->second = process_name(pid, executable_path(pid), stat ? stat->name : std::string());
			}
			return found->second;
		};

		struct table
		{
			const char* path;
			std::string_view protocol;
			bool ipv6;
			bool tcp;
		};
		static constexpr std::array<table, 4> tables = {{{"/proc/net/tcp", "TCP", false, true},
		                                                 {"/proc/net/tcp6", "TCPv6", true, true},
		                                                 {"/proc/net/udp", "UDP", false, false},
		                                                 {"/proc/net/udp6", "UDPv6", true, false}}};
		for (const auto& [path, protocol, ipv6, tcp] : tables)
		{
			const auto text = read_text(path);
			if (!text) continue;
			const auto lines = split_lines(*text);
			for (size_t i = 1; i < lines.size(); ++i)
			{
				const auto words = split_words(lines[i]);
				if (words.size() < 10) continue;
				bool local_unspecified = false;
				bool remote_unspecified = false;
				const auto local = format_address(words[1], ipv6, local_unspecified);
				const auto remote = format_address(words[2], ipv6, remote_unspecified);
				if (!local || !remote) continue;
				const auto state = parse_u64(words[3], 16).value_or(0);
				const auto inode = parse_u64(words[9]).value_or(0);
				const auto owner = inode != 0 ? owners.find(inode) : owners.end();
				const uint32_t pid = owner != owners.end() ? owner->second : 0;

				network_connection connection;
				connection.protocol = protocol;
				connection.local_address = *local;
				// As Windows lists UDP, a socket with no peer has none to show.
				connection.remote_address = !tcp && remote_unspecified ? "*:*" : *remote;
				if (tcp) connection.state = tcp_state(state);
				connection.pid = pid;
				if (pid != 0) connection.process_name = owner_name(pid);
				result.push_back(std::move(connection));
			}
		}
		return result;
	}

	bool lists_windows()
	{
		return false;
	}

	std::vector<window_info> snapshot_windows()
	{
		return {};
	}

	std::string_view file_browser_name()
	{
		return "File Manager";
	}

	bool show_process_in_explorer(const process_info& process, std::string& error)
	{
		if (process.path.empty())
		{
			error = "The process path is unavailable.";
			return false;
		}
		platform::show_in_file_browser(core::file_path(process.path));
		return true;
	}

	bool terminate_process(const process_info& process, std::string& error)
	{
		const auto pid = static_cast<pid_t>(process.pid);
		// A pidfd holds the process itself, as a Windows handle does, so the start time read once it is open
		// names the process that is signalled, not one that has taken over its id. Kernels before 5.3 have none.
		const auto pidfd = static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
		if (pidfd < 0 && errno != ENOSYS)
		{
			error = errno == ESRCH ? "The process has already exited."
			                       : "Could not open the process. Access may be denied.";
			return false;
		}
		const auto stat = read_stat(process.pid);
		if (!stat || stat->start_time != process.created)
		{
			if (pidfd >= 0) close(pidfd);
			error = "The process has exited since the list was refreshed.";
			return false;
		}
		const bool terminated = (pidfd >= 0 ? syscall(SYS_pidfd_send_signal, pidfd, SIGKILL, nullptr, 0)
		                                    : kill(pid, SIGKILL)) == 0;
		const auto reason = errno;
		if (pidfd >= 0) close(pidfd);
		if (!terminated)
			error = reason == EPERM ? "Could not terminate the process. Access is denied."
			                        : "Failed to terminate the process.";
		return terminated;
	}

	bool show_window_process_in_explorer(const window_info&, std::string& error)
	{
		error = "Other programs' windows are not listed on Linux.";
		return false;
	}

	bool close_window(const window_info&, std::string& error)
	{
		error = "Other programs' windows are not listed on Linux.";
		return false;
	}

	bool open_issue_url(std::string& error)
	{
		if (platform::open(std::string_view("https://github.com/ZacWalk/sys-mate/issues"))) return true;
		error = "The requested action could not be started.";
		return false;
	}

	std::vector<std::pair<std::string, std::string>> collect_system_summary(const hardware_info& hardware)
	{
		std::vector<std::pair<std::string, std::string>> rows;
		utsname system = {};
		const bool named = uname(&system) == 0;
		if (named) rows.emplace_back("Computer Name", system.nodename);

		std::string user;
		if (const passwd* const account = getpwuid(geteuid())) user = account->pw_name;
		else if (const char* const name = std::getenv("USER")) user = name;
		if (!user.empty()) rows.emplace_back("User Name", user);

		std::string os;
		if (const auto release = read_text("/etc/os-release"))
			if (auto pretty = field(*release, "PRETTY_NAME", '='))
			{
				if (pretty->size() >= 2 && (pretty->front() == '"' || pretty->front() == '\'') &&
				    pretty->back() == pretty->front())
					*pretty = pretty->substr(1, pretty->size() - 2);
				os = *pretty;
			}
		if (named)
		{
			const auto kernel = std::format("{} {}", system.sysname, system.release);
			os = os.empty() ? kernel : std::format("{} ({})", os, kernel);
		}
		if (!os.empty()) rows.emplace_back("OS Version", os);

		if (named)
		{
			const std::string_view machine = system.machine;
			const auto architecture = machine == "x86_64"                        ? std::string_view("x64")
			                          : machine == "aarch64"                     ? std::string_view("ARM64")
			                          : machine.size() == 4 && machine[0] == 'i' ? std::string_view("x86")
			                                                                     : machine;
			rows.emplace_back("Architecture", std::string(architecture));
		}
		if (!hardware.cpu_name.empty()) rows.emplace_back("Processor", hardware.cpu_name);
		rows.emplace_back("Logical Cores", std::format("{}", hardware.logical_cores));
		if (hardware.cpu_mhz > 0) rows.emplace_back("CPU Speed", std::format("{:.2f} GHz", hardware.cpu_mhz / 1000.0));
		if (!hardware.gpu_name.empty()) rows.emplace_back("Graphics", hardware.gpu_name);

		if (const auto meminfo = read_text("/proc/meminfo"))
		{
			const auto total = meminfo_bytes(*meminfo, "MemTotal");
			const auto available = meminfo_bytes(*meminfo, "MemAvailable");
			if (total > 0)
			{
				rows.emplace_back("Total RAM", format_bytes(total));
				rows.emplace_back("Available RAM", format_bytes(available));
				rows.emplace_back("Memory Load",
				                  std::format("{}%", (total - std::min(available, total)) * 100 / total));
			}
		}
		add_disk_rows(rows, hardware);

		if (const auto uptime = read_text("/proc/uptime"))
		{
			const auto words = split_words(trim(*uptime));
			double seconds = 0.0;
			if (!words.empty() &&
			    std::from_chars(words[0].data(), words[0].data() + words[0].size(), seconds).ec == std::errc{})
			{
				const auto total = static_cast<uint64_t>(seconds);
				rows.emplace_back("System Uptime",
				                  std::format("{} hours, {} minutes", total / 3600, total % 3600 / 60));
			}
		}
		return rows;
	}
}
