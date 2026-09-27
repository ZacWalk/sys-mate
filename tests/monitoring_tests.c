/* The POSIX calls below, which -std=c17 hides. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

/* SysMate by Zac Walker
 *
 * Monitoring suite: hardware and performance sampling, process/module/connection/window cursors, socket-owner
 * batches and the system summary. Every cursor and arena uses t->alloc and leaves nothing live. */

#include "sm_test.h"

#include "model.h"
#include "native_internal.h"

#include "libdesktop/sys/info.h"
#include "libdesktop/sys/thread.h"
#include "libdesktop/sys/time.h"

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

enum
{
	TEXT_CAP = 32 * 1024
};

static bool text_inside(dd_string s, const uint8_t* base, size_t len)
{
	if (s.len == 0)
	{
		return true;
	}
	return s.p >= base && (size_t)(s.p - base) <= len && s.len <= len - (size_t)(s.p - base);
}

static void test_monitor_lifecycle_and_sample(dd_test* t)
{
	const sm_hardware* hw;
	sm_sample sample;
	DD_EXPECT(t, sm_monitor_initialize(t->alloc));
	hw = sm_monitor_hardware();
	DD_EXPECT(t, hw != NULL && hw->logical_cores > 0 && hw->system_drive != 0);
	memset(&sample, 0, sizeof sample);
	sm_monitor_sample(&sample);
	DD_EXPECT(t, sample.memory_total_bytes > 0);
	DD_EXPECT(t, sample.memory_load <= 100);
	DD_EXPECT(t, sample.cpu_percent >= 0.0);
	sm_monitor_shutdown();
}

/* A sample taken a measurable interval after the first has every logical processor's share, and rates that agree. */
static void test_sample_parts(dd_test* t)
{
	sm_sample sample;
	uint32_t i;
	sm_monitor_initialize(t->alloc);
	sys_sleep_ms(300);
	sm_monitor_sample(&sample);
	DD_EXPECT(t, sample.core_count == sm_monitor_hardware()->logical_cores || sample.core_count == SM_MAX_CORES);
	for (i = 0; i < sample.core_count && i < SM_MAX_CORES; ++i)
	{
		DD_EXPECT(t, sample.core_percent[i] <= 100);
	}
	DD_EXPECT(t, sample.network_received_per_second >= 0.0 && sample.network_sent_per_second >= 0.0);
	DD_EXPECT_NEAR(t, sample.network_bytes_per_second,
	               sample.network_received_per_second + sample.network_sent_per_second, 2.0);
	DD_EXPECT(t, sample.disk_read_per_second >= 0.0 && sample.disk_written_per_second >= 0.0);
	DD_EXPECT(t, sample.gpu_memory_total == 0 || sample.gpu_memory_used <= sample.gpu_memory_total);
	sm_monitor_shutdown();
}

/* The light listing: this process is in it as the full one has it, with its times. */
static void test_loads(dd_test* t)
{
	enum
	{
		RUNS = 20
	};
	const uint32_t self = sys_process_id();
	uint64_t created[2] = {0};
	uint64_t memory[2] = {0, 0};
	uint64_t total_ns = 0;
	size_t count = 0;
	uint32_t run;
	for (run = 0; run < RUNS + 1; ++run)
	{
		sm_cursor it;
		dd_error err;
		static sm_process batch[64];
		static uint8_t text[64 * 1024];
		size_t n = 0;
		const uint64_t start = sys_monotonic_ns();
		const dd_status opened = run == 0 ? sm_processes_open(&it, false, t->alloc, &err)
		                                  : sm_loads_open(&it, t->alloc, &err);
		DD_EXPECT(t, opened == DD_OK);
		count = 0;
		while (sm_processes_next(&it, batch, 64, dd_slice_u8_make(text, sizeof text), &n, &err) == DD_OK && n != 0)
		{
			size_t i;
			count += n;
			for (i = 0; i < n; ++i)
			{
				if (batch[i].pid == self)
				{
					created[run != 0] = batch[i].created;
					memory[run != 0] = (batch[i].counters & SM_PROCESS_HAS_MEMORY) != 0 ? batch[i].memory_bytes : 0;
					DD_EXPECT(t, batch[i].name.len != 0);
				}
			}
		}
		sm_cursor_close(&it);
		total_ns += run != 0 ? sys_monotonic_ns() - start : 0;
	}
	DD_EXPECT(t, created[0] != 0 && created[0] == created[1]);
	DD_EXPECT(t, memory[0] != 0 && memory[1] != 0);
	(void)fprintf(stdout, "the light listing: %u processes in %u us\n", (unsigned)count,
	              (unsigned)(total_ns / RUNS / 1000));
}

