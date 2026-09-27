/* One process on Windows: what the details list shows of it, and what the row's menu does to it short of ending it. Each
   call opens the process again and checks that it is still the one that was listed. */

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "native_internal.h"

#include <windows.h>
#include <winternl.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <mscat.h>

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* In ntdll and its import library, but in no header. */
NTSTATUS NTAPI NtSuspendProcess(HANDLE process);
NTSTATUS NTAPI NtResumeProcess(HANDLE process);

enum
{
	SM_COMMAND_LINE_INFORMATION = 60, /* ProcessCommandLineInformation */
	SM_THREAD_WAITING = 5,            /* KTHREAD_STATE's Waiting, and KWAIT_REASON's Suspended */
	SM_THREAD_SUSPENDED = 5
};

/* The process with the access asked for, or null, with what to tell the user. */
static HANDLE open_listed(const sm_process* process, const DWORD access, const char** failed)
{
	const HANDLE handle = OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process->pid);
	FILETIME created;
	FILETIME exited;
	FILETIME kernel;
	FILETIME user;
	DWORD exit_code = 0;
	if (handle == NULL)
	{
		*failed = GetLastError() == ERROR_INVALID_PARAMETER ? "The process has already exited."
		                                                    : "Could not open the process. Access may be denied.";
		return NULL;
	}
	if (process->created == 0 || !GetExitCodeProcess(handle, &exit_code) || exit_code != STILL_ACTIVE ||
	    !GetProcessTimes(handle, &created, &exited, &kernel, &user) ||
	    (((uint64_t)created.dwHighDateTime << 32) | created.dwLowDateTime) != process->created)
	{
		CloseHandle(handle);
		*failed = "The process has exited since the list was refreshed.";
		return NULL;
	}
	*failed = NULL;
	return handle;
}

const char* sm_suspend_process(const sm_process* process, const bool suspend, const dd_allocator* alloc)
{
	const char* failed;
	(void)alloc;
	if (process->pid == GetCurrentProcessId())
	{
		return "SysMate cannot suspend itself.";
	}
	const HANDLE handle = open_listed(process, PROCESS_SUSPEND_RESUME, &failed);
	if (handle == NULL)
	{
		return failed;
	}
	const NTSTATUS status = suspend ? NtSuspendProcess(handle) : NtResumeProcess(handle);
	CloseHandle(handle);
	return status >= 0 ? NULL : suspend ? "The process could not be suspended." : "The process could not be resumed.";
}

const char* sm_set_process_priority(const sm_process* process, const sm_priority priority, const dd_allocator* alloc)
{
	DWORD value = NORMAL_PRIORITY_CLASS;
	const char* failed;
	(void)alloc;
	switch (priority)
	{
	case SM_PRIORITY_LOW: value = IDLE_PRIORITY_CLASS; break;
	case SM_PRIORITY_BELOW_NORMAL: value = BELOW_NORMAL_PRIORITY_CLASS; break;
	case SM_PRIORITY_NORMAL: break;
	case SM_PRIORITY_ABOVE_NORMAL: value = ABOVE_NORMAL_PRIORITY_CLASS; break;
	case SM_PRIORITY_HIGH: value = HIGH_PRIORITY_CLASS; break;
	case SM_PRIORITY_UNKNOWN:
	case SM_PRIORITY_REALTIME: return "That priority cannot be set.";
	}
	const HANDLE handle = open_listed(process, PROCESS_SET_INFORMATION, &failed);
	if (handle == NULL)
	{
		return failed;
	}
	const bool set = SetPriorityClass(handle, value) != FALSE;
	CloseHandle(handle);
	return set ? NULL : "The priority could not be changed.";
}

bool sm_has_efficiency_mode(void)
{
	return true;
}

