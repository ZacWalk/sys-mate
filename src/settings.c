/* SysMate by Zac Walker
 *
 * What SysMate remembers between runs, in the platform's settings store: the tab, the charts' range, the window's
 * place, each list's order and column widths (views.c), the tray's choices, and the lighting last applied. A run nobody
 * sees - a test's, an agent's - neither starts from the user's choices nor writes them. */

#include "app.h"

#include "libdesktop/sys/log.h"
#include "libdesktop/sys/settings.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum
{
	LIGHTING_BYTES = 8 /* a look: its mode, red, green, blue, brightness, speed, direction, random colour */
};

static dd_string cstr(const char* s)
{
	return dd_string_cstr(s);
}

static bool flag(const sys_settings* s, const char* section, const char* name)
{
	bool value = false;
	return sys_settings_get_bool(s, cstr(section), cstr(name), &value) && value;
}

/* A choice from 0 to count - 1, or fallback where the store holds none that is. */
static uint32_t choice(const sys_settings* s, const char* section, const char* name, uint32_t count, uint32_t fallback)
{
	uint32_t value = 0;
	return sys_settings_get_u32(s, cstr(section), cstr(name), &value) && value < count ? value : fallback;
}

bool sm_keeps_settings(const sm_app* a)
{
	return !a->unseen && !a->fixtures;
}

sm_tab sm_settings_load(sm_app* a)
{
	const sys_settings* s = pf_settings();
	if (s == NULL)
	{
		return SM_TAB_PERFORMANCE;
	}
	a->range = (sm_range)choice(s, "view", "range", SM_RANGES, SM_RANGE_MINUTE);
	a->listening_only = flag(s, "view", "listening_only");
	a->tray.wanted = flag(s, "tray", "icon");
	a->tray.shows_heat = flag(s, "tray", "shows_gpu_temperature");
	a->tray.alert_heat = flag(s, "tray", "alert_gpu_heat");
	a->tray.alert_disk = flag(s, "tray", "alert_disk_space");
	a->lighting_reactive = (sm_reactive_source)choice(s, "lighting", "follows", SM_REACTIVE_GPU_LOAD + 1,
	                                                  SM_REACTIVE_MANUAL);
	return (sm_tab)choice(s, "view", "tab", SM_TAB_COUNT, SM_TAB_PERFORMANCE);
}

static const char* place_section(uint64_t window)
{
	return window == SM_COMPACT_WINDOW ? "compact_window" : "window";
}

void sm_settings_place(uint64_t window, pf_placement* place)
{
	const sys_settings* s = pf_settings();
	const dd_string section = cstr(place_section(window));
	ld_rect r;
	memset(place, 0, sizeof *place);
	if (s != NULL && sys_settings_get_i32(s, section, cstr("left"), &r.left) &&
	    sys_settings_get_i32(s, section, cstr("top"), &r.top) &&
	    sys_settings_get_i32(s, section, cstr("right"), &r.right) &&
	    sys_settings_get_i32(s, section, cstr("bottom"), &r.bottom) && r.left < r.right && r.top < r.bottom)
	{
		place->bounds = r;
		place->maximised = flag(s, place_section(window), "maximised");
		place->valid = true;
	}
}

static void commit(sys_settings* s)
{
	dd_error error;
	memset(&error, 0, sizeof error);
	if (sys_settings_commit(s, &error) != DD_OK)
	{
		sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("settings"), cstr("The settings could not be saved."));
	}
}

void sm_settings_save_place(uint64_t window)
{
	sys_settings* s = pf_settings();
	const dd_string section = cstr(place_section(window));
	pf_window_info info;
	if (s == NULL || pf_window_get(window, &info) != DD_OK || !info.placement.valid)
	{
		return;
	}
	sys_settings_begin(s);
	(void)sys_settings_set_i32(s, section, cstr("left"), info.placement.bounds.left);
	(void)sys_settings_set_i32(s, section, cstr("top"), info.placement.bounds.top);
	(void)sys_settings_set_i32(s, section, cstr("right"), info.placement.bounds.right);
	(void)sys_settings_set_i32(s, section, cstr("bottom"), info.placement.bounds.bottom);
	(void)sys_settings_set_bool(s, section, cstr("maximised"), info.placement.maximised);
	commit(s);
}

void sm_settings_save(sm_app* a)
{
	sys_settings* s = pf_settings();
	if (s == NULL)
	{
		return;
	}
	sys_settings_begin(s);
	(void)sys_settings_set_u32(s, cstr("view"), cstr("tab"), (uint32_t)a->tab);
	(void)sys_settings_set_u32(s, cstr("view"), cstr("range"), (uint32_t)a->range);
	(void)sys_settings_set_bool(s, cstr("view"), cstr("listening_only"), a->listening_only);
	(void)sys_settings_set_bool(s, cstr("tray"), cstr("icon"), a->tray.wanted);
	(void)sys_settings_set_bool(s, cstr("tray"), cstr("shows_gpu_temperature"), a->tray.shows_heat);
	(void)sys_settings_set_bool(s, cstr("tray"), cstr("alert_gpu_heat"), a->tray.alert_heat);
	(void)sys_settings_set_bool(s, cstr("tray"), cstr("alert_disk_space"), a->tray.alert_disk);
	(void)sys_settings_set_u32(s, cstr("lighting"), cstr("follows"), (uint32_t)a->lighting_reactive);
	sm_views_save_lists(a, s);
	commit(s);
}

/* ---- Lighting ---------------------------------------------------------------------------------------------------- */

/* A device's name in the store: its id may hold what a setting's name may not. */
static dd_string lighting_name(dd_string id, char* text, size_t cap)
{
	(void)snprintf(text, cap, "look_%016" PRIx64, sm_identity(id));
	return cstr(text);
}

void sm_settings_save_lighting(const sm_lighting_device* device, const sm_lighting_state* look)
{
	const uint8_t bytes[LIGHTING_BYTES] = {look->mode,       look->color.r,
	                                       look->color.g,    look->color.b,
	                                       look->brightness, look->speed,
	                                       look->direction,  look->random_color ? 1 : 0};
	sys_settings* s = pf_settings();
	char name[32];
	if (s == NULL)
	{
		return;
	}
	sys_settings_begin(s);
	(void)sys_settings_set_bytes(s, cstr("lighting"), lighting_name(device->id, name, sizeof name),
	                             dd_view_u8_make(bytes, sizeof bytes));
	commit(s);
}

bool sm_settings_load_lighting(const sm_lighting_device* device, sm_lighting_state* look)
{
	const sys_settings* s = pf_settings();
	uint8_t storage[LIGHTING_BYTES];
	dd_view_u8 bytes;
	size_t needed = 0;
	char name[32];
	if (s == NULL ||
	    sys_settings_get_bytes(s, cstr("lighting"), lighting_name(device->id, name, sizeof name),
	                           dd_slice_u8_make(storage, sizeof storage), &bytes, &needed) != DD_OK ||
	    bytes.len != LIGHTING_BYTES || bytes.p[5] < 1 || bytes.p[5] > 5 ||
	    sm_lighting_find_mode_code(device->protocol, bytes.p[0]) == NULL)
	{
		return false;
	}
	look->mode = bytes.p[0];
	look->color.r = bytes.p[1];
	look->color.g = bytes.p[2];
	look->color.b = bytes.p[3];
	look->brightness = bytes.p[4];
	look->speed = bytes.p[5];
	look->direction = bytes.p[6];
	look->random_color = bytes.p[7] != 0;
	return true;
}