static void test_gpu_temperature(dd_test* t)
{
	sm_sample sample = {0};
	sm_record_gpu_temperature(&sample, 0.0);
	sm_record_gpu_temperature(&sample, 429496729.5);
	DD_EXPECT(t, sample.gpu_temperature_c == 0.0);
	sm_record_gpu_temperature(&sample, 48.9);
	sm_record_gpu_temperature(&sample, 103.2);
	sm_record_gpu_temperature(&sample, 61.0);
	DD_EXPECT_NEAR(t, 103.2, sample.gpu_temperature_c, 1e-9);
}

static void test_processes_cursor(dd_test* t)
{
	sm_cursor it;
	dd_error err;
	dd_slice_u8 text;
	sm_process batch[32];
	size_t total = 0;
	size_t got = 0;
	dd_status s;
	uint8_t prev_name[256] = {0};
	size_t prev_len = 0;
	uint32_t prev_pid = 0;
	const uint32_t own_pid = sys_process_id();
	bool own_counters = false;
#if defined(_WIN32)
	PROCESS_MEMORY_COUNTERS_EX2 own_memory = {.cb = sizeof own_memory, .PrivateWorkingSetSize = SIZE_MAX};
	const bool expect_private_memory = GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&own_memory,
	                                                        sizeof own_memory) &&
	                                   own_memory.PrivateWorkingSetSize != SIZE_MAX;
#endif

	memset(&it, 0, sizeof it);
	memset(&err, 0, sizeof err);
	text = dd_slice_u8_make((uint8_t*)dd_alloc(t->alloc, TEXT_CAP), TEXT_CAP);
	if (!DD_EXPECT(t, text.p != NULL))
	{
		return;
	}
	if (!DD_EXPECT_OK(t, sm_processes_open(&it, true, t->alloc, &err)))
	{
		dd_free(t->alloc, text.p, TEXT_CAP);
		return;
	}

	/* An empty text buffer returns DD_TOO_SMALL while processes remain. */
	if (it.count > 0)
	{
		s = sm_processes_next(&it, batch, 1, dd_slice_u8_make(NULL, 0), &got, &err);
		DD_EXPECT(t, s == DD_TOO_SMALL || s == DD_OK);
	}

	for (;;)
	{
		size_t i;
		s = sm_processes_next(&it, batch, sizeof batch / sizeof batch[0], text, &got, &err);
		if (!DD_EXPECT_OK(t, s) || got == 0)
		{
			break;
		}
		for (i = 0; i < got; ++i)
		{
			const dd_string prev = dd_string_make(prev_name, prev_len);
			DD_EXPECT(t, batch[i].pid != 0);
			DD_EXPECT(t, text_inside(batch[i].name, text.p, text.len));
			DD_EXPECT(t, text_inside(batch[i].path, text.p, text.len));
			if (batch[i].pid == own_pid)
			{
				const uint32_t mask = SM_PROCESS_HAS_CPU | SM_PROCESS_HAS_IO;
				own_counters = (batch[i].counters & mask) == mask;
#if defined(_WIN32)
				if (expect_private_memory)
				{
					DD_EXPECT(t, (batch[i].counters & SM_PROCESS_HAS_MEMORY) != 0);
					DD_EXPECT(t, batch[i].memory_bytes > 0 && batch[i].memory_bytes < batch[i].working_set);
				}
#endif
			}
			if (total > 0)
			{
				const int32_t order = sm_compare_folded(prev, batch[i].name);
				DD_EXPECT(t, order < 0 || (order == 0 && prev_pid <= batch[i].pid));
			}
			prev_len = batch[i].name.len < sizeof prev_name ? batch[i].name.len : sizeof prev_name;
			if (prev_len != 0)
			{
				memcpy(prev_name, batch[i].name.p, prev_len);
			}
			prev_pid = batch[i].pid;
			total += 1;
		}
	}
	DD_EXPECT(t, total > 0);
	DD_EXPECT(t, own_counters);
	const dd_status network_status = sm_process_network_status(&err);
	if (network_status != DD_OK)
	{
		dd_test_note(t, err.text);
	}
	sm_cursor_close(&it);
	sm_process_sampling_stop();
	dd_free(t->alloc, text.p, TEXT_CAP);
}

