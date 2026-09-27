/* SysMate by Zac Walker
 *
 * The icon on the tray, which shows the processor's load or the GPU's temperature as a number, and the notifications
 * sent from it: the GPU hot, the system drive nearly full. All are off until the user asks. */

#include "app.h"

#include "libdesktop/sys/log.h"
#include "libdesktop/sys/time.h"

#include <stdio.h>
#include <string.h>

enum
{
	GLYPH_WIDTH = 3,
	GLYPH_HEIGHT = 5,
	UNKNOWN = 10, /* the glyph for no reading: a dash */
	WARM_PERCENT = 75,
	HOT_PERCENT = 90,
	WARM_CELSIUS = 75
};

#define GB (1024.0 * 1024.0 * 1024.0)

static dd_string cstr(const char* s)
{
	return dd_string_cstr(s);
}

/* The digits, a row to each entry and its leftmost pixel in bit 2. */
static const uint8_t glyphs[UNKNOWN + 1][GLYPH_HEIGHT] = {
	{7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7},
	{7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7}, {0, 0, 7, 0, 0},
};

static void fill(uint8_t* pixels, int x, int y, int width, int height, const uint8_t bgr[3])
{
	int row;
	int column;
	for (row = y; row < y + height; ++row)
	{
		for (column = x; column < x + width; ++column)
		{
			uint8_t* p = pixels + ((size_t)row * SM_TRAY_SIZE + (size_t)column) * 4;
			p[0] = bgr[0];
			p[1] = bgr[1];
			p[2] = bgr[2];
			p[3] = 255;
		}
	}
}

void sm_tray_draw(uint32_t value, bool known, bool heat, uint8_t* pixels)
{
	static const uint8_t ground[3] = {0x26, 0x20, 0x20};
	static const uint8_t calm[3] = {0xFF, 0xFF, 0xFF};
	static const uint8_t warm[3] = {0x30, 0xB4, 0xFF};
	static const uint8_t hot[3] = {0x50, 0x60, 0xFF};
	const uint32_t shown = value > 999 ? 999 : value;
	const bool is_hot = known && shown >= (heat ? (uint32_t)SM_ALERT_CELSIUS : (uint32_t)HOT_PERCENT);
	const bool is_warm = known && shown >= (heat ? (uint32_t)WARM_CELSIUS : (uint32_t)WARM_PERCENT);
	const uint8_t* ink = is_hot ? hot : is_warm ? warm : calm;
	uint8_t digits[3];
	int count = 0;
	int i;
	if (!known)
	{
		digits[count++] = UNKNOWN;
		digits[count++] = UNKNOWN;
	}
	else
	{
		if (shown >= 100)
		{
			digits[count++] = (uint8_t)(shown / 100);
		}
		if (shown >= 10)
		{
			digits[count++] = (uint8_t)(shown / 10 % 10);
		}
		digits[count++] = (uint8_t)(shown % 10);
	}
	{
		/* Even sizes, so that a tray half the picture's size still has whole pixels; three digits only just fit. */
		const int across = count == 3 ? 3 : 4;
		const int down = 4;
		const int gap = count == 3 ? 2 : 4;
		const int width = count * GLYPH_WIDTH * across + (count - 1) * gap;
		int x = (SM_TRAY_SIZE - width) / 2;
		const int y = (SM_TRAY_SIZE - GLYPH_HEIGHT * down) / 2;
		fill(pixels, 0, 0, SM_TRAY_SIZE, SM_TRAY_SIZE, ground);
		for (i = 0; i < count; ++i)
		{
			int row;
			int column;
			for (row = 0; row < GLYPH_HEIGHT; ++row)
			{
				for (column = 0; column < GLYPH_WIDTH; ++column)
				{
					if ((glyphs[digits[i]][row] >> (GLYPH_WIDTH - 1 - column) & 1) != 0)
					{
						fill(pixels, x + column * across, y + row * down, across, down, ink);
					}
				}
			}
			x += GLYPH_WIDTH * across + gap;
		}
	}
}

bool sm_has_tray(void)
{
	return (pf_capabilities() & PF_CAP_TRAY) != 0;
}

bool sm_has_alerts(void)
{
	return (pf_capabilities() & PF_CAP_NOTIFICATIONS) != 0;
}

static bool icon_wanted(const sm_app* a)
{
	return !a->unseen && a->views_open && sm_has_tray() &&
	       (a->tray.wanted || (sm_has_alerts() && (a->tray.alert_heat || a->tray.alert_disk)));
}

static uint32_t rounded(double value)
{
	return value > 0.0 ? (uint32_t)(value + 0.5) : 0;
}

