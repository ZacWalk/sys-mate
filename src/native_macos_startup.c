/* What macOS starts at sign-in through launchd: the agents in the user's and the computer's LaunchAgents folders. launchd
   keeps whether each is disabled, by its label, and launchctl reads and changes that. */
#include "native_internal.h"

#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/process.h"

#include <CoreFoundation/CoreFoundation.h>

#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum
{
	STARTUP_PATH = 4096,
	STARTUP_BATCH = 32,
	STARTUP_NAMES = 16384,
	STARTUP_FILE = 1024 * 1024,
	STARTUP_TEXT = 4096,
	LAUNCHCTL_WAIT = 5000
};

static dd_string joined(dd_arena* arena, const dd_string left, const char* between, const dd_string right)
{
	const size_t middle = strlen(between);
	const dd_slice_u8 text = dd_arena_bytes(arena, left.len + middle + right.len + 1);
	if (text.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	if (left.len != 0)
	{
		memcpy(text.p, left.p, left.len);
	}
	memcpy(text.p + left.len, between, middle);
	if (right.len != 0)
	{
		memcpy(text.p + left.len + middle, right.p, right.len);
	}
	return dd_string_make(text.p, text.len - 1);
}

/* Runs launchctl, whose output is left in arena. */
static bool launchctl(dd_arena* arena, const char* verb, const dd_string target, dd_string* output)
{
	dd_string argv[3];
	sys_process_options options;
	dd_pack pack = dd_pack_alloc(arena->alloc);
	const dd_block* capture = NULL;
	bool ran;
	argv[0] = dd_string_cstr("/bin/launchctl");
	argv[1] = dd_string_cstr(verb);
	argv[2] = target;
	memset(&options, 0, sizeof options);
	options.argv = dd_view_string_make(argv, 3);
	if (sys_process_capture(options, dd_view_u8_make(NULL, 0), LAUNCHCTL_WAIT, arena, &pack, &capture, NULL) != DD_OK)
	{
		return false;
	}
	ran = sys_capture_exit_code(capture) == 0;
	if (output != NULL)
	{
		*output = dd_arena_string(arena, dd_string_of_bytes(sys_capture_out(capture)));
	}
	dd_block_free(capture, arena->alloc);
	return ran;
}

/* print-disabled lists "label" => disabled, or => true before macOS 13. */
static bool is_disabled(const dd_string listing, const dd_string label)
{
	size_t at;
	for (at = 0; label.len + 2 <= listing.len && at <= listing.len - label.len - 2; ++at)
	{
		if (listing.p[at] == '"' && listing.p[at + label.len + 1] == '"' &&
		    memcmp(listing.p + at + 1, label.p, label.len) == 0)
		{
			const size_t start = at + label.len + 2;
			size_t end = start;
			dd_string rest;
			while (end < listing.len && listing.p[end] != '\n')
			{
				++end;
			}
			rest = dd_string_make(listing.p + start, end - start);
			return sm_contains_folded(rest, dd_string_cstr("disabled")) ||
			       sm_contains_folded(rest, dd_string_cstr("true"));
		}
	}
	return false;
}

static dd_string cf_text(dd_arena* arena, CFTypeRef value)
{
	char text[STARTUP_TEXT];
	return value != NULL && CFGetTypeID(value) == CFStringGetTypeID() &&
	               CFStringGetCString((CFStringRef)value, text, sizeof text, kCFStringEncodingUTF8)
	           ? sm_text(arena, text)
	           : dd_string_make(NULL, 0);
}

static CFDictionaryRef read_plist(dd_arena* scratch, const dd_string path)
{
	size_t size = 0;
	dd_slice_u8 bytes;
	CFDataRef data;
	CFPropertyListRef plist;
	if (sys_file_read_all(path, dd_slice_u8_make(NULL, 0), &size, NULL) != DD_TOO_SMALL || size > STARTUP_FILE)
	{
		return NULL;
	}
	bytes = dd_arena_bytes(scratch, size);
	if (bytes.len == 0 || sys_file_read_all(path, bytes, &size, NULL) != DD_OK)
	{
		return NULL;
	}
	data = CFDataCreate(NULL, bytes.p, (CFIndex)size);
	plist = data != NULL ? CFPropertyListCreateWithData(NULL, data, kCFPropertyListImmutable, NULL, NULL) : NULL;
	if (data != NULL)
	{
		CFRelease(data);
	}
	if (plist != NULL && CFGetTypeID(plist) != CFDictionaryGetTypeID())
	{
		CFRelease(plist);
		plist = NULL;
	}
	return (CFDictionaryRef)plist;
}

static dd_string command_of(dd_arena* arena, CFDictionaryRef plist)
{
	const void* arguments = CFDictionaryGetValue(plist, CFSTR("ProgramArguments"));
	dd_string command = cf_text(arena, CFDictionaryGetValue(plist, CFSTR("Program")));
	CFIndex i;
	if (arguments != NULL && CFGetTypeID(arguments) == CFArrayGetTypeID())
	{
		const CFIndex count = CFArrayGetCount((CFArrayRef)arguments);
		for (i = command.len != 0 ? 1 : 0; i < count; ++i)
		{
			const dd_string word = cf_text(arena, CFArrayGetValueAtIndex((CFArrayRef)arguments, i));
			command = command.len != 0 ? joined(arena, command, " ", word) : word;
		}
	}
	return command;
}

static bool list_folder(dd_arena* arena, dd_arena* scratch, sm_list* items, const uint32_t source,
                        const dd_string disabled)
{
	const dd_slice_u8 storage = dd_arena_bytes(scratch, STARTUP_PATH);
	sys_dir_iter* it = dd_arena_alloc(scratch, sizeof *it, _Alignof(sys_dir_iter));
	sys_dir_entry* entries = dd_arena_array(scratch, STARTUP_BATCH, sizeof(sys_dir_entry), _Alignof(sys_dir_entry));
	const dd_slice_u8 names = dd_arena_bytes(scratch, STARTUP_NAMES);
	dd_string home = {NULL, 0};
	dd_string folder;
	size_t count = 0;
	bool done = true;
	if (storage.len == 0 || it == NULL || entries == NULL || names.len == 0)
	{
		return false;
	}
	if (source == 0 && sys_folder_path(SYS_FOLDER_HOME, storage, &home, NULL) != DD_OK)
	{
		return true;
	}
	folder = joined(scratch, home, "/Library/LaunchAgents", dd_string_make(NULL, 0));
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
			CFDictionaryRef plist = NULL;
			if (sm_compare_folded(sys_path_extension(file), dd_string_cstr(".plist")) == 0)
			{
				plist = read_plist(scratch, joined(scratch, folder, "/", file));
			}
			if (plist != NULL)
			{
				const dd_string label = cf_text(arena, CFDictionaryGetValue(plist, CFSTR("Label")));
				sm_startup_item* item = label.len != 0 ? sm_list_push(arena, items) : NULL;
				if (item != NULL)
				{
					item->source = source;
					item->key = label;
					item->name = label;
					item->command = command_of(arena, plist);
					item->location = sm_text(arena, source == 0 ? "Launch agents" : "Launch agents, all users");
					item->enabled = !is_disabled(disabled, label);
				}
				done = item != NULL || label.len == 0;
				CFRelease(plist);
			}
			dd_arena_restore(scratch, mark);
		}
	}
	sys_dir_close(it);
	return done;
}