#if defined(_WIN32) || defined(__linux__)
static bool sample_process(dd_test* t, sm_cursor* cursor, uint32_t pid, sm_process* result)
{
	dd_error error = {0};
	if (!DD_EXPECT_OK(t, sm_processes_open(cursor, true, t->alloc, &error)))
	{
		return false;
	}
	uint8_t text[8192];
	for (;;)
	{
		size_t count;
		if (!DD_EXPECT_OK(t,
		                  sm_processes_next(cursor, result, 1, dd_slice_u8_make(text, sizeof text), &count, &error)) ||
		    count == 0)
		{
			return false;
		}
		if (result->pid == pid)
		{
			result->name = (dd_string){0};
			result->path = (dd_string){0};
			return true;
		}
	}
}

static bool sample_self(dd_test* t, sm_cursor* cursor, sm_process* result)
{
	return sample_process(t, cursor, sys_process_id(), result);
}

/* The process a test suspends and changes: one of its own, that only waits. */
typedef struct waiting_child
{
	uint32_t pid;
#if defined(_WIN32)
	PROCESS_INFORMATION info;
#endif
} waiting_child;

static bool start_child(waiting_child* child)
{
#if defined(_WIN32)
	STARTUPINFOW start = {.cb = sizeof start};
	wchar_t command[] = L"ping.exe -n 60 127.0.0.1";
	if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &start, &child->info))
	{
		return false;
	}
	child->pid = child->info.dwProcessId;
	return true;
#else
	const pid_t pid = fork();
	if (pid == 0)
	{
		(void)sleep(60);
		_exit(0);
	}
	child->pid = (uint32_t)pid;
	return pid > 0;
#endif
}

static void end_child(const waiting_child* child)
{
#if defined(_WIN32)
	(void)TerminateProcess(child->info.hProcess, 0);
	(void)WaitForSingleObject(child->info.hProcess, 5000);
	CloseHandle(child->info.hThread);
	CloseHandle(child->info.hProcess);
#else
	(void)kill((pid_t)child->pid, SIGKILL);
	(void)waitpid((pid_t)child->pid, NULL, 0);
#endif
}

/* The state a signal or a suspend leaves can take a moment to show. */
static bool reads_suspended(const sm_process* p, dd_arena* arena, bool suspended)
{
	for (int tries = 0; tries < 100; ++tries)
	{
		sm_process_details d;
		if (sm_read_process_details(p, arena, &d) && (d.has & SM_DETAIL_SUSPENDED) != 0 && d.suspended == suspended)
		{
			return true;
		}
#if defined(_WIN32)
		Sleep(10);
#else
		(void)usleep(10000);
#endif
	}
	return false;
}

