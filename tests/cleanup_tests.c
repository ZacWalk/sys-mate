/* The POSIX calls below, which -std=c17 hides. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

/* SysMate by Zac Walker
 *
 * Cleanup suite: the engine that deletes files, over folders of its own below the temporary folder - which files it
 * takes, what it must keep, and the folders it must refuse - and the desktop entries that Linux's startup apps are. */

#include "sm_test.h"

#include "native.h"

#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif

enum
{
	PATH_CAP = 1024
};

#define HOUR (INT64_C(3600) * 10000000)

typedef struct sandbox
{
	char root[PATH_CAP];
	char path[PATH_CAP];
	int64_t now;
} sandbox;

/* The path of name in the sandbox, until the next call. */
static dd_string in(sandbox* s, const char* name)
{
	const int n = snprintf(s->path, sizeof s->path, "%s/%s", s->root, name);
	return dd_string_make((const uint8_t*)s->path, n > 0 ? (size_t)n : 0);
}

static dd_string whole(const sandbox* s)
{
	return dd_string_cstr(s->root);
}

static bool open_sandbox(dd_test* t, sandbox* s, const char* name)
{
	uint8_t storage[PATH_CAP];
	dd_string temp = {NULL, 0};
	memset(s, 0, sizeof *s);
	if (!DD_EXPECT_OK(t, sys_folder_path(SYS_FOLDER_TEMP, dd_slice_u8_make(storage, sizeof storage), &temp, NULL)))
	{
		return false;
	}
	(void)snprintf(s->root, sizeof s->root, "%.*s/sys-mate-%s-%u", (int)temp.len, (const char*)temp.p, name,
	               (unsigned)sys_process_id());
	/* POSIX keeps a file's creation time to itself, and a place ages by the later of the two: there the sandbox's clock
	   runs far ahead, so that everything was created long ago and the changed time alone decides. */
#ifdef _WIN32
	s->now = sys_utc_now();
#else
	s->now = sys_utc_now() + 100000 * HOUR;
#endif
	return DD_EXPECT_OK(t, sys_dir_create(whole(s), NULL));
}

static void folder(dd_test* t, sandbox* s, const char* name)
{
	DD_EXPECT_OK(t, sys_dir_create(in(s, name), NULL));
}

static bool exists(sandbox* s, const char* name)
{
	sys_file_info info;
	return sys_path_info(in(s, name), &info, NULL) == DD_OK;
}

static void age(dd_test* t, sandbox* s, const char* name, int64_t created_hours, int64_t modified_hours)
{
#ifdef _WIN32
	const int64_t created = s->now - created_hours * HOUR;
#else
	const int64_t created = SYS_TIME_UNSET;
	(void)created_hours;
#endif
	DD_EXPECT_OK(t, sys_path_set_times(in(s, name), created, s->now - modified_hours * HOUR,
	                                   s->now - modified_hours * HOUR, NULL));
}

/* A file of 100 bytes, made and changed hours ago. */
static void file(dd_test* t, sandbox* s, const char* name, int64_t hours)
{
	static const uint8_t bytes[100] = {0};
	const sys_open_mode create = {.access = SYS_ACCESS_WRITE, .disposition = SYS_CREATE_NEW};
	sys_file f;
	size_t done = 0;
	if (DD_EXPECT_OK(t, sys_file_open(in(s, name), create, &f, NULL)))
	{
		DD_EXPECT_OK(t, sys_file_write_at(&f, 0, dd_view_u8_make(bytes, sizeof bytes), &done, NULL));
		sys_file_close(&f);
		age(t, s, name, hours, hours);
	}
}

static sm_cleanup_result run(dd_test* t, sandbox* s, const char* below, const char* match, uint32_t hours, bool remove)
{
	sm_cleanup_result r;
	const dd_string path = below != NULL ? in(s, below) : whole(s);
	sm_cleanup_folder_run(path, match, hours, s->now, remove, t->alloc, NULL, &r);
	return r;
}

/* Everything goes, through the engine itself, and then the root, which it keeps. */
static void close_sandbox(dd_test* t, sandbox* s)
{
	(void)run(t, s, NULL, NULL, 0, true);
	DD_EXPECT_OK(t, sys_dir_remove(whole(s), NULL));
}

