/* The cleanup engine: it measures and clears the folders that its table names for this system. Everything
   that keeps it from deleting what it should not is here, once, for every system. */
#include "native.h"

#include "libdesktop/sys/known.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/system.h"
#include "libdesktop/sys/time.h"

#include <string.h>

enum
{
	CLEAN_PATH = 4096,
	CLEAN_ENTRIES = 64,
	CLEAN_NAMES = 16384,
	CLEAN_DEPTH = 64
};

#ifdef _WIN32
#define SEPARATOR '\\'
#else
#define SEPARATOR '/'
#endif

#define HOUR_TICKS (INT64_C(3600) * 10000000)

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))
#define FOLDERS(a) (a), COUNT_OF(a)

/* ---- The places -------------------------------------------------------------------------------------------------- */

#if defined(_WIN32)

static const sm_cleanup_folder user_temp[] = {{"TEMP", NULL, "", NULL}};
static const sm_cleanup_folder windows_temp[] = {{"SystemRoot", NULL, "Temp", NULL}};
static const sm_cleanup_folder thumbnails[] = {
	{"LOCALAPPDATA", NULL, "Microsoft/Windows/Explorer", "thumbcache_*.db"},
	{"LOCALAPPDATA", NULL, "Microsoft/Windows/Explorer", "iconcache_*.db"},
};
static const sm_cleanup_folder shaders[] = {
	{"LOCALAPPDATA", NULL, "D3DSCache", NULL},      {"LOCALAPPDATA", NULL, "NVIDIA/DXCache", NULL},
	{"LOCALAPPDATA", NULL, "NVIDIA/GLCache", NULL}, {"LOCALAPPDATA", NULL, "AMD/DxCache", NULL},
	{"LOCALAPPDATA", NULL, "AMD/DxcCache", NULL},
};
static const sm_cleanup_folder dumps[] = {
	{"LOCALAPPDATA", NULL, "CrashDumps", NULL},
	{"LOCALAPPDATA", NULL, "Microsoft/Windows/WER/ReportArchive", NULL},
	{"LOCALAPPDATA", NULL, "Microsoft/Windows/WER/ReportQueue", NULL},
	{"ProgramData", NULL, "Microsoft/Windows/WER/ReportArchive", NULL},
	{"ProgramData", NULL, "Microsoft/Windows/WER/ReportQueue", NULL},
};
static const sm_cleanup_folder browsers[] = {
	{"LOCALAPPDATA", NULL, "Google/Chrome/User Data/*/Cache", NULL},
	{"LOCALAPPDATA", NULL, "Google/Chrome/User Data/*/Code Cache", NULL},
	{"LOCALAPPDATA", NULL, "Google/Chrome/User Data/*/GPUCache", NULL},
	{"LOCALAPPDATA", NULL, "Microsoft/Edge/User Data/*/Cache", NULL},
	{"LOCALAPPDATA", NULL, "Microsoft/Edge/User Data/*/Code Cache", NULL},
	{"LOCALAPPDATA", NULL, "Microsoft/Edge/User Data/*/GPUCache", NULL},
	{"LOCALAPPDATA", NULL, "BraveSoftware/Brave-Browser/User Data/*/Cache", NULL},
	{"LOCALAPPDATA", NULL, "BraveSoftware/Brave-Browser/User Data/*/Code Cache", NULL},
	{"LOCALAPPDATA", NULL, "BraveSoftware/Brave-Browser/User Data/*/GPUCache", NULL},
	{"LOCALAPPDATA", NULL, "Mozilla/Firefox/Profiles/*/cache2", NULL},
};
static const sm_cleanup_folder apps[] = {
	{"APPDATA", NULL, "discord/Cache", NULL}, {"APPDATA", NULL, "discord/Code Cache", NULL},
	{"APPDATA", NULL, "Slack/Cache", NULL},   {"APPDATA", NULL, "Slack/Code Cache", NULL},
	{"APPDATA", NULL, "Code/Cache", NULL},    {"APPDATA", NULL, "Code/CachedData", NULL},
};
static const sm_cleanup_folder packages[] = {
	{"LOCALAPPDATA", NULL, "npm-cache/_cacache", NULL}, {"LOCALAPPDATA", NULL, "pip/Cache", NULL},
	{"LOCALAPPDATA", NULL, "NuGet/v3-cache", NULL},     {"LOCALAPPDATA", NULL, "Yarn/Cache", NULL},
	{"LOCALAPPDATA", NULL, "go-build", NULL},           {"USERPROFILE", NULL, ".cargo/registry/cache", NULL},
};