/* What is read of a process, and what is done to one, on a child of the test's own. */
static void test_process_details_and_actions(dd_test* t)
{
	waiting_child child;
	sm_process p;
	sm_process self;
	sm_process_details d;
	sm_process_identity who;
	sm_cursor cursor;
	dd_arena arena;
	bool found;
	memset(&child, 0, sizeof child);
	if (!DD_EXPECT(t, start_child(&child)))
	{
		return;
	}
	dd_arena_init_growable(&arena, t->alloc, 0);
	found = sample_process(t, &cursor, child.pid, &p);
	sm_cursor_close(&cursor);
	if (DD_EXPECT(t, found) && DD_EXPECT(t, sm_read_process_details(&p, &arena, &d)))
	{
		DD_EXPECT(t, (d.has & SM_DETAIL_THREADS) != 0 && d.threads >= 1);
		DD_EXPECT(t, d.started.len != 0);
		DD_EXPECT(t, d.command_line.len != 0);
		DD_EXPECT(t, d.priority != SM_PRIORITY_UNKNOWN);
		DD_EXPECT(t, !d.suspended);

		DD_EXPECT(t, sm_suspend_process(&p, true, t->alloc) == NULL);
		DD_EXPECT(t, reads_suspended(&p, &arena, true));
		DD_EXPECT(t, sm_suspend_process(&p, false, t->alloc) == NULL);
		DD_EXPECT(t, reads_suspended(&p, &arena, false));

		DD_EXPECT(t, sm_set_process_priority(&p, SM_PRIORITY_BELOW_NORMAL, t->alloc) == NULL);
		DD_EXPECT(t, sm_read_process_details(&p, &arena, &d));
		DD_EXPECT_EQ_U64(t, SM_PRIORITY_BELOW_NORMAL, d.priority);
		DD_EXPECT(t, sm_set_process_priority(&p, SM_PRIORITY_REALTIME, t->alloc) != NULL);
		if (sm_has_efficiency_mode())
		{
			DD_EXPECT(t, sm_set_process_efficiency(&p, true, t->alloc) == NULL);
			DD_EXPECT(t, sm_read_process_details(&p, &arena, &d) && d.efficiency);
			DD_EXPECT(t, sm_set_process_efficiency(&p, false, t->alloc) == NULL);
			DD_EXPECT(t, sm_read_process_details(&p, &arena, &d) && !d.efficiency);
		}

#if defined(_WIN32)
		p.path = dd_string_cstr("C:\\Windows\\System32\\ping.exe");
#endif
		memset(&who, 0, sizeof who);
		sm_read_process_identity(&p, t->alloc, &who);
		DD_EXPECT(t, who.user[0] != '\0');
#if defined(_WIN32)
		DD_EXPECT_EQ_U64(t, SM_SIGNATURE_VALID, who.signature);
		DD_EXPECT(t, strstr(who.publisher, "Microsoft") != NULL);
#endif
		/* Another process under the same PID is not the one listed, and is left alone. */
		p.created += 1000000000;
		DD_EXPECT(t, sm_suspend_process(&p, true, t->alloc) != NULL);
		DD_EXPECT(t, !sm_read_process_details(&p, &arena, &d));
	}
	end_child(&child);

	found = sample_self(t, &cursor, &self);
	sm_cursor_close(&cursor);
	DD_EXPECT(t, found && sm_suspend_process(&self, true, t->alloc) != NULL);
	sm_process_sampling_stop();
	dd_arena_free(&arena);
}
#endif

#if defined(__linux__)
static void expect_listener_owner(dd_test* t, uint16_t port)
{
	char local[32];
	snprintf(local, sizeof local, "127.0.0.1:%u", (uint32_t)port);
	sm_cursor cursor = {0};
	bool found = false;
	if (DD_EXPECT_OK(t, sm_connections_open(&cursor, t->alloc, NULL)))
	{
		const sm_connection* rows = cursor.records;
		for (size_t i = 0; i < cursor.count; ++i)
		{
			if (dd_string_eq(rows[i].local_address, dd_string_cstr(local)) &&
			    dd_string_eq(rows[i].state, dd_string_cstr("LISTENING")))
			{
				DD_EXPECT_EQ_U64(t, sys_process_id(), rows[i].pid);
				found = true;
			}
		}
	}
	sm_cursor_close(&cursor);
	DD_EXPECT(t, found);
}