static void test_age_and_measure(dd_test* t)
{
	sandbox s;
	sm_cleanup_result r;
	if (!open_sandbox(t, &s, "age"))
	{
		return;
	}
	file(t, &s, "old", 48);
	file(t, &s, "fresh", 1);
	folder(t, &s, "deep");
	folder(t, &s, "deep/er");
	file(t, &s, "deep/er/old", 30);
	folder(t, &s, "kept");
	file(t, &s, "kept/fresh", 2);
	age(t, &s, "deep/er", 48, 48);
	age(t, &s, "deep", 48, 48);
	age(t, &s, "kept", 48, 48);

	r = run(t, &s, NULL, NULL, 24, false);
	DD_EXPECT(t, r.found && !r.failed && !r.cancelled);
	DD_EXPECT_EQ_U64(t, 2, r.files);
	DD_EXPECT_EQ_U64(t, 200, r.bytes);
	DD_EXPECT(t, exists(&s, "old") && exists(&s, "deep/er/old")); /* measuring deletes nothing */

	r = run(t, &s, NULL, NULL, 24, true);
	DD_EXPECT_EQ_U64(t, 2, r.files);
	DD_EXPECT_EQ_U64(t, 200, r.bytes);
	DD_EXPECT_EQ_U64(t, 0, r.skipped);
	DD_EXPECT(t, !exists(&s, "old") && !exists(&s, "deep"));
	DD_EXPECT(t, exists(&s, "fresh") && exists(&s, "kept/fresh"));
	DD_EXPECT(t, exists(&s, ""));

	r = run(t, &s, NULL, NULL, 24, false);
	DD_EXPECT_EQ_U64(t, 0, r.files);
	close_sandbox(t, &s);
}

#if defined(_WIN32)
/* A file just unpacked keeps the time its archive gives it: only when it was made says it is in use. */
static void test_unpacked_file_is_kept(dd_test* t)
{
	sandbox s;
	if (!open_sandbox(t, &s, "unpacked"))
	{
		return;
	}
	s.now = sys_utc_now();
	file(t, &s, "new", 0);
	age(t, &s, "new", 1, 9000);
	DD_EXPECT_EQ_U64(t, 0, run(t, &s, NULL, NULL, 24, true).files);
	DD_EXPECT(t, exists(&s, "new"));
	close_sandbox(t, &s);
}

static void test_file_in_use_is_skipped(dd_test* t)
{
	sandbox s;
	sys_file held;
	const sys_open_mode only_read = {.access = SYS_ACCESS_READ,
	                                 .disposition = SYS_OPEN_EXISTING,
	                                 .share = SYS_SHARE_READ};
	sm_cleanup_result r;
	if (!open_sandbox(t, &s, "held"))
	{
		return;
	}
	file(t, &s, "held", 48);
	file(t, &s, "other", 48);
	if (DD_EXPECT_OK(t, sys_file_open(in(&s, "held"), only_read, &held, NULL)))
	{
		r = run(t, &s, NULL, NULL, 24, true);
		DD_EXPECT_EQ_U64(t, 1, r.files);
		DD_EXPECT_EQ_U64(t, 1, r.skipped);
		DD_EXPECT_EQ_U64(t, 100, r.bytes);
		sys_file_close(&held);
		DD_EXPECT(t, exists(&s, "held") && !exists(&s, "other"));
	}
	close_sandbox(t, &s);
}
#endif

static void test_match(dd_test* t)
{
	sandbox s;
	if (!open_sandbox(t, &s, "match"))
	{
		return;
	}
	file(t, &s, "thumbcache_32.db", 48);
	file(t, &s, "ThumbCache_idx.DB", 48);
	file(t, &s, "thumbcache_32.txt", 48);
	file(t, &s, "settings.db", 48);
	folder(t, &s, "below");
	file(t, &s, "below/thumbcache_1.db", 48);
	DD_EXPECT_EQ_U64(t, 2, run(t, &s, NULL, "thumbcache_*.db", 1, true).files);
	DD_EXPECT(t, !exists(&s, "thumbcache_32.db") && !exists(&s, "ThumbCache_idx.DB"));
	DD_EXPECT(t, exists(&s, "thumbcache_32.txt") && exists(&s, "settings.db") && exists(&s, "below/thumbcache_1.db"));
	close_sandbox(t, &s);
}