dd_status sm_startup_snapshot(dd_arena* arena, sm_startup_slice* out)
{
	char domain[32];
	dd_arena scratch;
	dd_string disabled = {NULL, 0};
	sm_list items;
	bool done;
	memset(out, 0, sizeof *out);
	(void)snprintf(domain, sizeof domain, "gui/%u", (unsigned)getuid());
	sm_list_init(&items, sizeof(sm_startup_item), _Alignof(sm_startup_item));
	dd_arena_init_growable(&scratch, arena->alloc, 0);
	(void)launchctl(&scratch, "print-disabled", dd_string_cstr(domain), &disabled);
	done = list_folder(arena, &scratch, &items, 0, disabled) && list_folder(arena, &scratch, &items, 1, disabled);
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
	char domain[32];
	dd_arena scratch;
	dd_string target;
	bool ran;
	(void)snprintf(domain, sizeof domain, "gui/%u", (unsigned)getuid());
	dd_arena_init_growable(&scratch, alloc, 0);
	target = joined(&scratch, dd_string_cstr(domain), "/", item->key);
	ran = target.len != 0 && launchctl(&scratch, enabled ? "enable" : "disable", target, NULL);
	dd_arena_free(&scratch);
	return ran ? NULL : "macOS could not change this startup app.";
}