static void test_process_network_loopback(dd_test* t)
{
	const int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	const int sender = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	int receiver = -1;
	struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t len = sizeof address;
	sm_cursor before = {0};
	sm_cursor after = {0};
	if (DD_EXPECT(t, listener >= 0 && sender >= 0) &&
	    DD_EXPECT(t, bind(listener, (const struct sockaddr*)&address, len) == 0 && listen(listener, 1) == 0 &&
	                     getsockname(listener, (struct sockaddr*)&address, &len) == 0 &&
	                     connect(sender, (const struct sockaddr*)&address, len) == 0))
	{
		receiver = accept(listener, NULL, NULL);
		expect_listener_owner(t, ntohs(address.sin_port));
		sm_process prior;
		sm_process current;
		const struct timeval timeout = {.tv_sec = 1};
		if (DD_EXPECT(t,
		              receiver >= 0 && setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0) &&
		    DD_EXPECT(t, sample_self(t, &before, &prior)))
		{
			const uint8_t payload[4096] = {0};
			uint8_t received[sizeof payload];
			if (DD_EXPECT_EQ_I64(t, sizeof payload, send(sender, payload, sizeof payload, MSG_NOSIGNAL)) &&
			    DD_EXPECT_EQ_I64(t, sizeof payload, recv(receiver, received, sizeof received, MSG_WAITALL)) &&
			    DD_EXPECT(t, sample_self(t, &after, &current)))
			{
				const sm_process_usage rates = sm_process_rates(&current, &prior, UINT64_C(1000000000), 1);
				DD_EXPECT(t, rates.network_bytes_per_second >= (double)sizeof payload);
			}
		}
	}
	sm_cursor_close(&after);
	sm_cursor_close(&before);
	if (receiver >= 0)
	{
		close(receiver);
	}
	if (sender >= 0)
	{
		close(sender);
	}
	if (listener >= 0)
	{
		close(listener);
	}
}

/* The side that closes first keeps a TIME_WAIT socket, which the kernel describes without tcp_info. That socket must not
   fail the whole listing: this process's network counters are still read, and the status stays OK. */
static void test_process_network_time_wait(dd_test* t)
{
	const int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	int sender = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	int receiver = -1;
	struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t len = sizeof address;
	sm_cursor cursor = {0};
	if (DD_EXPECT(t, listener >= 0 && sender >= 0) &&
	    DD_EXPECT(t, bind(listener, (const struct sockaddr*)&address, len) == 0 && listen(listener, 1) == 0 &&
	                     getsockname(listener, (struct sockaddr*)&address, &len) == 0 &&
	                     connect(sender, (const struct sockaddr*)&address, len) == 0))
	{
		receiver = accept(listener, NULL, NULL);
		const struct timeval timeout = {.tv_sec = 1};
		if (DD_EXPECT(t, receiver >= 0 && setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0))
		{
			uint8_t byte = 0;
			close(sender);
			sender = -1;
			DD_EXPECT_EQ_I64(t, 0, recv(receiver, &byte, 1, 0));
			close(receiver);
			receiver = -1;

			sm_process self;
			if (DD_EXPECT(t, sample_self(t, &cursor, &self)))
			{
				DD_EXPECT(t, (self.counters & SM_PROCESS_HAS_NETWORK) != 0);
			}
			dd_error error = {0};
			DD_EXPECT_OK(t, sm_process_network_status(&error));
		}
	}
	sm_cursor_close(&cursor);
	if (receiver >= 0)
	{
		close(receiver);
	}
	if (sender >= 0)
	{
		close(sender);
	}
	if (listener >= 0)
	{
		close(listener);
	}
}
#elif defined(_WIN32)
static bool socket_address(SOCKET socket, struct sockaddr_in* address)
{
	*address = (struct sockaddr_in){.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	int length = sizeof *address;
	return bind(socket, (const struct sockaddr*)address, length) == 0 &&
	       getsockname(socket, (struct sockaddr*)address, &length) == 0;
}

static bool win_transfer(dd_test* t, SOCKET sender, SOCKET receiver, const struct sockaddr_in* dest, int bytes)
{
	char buffer[8192] = {0};
	const DWORD timeout = 1500;
	if (!DD_EXPECT(t, setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof timeout) == 0))
	{
		return false;
	}
	if (dest != NULL)
	{
		return DD_EXPECT_EQ_I64(t, bytes,
		                        sendto(sender, buffer, bytes, 0, (const struct sockaddr*)dest, sizeof *dest)) &&
		       DD_EXPECT_EQ_I64(t, bytes, recv(receiver, buffer, sizeof buffer, 0));
	}
	return DD_EXPECT_EQ_I64(t, bytes, send(sender, buffer, bytes, 0)) &&
	       DD_EXPECT_EQ_I64(t, bytes, recv(receiver, buffer, bytes, MSG_WAITALL));
}

