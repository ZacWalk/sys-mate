/* What Windows starts at sign-in - the Run keys and the Startup folders - and the Recycle Bin. Whether an item is on is
   kept where Task Manager and Settings keep it, so all three agree. */
#define WIN32_LEAN_AND_MEAN
#include "native_internal.h"

#include "libdesktop/sys/path.h"

#include <windows.h>

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <string.h>
#include <wchar.h>

enum
{
	RUN_NAME = 16384, /* the longest name a registry value can have, with its terminator */
	RUN_COMMAND = 65536,
	APPROVED_BYTES = 12,
	STARTUP_BATCH = 32,
	STARTUP_NAMES = 16384
};

#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define APPROVED_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\"

typedef struct sm_startup_place
{
	const char* location;
	const wchar_t* approved;
	bool machine; /* for all users: changing it needs administrator rights */
	bool folder;
	REGSAM view;
} sm_startup_place;

static const sm_startup_place places[] = {
	{"Registry", APPROVED_KEY L"Run", false, false, KEY_WOW64_64KEY},
	{"Registry, all users", APPROVED_KEY L"Run", true, false, KEY_WOW64_64KEY},
	{"Registry, all users (32-bit)", APPROVED_KEY L"Run32", true, false, KEY_WOW64_32KEY},
	{"Startup folder", APPROVED_KEY L"StartupFolder", false, true, 0},
	{"Startup folder, all users", APPROVED_KEY L"StartupFolder", true, true, 0},
};

enum
{
	PLACES = sizeof places / sizeof places[0]
};