const char* sm_set_process_efficiency(const sm_process* process, const bool on, const dd_allocator* alloc)
{
	PROCESS_POWER_THROTTLING_STATE state;
	const char* failed;
	(void)alloc;
	const HANDLE handle = open_listed(process, PROCESS_SET_INFORMATION, &failed);
	if (handle == NULL)
	{
		return failed;
	}
	memset(&state, 0, sizeof state);
	state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
	state.ControlMask = on ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
	state.StateMask = state.ControlMask;
	/* The pair Task Manager sets; off gives both back to Windows. */
	const bool set = SetProcessInformation(handle, ProcessPowerThrottling, &state, sizeof state) &&
	                 SetPriorityClass(handle, on ? IDLE_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
	CloseHandle(handle);
	return set ? NULL : "Efficiency mode could not be changed.";
}

/* ---- The details --------------------------------------------------------------------------------------------------- */

static uint32_t priority_of(const HANDLE handle)
{
	switch (GetPriorityClass(handle))
	{
	case IDLE_PRIORITY_CLASS: return SM_PRIORITY_LOW;
	case BELOW_NORMAL_PRIORITY_CLASS: return SM_PRIORITY_BELOW_NORMAL;
	case NORMAL_PRIORITY_CLASS: return SM_PRIORITY_NORMAL;
	case ABOVE_NORMAL_PRIORITY_CLASS: return SM_PRIORITY_ABOVE_NORMAL;
	case HIGH_PRIORITY_CLASS: return SM_PRIORITY_HIGH;
	case REALTIME_PRIORITY_CLASS: return SM_PRIORITY_REALTIME;
	default: return SM_PRIORITY_UNKNOWN;
	}
}

static dd_string command_line_of(const HANDLE handle, dd_arena* scratch, dd_arena* arena)
{
	ULONG size = 0;
	(void)NtQueryInformationProcess(handle, (PROCESSINFOCLASS)SM_COMMAND_LINE_INFORMATION, NULL, 0, &size);
	if (size < sizeof(UNICODE_STRING) || size > 1024 * 1024)
	{
		return dd_string_make(NULL, 0);
	}
	UNICODE_STRING* text = dd_arena_alloc(scratch, size, _Alignof(UNICODE_STRING));
	if (text == NULL ||
	    NtQueryInformationProcess(handle, (PROCESSINFOCLASS)SM_COMMAND_LINE_INFORMATION, text, size, &size) < 0)
	{
		return dd_string_make(NULL, 0);
	}
	return sm_win_lighting_text(arena, text->Buffer, text->Length / sizeof(wchar_t));
}

/* One listing of every process and thread, or null. */
static uint8_t* system_processes(dd_arena* arena)
{
	ULONG size = 512 * 1024;
	for (int attempt = 0; attempt < 6; ++attempt)
	{
		const ULONG capacity = size + 64 * 1024;
		uint8_t* buffer = dd_arena_alloc(arena, capacity, 16);
		if (buffer == NULL)
		{
			return NULL;
		}
		if (NtQuerySystemInformation(SystemProcessInformation, buffer, capacity, &size) >= 0)
		{
			return buffer;
		}
	}
	return NULL;
}

/* A record's head as Windows lays it out: winternl.h names only some of its fields. */
typedef struct sm_system_process
{
	ULONG next;
	ULONG threads;
	LARGE_INTEGER private_working_set;
	ULONG hard_faults;
	ULONG threads_most;
	ULONGLONG cycles;
	LARGE_INTEGER created;
	LARGE_INTEGER user;
	LARGE_INTEGER kernel;
	UNICODE_STRING name;
	LONG priority;
	HANDLE pid;
	HANDLE parent_pid;
	ULONG handles;
	ULONG session;
	ULONG_PTR key;
	SIZE_T virtual_most;
	SIZE_T virtual_size;
	ULONG faults;
	SIZE_T working_set_most;
	SIZE_T working_set;
	SIZE_T quotas[4];
	SIZE_T pagefile;
	SIZE_T pagefile_most;
	SIZE_T private_pages;
	LARGE_INTEGER operations[3];
	LARGE_INTEGER transferred[3]; /* read, written, other */
} sm_system_process;

_Static_assert(offsetof(sm_system_process, name) == offsetof(SYSTEM_PROCESS_INFORMATION, ImageName) &&
                   offsetof(sm_system_process, pid) == offsetof(SYSTEM_PROCESS_INFORMATION, UniqueProcessId) &&
                   offsetof(sm_system_process, working_set) == offsetof(SYSTEM_PROCESS_INFORMATION, WorkingSetSize) &&
                   sizeof(sm_system_process) == sizeof(SYSTEM_PROCESS_INFORMATION),
               "the record's layout");

dd_status sm_snapshot_loads(dd_arena* arena, sm_process_slice* out)
{
	const uint8_t* buffer = system_processes(arena);
	sm_list result;
	sm_list_init(&result, sizeof(sm_process), _Alignof(sm_process));
	out->p = NULL;
	out->len = 0;
	if (buffer == NULL)
	{
		return DD_IO;
	}
	for (size_t at = 0;;)
	{
		const sm_system_process* info = (const sm_system_process*)(const void*)(buffer + at);
		if (info->pid != NULL)
		{
			sm_process* p = (sm_process*)(void*)sm_list_push(arena, &result);
			if (p == NULL)
			{
				return DD_NO_MEMORY;
			}
			memset(p, 0, sizeof *p);
			p->pid = (uint32_t)(uintptr_t)info->pid;
			p->parent_pid = (uint32_t)(uintptr_t)info->parent_pid;
			p->counters = SM_PROCESS_HAS_CPU | SM_PROCESS_HAS_IO | SM_PROCESS_HAS_MEMORY | SM_PROCESS_HAS_WORKING_SET;
			p->created = (uint64_t)info->created.QuadPart;
			p->name = sm_win_lighting_text(arena, info->name.Buffer, info->name.Length / sizeof(wchar_t));
			p->working_set = info->working_set;
			p->memory_bytes = (uint64_t)info->private_working_set.QuadPart;
			p->cpu_ns = (uint64_t)(info->user.QuadPart + info->kernel.QuadPart) * 100;
			p->io_bytes = (uint64_t)(info->transferred[0].QuadPart + info->transferred[1].QuadPart);
		}
		if (info->next == 0)
		{
			break;
		}
		at += info->next;
	}
	out->p = (sm_process*)(void*)result.items;
	out->len = result.count;
	return DD_OK;
}

/* The counts and the threads' states, which one listing of the whole system gives, and no single process's does. */
static void read_threads(const uint32_t pid, dd_arena* scratch, sm_process_details* out)
{
	const uint8_t* buffer = system_processes(scratch);
	if (buffer == NULL)
	{
		return;
	}
	for (size_t at = 0;;)
	{
		const SYSTEM_PROCESS_INFORMATION* info = (const SYSTEM_PROCESS_INFORMATION*)(const void*)(buffer + at);
		if ((uint32_t)(uintptr_t)info->UniqueProcessId == pid)
		{
			const SYSTEM_THREAD_INFORMATION* threads = (const SYSTEM_THREAD_INFORMATION*)(const void*)(info + 1);
			bool suspended = info->NumberOfThreads != 0;
			for (ULONG i = 0; i < info->NumberOfThreads && suspended; ++i)
			{
				suspended = threads[i].ThreadState == SM_THREAD_WAITING && threads[i].WaitReason == SM_THREAD_SUSPENDED;
			}
			out->threads = info->NumberOfThreads;
			out->handles = info->HandleCount;
			out->suspended = suspended;
			out->has |= SM_DETAIL_THREADS | SM_DETAIL_HANDLES | SM_DETAIL_SUSPENDED;
			return;
		}
		if (info->NextEntryOffset == 0)
		{
			return;
		}
		at += info->NextEntryOffset;
	}
}

static dd_string services_of(const uint32_t pid, dd_arena* scratch, dd_arena* arena)
{
	const SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
	char text[1024];
	size_t length = 0;
	DWORD needed = 0;
	DWORD count = 0;
	DWORD resume = 0;
	if (manager == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	(void)EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, NULL, 0, &needed, &count,
	                            &resume, NULL);
	const DWORD capacity = needed + 16 * 1024;
	uint8_t* buffer = dd_arena_alloc(scratch, capacity, 16);
	resume = 0;
	if (buffer == NULL || !EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, buffer,
	                                             capacity, &needed, &count, &resume, NULL))
	{
		count = 0;
	}
	const ENUM_SERVICE_STATUS_PROCESSW* services = (const ENUM_SERVICE_STATUS_PROCESSW*)(const void*)buffer;
	for (DWORD i = 0; i < count; ++i)
	{
		if (services[i].ServiceStatusProcess.dwProcessId != pid)
		{
			continue;
		}
		const dd_string name = sm_win_lighting_text(scratch, services[i].lpDisplayName,
		                                            wcslen(services[i].lpDisplayName));
		if (name.len == 0 || name.len + 2 > sizeof text - length)
		{
			continue;
		}
		if (length != 0)
		{
			text[length++] = ',';
			text[length++] = ' ';
		}
		memcpy(text + length, name.p, name.len);
		length += name.len;
	}
	CloseServiceHandle(manager);
	return length != 0 ? dd_arena_string(arena, dd_string_make((const uint8_t*)text, length)) : dd_string_make(NULL, 0);
}