static void expect_win_network_delta(dd_test* t, const sm_process* before, int bytes)
{
	const ULONGLONG deadline = GetTickCount64() + 4000;
	uint64_t received = 0;
	do
	{
		sm_cursor cursor = {0};
		sm_process after = {0};
		const bool listed = sample_self(t, &cursor, &after);
		sm_cursor_close(&cursor);
		if (!listed)
		{
			return;
		}
		if ((after.counters & SM_PROCESS_HAS_NETWORK) != 0 && after.network_bytes >= before->network_bytes)
		{
			received = after.network_bytes - before->network_bytes;
		}
		if (received >= (uint64_t)bytes)
		{
			break;
		}
		Sleep(100);
	} while (GetTickCount64() < deadline);
	DD_EXPECT_NEAR(t, (double)bytes, (double)received, 32.0);
}

static void test_process_network_loopback(dd_test* t)
{
	WSADATA wsa;
	if (!DD_EXPECT(t, WSAStartup(MAKEWORD(2, 2), &wsa) == 0))
	{
		return;
	}
	const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	const SOCKET sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	const SOCKET udp_in = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	const SOCKET udp_out = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	const SOCKET later_sender = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	SOCKET receiver = INVALID_SOCKET;
	SOCKET later_receiver = INVALID_SOCKET;
	struct sockaddr_in tcp_address;
	struct sockaddr_in udp_address;
	sm_cursor cursor = {0};
	sm_process before = {0};
	if (DD_EXPECT(t, listener != INVALID_SOCKET && sender != INVALID_SOCKET && udp_in != INVALID_SOCKET &&
	                     udp_out != INVALID_SOCKET && later_sender != INVALID_SOCKET) &&
	    DD_EXPECT(t, socket_address(listener, &tcp_address) && listen(listener, 1) == 0 &&
	                     connect(sender, (const struct sockaddr*)&tcp_address, sizeof tcp_address) == 0))
	{
		receiver = accept(listener, NULL, NULL);
		if (DD_EXPECT(t, receiver != INVALID_SOCKET) && DD_EXPECT(t, sample_self(t, &cursor, &before)))
		{
			dd_error error = {0};
			const dd_status status = sm_process_network_status(&error);
			if (status == DD_ACCESS_DENIED)
			{
				dd_test_skip(t, error.text);
			}
			else if (DD_EXPECT_OK(t, status) && DD_EXPECT(t, (before.counters & SM_PROCESS_HAS_NETWORK) != 0) &&
			         DD_EXPECT(t, socket_address(udp_in, &udp_address)) &&
			         win_transfer(t, udp_out, udp_in, &udp_address, 678))
			{
				expect_win_network_delta(t, &before, 1356);
				if (win_transfer(t, sender, receiver, NULL, 1234))
				{
					expect_win_network_delta(t, &before, 3824);
				}
				if (DD_EXPECT(t, connect(later_sender, (const struct sockaddr*)&tcp_address, sizeof tcp_address) == 0))
				{
					later_receiver = accept(listener, NULL, NULL);
					if (DD_EXPECT(t, later_receiver != INVALID_SOCKET) &&
					    win_transfer(t, later_sender, later_receiver, NULL, 1777))
					{
						expect_win_network_delta(t, &before, 7378);
					}
				}
			}
		}
	}
	sm_cursor_close(&cursor);
	sm_process_sampling_stop();
	const SOCKET sockets[] = {later_receiver, later_sender, receiver, udp_out, udp_in, sender, listener};
	for (size_t i = 0; i < sizeof sockets / sizeof sockets[0]; ++i)
	{
		if (sockets[i] != INVALID_SOCKET)
		{
			(void)closesocket(sockets[i]);
		}
	}
	(void)WSACleanup();
}
#endif