/* A link to a folder: what it leads to is somebody's, wherever the link is. */
static bool link_folder(sandbox* s, const char* name, const char* target)
{
	char command[PATH_CAP * 3];
	char from[PATH_CAP + 64];
	char to[PATH_CAP + 64];
	(void)snprintf(from, sizeof from, "%s/%s", s->root, name);
	(void)snprintf(to, sizeof to, "%s/%s", s->root, target);
#if defined(_WIN32)
	for (char* c = from; *c != 0; ++c)
	{
		*c = *c == '/' ? '\\' : *c;
	}
	for (char* c = to; *c != 0; ++c)
	{
		*c = *c == '/' ? '\\' : *c;
	}
	(void)snprintf(command, sizeof command, "mklink /J \"%s\" \"%s\" >nul 2>nul", from, to);
	return system(command) == 0;
#else
	(void)command;
	return symlink(to, from) == 0;
#endif
}

static void unlink_folder(dd_test* t, sandbox* s, const char* name)
{
	const dd_string path = in(s, name);
	DD_EXPECT(t, sys_path_delete(path, NULL) == DD_OK || sys_dir_remove(path, NULL) == DD_OK);
}

static void test_links_are_left(dd_test* t)
{
	sandbox s;
	sm_cleanup_result r;
	if (!open_sandbox(t, &s, "links"))
	{
		return;
	}
	folder(t, &s, "theirs");
	file(t, &s, "theirs/precious", 9000);
	folder(t, &s, "cache");
	file(t, &s, "cache/old", 48);
	if (DD_EXPECT(t, link_folder(&s, "cache/link", "theirs")) && DD_EXPECT(t, link_folder(&s, "root", "theirs")))
	{
		r = run(t, &s, "cache", NULL, 0, true);
		DD_EXPECT_EQ_U64(t, 1, r.files);
		DD_EXPECT(t, !exists(&s, "cache/old"));
		DD_EXPECT(t, exists(&s, "cache/link") && exists(&s, "theirs/precious"));

		/* Nor is a place that is itself a link cleared. */
		r = run(t, &s, "root", NULL, 0, true);
		DD_EXPECT(t, !r.found && r.files == 0);
		DD_EXPECT(t, exists(&s, "theirs/precious"));
		unlink_folder(t, &s, "cache/link");
		unlink_folder(t, &s, "root");
	}
	close_sandbox(t, &s);
}

static void set_variable(const char* name, const char* value)
{
#if defined(_WIN32)
	(void)_putenv_s(name, value);
#else
	(void)setenv(name, value, 1);
#endif
}

/* The trash is emptied whole: its links go, and what they lead to stays. */
static void test_trash_links_go(dd_test* t)
{
	static const sm_cleanup_folder trash = {.root = "SM_TEST_PLACE", .below = "trash"};
	const sm_cleanup_place place = {.name = "trash", .note = "test", .folders = &trash, .folder_count = 1};
	sandbox s;
	sm_cleanup_result r;
	if (!open_sandbox(t, &s, "trash"))
	{
		return;
	}
	folder(t, &s, "theirs");
	file(t, &s, "theirs/precious", 9000);
	folder(t, &s, "trash");
	folder(t, &s, "trash/deep");
	file(t, &s, "trash/deep/old", 48);
	if (DD_EXPECT(t, link_folder(&s, "trash/deep/link", "theirs")))
	{
		set_variable("SM_TEST_PLACE", s.root);
		sm_cleanup_run(&place, false, t->alloc, NULL, &r);
		DD_EXPECT_EQ_U64(t, 2, r.files);
		DD_EXPECT(t, exists(&s, "trash/deep/link"));
		sm_cleanup_run(&place, true, t->alloc, NULL, &r);
		DD_EXPECT(t, r.found && !r.failed && r.skipped == 0 && r.files == 2);
		DD_EXPECT(t, exists(&s, "trash") && !exists(&s, "trash/deep") && exists(&s, "theirs/precious"));
	}
	close_sandbox(t, &s);
}