static dd_string started_text(const uint64_t created, dd_arena* arena)
{
	const FILETIME time = {.dwLowDateTime = (DWORD)created, .dwHighDateTime = (DWORD)(created >> 32)};
	SYSTEMTIME utc;
	SYSTEMTIME local;
	char text[64];
	if (created == 0 || !FileTimeToSystemTime(&time, &utc) || !SystemTimeToTzSpecificLocalTime(NULL, &utc, &local))
	{
		return dd_string_make(NULL, 0);
	}
	(void)snprintf(text, sizeof text, "%04u-%02u-%02u %02u:%02u:%02u", local.wYear, local.wMonth, local.wDay,
	               local.wHour, local.wMinute, local.wSecond);
	return sm_text(arena, text);
}

bool sm_read_process_details(const sm_process* process, dd_arena* arena, sm_process_details* out)
{
	PROCESS_POWER_THROTTLING_STATE throttling;
	const char* failed = NULL;
	dd_arena scratch;
	memset(out, 0, sizeof *out);
	const HANDLE handle = process->created != 0 ? open_listed(process, 0, &failed) : NULL;
	if (handle == NULL && process->created != 0)
	{
		return false;
	}
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	if (handle != NULL)
	{
		out->started = started_text(process->created, arena);
		out->priority = priority_of(handle);
		memset(&throttling, 0, sizeof throttling);
		throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
		if (GetProcessInformation(handle, ProcessPowerThrottling, &throttling, sizeof throttling))
		{
			out->has |= SM_DETAIL_EFFICIENCY;
			out->efficiency = (throttling.ControlMask & throttling.StateMask &
			                   PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0;
		}
		out->command_line = command_line_of(handle, &scratch, arena);
		CloseHandle(handle);
	}
	/* A protected process is not opened, but the system still says this much of it. */
	read_threads(process->pid, &scratch, out);
	out->services = services_of(process->pid, &scratch, arena);
	dd_arena_free(&scratch);
	return true;
}

/* ---- Who runs it, and who signed it -------------------------------------------------------------------------------- */

static void fixed_text(const wchar_t* text, char* out, const size_t capacity)
{
	if (WideCharToMultiByte(CP_UTF8, 0, text, -1, out, (int)capacity, NULL, NULL) == 0)
	{
		out[0] = '\0';
	}
}

static void read_user(const HANDLE process, char* out, const size_t capacity)
{
	union
	{
		TOKEN_USER user;
		uint8_t bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
	} token_user;
	HANDLE token = NULL;
	DWORD size = 0;
	wchar_t name[256];
	wchar_t domain[256];
	wchar_t text[514];
	DWORD name_size = sizeof name / sizeof name[0];
	DWORD domain_size = sizeof domain / sizeof domain[0];
	SID_NAME_USE use;
	if (!OpenProcessToken(process, TOKEN_QUERY, &token))
	{
		return;
	}
	const bool read = GetTokenInformation(token, TokenUser, &token_user, sizeof token_user, &size) != FALSE;
	CloseHandle(token);
	if (read && LookupAccountSidW(NULL, token_user.user.User.Sid, name, &name_size, domain, &domain_size, &use))
	{
		(void)swprintf(text, sizeof text / sizeof text[0], domain[0] != L'\0' ? L"%ls\\%ls" : L"%ls%ls", domain, name);
		fixed_text(text, out, capacity);
	}
}

/* Runs one trust check and, where it holds, takes the signer's name. */
static LONG verify(WINTRUST_DATA* data, char* publisher, const size_t capacity)
{
	GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
	data->cbStruct = sizeof *data;
	data->dwUIChoice = WTD_UI_NONE;
	data->fdwRevocationChecks = WTD_REVOKE_NONE;
	data->dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
	data->dwStateAction = WTD_STATEACTION_VERIFY;
	const LONG result = WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, data);
	CRYPT_PROVIDER_DATA* provider = result == ERROR_SUCCESS ? WTHelperProvDataFromStateData(data->hWVTStateData) : NULL;
	CRYPT_PROVIDER_SGNR* signer = provider != NULL ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : NULL;
	CRYPT_PROVIDER_CERT* certificate = signer != NULL ? WTHelperGetProvCertFromChain(signer, 0) : NULL;
	if (certificate != NULL)
	{
		wchar_t name[256];
		if (CertGetNameStringW(certificate->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, name,
		                       sizeof name / sizeof name[0]) > 1)
		{
			fixed_text(name, publisher, capacity);
		}
	}
	data->dwStateAction = WTD_STATEACTION_CLOSE;
	(void)WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, data);
	return result;
}