static void test_modules_cursor(dd_test* t)
{
	sm_cursor proc_it;
	dd_error err;
	dd_slice_u8 text;
	sm_process procs[32];
	uint32_t pids[32];
	size_t pid_count = 0;
	size_t p;
	bool inspected = false;

	memset(&proc_it, 0, sizeof proc_it);
	memset(&err, 0, sizeof err);
	text = dd_slice_u8_make((uint8_t*)dd_alloc(t->alloc, TEXT_CAP), TEXT_CAP);
	if (!DD_EXPECT(t, text.p != NULL))
	{
		return;
	}
	if (DD_EXPECT_OK(t, sm_processes_open(&proc_it, false, t->alloc, &err)))
	{
		size_t got = 0;
		if (DD_EXPECT_OK(t, sm_processes_next(&proc_it, procs, 32, text, &got, &err)))
		{
			size_t i;
			for (i = 0; i < got; ++i)
			{
				pids[pid_count++] = procs[i].pid;
			}
		}
		sm_cursor_close(&proc_it);
	}

	for (p = 0; p < pid_count && !inspected; ++p)
	{
		sm_cursor mod_it;
		sm_module mods[16];
		size_t got = 0;
		memset(&mod_it, 0, sizeof mod_it);
		if (sm_modules_open(&mod_it, pids[p], t->alloc, &err) == DD_OK)
		{
			while (sm_modules_next(&mod_it, mods, 16, text, &got, &err) == DD_OK && got > 0)
			{
				size_t i;
				for (i = 0; i < got; ++i)
				{
					DD_EXPECT(t, mods[i].name.len > 0);
					DD_EXPECT(t, text_inside(mods[i].name, text.p, text.len));
					DD_EXPECT(t, text_inside(mods[i].path, text.p, text.len));
				}
				inspected = true;
			}
			sm_cursor_close(&mod_it);
		}
	}
	DD_EXPECT(t, inspected);
	dd_free(t->alloc, text.p, TEXT_CAP);
}

#if defined(__linux__)
static dd_status modules_with_allocator(dd_test* t, const dd_allocator* alloc, void* ctx)
{
	(void)ctx;
	sm_cursor it = {0};
	const dd_status status = sm_modules_open(&it, sys_process_id(), alloc, NULL);
	if (status == DD_OK)
	{
		DD_EXPECT(t, it.count > 0);
	}
	else
	{
		DD_EXPECT_STATUS(t, DD_NO_MEMORY, status);
		DD_EXPECT(t, it.records == NULL && it.count == 0);
	}
	sm_cursor_close(&it);
	return status;
}

static void test_modules_allocation_failure(dd_test* t)
{
	dd_test_refuse_each(t, modules_with_allocator, NULL);
}
#endif

static void test_connections_cursor_and_owners(dd_test* t)
{
	sm_cursor it;
	dd_error err;
	dd_slice_u8 text;
	sm_connection batch[8];
	size_t got = 0;

	memset(&it, 0, sizeof it);
	memset(&err, 0, sizeof err);
	text = dd_slice_u8_make((uint8_t*)dd_alloc(t->alloc, TEXT_CAP), TEXT_CAP);
	if (!DD_EXPECT(t, text.p != NULL))
	{
		return;
	}
	if (DD_EXPECT_OK(t, sm_connections_open(&it, t->alloc, &err)))
	{
		for (;;)
		{
			size_t i;
			const dd_status s = sm_connections_next(&it, batch, sizeof batch / sizeof batch[0], text, &got, &err);
			if (!DD_EXPECT_OK(t, s) || got == 0)
			{
				break;
			}
			for (i = 0; i < got; ++i)
			{
				const sm_connection* c = &batch[i];
				DD_EXPECT(t, c->protocol.len > 0);
				DD_EXPECT(t, c->local_address.len > 0);
				DD_EXPECT(t, text_inside(c->protocol, text.p, text.len));
				DD_EXPECT(t, text_inside(c->local_address, text.p, text.len));
				DD_EXPECT(t, text_inside(c->remote_address, text.p, text.len));
				DD_EXPECT(t, text_inside(c->state, text.p, text.len));
				DD_EXPECT(t, text_inside(c->process_name, text.p, text.len));
				if (c->process_name.len > 0)
				{
					DD_EXPECT(t, memchr(c->process_name.p, 0, c->process_name.len) == NULL);
				}
			}
		}
	}
	sm_cursor_close(&it);
	dd_free(t->alloc, text.p, TEXT_CAP);
}