static HKEY root_of(const sm_startup_place* place)
{
	return place->machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

static wchar_t* wide_text(dd_arena* arena, const dd_string text)
{
	const int count = text.len != 0 && text.len < INT32_MAX
	                      ? MultiByteToWideChar(CP_UTF8, 0, (const char*)text.p, (int)text.len, NULL, 0)
	                      : 0;
	wchar_t* wide = dd_arena_array(arena, (size_t)count + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (wide != NULL && count != 0)
	{
		(void)MultiByteToWideChar(CP_UTF8, 0, (const char*)text.p, (int)text.len, wide, count);
	}
	return count != 0 ? wide : NULL;
}

/* An item is on unless its approval says otherwise: the first byte's low bit is set when it is off. */
static bool approved(const sm_startup_place* place, const wchar_t* name)
{
	BYTE data[APPROVED_BYTES * 2] = {0};
	DWORD size = sizeof data;
	return RegGetValueW(root_of(place), place->approved, name, RRF_RT_REG_BINARY | RRF_SUBKEY_WOW6464KEY, NULL, data,
	                    &size) != ERROR_SUCCESS ||
	       size == 0 || (data[0] & 1) == 0;
}

static bool list_run_key(dd_arena* arena, dd_arena* scratch, sm_list* items, const uint32_t source)
{
	const sm_startup_place* place = &places[source];
	wchar_t* name = dd_arena_array(scratch, RUN_NAME, sizeof(wchar_t), _Alignof(wchar_t));
	wchar_t* command = dd_arena_array(scratch, RUN_COMMAND / sizeof(wchar_t), sizeof(wchar_t), _Alignof(wchar_t));
	HKEY key = NULL;
	DWORD i;
	if (name == NULL || command == NULL)
	{
		return false;
	}
	if (RegOpenKeyExW(root_of(place), RUN_KEY, 0, KEY_READ | place->view, &key) != ERROR_SUCCESS)
	{
		return true; /* a key that is not there lists nothing */
	}
	for (i = 0;; ++i)
	{
		DWORD name_len = RUN_NAME;
		DWORD size = RUN_COMMAND;
		DWORD type = 0;
		const LSTATUS status = RegEnumValueW(key, i, name, &name_len, NULL, &type, (BYTE*)command, &size);
		sm_startup_item* item;
		if (status == ERROR_MORE_DATA)
		{
			continue;
		}
		if (status != ERROR_SUCCESS)
		{
			break;
		}
		if (name_len == 0 || (type != REG_SZ && type != REG_EXPAND_SZ))
		{
			continue;
		}
		item = sm_list_push(arena, items);
		if (item == NULL)
		{
			(void)RegCloseKey(key);
			return false;
		}
		item->source = source;
		item->key = sm_win_lighting_text(arena, name, name_len);
		item->name = item->key;
		item->command = sm_win_lighting_text(arena, command, wcsnlen(command, size / sizeof(wchar_t)));
		item->location = sm_text(arena, place->location);
		item->enabled = approved(place, name);
		item->needs_admin = place->machine;
	}
	(void)RegCloseKey(key);
	return true;
}

static bool list_folder(dd_arena* arena, dd_arena* scratch, sm_list* items, const uint32_t source)
{
	const sm_startup_place* place = &places[source];
	sys_dir_iter* it = dd_arena_alloc(scratch, sizeof *it, _Alignof(sys_dir_iter));
	sys_dir_entry* entries = dd_arena_array(scratch, STARTUP_BATCH, sizeof(sys_dir_entry), _Alignof(sys_dir_entry));
	const dd_slice_u8 names = dd_arena_bytes(scratch, STARTUP_NAMES);
	wchar_t* wide = NULL;
	dd_string folder = {NULL, 0};
	size_t count = 0;
	bool done = true;
	if (it == NULL || entries == NULL || names.len == 0)
	{
		return false;
	}
	if (SUCCEEDED(SHGetKnownFolderPath(place->machine ? &FOLDERID_CommonStartup : &FOLDERID_Startup, 0, NULL, &wide)))
	{
		folder = sm_win_lighting_text(scratch, wide, wcslen(wide));
	}
	CoTaskMemFree(wide);
	if (folder.len == 0 || sys_dir_open(folder, it, NULL) != DD_OK)
	{
		return true;
	}
	while (done && sys_dir_next(it, (sys_dir_entries){entries, STARTUP_BATCH}, names, &count, NULL) == DD_OK &&
	       count != 0)
	{
		size_t i;
		for (i = 0; i < count && done; ++i)
		{
			const dd_string file = entries[i].name;
			const dd_string extension = sys_path_extension(file);
			sm_startup_item* item;
			wchar_t* name;
			dd_slice_u8 path;
			if (entries[i].info.kind == SYS_KIND_DIRECTORY ||
			    sm_compare_folded(file, dd_string_cstr("desktop.ini")) == 0)
			{
				continue;
			}
			item = sm_list_push(arena, items);
			path = dd_arena_bytes(arena, folder.len + 1 + file.len);
			name = wide_text(scratch, file);
			done = item != NULL && path.len != 0 && name != NULL;
			if (done)
			{
				memcpy(path.p, folder.p, folder.len);
				path.p[folder.len] = '\\';
				memcpy(path.p + folder.len + 1, file.p, file.len);
				item->source = source;
				item->key = dd_arena_string(arena, file);
				item->name = dd_string_make(item->key.p, file.len - (extension.len < file.len ? extension.len : 0));
				item->command = dd_string_make(path.p, path.len);
				item->location = sm_text(arena, place->location);
				item->enabled = approved(place, name);
				item->needs_admin = place->machine;
			}
		}
	}
	sys_dir_close(it);
	return done;
}

dd_status sm_startup_snapshot(dd_arena* arena, sm_startup_slice* out)
{
	dd_arena scratch;
	sm_list items;
	uint32_t i;
	bool done = true;
	memset(out, 0, sizeof *out);
	sm_list_init(&items, sizeof(sm_startup_item), _Alignof(sm_startup_item));
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	for (i = 0; i < PLACES && done; ++i)
	{
		const dd_arena_mark mark = dd_arena_save(&scratch);
		done = places[i].folder ? list_folder(arena, &scratch, &items, i) : list_run_key(arena, &scratch, &items, i);
		dd_arena_restore(&scratch, mark);
	}
	dd_arena_free(&scratch);
	if (!done)
	{
		return DD_NO_MEMORY;
	}
	out->p = (sm_startup_item*)(void*)items.items;
	out->len = items.count;
	return DD_OK;
}

const char* sm_startup_set_enabled(const sm_startup_item* item, const bool enabled, const dd_allocator* alloc)
{
	const sm_startup_place* place = item->source < PLACES ? &places[item->source] : NULL;
	BYTE data[APPROVED_BYTES] = {0};
	dd_arena scratch;
	wchar_t* name;
	HKEY key = NULL;
	LSTATUS status;
	if (place == NULL)
	{
		return "This startup app is no longer listed.";
	}
	dd_arena_init_growable(&scratch, alloc, 0);
	name = wide_text(&scratch, item->key);
	status = name == NULL ? ERROR_NOT_ENOUGH_MEMORY
	                      : RegCreateKeyExW(root_of(place), place->approved, 0, NULL, 0,
	                                        KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &key, NULL);
	if (status == ERROR_SUCCESS)
	{
		data[0] = enabled ? 2 : 3;
		if (!enabled)
		{
			FILETIME now;
			GetSystemTimeAsFileTime(&now);
			memcpy(data + 4, &now, sizeof now);
		}
		status = RegSetValueExW(key, name, 0, REG_BINARY, data, sizeof data);
		(void)RegCloseKey(key);
	}
	dd_arena_free(&scratch);
	if (status == ERROR_ACCESS_DENIED)
	{
		return "This starts for every user. Run SysMate as administrator to change it.";
	}
	return status == ERROR_SUCCESS ? NULL : "Windows could not change this startup app.";
}

/* ---- The Recycle Bin --------------------------------------------------------------------------------------------- */

bool sm_trash_size(uint64_t* bytes, uint64_t* files)
{
	SHQUERYRBINFO info = {0};
	info.cbSize = sizeof info;
	*bytes = 0;
	*files = 0;
	if (FAILED(SHQueryRecycleBinW(NULL, &info)))
	{
		return false;
	}
	*bytes = (uint64_t)info.i64Size;
	*files = (uint64_t)info.i64NumItems;
	return true;
}

bool sm_trash_empty(void)
{
	const HRESULT started = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
	const HRESULT emptied = SHEmptyRecycleBinW(NULL, NULL, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
	if (SUCCEEDED(started))
	{
		CoUninitialize();
	}
	return SUCCEEDED(emptied);
}