/* A variable that alone says what to empty is believed only where the folder it leads to is a temporary one. */
static void test_misplaced_temp(dd_test* t)
{
	static const sm_cleanup_folder temp = {.root = "SM_TEST_PLACE", .below = ""};
	const sm_cleanup_place place = {.name = "temp",
	                                .note = "test",
	                                .folders = &temp,
	                                .folder_count = 1,
	                                .min_age_hours = 24};
	uint8_t storage[PATH_CAP];
	dd_string work = {NULL, 0};
	char path[PATH_CAP + 64];
	sandbox s;
	sm_cleanup_result r;
	sys_cancel stop = {0}; /* only measured, and already told to stop */
	sys_cancel_request(&stop);
	if (!open_sandbox(t, &s, "misplaced"))
	{
		return;
	}
	folder(t, &s, "TMP");
	set_variable("SM_TEST_PLACE", (const char*)in(&s, "TMP").p);
	sm_cleanup_run(&place, false, t->alloc, NULL, &r);
	DD_EXPECT(t, r.found && !r.failed);

	if (DD_EXPECT_OK(t,
	                 sys_path_canonical(dd_string_cstr("."), dd_slice_u8_make(storage, sizeof storage), &work, NULL)))
	{
		(void)snprintf(path, sizeof path, "%.*s", (int)work.len, (const char*)work.p);
		set_variable("SM_TEST_PLACE", path);
		sm_cleanup_run(&place, false, t->alloc, &stop, &r);
		DD_EXPECT(t, r.failed && !r.cancelled && r.files == 0);
	}
	close_sandbox(t, &s);
}

/* Only measured, so that a refusal that fails deletes nothing. */
static void test_refused_folders(dd_test* t)
{
	uint8_t storage[PATH_CAP];
	char parent[PATH_CAP];
	dd_string home = {NULL, 0};
	sm_cleanup_result r;
	const char* cut;
	sys_cancel stop = {0}; /* already asked for: a folder wrongly accepted ends at once */
	sys_cancel_request(&stop);
	if (!DD_EXPECT_OK(t, sys_folder_path(SYS_FOLDER_HOME, dd_slice_u8_make(storage, sizeof storage), &home, NULL)))
	{
		return;
	}
	sm_cleanup_folder_run(home, NULL, 0, sys_utc_now(), false, t->alloc, &stop, &r);
	DD_EXPECT(t, r.failed && !r.cancelled && r.files == 0);

	(void)snprintf(parent, sizeof parent, "%.*s", (int)home.len, (const char*)home.p);
	cut = strrchr(parent, '\\') != NULL ? strrchr(parent, '\\') : strrchr(parent, '/');
	if (cut != NULL && cut != parent)
	{
		parent[cut - parent] = 0;
		sm_cleanup_folder_run(dd_string_cstr(parent), NULL, 0, sys_utc_now(), false, t->alloc, &stop, &r);
		DD_EXPECT(t, r.failed && !r.cancelled && r.files == 0);
	}
	sm_cleanup_folder_run(dd_string_cstr(home.p[0] == '/' ? "/" : "C:\\"), NULL, 0, sys_utc_now(), false, t->alloc,
	                      &stop, &r);
	DD_EXPECT(t, r.failed && !r.cancelled && r.files == 0);
}

static void test_cancel_and_missing(dd_test* t)
{
	sandbox s;
	sys_cancel cancel = {0};
	sm_cleanup_result r;
	if (!open_sandbox(t, &s, "cancel"))
	{
		return;
	}
	file(t, &s, "old", 48);
	sys_cancel_request(&cancel);
	sm_cleanup_folder_run(whole(&s), NULL, 0, s.now, true, t->alloc, &cancel, &r);
	DD_EXPECT(t, r.cancelled && r.files == 0);
	DD_EXPECT(t, exists(&s, "old"));
	r = run(t, &s, "nowhere", NULL, 0, true);
	DD_EXPECT(t, !r.found && !r.failed && r.files == 0);
	close_sandbox(t, &s);
}