static void test_windows_cursor(dd_test* t)
{
	sm_cursor it;
	dd_error err;
	dd_slice_u8 text;
	sm_window batch[16];
	size_t total = 0;
	size_t got = 0;

	memset(&it, 0, sizeof it);
	memset(&err, 0, sizeof err);
	text = dd_slice_u8_make((uint8_t*)dd_alloc(t->alloc, TEXT_CAP), TEXT_CAP);
	if (!DD_EXPECT(t, text.p != NULL))
	{
		return;
	}
	if (DD_EXPECT_OK(t, sm_windows_open(&it, t->alloc, &err)))
	{
		while (DD_EXPECT_OK(t, sm_windows_next(&it, batch, sizeof batch / sizeof batch[0], text, &got, &err)) &&
		       got > 0)
		{
			size_t i;
			for (i = 0; i < got; ++i)
			{
				DD_EXPECT(t, batch[i].window_id != 0);
				DD_EXPECT(t, batch[i].pid != 0);
				DD_EXPECT(t, text_inside(batch[i].title, text.p, text.len));
				DD_EXPECT(t, text_inside(batch[i].class_name, text.p, text.len));
				total += 1;
			}
		}
	}
	if (!sm_lists_windows())
	{
		DD_EXPECT_EQ_U64(t, 0, total);
	}
	sm_cursor_close(&it);
	dd_free(t->alloc, text.p, TEXT_CAP);
}

static void test_system_summary(dd_test* t)
{
	dd_arena arena;
	const sm_hardware* hw;
	sm_summary summary;
	size_t i;
	bool has_os = false;

	DD_EXPECT(t, sm_monitor_initialize(t->alloc));
	hw = sm_monitor_hardware();
	dd_arena_init_growable(&arena, t->alloc, 0);
	memset(&summary, 0, sizeof summary);
	if (DD_EXPECT_OK(t, sm_system_summary(hw, &arena, &summary)))
	{
		DD_EXPECT(t, summary.len >= 3);
		for (i = 0; i < summary.len; ++i)
		{
			DD_EXPECT(t, summary.p[i].label.len > 0);
			DD_EXPECT(t, summary.p[i].value.len > 0);
			DD_EXPECT(t, memchr(summary.p[i].value.p, 0, summary.p[i].value.len) == NULL);
			if (dd_string_eq(summary.p[i].label, dd_string_cstr("OS Version")) ||
			    dd_string_eq(summary.p[i].label, dd_string_cstr("Operating System")))
			{
				has_os = true;
			}
		}
		DD_EXPECT(t, has_os);
	}
	dd_arena_free(&arena);
	sm_monitor_shutdown();
}

static const dd_test_case monitoring_cases[] = {
	{"monitor_lifecycle_and_sample", test_monitor_lifecycle_and_sample},
	{"sample_parts", test_sample_parts},
	{"loads", test_loads},
	{"gpu_temperature", test_gpu_temperature},
	{"processes_cursor", test_processes_cursor},
#if defined(_WIN32) || defined(__linux__)
	{"process_network_loopback", test_process_network_loopback},
	{"process_details_and_actions", test_process_details_and_actions},
#endif
#if defined(__linux__)
	{"process_network_time_wait", test_process_network_time_wait},
#endif
	{"modules_cursor", test_modules_cursor},
#if defined(__linux__)
	{"modules_allocation_failure", test_modules_allocation_failure},
#endif
	{"connections_cursor_and_owners", test_connections_cursor_and_owners},
	{"windows_cursor", test_windows_cursor},
	{"system_summary", test_system_summary},
};

const dd_test_suite sm_monitoring_suite = {"monitoring", monitoring_cases,
                                           sizeof monitoring_cases / sizeof monitoring_cases[0]};