static const sm_cleanup_place places[] = {
	{"Your temporary files", "Left behind by apps. Files from the last day are kept.", FOLDERS(user_temp), 24, true,
     false},
	{"Windows temporary files", "Left by installers and services. Some need administrator rights.",
     FOLDERS(windows_temp), 24, true, false},
	{"Thumbnails and icons", "File Explorer makes them again as you browse.", FOLDERS(thumbnails), 1, true, false},
	{"Graphics shader caches", "Games and apps rebuild them, so their first start may be slower.", FOLDERS(shaders), 1,
     true, false},
	{"Crash dumps and reports", "Useful only for diagnosing past crashes.", FOLDERS(dumps), 1, false, false},
	{"Web browser caches", "Pages load slower the first time. Sign-ins, history and cookies are kept.",
     FOLDERS(browsers), 1, false, false},
	{"Desktop app caches", "Discord, Slack and Visual Studio Code download them again.", FOLDERS(apps), 1, false,
     false},
	{"Developer package caches", "npm, pip, NuGet, Yarn, Go and Cargo download packages again.", FOLDERS(packages), 1,
     false, false},
	{"Recycle Bin", "Deletes everything in it for good.", NULL, 0, 0, false, true},
};

#elif defined(__APPLE__)

static const sm_cleanup_folder browsers[] = {
	{"HOME", NULL, "Library/Caches/com.apple.Safari", NULL},
	{"HOME", NULL, "Library/Caches/Google/Chrome", NULL},
	{"HOME", NULL, "Library/Caches/Microsoft Edge", NULL},
	{"HOME", NULL, "Library/Caches/BraveSoftware", NULL},
	{"HOME", NULL, "Library/Caches/Firefox/Profiles/*/cache2", NULL},
};
static const sm_cleanup_folder packages[] = {
	{"HOME", NULL, "Library/Caches/Homebrew/downloads", NULL},
	{"HOME", NULL, "Library/Caches/pip", NULL},
	{"HOME", NULL, "Library/Caches/Yarn", NULL},
	{"HOME", NULL, "Library/Caches/go-build", NULL},
	{"HOME", NULL, ".npm/_cacache", NULL},
	{"HOME", NULL, ".cargo/registry/cache", NULL},
};
static const sm_cleanup_folder logs[] = {{"HOME", NULL, "Library/Logs", NULL}};
static const sm_cleanup_folder trash[] = {{"HOME", NULL, ".Trash", NULL}};

static const sm_cleanup_place places[] = {
	{"App logs", "Useful only for diagnosing past problems. The last week's are kept.", FOLDERS(logs), 168, true,
     false},
	{"Web browser caches", "Pages load slower the first time. Sign-ins, history and cookies are kept.",
     FOLDERS(browsers), 1, false, false},
	{"Developer package caches", "Homebrew, pip, npm, Yarn, Go and Cargo download packages again.", FOLDERS(packages),
     1, false, false},
	{"Trash", "Deletes everything in it for good.", FOLDERS(trash), 0, false, false},
};

#else