void sm_tray_tip(const sm_app* a, char* text, size_t cap)
{
	const sm_sample* s = &a->sample;
	char gpu[64];
	gpu[0] = 0;
	if (s->gpu_available)
	{
		(void)snprintf(gpu, sizeof gpu, "\nGPU %u%%", (unsigned)rounded(s->gpu_percent));
	}
	if (s->gpu_temperature_c > 0.0)
	{
		const size_t len = strlen(gpu);
		(void)snprintf(gpu + len, sizeof gpu - len,
		               "%s%u \xC2\xB0"
		               "C",
		               len != 0 ? ", " : "\nGPU ", (unsigned)rounded(s->gpu_temperature_c));
	}
	(void)snprintf(text, cap, "CPU %u%%\nMemory %u%%%s\n%.1f GB free", (unsigned)rounded(s->cpu_percent),
	               (unsigned)s->memory_load, gpu, (double)s->disk_free_bytes / GB);
}

/* Puts the icon on the tray, changes it to the last sample, or takes it off. */
static void show_icon(sm_app* a)
{
	sm_tray* t = &a->tray;
	uint8_t pixels[SM_TRAY_SIZE * SM_TRAY_SIZE * 4];
	char tip[sizeof t->tip];
	pf_tray_desc desc;
	const bool known = !t->shows_heat || a->sample.gpu_temperature_c > 0.0;
	const uint32_t value = rounded(t->shows_heat ? a->sample.gpu_temperature_c : a->sample.cpu_percent);
	if (!icon_wanted(a))
	{
		if (t->installed)
		{
			(void)pf_tray_remove();
			t->installed = false;
			sm_update_commands(a);
			if (a->views_open && !a->compact_open)
			{
				/* The icon may have been the only way back to a hidden window. */
				(void)pf_window_command(SM_WINDOW, PF_CMD_SHOW);
			}
		}
		return;
	}
	sm_tray_tip(a, tip, sizeof tip);
	if (t->installed && strcmp(tip, t->tip) == 0 && t->value == value && t->drawn_heat == t->shows_heat)
	{
		return;
	}
	sm_tray_draw(value, known, t->shows_heat, pixels);
	memset(&desc, 0, sizeof desc);
	desc.icon.pixels = pixels;
	desc.icon.width = SM_TRAY_SIZE;
	desc.icon.height = SM_TRAY_SIZE;
	desc.icon.stride = (ptrdiff_t)SM_TRAY_SIZE * 4;
	desc.icon.format = DD_PIXEL_BGRA8;
	desc.icon.orientation = DD_ORIENTATION_TOP_LEFT;
	desc.tooltip = cstr(tip);
	desc.view = &a->main_view.view;
	desc.token = SM_POST_TRAY;
	desc.generation = a->main_view.view.generation;
	if (pf_tray_set(&desc) != DD_OK)
	{
		/* The taskbar may not be there yet: the next sample tries again. */
		return;
	}
	memcpy(t->tip, tip, sizeof tip);
	t->value = value;
	t->drawn_heat = t->shows_heat;
	if (!t->installed)
	{
		t->installed = true;
		sm_update_commands(a);
	}
}

static void notify(const char* title, const char* text)
{
	if (pf_tray_balloon(cstr(title), cstr(text), PF_BALLOON_WARNING) != DD_OK)
	{
		sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("alert"), cstr(text));
	}
}

uint32_t sm_check_alerts(sm_app* a, uint64_t now_ns)
{
	sm_tray* t = &a->tray;
	uint32_t raised = 0;
	if (sm_alert_step(&t->heat, a->sample.gpu_temperature_c, t->alert_heat && a->sample.gpu_temperature_c > 0.0,
	                  (double)SM_ALERT_CELSIUS, (double)SM_ALERT_CELSIUS - 5.0,
	                  (uint64_t)SM_ALERT_SECONDS * UINT64_C(1000000000), now_ns))
	{
		raised |= SM_ALERT_HEAT;
	}
	/* Turned over, so that less space is a higher reading. */
	if (sm_alert_step(&t->disk, -(double)a->sample.disk_free_bytes / GB,
	                  t->alert_disk && a->sample.disk_total_bytes != 0, -(double)SM_ALERT_DISK_GB,
	                  -(double)SM_ALERT_DISK_GB - 1.0, 0, now_ns))
	{
		raised |= SM_ALERT_DISK;
	}
	return raised;
}

void sm_tray_sampled(sm_app* a)
{
	char text[SM_TEXT_BYTES];
	uint32_t raised;
	show_icon(a);
	if (!a->tray.installed)
	{
		return;
	}
	raised = sm_check_alerts(a, sys_monotonic_ns());
	if ((raised & SM_ALERT_HEAT) != 0)
	{
		(void)snprintf(text, sizeof text,
		               "The GPU has been at %d \xC2\xB0"
		               "C or more for %d seconds. It is now at %u \xC2\xB0"
		               "C.",
		               (int)SM_ALERT_CELSIUS, (int)SM_ALERT_SECONDS, (unsigned)rounded(a->sample.gpu_temperature_c));
		notify("The GPU is hot", text);
	}
	if ((raised & SM_ALERT_DISK) != 0)
	{
		(void)snprintf(text, sizeof text,
		               "The system drive has %.1f GB free. The Cleanup tab can clear temporary files.",
		               (double)a->sample.disk_free_bytes / GB);
		notify("The system drive is nearly full", text);
	}
}

