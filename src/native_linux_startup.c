/* What a Linux desktop starts at sign-in: the XDG autostart entries. A user's entry stands in for the system's of the same
   name, which is how one for every user is turned off for one. */
#include "native_internal.h"

#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/system.h"

#include <string.h>

enum
{
	STARTUP_PATH = 4096,
	STARTUP_BATCH = 32,
	STARTUP_NAMES = 16384,
	STARTUP_FILE = 1024 * 1024
};

enum
{
	SOURCE_USER = 0,
	SOURCE_SYSTEM = 1
};

static dd_string joined(dd_arena* arena, const dd_string left, const char* between, const dd_string right)
{
	const size_t middle = strlen(between);
	const dd_slice_u8 text = dd_arena_bytes(arena, left.len + middle + right.len + 1);
	if (text.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	memcpy(text.p, left.p, left.len);
	memcpy(text.p + left.len, between, middle);
	if (right.len != 0)
	{
		memcpy(text.p + left.len + middle, right.p, right.len);
	}
	return dd_string_make(text.p, text.len - 1);
}

static dd_string startup_folder(dd_arena* arena, const uint32_t source)
{
	const dd_slice_u8 storage = dd_arena_bytes(arena, STARTUP_PATH);
	dd_string root = {NULL, 0};
	if (source == SOURCE_SYSTEM)
	{
		return dd_string_cstr("/etc/xdg/autostart");
	}
	if (storage.len == 0)
	{
		return root;
	}
	if (sys_env_get(dd_string_cstr("XDG_CONFIG_HOME"), storage, &root, NULL, NULL) == DD_OK && root.len != 0)
	{
		return joined(arena, root, "/autostart", dd_string_make(NULL, 0));
	}
	return sys_folder_path(SYS_FOLDER_HOME, storage, &root, NULL) == DD_OK && root.len != 0
	           ? joined(arena, root, "/.config/autostart", dd_string_make(NULL, 0))
	           : dd_string_make(NULL, 0);
}

static dd_string read_entry(dd_arena* arena, const dd_string path)
{
	size_t size = 0;
	dd_slice_u8 data;
	if (sys_file_read_all(path, dd_slice_u8_make(NULL, 0), &size, NULL) != DD_TOO_SMALL || size > STARTUP_FILE)
	{
		return dd_string_make(NULL, 0);
	}
	data = dd_arena_bytes(arena, size);
	return data.len != 0 && sys_file_read_all(path, data, &size, NULL) == DD_OK ? dd_string_make(data.p, size)
	                                                                            : dd_string_make(NULL, 0);
}

static bool is(const dd_string value, const char* text)
{
	return sm_compare_folded(value, dd_string_cstr(text)) == 0;
}

static bool listed(const sm_list* items, const dd_string key)
{
	const sm_startup_item* p = (const sm_startup_item*)(const void*)items->items;
	size_t i;
	for (i = 0; i < items->count; ++i)
	{
		if (dd_string_eq(p[i].key, key))
		{
			return true;
		}
	}
	return false;
}

static bool list_folder(dd_arena* arena, dd_arena* scratch, sm_list* items, const uint32_t source)
{
	const dd_string folder = startup_folder(scratch, source);
	sys_dir_iter* it = dd_arena_alloc(scratch, sizeof *it, _Alignof(sys_dir_iter));
	sys_dir_entry* entries = dd_arena_array(scratch, STARTUP_BATCH, sizeof(sys_dir_entry), _Alignof(sys_dir_entry));
	const dd_slice_u8 names = dd_arena_bytes(scratch, STARTUP_NAMES);
	size_t count = 0;
	bool done = true;
	if (it == NULL || entries == NULL || names.len == 0)
	{
		return false;
	}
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
			const dd_arena_mark mark = dd_arena_save(scratch);
			const dd_string file = entries[i].name;
			sm_startup_item* item;
			dd_string text;
			dd_string name;
			if (!is(sys_path_extension(file), ".desktop") || listed(items, file))
			{
				continue;
			}
			text = read_entry(scratch, joined(scratch, folder, "/", file));
			item = sm_list_push(arena, items);
			done = item != NULL;
			if (done)
			{
				name = sm_desktop_entry_value(text, dd_string_cstr("Name"));
				item->source = source;
				item->key = dd_arena_string(arena, file);
				item->name = name.len != 0 ? dd_arena_string(arena, name) : item->key;
				item->command = dd_arena_string(arena, sm_desktop_entry_value(text, dd_string_cstr("Exec")));
				item->location = sm_text(arena, source == SOURCE_USER ? "Autostart folder" : "Autostart, all users");
				item->enabled = !is(sm_desktop_entry_value(text, dd_string_cstr("Hidden")), "true") &&
				                !is(sm_desktop_entry_value(text, dd_string_cstr("X-GNOME-Autostart-enabled")), "false");
			}
			dd_arena_restore(scratch, mark);
		}
	}
	sys_dir_close(it);
	return done;
}

dd_status sm_startup_snapshot(dd_arena* arena, sm_startup_slice* out)
{
	dd_arena scratch;
	sm_list items;
	bool done;
	memset(out, 0, sizeof *out);
	sm_list_init(&items, sizeof(sm_startup_item), _Alignof(sm_startup_item));
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	done = list_folder(arena, &scratch, &items, SOURCE_USER) && list_folder(arena, &scratch, &items, SOURCE_SYSTEM);
	dd_arena_free(&scratch);
	if (!done)
	{
		return DD_NO_MEMORY;
	}
	out->p = (sm_startup_item*)(void*)items.items;
	out->len = items.count;
	return DD_OK;
}

static bool save(dd_arena* scratch, const dd_string path, const dd_string text)
{
	const dd_slice_u8 storage = dd_arena_bytes(scratch, STARTUP_PATH);
	sys_file file = {0};
	dd_string temp = {NULL, 0};
	size_t written = 0;
	bool saved;
	if (storage.len == 0 || sys_temp_file_beside(path, dd_string_cstr(".tmp"), storage, &temp, &file, NULL) != DD_OK)
	{
		return false;
	}
	saved = sys_file_write_at(&file, 0, dd_string_bytes(text), &written, NULL) == DD_OK && written == text.len &&
	        sys_file_flush(&file, NULL) == DD_OK;
	sys_file_close(&file);
	saved = saved && sys_path_replace(temp, path, NULL) == DD_OK;
	if (!saved)
	{
		(void)sys_path_delete(temp, NULL);
	}
	return saved;
}

const char* sm_startup_set_enabled(const sm_startup_item* item, const bool enabled, const dd_allocator* alloc)
{
	dd_arena scratch;
	dd_string from;
	dd_string to;
	dd_string text;
	const char* failed = NULL;
	dd_arena_init_growable(&scratch, alloc, 0);
	from = joined(&scratch, startup_folder(&scratch, item->source), "/", item->key);
	to = startup_folder(&scratch, SOURCE_USER);
	text = sm_desktop_entry_enable(&scratch, read_entry(&scratch, from), enabled);
	if (text.len == 0)
	{
		failed = "This startup app's entry could not be read.";
	}
	else
	{
		(void)sys_dir_create(to, NULL); /* there already, most often: saving tells */
		if (to.len == 0 || !save(&scratch, joined(&scratch, to, "/", item->key), text))
		{
			failed = "This startup app's entry could not be saved.";
		}
	}
	dd_arena_free(&scratch);
	return failed;
}