static const sm_cleanup_folder thumbnails[] = {{"XDG_CACHE_HOME", ".cache", "thumbnails", NULL}};
static const sm_cleanup_folder shaders[] = {
	{"XDG_CACHE_HOME", ".cache", "mesa_shader_cache", NULL},
	{"XDG_CACHE_HOME", ".cache", "mesa_shader_cache_db", NULL},
	{"XDG_CACHE_HOME", ".cache", "nvidia/GLCache", NULL},
};
static const sm_cleanup_folder browsers[] = {
	{"XDG_CACHE_HOME", ".cache", "google-chrome/*/Cache", NULL},
	{"XDG_CACHE_HOME", ".cache", "google-chrome/*/Code Cache", NULL},
	{"XDG_CACHE_HOME", ".cache", "chromium/*/Cache", NULL},
	{"XDG_CACHE_HOME", ".cache", "chromium/*/Code Cache", NULL},
	{"XDG_CACHE_HOME", ".cache", "microsoft-edge/*/Cache", NULL},
	{"XDG_CACHE_HOME", ".cache", "microsoft-edge/*/Code Cache", NULL},
	{"XDG_CACHE_HOME", ".cache", "mozilla/firefox/*/cache2", NULL},
};
static const sm_cleanup_folder packages[] = {
	{"XDG_CACHE_HOME", ".cache", "pip", NULL},     {"XDG_CACHE_HOME", ".cache", "go-build", NULL},
	{"XDG_CACHE_HOME", ".cache", "yarn", NULL},    {"HOME", NULL, ".npm/_cacache", NULL},
	{"HOME", NULL, ".cargo/registry/cache", NULL},
};
static const sm_cleanup_folder trash[] = {
	{"XDG_DATA_HOME", ".local/share", "Trash/files", NULL},
	{"XDG_DATA_HOME", ".local/share", "Trash/info", NULL},
};

static const sm_cleanup_place places[] = {
	{"Thumbnails", "Your file manager makes them again as you browse.", FOLDERS(thumbnails), 1, true, false},
	{"Graphics shader caches", "Games and apps rebuild them, so their first start may be slower.", FOLDERS(shaders), 1,
     true, false},
	{"Web browser caches", "Pages load slower the first time. Sign-ins, history and cookies are kept.",
     FOLDERS(browsers), 1, false, false},
	{"Developer package caches", "pip, npm, Yarn, Go and Cargo download packages again.", FOLDERS(packages), 1, false,
     false},
	{"Trash", "Deletes everything in it for good.", FOLDERS(trash), 0, false, false},
};

#endif

size_t sm_cleanup_places(const sm_cleanup_place** out)
{
	*out = places;
	return COUNT_OF(places);
}

/* ---- One folder's contents --------------------------------------------------------------------------------------- */

/* A path being walked: each step appends to it and cuts it back. */
typedef struct sm_clean_path
{
	uint8_t text[CLEAN_PATH];
	size_t len;
} sm_clean_path;

typedef struct sm_cleaner
{
	dd_arena arena;
	const sys_cancel* cancel;
	sm_cleanup_result* out;
	int64_t newest; /* what is newer is kept */
	bool remove;
	bool links;     /* a link goes too, though never what it leads to */
	bool temporary; /* only a folder within one called Temp or Tmp is cleared */
	sm_clean_path walked;
} sm_cleaner;

/* One folder open: too big for the stack at every depth. */
typedef struct sm_clean_level
{
	sys_dir_iter it;
	sys_dir_entry entries[CLEAN_ENTRIES];
	uint8_t names[CLEAN_NAMES];
} sm_clean_level;

static dd_string path_text(const sm_clean_path* path)
{
	return dd_string_make(path->text, path->len);
}

/* Adds names to the path, '/' in them becoming the system's separator. False, the path unchanged, when it is too long. */
static bool path_add(sm_clean_path* path, const dd_string names)
{
	const bool joined = path->len != 0 && path->text[path->len - 1] != '/' && path->text[path->len - 1] != SEPARATOR;
	size_t i;
	if (names.len == 0)
	{
		return true;
	}
	if (names.len + 2 > sizeof path->text - path->len)
	{
		return false;
	}
	if (joined)
	{
		path->text[path->len++] = SEPARATOR;
	}
	for (i = 0; i < names.len; ++i)
	{
		path->text[path->len++] = names.p[i] == '/' ? (uint8_t)SEPARATOR : names.p[i];
	}
	return true;
}