/* Windows's own programs carry no signature: a signed catalogue lists their hashes. */
static bool verify_catalog(const wchar_t* path, const HANDLE file, char* publisher, const size_t capacity)
{
	HCATADMIN admin = NULL;
	BYTE hash[64];
	DWORD hash_size = sizeof hash;
	wchar_t tag[2 * sizeof hash + 1];
	bool valid = false;
	if (!CryptCATAdminAcquireContext2(&admin, NULL, BCRYPT_SHA256_ALGORITHM, NULL, 0))
	{
		return false;
	}
	if (CryptCATAdminCalcHashFromFileHandle2(admin, file, &hash_size, hash, 0))
	{
		HCATINFO catalog = CryptCATAdminEnumCatalogFromHash(admin, hash, hash_size, 0, NULL);
		CATALOG_INFO info;
		memset(&info, 0, sizeof info);
		info.cbStruct = sizeof info;
		if (catalog != NULL && CryptCATCatalogInfoFromContext(catalog, &info, 0))
		{
			WINTRUST_CATALOG_INFO member;
			WINTRUST_DATA data;
			for (DWORD i = 0; i < hash_size; ++i)
			{
				(void)swprintf(tag + (size_t)i * 2, 3, L"%02X", hash[i]);
			}
			memset(&member, 0, sizeof member);
			member.cbStruct = sizeof member;
			member.pcwszCatalogFilePath = info.wszCatalogFile;
			member.pcwszMemberTag = tag;
			member.pcwszMemberFilePath = path;
			member.hMemberFile = file;
			member.pbCalculatedFileHash = hash;
			member.cbCalculatedFileHash = hash_size;
			member.hCatAdmin = admin;
			memset(&data, 0, sizeof data);
			data.dwUnionChoice = WTD_CHOICE_CATALOG;
			data.pCatalog = &member;
			valid = verify(&data, publisher, capacity) == ERROR_SUCCESS;
		}
		if (catalog != NULL)
		{
			CryptCATAdminReleaseCatalogContext(admin, catalog, 0);
		}
	}
	CryptCATAdminReleaseContext(admin, 0);
	return valid;
}