/* Every place has what its row shows, and one bit in the question that asks about it. */
static void test_places(dd_test* t)
{
	const sm_cleanup_place* places = NULL;
	const size_t count = sm_cleanup_places(&places);
	size_t i;
	size_t f;
	DD_EXPECT(t, count > 0 && count <= 16);
	for (i = 0; i < count; ++i)
	{
		DD_EXPECT(t, places[i].name[0] != 0 && places[i].note[0] != 0);
		DD_EXPECT(t, places[i].trash == (places[i].folder_count == 0));
		for (f = 0; f < places[i].folder_count; ++f)
		{
			/* Only the variable for temporary files names a folder to clear itself; the rest are folders above one. */
			DD_EXPECT(t, places[i].folders[f].below[0] != 0 || strcmp(places[i].folders[f].root, "TEMP") == 0);
		}
	}
}

static void test_desktop_entry(dd_test* t)
{
	const dd_string text = dd_string_cstr(
		"# made by hand\n[Desktop Entry]\nName=Notes\nHidden=true\nExec=notes --quiet\n"
		"[Desktop Action New]\nName=New\nHidden=true\n");
	dd_arena arena;
	dd_string on;
	dd_string off;
	dd_arena_init_growable(&arena, t->alloc, 0);
	DD_EXPECT_STR(t, "Notes", sm_desktop_entry_value(text, dd_string_cstr("Name")));
	DD_EXPECT_STR(t, "notes --quiet", sm_desktop_entry_value(text, dd_string_cstr("Exec")));
	DD_EXPECT_EQ_U64(t, 0, sm_desktop_entry_value(text, dd_string_cstr("Icon")).len);

	on = sm_desktop_entry_enable(&arena, text, true);
	DD_EXPECT_STR(t, "false", sm_desktop_entry_value(on, dd_string_cstr("Hidden")));
	DD_EXPECT_STR(t, "true", sm_desktop_entry_value(on, dd_string_cstr("X-GNOME-Autostart-enabled")));
	DD_EXPECT_STR(t, "Notes", sm_desktop_entry_value(on, dd_string_cstr("Name")));
	DD_EXPECT(t, on.len > 12 && memcmp(on.p + on.len - 12, "Hidden=true\n", 12) == 0); /* the other group's, kept */

	off = sm_desktop_entry_enable(&arena, on, false);
	DD_EXPECT_STR(t, "true", sm_desktop_entry_value(off, dd_string_cstr("Hidden")));
	DD_EXPECT_STR(t, "false", sm_desktop_entry_value(off, dd_string_cstr("X-GNOME-Autostart-enabled")));
	DD_EXPECT_EQ_U64(t, on.len, off.len); /* replaced, not added again */
	DD_EXPECT_EQ_U64(t, 0, sm_desktop_entry_enable(&arena, dd_string_cstr("Name=Notes\n"), true).len);
	dd_arena_free(&arena);
}

/* The real list, read only. */
static void test_startup_snapshot(dd_test* t)
{
	dd_arena arena;
	sm_startup_slice items = {0};
	size_t i;
	dd_arena_init_growable(&arena, t->alloc, 0);
	DD_EXPECT_OK(t, sm_startup_snapshot(&arena, &items));
	for (i = 0; i < items.len; ++i)
	{
		DD_EXPECT(t, items.p[i].key.len != 0 && items.p[i].name.len != 0 && items.p[i].location.len != 0);
	}
	dd_arena_free(&arena);
}

static const dd_test_case cleanup_cases[] = {
	{"age_and_measure", test_age_and_measure},
#if defined(_WIN32)
	{"unpacked_file_is_kept", test_unpacked_file_is_kept},
	{"file_in_use_is_skipped", test_file_in_use_is_skipped},
#endif
	{"match", test_match},
	{"links_are_left", test_links_are_left},
	{"trash_links_go", test_trash_links_go},
	{"misplaced_temp", test_misplaced_temp},
	{"refused_folders", test_refused_folders},
	{"cancel_and_missing", test_cancel_and_missing},
	{"places", test_places},
	{"desktop_entry", test_desktop_entry},
	{"startup_snapshot", test_startup_snapshot},
};

const dd_test_suite sm_cleanup_suite = {"cleanup", cleanup_cases, sizeof cleanup_cases / sizeof cleanup_cases[0]};