static int fold(const uint8_t c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static bool same_folded(const uint8_t* left, const char* right, const size_t len)
{
	size_t i;
	for (i = 0; i < len; ++i)
	{
		if (fold(left[i]) != fold((uint8_t)right[i]))
		{
			return false;
		}
	}
	return true;
}

static bool name_matches(const dd_string name, const char* pattern)
{
	const char* star = pattern != NULL ? strchr(pattern, '*') : NULL;
	size_t before;
	size_t after;
	if (pattern == NULL)
	{
		return true;
	}
	if (star == NULL)
	{
		return name.len == strlen(pattern) && same_folded(name.p, pattern, name.len);
	}
	before = (size_t)(star - pattern);
	after = strlen(star + 1);
	return name.len >= before + after && same_folded(name.p, pattern, before) &&
	       same_folded(name.p + name.len - after, star + 1, after);
}

/* A file unpacked today may carry last year's modified time, so the later of the two decides. */
static bool old_enough(const sm_cleaner* cl, const sys_file_info* info)
{
	const int64_t latest = info->created > info->modified ? info->created : info->modified;
	return latest <= cl->newest;
}

/* Whether the path is a folder, and no link to one. */
static bool real_folder(const dd_string path)
{
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK && info.kind == SYS_KIND_DIRECTORY;
}

static bool walk(sm_cleaner* cl, const char* match, uint32_t depth);

/* One file or folder, whose name the path ends with. True when it is gone. */
static bool clear_entry(sm_cleaner* cl, const sys_dir_entry* entry, const char* match, const uint32_t depth)
{
	const dd_string path = path_text(&cl->walked);
	if (entry->info.kind == SYS_KIND_DIRECTORY)
	{
		/* Clearing it changes its time, so its age is decided first. */
		const bool old = old_enough(cl, &entry->info);
		/* The listing may be out of date by now: what became a link must not be walked. */
		if (match != NULL || depth + 1 >= CLEAN_DEPTH || !real_folder(path))
		{
			return false;
		}
		return walk(cl, NULL, depth + 1) && old && cl->remove && sys_dir_remove(path, NULL) == DD_OK;
	}
	if (entry->info.kind == SYS_KIND_LINK && cl->links && match == NULL)
	{
		/* Windows has links that are folders: removing one leaves what it leads to. */
		if (cl->remove && sys_path_delete(path, NULL) != DD_OK && sys_dir_remove(path, NULL) != DD_OK)
		{
			++cl->out->skipped;
			return false;
		}
		++cl->out->files;
		return cl->remove;
	}
	if (entry->info.kind != SYS_KIND_FILE || !name_matches(entry->name, match) || !old_enough(cl, &entry->info))
	{
		return false;
	}
	if (cl->remove && sys_path_delete(path, NULL) != DD_OK)
	{
		++cl->out->skipped;
		return false;
	}
	cl->out->bytes += entry->info.size;
	++cl->out->files;
	return cl->remove;
}

/* Measures or clears what the walked folder holds. True when that left it empty. */
static bool walk(sm_cleaner* cl, const char* match, const uint32_t depth)
{
	const dd_arena_mark mark = dd_arena_save(&cl->arena);
	const size_t len = cl->walked.len;
	sm_clean_level* level = dd_arena_alloc_uninit(&cl->arena, sizeof *level, _Alignof(sm_clean_level));
	bool empty = true;
	size_t count = 0;
	size_t i;
	if (level == NULL || sys_dir_open(path_text(&cl->walked), &level->it, NULL) != DD_OK)
	{
		cl->out->failed = true;
		dd_arena_restore(&cl->arena, mark);
		return false;
	}
	while (!cl->out->cancelled)
	{
		if (sys_dir_next(&level->it, (sys_dir_entries){level->entries, CLEAN_ENTRIES},
		                 dd_slice_u8_make(level->names, sizeof level->names), &count, NULL) != DD_OK)
		{
			cl->out->failed = true;
			empty = false;
			break;
		}
		if (count == 0)
		{
			break;
		}
		for (i = 0; i < count; ++i)
		{
			if (sys_cancel_requested(cl->cancel))
			{
				cl->out->cancelled = true;
				empty = false;
				break;
			}
			if (!path_add(&cl->walked, level->entries[i].name) || !clear_entry(cl, &level->entries[i], match, depth))
			{
				empty = false;
			}
			cl->walked.len = len;
		}
	}
	sys_dir_close(&level->it);
	dd_arena_restore(&cl->arena, mark);
	return empty && !cl->out->cancelled;
}

/* ---- What may be cleared ----------------------------------------------------------------------------------------- */

/* Whether the folder holds one of the user's own, or the system's: an environment variable that names the wrong folder
   must not empty it. What cannot be told is refused. */
static bool is_protected(sm_cleaner* cl, const dd_string folder)
{
	static const sys_known_folder own[] = {SYS_KNOWN_HOME,      SYS_KNOWN_DESKTOP,         SYS_KNOWN_DOCUMENTS,
	                                       SYS_KNOWN_DOWNLOADS, SYS_KNOWN_MUSIC,           SYS_KNOWN_PICTURES,
	                                       SYS_KNOWN_VIDEO,     SYS_KNOWN_ROAMING_APP_DATA};
	const dd_arena_mark mark = dd_arena_save(&cl->arena);
	const dd_slice_u8 storage = dd_slice_u8_make(dd_arena_alloc_uninit(&cl->arena, CLEAN_PATH, 1), CLEAN_PATH);
	bool refused = storage.p == NULL || sys_path_file_name(folder).len == 0;
	size_t i;
	for (i = 0; i < COUNT_OF(own) + 1 && !refused; ++i)
	{
		dd_string path = {NULL, 0};
		bool holds = false;
		if (i < COUNT_OF(own))
		{
			if (sys_known_folder_path(own[i], storage, &path, NULL) != DD_OK || path.len == 0)
			{
				refused = own[i] == SYS_KNOWN_HOME;
				continue;
			}
		}
		else if (sys_env_get(dd_string_cstr("SystemRoot"), storage, &path, NULL, NULL) != DD_OK || path.len == 0)
		{
			continue;
		}
		refused = sys_path_contains(folder, path, &cl->arena, &holds) != DD_OK || holds;
	}
	dd_arena_restore(&cl->arena, mark);
	return refused;
}

/* Whether the path has a folder called Temp or Tmp in it. */
static bool is_temporary(const dd_string path)
{
	size_t start = 0;
	size_t i;
	for (i = 0; i <= path.len; ++i)
	{
		if (i == path.len || path.p[i] == '/' || path.p[i] == SEPARATOR)
		{
			if (i - start == 4 ? same_folded(path.p + start, "temp", 4)
			                   : i - start == 3 && same_folded(path.p + start, "tmp", 3))
			{
				return true;
			}
			start = i + 1;
		}
	}
	return false;
}

static void clean_folder(sm_cleaner* cl, const dd_string path, const char* match)
{
	dd_string whole = {NULL, 0};
	if (!real_folder(path))
	{
		return;
	}
	cl->out->found = true;
	if (sys_path_canonical(path, dd_slice_u8_make(cl->walked.text, sizeof cl->walked.text), &whole, NULL) != DD_OK ||
	    whole.p != cl->walked.text)
	{
		cl->out->failed = true;
		return;
	}
	cl->walked.len = whole.len;
	if (is_protected(cl, whole) || (cl->temporary && !is_temporary(whole)))
	{
		cl->out->failed = true;
		return;
	}
	(void)walk(cl, match, 0);
}

/* Cleans the folder at below, or each that its '*' stands for. */
static void clean_below(sm_cleaner* cl, sm_clean_path* path, const dd_string below, const char* match)
{
	const size_t len = path->len;
	const dd_arena_mark mark = dd_arena_save(&cl->arena);
	const uint8_t* star = below.len != 0 ? memchr(below.p, '*', below.len) : NULL;
	const size_t before = star != NULL ? (size_t)(star - below.p) : below.len;
	sm_clean_level* level;
	size_t count = 0;
	size_t i;
	if (!path_add(path, dd_string_make(below.p, before != 0 && star != NULL ? before - 1 : before)))
	{
		cl->out->failed = true;
		return;
	}
	if (star == NULL)
	{
		clean_folder(cl, path_text(path), match);
		path->len = len;
		return;
	}
	level = dd_arena_alloc_uninit(&cl->arena, sizeof *level, _Alignof(sm_clean_level));
	if (level != NULL && real_folder(path_text(path)) && sys_dir_open(path_text(path), &level->it, NULL) == DD_OK)
	{
		const dd_string rest = dd_string_make(star + 1, below.len - before - 1);
		const size_t folder = path->len;
		while (sys_dir_next(&level->it, (sys_dir_entries){level->entries, CLEAN_ENTRIES},
		                    dd_slice_u8_make(level->names, sizeof level->names), &count, NULL) == DD_OK &&
		       count != 0)
		{
			for (i = 0; i < count; ++i)
			{
				if (level->entries[i].info.kind == SYS_KIND_DIRECTORY && !cl->out->cancelled &&
				    path_add(path, level->entries[i].name))
				{
					/* rest begins with its '/'. */
					clean_below(cl, path, rest.len != 0 ? dd_string_make(rest.p + 1, rest.len - 1) : rest, match);
				}
				path->len = folder;
			}
		}
		sys_dir_close(&level->it);
	}
	path->len = len;
	dd_arena_restore(&cl->arena, mark);
}

static bool find_root(sm_clean_path* path, const sm_cleanup_folder* folder)
{
	const dd_slice_u8 storage = dd_slice_u8_make(path->text, sizeof path->text);
	dd_string root = {NULL, 0};
	path->len = 0;
	if (sys_env_get(dd_string_cstr(folder->root), storage, &root, NULL, NULL) == DD_OK && root.len != 0)
	{
		path->len = root.len;
		return true;
	}
	if (folder->fallback == NULL || sys_folder_path(SYS_FOLDER_HOME, storage, &root, NULL) != DD_OK || root.len == 0)
	{
		return false;
	}
	path->len = root.len;
	return path_add(path, dd_string_cstr(folder->fallback));
}

static sm_cleaner* start(const dd_allocator* alloc, dd_arena* memory, const uint32_t min_age_hours, const int64_t now,
                         const bool remove, const sys_cancel* cancel, sm_cleanup_result* out)
{
	sm_cleaner* cl;
	memset(out, 0, sizeof *out);
	dd_arena_init_growable(memory, alloc, 0);
	cl = dd_arena_alloc(memory, sizeof *cl, _Alignof(sm_cleaner));
	if (cl == NULL)
	{
		out->failed = true;
		return NULL;
	}
	dd_arena_init_growable(&cl->arena, alloc, 0);
	cl->cancel = cancel;
	cl->out = out;
	cl->newest = min_age_hours == 0 ? INT64_MAX : now - (int64_t)min_age_hours * HOUR_TICKS;
	cl->remove = remove;
	return cl;
}

void sm_cleanup_folder_run(const dd_string path, const char* match, const uint32_t min_age_hours, const int64_t now,
                           const bool remove, const dd_allocator* alloc, const sys_cancel* cancel,
                           sm_cleanup_result* out)
{
	dd_arena memory;
	sm_cleaner* cl = start(alloc, &memory, min_age_hours, now, remove, cancel, out);
	if (cl != NULL)
	{
		clean_folder(cl, path, match);
		dd_arena_free(&cl->arena);
	}
	dd_arena_free(&memory);
}

void sm_cleanup_run(const sm_cleanup_place* place, const bool remove, const dd_allocator* alloc,
                    const sys_cancel* cancel, sm_cleanup_result* out)
{
	dd_arena memory;
	sm_cleaner* cl = start(alloc, &memory, place->min_age_hours, sys_utc_now(), remove, cancel, out);
	sm_clean_path* path = cl != NULL ? dd_arena_alloc(&memory, sizeof *path, _Alignof(sm_clean_path)) : NULL;
	size_t i;
	if (cl != NULL && place->trash)
	{
		out->found = sm_trash_size(&out->bytes, &out->files);
		if (out->found && remove && out->files != 0 && !sm_trash_empty())
		{
			out->skipped = out->files;
			out->files = 0;
			out->bytes = 0;
		}
	}
	else if (path != NULL)
	{
		cl->links = place->min_age_hours == 0; /* only the trash, which is emptied whole */
		for (i = 0; i < place->folder_count && !out->cancelled; ++i)
		{
			if (find_root(path, &place->folders[i]))
			{
				/* Where a variable alone says what to empty, it may name a folder of the user's by mistake. */
				cl->temporary = place->folders[i].below[0] == 0;
				clean_below(cl, path, dd_string_cstr(place->folders[i].below), place->folders[i].match);
			}
		}
	}
	else
	{
		out->failed = true;
	}
	if (cl != NULL)
	{
		dd_arena_free(&cl->arena);
	}
	dd_arena_free(&memory);
}

#ifndef _WIN32
bool sm_trash_size(uint64_t* bytes, uint64_t* files)
{
	*bytes = 0;
	*files = 0;
	return false;
}

bool sm_trash_empty(void)
{
	return false;
}
#endif