/* ---- What the user does with it ---------------------------------------------------------------------------------- */

void sm_show_main(void)
{
	pf_window_info info;
	if (pf_window_exists(SM_COMPACT_WINDOW))
	{
		/* Its closing shows the main window. */
		(void)pf_window_close(SM_COMPACT_WINDOW);
		return;
	}
	if (pf_window_get(SM_WINDOW, &info) != DD_OK || !info.minimised)
	{
		/* Activating restores a minimised window; showing it would forget that it was maximised. */
		(void)pf_window_command(SM_WINDOW, PF_CMD_SHOW);
	}
	(void)pf_window_command(SM_WINDOW, PF_CMD_ACTIVATE);
}

void sm_hide_to_tray(sm_app* a)
{
	if (a->tray.installed)
	{
		(void)pf_window_command(SM_WINDOW, PF_CMD_HIDE);
	}
}

/* The menu belongs to the window, so the window is shown under it. x and y are the pointer's, in screen pixels. */
static void show_menu(sm_app* a, int32_t x, int32_t y)
{
	pf_window_info info;
	ld_pointf at = {0.0f, 0.0f};
	if (a->compact_open)
	{
		/* The main window is hidden until the compact view has closed, which is after this returns. */
		a->tray.menu_waits = true;
		a->tray.menu_x = x;
		a->tray.menu_y = y;
		sm_show_main();
		return;
	}
	sm_show_main();
	if (pf_window_get(SM_WINDOW, &info) == DD_OK && info.scale > 0)
	{
		const int32_t border = (info.bounds.right - info.bounds.left - info.size.width) / 2;
		const int32_t edge = border > 0 ? border : 0;
		at.x = (float)((double)(x - (info.bounds.left + edge)) / (double)info.scale);
		at.y = (float)((double)(y - (info.bounds.bottom - edge - info.size.height)) / (double)info.scale);
	}
	if (ui_menu_show(&a->main_view.view, SM_MENU_TRAY, 0, 0, at) != DD_OK)
	{
		sys_log_write(pf_log(), SYS_LOG_MESSAGE, cstr("menu"), cstr("The tray menu could not be opened."));
	}
}

void sm_tray_compact_closed(sm_app* a)
{
	uint8_t bytes[12];
	dd_writer w = dd_writer_make(dd_slice_u8_make(bytes, sizeof bytes));
	if (!a->tray.menu_waits)
	{
		return;
	}
	a->tray.menu_waits = false;
	dd_write_u32le(&w, (uint32_t)PF_TRAY_MENU);
	dd_write_u32le(&w, (uint32_t)a->tray.menu_x);
	dd_write_u32le(&w, (uint32_t)a->tray.menu_y);
	(void)pf_post(&a->main_view.view, SM_POST_TRAY, a->main_view.view.generation, dd_writer_written(&w));
}

void sm_tray_heard(sm_app* a, dd_view_u8 payload)
{
	dd_reader r = dd_reader_make(payload);
	const uint32_t event = dd_read_u32le(&r);
	if (r.failed)
	{
		return;
	}
	if (event == (uint32_t)PF_TRAY_MENU)
	{
		const int32_t x = (int32_t)dd_read_u32le(&r);
		const int32_t y = (int32_t)dd_read_u32le(&r);
		if (!r.failed)
		{
			show_menu(a, x, y);
		}
	}
	else if (event == (uint32_t)PF_TRAY_ACTIVATE || event == (uint32_t)PF_TRAY_BALLOON)
	{
		sm_show_main();
	}
}

void sm_tray_command(sm_app* a, uint32_t id)
{
	sm_tray* t = &a->tray;
	switch (id)
	{
	case SM_CMD_TRAY:
		t->wanted = !(t->wanted || t->alert_heat || t->alert_disk);
		if (!t->wanted)
		{
			/* A notification comes from the icon: without it there are none. */
			t->alert_heat = false;
			t->alert_disk = false;
		}
		break;
	case SM_CMD_TRAY_CPU: t->shows_heat = false; break;
	case SM_CMD_TRAY_HEAT: t->shows_heat = true; break;
	case SM_CMD_ALERT_HEAT:
		t->alert_heat = !t->alert_heat;
		memset(&t->heat, 0, sizeof t->heat);
		break;
	case SM_CMD_ALERT_DISK:
		t->alert_disk = !t->alert_disk;
		memset(&t->disk, 0, sizeof t->disk);
		break;
	default: return;
	}
	if (sm_keeps_settings(a))
	{
		sm_settings_save(a);
	}
	show_icon(a);
	sm_update_commands(a);
}

void sm_tray_stop(sm_app* a)
{
	if (a->tray.installed)
	{
		(void)pf_tray_remove();
		a->tray.installed = false;
	}
}
