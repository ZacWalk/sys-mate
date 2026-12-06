// SysMate's macOS monitoring backend: sysctl, Mach host statistics, IOKit, libproc, getifaddrs and CoreGraphics.
// Everything it opens goes through libdesktop's platform layer.

#include "libdesktop/platform.h"

#include "byte_format.h"
#include "native_monitoring_backend.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/IOKitLib.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp_fsm.h>
#include <signal.h>
#include <sys/proc_info.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sysmate::native
{
	namespace
	{
		std::string sysctl_string(const char* name)
		{
			size_t size = 0;
			if (sysctlbyname(name, nullptr, &size, nullptr, 0) != 0 || size == 0) return {};
			std::string result(size, '\0');
			if (sysctlbyname(name, result.data(), &size, nullptr, 0) != 0) return {};
			while (!result.empty() && result.back() == '\0') result.pop_back();
			return result;
		}

		uint64_t sysctl_u64(const char* name)
		{
			uint64_t value = 0;
			size_t size = sizeof(value);
			if (sysctlbyname(name, &value, &size, nullptr, 0) == 0)
			{
				if (size == sizeof(uint32_t))
				{
					uint32_t v32 = 0;
					std::memcpy(&v32, &value, sizeof(v32));
					return v32;
				}
				return value;
			}
			return 0;
		}

		std::string cfstring_to_utf8(const CFStringRef ref)
		{
			if (!ref) return {};
			if (const char* direct = CFStringGetCStringPtr(ref, kCFStringEncodingUTF8)) return std::string(direct);
			const CFIndex length = CFStringGetLength(ref);
			const CFIndex max_bytes = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
			std::string out(static_cast<size_t>(max_bytes), '\0');
			if (!CFStringGetCString(ref, out.data(), max_bytes, kCFStringEncodingUTF8)) return {};
			out.resize(std::strlen(out.c_str()));
			return out;
		}

		std::string detect_gpu_name()
		{
			io_iterator_t iterator = IO_OBJECT_NULL;
			const CFMutableDictionaryRef match = IOServiceMatching("IOPCIDevice");
			if (match && IOServiceGetMatchingServices(kIOMainPortDefault, match, &iterator) == KERN_SUCCESS)
			{
				io_registry_entry_t device = IO_OBJECT_NULL;
				while ((device = IOIteratorNext(iterator)) != IO_OBJECT_NULL)
				{
					const CFTypeRef model = IORegistryEntryCreateCFProperty(device, CFSTR("model"), kCFAllocatorDefault,
					                                                        0);
					if (model)
					{
						std::string name;
						if (CFGetTypeID(model) == CFDataGetTypeID())
						{
							const auto data = static_cast<CFDataRef>(model);
							const auto* bytes = reinterpret_cast<const char*>(CFDataGetBytePtr(data));
							const auto len = static_cast<size_t>(CFDataGetLength(data));
							name.assign(bytes, len);
							while (!name.empty() && name.back() == '\0') name.pop_back();
						}
						else if (CFGetTypeID(model) == CFStringGetTypeID())
						{
							name = cfstring_to_utf8(static_cast<CFStringRef>(model));
						}
						CFRelease(model);
						if (!name.empty())
						{
							IOObjectRelease(device);
							IOObjectRelease(iterator);
							return name;
						}
					}
					IOObjectRelease(device);
				}
				IOObjectRelease(iterator);
			}

			// Apple Silicon GPUs are AGXAccelerator / IOAccelerator nodes rather than PCI devices.
			io_iterator_t accel_iter = IO_OBJECT_NULL;
			if (const CFMutableDictionaryRef accel = IOServiceMatching("IOAccelerator");
			    accel && IOServiceGetMatchingServices(kIOMainPortDefault, accel, &accel_iter) == KERN_SUCCESS)
			{
				io_registry_entry_t device = IO_OBJECT_NULL;
				while ((device = IOIteratorNext(accel_iter)) != IO_OBJECT_NULL)
				{
					const CFTypeRef model = IORegistryEntryCreateCFProperty(device, CFSTR("model"), kCFAllocatorDefault,
					                                                        0);
					if (model && CFGetTypeID(model) == CFStringGetTypeID())
					{
						auto name = cfstring_to_utf8(static_cast<CFStringRef>(model));
						CFRelease(model);
						IOObjectRelease(device);
						IOObjectRelease(accel_iter);
						if (!name.empty()) return name;
					}
					else if (model)
					{
						CFRelease(model);
					}
					IOObjectRelease(device);
				}
				IOObjectRelease(accel_iter);
			}
			return {};
		}

		void read_root_disk_space(uint64_t& total, uint64_t& free_bytes)
		{
			total = 0;
			free_bytes = 0;
			struct statvfs stat = {};
			if (statvfs("/", &stat) != 0) return;
			const uint64_t block = stat.f_frsize != 0 ? static_cast<uint64_t>(stat.f_frsize)
			                                          : static_cast<uint64_t>(stat.f_bsize);
			total = static_cast<uint64_t>(stat.f_blocks) * block;
			free_bytes = static_cast<uint64_t>(stat.f_bavail) * block;
		}

		bool read_cpu_ticks(uint64_t& active, uint64_t& total)
		{
			host_cpu_load_info_data_t info = {};
			mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
			if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&info), &count) !=
			    KERN_SUCCESS)
				return false;
			const uint64_t user = info.cpu_ticks[CPU_STATE_USER];
			const uint64_t sys = info.cpu_ticks[CPU_STATE_SYSTEM];
			const uint64_t nice = info.cpu_ticks[CPU_STATE_NICE];
			const uint64_t idle = info.cpu_ticks[CPU_STATE_IDLE];
			active = user + sys + nice;
			total = active + idle;
			return true;
		}

		uint64_t read_network_bytes()
		{
			ifaddrs* list = nullptr;
			if (getifaddrs(&list) != 0 || !list) return 0;
			uint64_t total = 0;
			for (const ifaddrs* cur = list; cur != nullptr; cur = cur->ifa_next)
			{
				if (!cur->ifa_addr || cur->ifa_addr->sa_family != AF_LINK) continue;
				if ((cur->ifa_flags & IFF_LOOPBACK) != 0 || !cur->ifa_data) continue;
				const auto* data = static_cast<const struct if_data*>(cur->ifa_data);
				total += static_cast<uint64_t>(data->ifi_ibytes) + static_cast<uint64_t>(data->ifi_obytes);
			}
			freeifaddrs(list);
			return total;
		}

		std::vector<pid_t> list_all_pids()
		{
			int bytes = proc_listallpids(nullptr, 0);
			if (bytes <= 0) return {};
			std::vector<pid_t> pids(static_cast<size_t>(bytes) / sizeof(pid_t) + 64);
			bytes = proc_listallpids(pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
			if (bytes <= 0) return {};
			pids.resize(static_cast<size_t>(bytes) / sizeof(pid_t));
			return pids;
		}

		uint64_t process_created_stamp(const proc_bsdinfo& bsd)
		{
			return static_cast<uint64_t>(bsd.pbi_start_tvsec) * 1000000ULL +
			       static_cast<uint64_t>(bsd.pbi_start_tvusec);
		}

		std::string process_path_for(const pid_t pid)
		{
			char path[PROC_PIDPATHINFO_MAXSIZE] = {};
			const int len = proc_pidpath(pid, path, sizeof(path));
			if (len <= 0) return {};
			return std::string(path, static_cast<size_t>(len));
		}

		std::string format_socket_addr(const int family, const void* addr, const uint16_t port_host)
		{
			char text[INET6_ADDRSTRLEN] = {};
			if (!inet_ntop(family, addr, text, sizeof(text))) return {};
			if (family == AF_INET6) return std::format("[{}]:{}", text, port_host);
			return std::format("{}:{}", text, port_host);
		}

		std::string tcp_state_name(const int state)
		{
			switch (state)
			{
			case TSI_S_CLOSED: return "Closed";
			case TSI_S_LISTEN: return "Listen";
			case TSI_S_SYN_SENT: return "SYN Sent";
			case TSI_S_SYN_RECEIVED: return "SYN Received";
			case TSI_S_ESTABLISHED: return "Established";
			case TSI_S__CLOSE_WAIT: return "Close Wait";
			case TSI_S_FIN_WAIT_1: return "FIN Wait 1";
			case TSI_S_CLOSING: return "Closing";
			case TSI_S_LAST_ACK: return "Last ACK";
			case TSI_S_FIN_WAIT_2: return "FIN Wait 2";
			case TSI_S_TIME_WAIT: return "Time Wait";
			default: return "Unknown";
			}
		}
	}

	struct performance_monitor::impl
	{
		hardware_info hw;
		uint64_t prev_cpu_active = 0;
		uint64_t prev_cpu_total = 0;
		bool has_cpu_prev = false;
		uint64_t prev_net_bytes = 0;
		std::chrono::steady_clock::time_point prev_net_time;
		bool has_net_prev = false;
	};

	performance_monitor::performance_monitor() : _impl(std::make_unique<impl>())
	{
	}
	performance_monitor::~performance_monitor() = default;
	performance_monitor::performance_monitor(performance_monitor&&) noexcept = default;
	performance_monitor& performance_monitor::operator=(performance_monitor&&) noexcept = default;

	bool performance_monitor::initialize()
	{
		_impl->hw.cpu_name = sysctl_string("machdep.cpu.brand_string");
		if (_impl->hw.cpu_name.empty()) _impl->hw.cpu_name = sysctl_string("hw.model");
		_impl->hw.logical_cores = static_cast<uint32_t>(sysctl_u64("hw.logicalcpu"));
		const uint64_t freq_hz = sysctl_u64("hw.cpufrequency_max");
		_impl->hw.cpu_mhz = static_cast<uint32_t>(freq_hz / 1000000ULL);
		_impl->hw.gpu_name = detect_gpu_name();
		_impl->hw.system_drive = '/';
		read_root_disk_space(_impl->hw.disk_total_bytes, _impl->hw.disk_free_bytes);

		_impl->has_cpu_prev = read_cpu_ticks(_impl->prev_cpu_active, _impl->prev_cpu_total);
		_impl->prev_net_bytes = read_network_bytes();
		_impl->prev_net_time = std::chrono::steady_clock::now();
		_impl->has_net_prev = true;
		return true;
	}

	const hardware_info& performance_monitor::hardware() const
	{
		return _impl->hw;
	}

	performance_sample performance_monitor::sample()
	{
		performance_sample out;

		uint64_t active = 0;
		uint64_t total = 0;
		if (read_cpu_ticks(active, total))
		{
			if (_impl->has_cpu_prev && total > _impl->prev_cpu_total)
			{
				const double d_active = static_cast<double>(active - _impl->prev_cpu_active);
				const double d_total = static_cast<double>(total - _impl->prev_cpu_total);
				out.cpu_percent = std::clamp(d_active * 100.0 / d_total, 0.0, 100.0);
			}
			_impl->prev_cpu_active = active;
			_impl->prev_cpu_total = total;
			_impl->has_cpu_prev = true;
		}

		out.memory_total_bytes = sysctl_u64("hw.memsize");
		vm_size_t page_size = 0;
		host_page_size(mach_host_self(), &page_size);
		vm_statistics64_data_t vm = {};
		mach_msg_type_number_t vm_count = HOST_VM_INFO64_COUNT;
		if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &vm_count) ==
		    KERN_SUCCESS)
		{
			const uint64_t avail_pages = static_cast<uint64_t>(vm.free_count) +
			                             static_cast<uint64_t>(vm.inactive_count) +
			                             static_cast<uint64_t>(vm.speculative_count) +
			                             static_cast<uint64_t>(vm.purgeable_count);
			out.memory_available_bytes = std::min(out.memory_total_bytes,
			                                      avail_pages * static_cast<uint64_t>(page_size));
			if (out.memory_total_bytes > 0)
			{
				const uint64_t used = out.memory_total_bytes - out.memory_available_bytes;
				out.memory_load = static_cast<uint32_t>(
					std::clamp(static_cast<double>(used) * 100.0 / static_cast<double>(out.memory_total_bytes), 0.0,
				               100.0));
			}
		}

		const auto now = std::chrono::steady_clock::now();
		const uint64_t net_bytes = read_network_bytes();
		if (_impl->has_net_prev)
		{
			const double elapsed = std::chrono::duration<double>(now - _impl->prev_net_time).count();
			if (elapsed > 0.05 && net_bytes >= _impl->prev_net_bytes)
				out.network_bytes_per_second = static_cast<double>(net_bytes - _impl->prev_net_bytes) / elapsed;
		}
		_impl->prev_net_bytes = net_bytes;
		_impl->prev_net_time = now;
		_impl->has_net_prev = true;

		out.handle_count = static_cast<uint64_t>(sysctl_u64("kern.num_files"));
		read_root_disk_space(out.disk_total_bytes, out.disk_free_bytes);
		_impl->hw.disk_total_bytes = out.disk_total_bytes;
		_impl->hw.disk_free_bytes = out.disk_free_bytes;
		return out;
	}

	std::vector<process_info> snapshot_processes()
	{
		std::vector<process_info> result;
		const auto pids = list_all_pids();
		result.reserve(pids.size());

		for (const pid_t pid : pids)
		{
			if (pid <= 0) continue;
			proc_taskallinfo all = {};
			if (proc_pidinfo(pid, PROC_PIDTASKALLINFO, 0, &all, sizeof(all)) != static_cast<int>(sizeof(all)))
			{
				proc_bsdinfo bsd = {};
				if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bsd, sizeof(bsd)) != static_cast<int>(sizeof(bsd)))
					continue;
				process_info info;
				info.pid = static_cast<uint32_t>(pid);
				info.created = process_created_stamp(bsd);
				info.name = bsd.pbi_name[0] != '\0' ? std::string(bsd.pbi_name) : std::string(bsd.pbi_comm);
				info.path = process_path_for(pid);
				result.push_back(std::move(info));
				continue;
			}

			process_info info;
			info.pid = static_cast<uint32_t>(pid);
			info.created = process_created_stamp(all.pbsd);
			info.name = all.pbsd.pbi_name[0] != '\0' ? std::string(all.pbsd.pbi_name) : std::string(all.pbsd.pbi_comm);
			info.path = process_path_for(pid);
			info.working_set = static_cast<uint64_t>(all.ptinfo.pti_resident_size);
			result.push_back(std::move(info));
		}

		sort_processes(result);
		return result;
	}

	std::vector<module_info> snapshot_modules(const uint32_t pid)
	{
		std::vector<module_info> result;
		std::unordered_set<std::string> seen;

		uint64_t address = 0;
		for (int guard = 0; guard < 16384; ++guard)
		{
			proc_regionwithpathinfo region = {};
			const int bytes = proc_pidinfo(static_cast<int>(pid), PROC_PIDREGIONPATHINFO, address, &region,
			                               sizeof(region));
			if (bytes <= 0) break;

			const uint64_t next = region.prp_prinfo.pri_address + region.prp_prinfo.pri_size;
			if (region.prp_vip.vip_path[0] != '\0')
			{
				std::string path(region.prp_vip.vip_path);
				if (seen.insert(path).second)
				{
					module_info mod;
					mod.path = path;
					const auto slash = path.find_last_of('/');
					mod.name = slash == std::string::npos ? path : path.substr(slash + 1);
					mod.size = static_cast<uint64_t>(region.prp_vip.vip_vi.vi_stat.vst_size);
					result.push_back(std::move(mod));
				}
			}
			if (next <= address) break;
			address = next;
		}

		if (result.empty())
		{
			if (auto exe = process_path_for(static_cast<pid_t>(pid)); !exe.empty())
			{
				module_info mod;
				const auto slash = exe.find_last_of('/');
				mod.name = slash == std::string::npos ? exe : exe.substr(slash + 1);
				mod.path = std::move(exe);
				result.push_back(std::move(mod));
			}
		}
		return result;
	}

	std::vector<network_connection> snapshot_network()
	{
		std::vector<network_connection> result;
		const auto pids = list_all_pids();

		for (const pid_t pid : pids)
		{
			if (pid <= 0) continue;
			const int fd_bytes = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, nullptr, 0);
			if (fd_bytes <= 0) continue;

			std::vector<proc_fdinfo> fds(static_cast<size_t>(fd_bytes) / sizeof(proc_fdinfo));
			const int actual = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, fds.data(), fd_bytes);
			if (actual <= 0) continue;
			fds.resize(static_cast<size_t>(actual) / sizeof(proc_fdinfo));

			std::string process_name;
			for (const auto& fd : fds)
			{
				if (fd.proc_fdtype != PROX_FDTYPE_SOCKET) continue;
				socket_fdinfo sock = {};
				if (proc_pidfdinfo(pid, fd.proc_fd, PROC_PIDFDSOCKETINFO, &sock, sizeof(sock)) !=
				    static_cast<int>(sizeof(sock)))
					continue;

				const int family = sock.psi.soi_family;
				if (family != AF_INET && family != AF_INET6) continue;
				const int kind = sock.psi.soi_kind;
				if (kind != SOCKINFO_TCP && kind != SOCKINFO_IN) continue;

				if (process_name.empty())
				{
					char name_buf[MAXCOMLEN + 1] = {};
					if (::proc_name(pid, name_buf, sizeof(name_buf)) > 0) process_name = name_buf;
				}

				const in_sockinfo& ini = kind == SOCKINFO_TCP ? sock.psi.soi_proto.pri_tcp.tcpsi_ini
				                                              : sock.psi.soi_proto.pri_in;
				network_connection conn;
				conn.pid = static_cast<uint32_t>(pid);
				conn.process_name = process_name;
				conn.protocol = kind == SOCKINFO_TCP ? (family == AF_INET6 ? "TCP6" : "TCP")
				                                     : (family == AF_INET6 ? "UDP6" : "UDP");
				const uint16_t lport = ntohs(static_cast<uint16_t>(ini.insi_lport));
				const uint16_t fport = ntohs(static_cast<uint16_t>(ini.insi_fport));
				if (family == AF_INET)
				{
					conn.local_address = format_socket_addr(AF_INET, &ini.insi_laddr.ina_46.i46a_addr4, lport);
					conn.remote_address = format_socket_addr(AF_INET, &ini.insi_faddr.ina_46.i46a_addr4, fport);
				}
				else
				{
					conn.local_address = format_socket_addr(AF_INET6, &ini.insi_laddr.ina_6, lport);
					conn.remote_address = format_socket_addr(AF_INET6, &ini.insi_faddr.ina_6, fport);
				}
				if (kind == SOCKINFO_TCP) conn.state = tcp_state_name(sock.psi.soi_proto.pri_tcp.tcpsi_state);
				result.push_back(std::move(conn));
			}
		}

		return result;
	}

	bool lists_windows()
	{
		return true;
	}

	std::vector<window_info> snapshot_windows()
	{
		std::vector<window_info> result;
		const CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly |
		                                                       kCGWindowListExcludeDesktopElements,
		                                                   kCGNullWindowID);
		if (!list) return result;

		const CFIndex count = CFArrayGetCount(list);
		for (CFIndex i = 0; i < count; ++i)
		{
			const auto dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
			if (!dict) continue;

			int layer = 0;
			if (const auto layer_num = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowLayer)))
				CFNumberGetValue(layer_num, kCFNumberIntType, &layer);
			if (layer != 0) continue;

			window_info info;
			int64_t wid = 0;
			if (const auto id_num = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowNumber)))
				CFNumberGetValue(id_num, kCFNumberSInt64Type, &wid);
			info.window_id = static_cast<uint64_t>(wid);

			int32_t owner_pid = 0;
			if (const auto pid_num = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowOwnerPID)))
				CFNumberGetValue(pid_num, kCFNumberSInt32Type, &owner_pid);
			info.pid = static_cast<uint32_t>(std::max<int32_t>(0, owner_pid));

			if (const auto name = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCGWindowName)))
				info.title = cfstring_to_utf8(name);
			if (const auto owner = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCGWindowOwnerName)))
				info.class_name = cfstring_to_utf8(owner);
			if (info.title.empty()) info.title = info.class_name;

			if (const auto bounds_dict = static_cast<CFDictionaryRef>(CFDictionaryGetValue(dict, kCGWindowBounds)))
			{
				CGRect cg_rect = CGRectZero;
				if (CGRectMakeWithDictionaryRepresentation(bounds_dict, &cg_rect))
				{
					info.bounds.left = static_cast<int>(std::lround(cg_rect.origin.x));
					info.bounds.top = static_cast<int>(std::lround(cg_rect.origin.y));
					info.bounds.right = static_cast<int>(std::lround(cg_rect.origin.x + cg_rect.size.width));
					info.bounds.bottom = static_cast<int>(std::lround(cg_rect.origin.y + cg_rect.size.height));
				}
			}

			result.push_back(std::move(info));
		}

		CFRelease(list);
		return result;
	}

	std::string_view file_browser_name()
	{
		return "Finder";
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
		proc_bsdinfo bsd = {};
		if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bsd, sizeof(bsd)) != static_cast<int>(sizeof(bsd)) ||
		    process_created_stamp(bsd) != process.created)
		{
			error = "The process has exited since the list was refreshed.";
			return false;
		}
		if (kill(pid, SIGKILL) != 0)
		{
			error = errno == EPERM ? "Could not terminate the process. Access is denied."
			                       : "Failed to terminate the process.";
			return false;
		}
		return true;
	}

	bool show_window_process_in_explorer(const window_info& window, std::string& error)
	{
		const auto path = process_path_for(static_cast<pid_t>(window.pid));
		if (path.empty())
		{
			error = "The process path is unavailable.";
			return false;
		}
		platform::show_in_file_browser(core::file_path(path));
		return true;
	}

	bool close_window(const window_info& window, std::string& error)
	{
		if (window.pid == 0)
		{
			error = "The window's owning process is unavailable.";
			return false;
		}
		if (kill(static_cast<pid_t>(window.pid), SIGTERM) != 0)
		{
			error = errno == EPERM ? "Could not close the window's application. Access is denied."
			                       : "Failed to signal the window's application.";
			return false;
		}
		return true;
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
		if (uname(&system) == 0)
		{
			rows.emplace_back("Computer Name", system.nodename);
			const auto product = sysctl_string("kern.osproductversion");
			rows.emplace_back("Operating System", product.empty() ? std::format("{} {}", system.sysname, system.release)
			                                                      : std::format("macOS {} ({} {})", product,
			                                                                    system.sysname, system.release));
			rows.emplace_back("Architecture", system.machine);
		}
		if (!hardware.cpu_name.empty()) rows.emplace_back("Processor", hardware.cpu_name);
		if (hardware.logical_cores > 0) rows.emplace_back("Logical Processors", std::to_string(hardware.logical_cores));
		if (!hardware.gpu_name.empty()) rows.emplace_back("Graphics", hardware.gpu_name);
		if (const uint64_t mem = sysctl_u64("hw.memsize"); mem > 0) rows.emplace_back("Memory", format_bytes(mem));
		add_disk_rows(rows, hardware);
		return rows;
	}
}