static void read_signature(const dd_string path, const dd_allocator* alloc, sm_process_identity* out)
{
	dd_arena scratch;
	const int length = path.len != 0 && path.len < 32768
	                       ? MultiByteToWideChar(CP_UTF8, 0, (const char*)path.p, (int)path.len, NULL, 0)
	                       : 0;
	if (length <= 0)
	{
		return;
	}
	dd_arena_init_growable(&scratch, alloc, 0);
	wchar_t* wide = dd_arena_array(&scratch, (size_t)length + 1, sizeof *wide, _Alignof(wchar_t));
	if (wide != NULL)
	{
		(void)MultiByteToWideChar(CP_UTF8, 0, (const char*)path.p, (int)path.len, wide, length);
		wide[length] = L'\0';
		const HANDLE file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0,
		                                NULL);
		if (file != INVALID_HANDLE_VALUE)
		{
			WINTRUST_FILE_INFO info;
			WINTRUST_DATA data;
			memset(&info, 0, sizeof info);
			info.cbStruct = sizeof info;
			info.pcwszFilePath = wide;
			info.hFile = file;
			memset(&data, 0, sizeof data);
			data.dwUnionChoice = WTD_CHOICE_FILE;
			data.pFile = &info;
			const LONG result = verify(&data, out->publisher, sizeof out->publisher);
			if (result == ERROR_SUCCESS || verify_catalog(wide, file, out->publisher, sizeof out->publisher))
			{
				out->signature = SM_SIGNATURE_VALID;
			}
			else
			{
				out->signature = result == TRUST_E_NOSIGNATURE || result == TRUST_E_SUBJECT_FORM_UNKNOWN ||
				                         result == TRUST_E_PROVIDER_UNKNOWN
				                     ? SM_SIGNATURE_NONE
				                     : SM_SIGNATURE_INVALID;
			}
			CloseHandle(file);
		}
	}
	dd_arena_free(&scratch);
}

void sm_read_process_identity(const sm_process* process, const dd_allocator* alloc, sm_process_identity* out)
{
	const char* failed;
	memset(out, 0, sizeof *out);
	const HANDLE handle = open_listed(process, 0, &failed);
	if (handle != NULL)
	{
		read_user(handle, out->user, sizeof out->user);
		CloseHandle(handle);
	}
	read_signature(process->path, alloc, out);
}
