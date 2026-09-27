/* localtime_r is POSIX, which -std=c17 hides. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "native_internal.h"

#include "libdesktop/sys/launch.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

void sm_record_gpu_temperature(sm_sample* sample, const double celsius)
{
	/* Drivers can return zero or a sentinel even when the query succeeds. */
	if (celsius > sample->gpu_temperature_c && celsius <= 150.0)
	{
		sample->gpu_temperature_c = celsius;
	}
}

/* ---- A process's details, on Linux and macOS --------------------------------------------------------------------- */

#ifndef _WIN32
bool sm_priority_to_nice(const sm_priority priority, int* nice_value)
{
	switch (priority)
	{
	case SM_PRIORITY_LOW: *nice_value = 19; return true;
	case SM_PRIORITY_BELOW_NORMAL: *nice_value = 10; return true;
	case SM_PRIORITY_NORMAL: *nice_value = 0; return true;
	case SM_PRIORITY_ABOVE_NORMAL: *nice_value = -5; return true;
	case SM_PRIORITY_HIGH: *nice_value = -10; return true;
	case SM_PRIORITY_UNKNOWN:
	case SM_PRIORITY_REALTIME: break;
	}
	return false;
}

sm_priority sm_priority_of_nice(const int nice_value)
{
	return nice_value >= 15   ? SM_PRIORITY_LOW
	       : nice_value > 0   ? SM_PRIORITY_BELOW_NORMAL
	       : nice_value == 0  ? SM_PRIORITY_NORMAL
	       : nice_value > -10 ? SM_PRIORITY_ABOVE_NORMAL
	                          : SM_PRIORITY_HIGH;
}

dd_string sm_local_time_text(const int64_t seconds, dd_arena* arena)
{
	const time_t time = (time_t)seconds;
	struct tm local;
	char text[64];
	if (localtime_r(&time, &local) == NULL || strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S", &local) == 0)
	{
		return dd_string_make(NULL, 0);
	}
	return sm_text(arena, text);
}

dd_string sm_join_arguments(dd_string text, dd_arena* arena)
{
	while (text.len != 0 && text.p[text.len - 1] == 0)
	{
		--text.len;
	}
	const dd_slice_u8 out = dd_arena_bytes(arena, text.len);
	for (size_t i = 0; i < out.len; ++i)
	{
		out.p[i] = text.p[i] != 0 ? text.p[i] : (uint8_t)' ';
	}
	return dd_string_make(out.p, out.len);
}

bool sm_has_efficiency_mode(void)
{
	return false;
}

const char* sm_set_process_efficiency(const sm_process* process, const bool on, const dd_allocator* alloc)
{
	(void)process;
	(void)on;
	(void)alloc;
	return "Efficiency mode is a Windows feature.";
}
#endif

/* ---- The process order -------------------------------------------------------------------------------------------- */

static bool process_before(const sm_process* left, const sm_process* right)
{
	const int32_t name_order = sm_compare_folded(left->name, right->name);
	if (name_order != 0)
	{
		return name_order < 0;
	}
	return left->pid < right->pid;
}

/* A stable merge sort, bottom up, through a copy in scratch; unsorted where scratch refuses the copy. */
static void sort_processes(sm_process* processes, const size_t count, dd_arena* scratch)
{
	sm_process* copy;
	size_t width;
	if (count < 2)
	{
		return;
	}
	copy = (sm_process*)dd_arena_array(scratch, count, sizeof(sm_process), _Alignof(sm_process));
	if (copy == NULL)
	{
		return;
	}
	for (width = 1; width < count; width *= 2)
	{
		size_t lo;
		for (lo = 0; lo < count; lo += 2 * width)
		{
			const size_t mid = lo + width < count ? lo + width : count;
			const size_t hi = lo + 2 * width < count ? lo + 2 * width : count;
			size_t i = lo;
			size_t j = mid;
			size_t k = lo;
			while (i < mid && j < hi)
			{
				if (process_before(&processes[j], &processes[i]))
				{
					copy[k++] = processes[j++];
				}
				else
				{
					copy[k++] = processes[i++];
				}
			}
			while (i < mid)
			{
				copy[k++] = processes[i++];
			}
			while (j < hi)
			{
				copy[k++] = processes[j++];
			}
		}
		memcpy(processes, copy, count * sizeof(sm_process));
	}
}

/* ---- Cursors ------------------------------------------------------------------------------------------------------ */

static size_t record_size(const uint32_t listing)
{
	switch ((sm_listing)listing)
	{
	case SM_LIST_PROCESSES: return sizeof(sm_process);
	case SM_LIST_MODULES: return sizeof(sm_module);
	case SM_LIST_CONNECTIONS: return sizeof(sm_connection);
	case SM_LIST_WINDOWS: return sizeof(sm_window);
	}
	return 0;
}

/* The text fields of a record, which next copies into the caller's text. */
static size_t strings_of(const uint32_t listing, uint8_t* record, dd_string* fields[5])
{
	switch ((sm_listing)listing)
	{
	case SM_LIST_PROCESSES:
	{
		sm_process* p = (sm_process*)record;
		fields[0] = &p->name;
		fields[1] = &p->path;
		return 2;
	}
	case SM_LIST_MODULES:
	{
		sm_module* m = (sm_module*)record;
		fields[0] = &m->name;
		fields[1] = &m->path;
		return 2;
	}
	case SM_LIST_CONNECTIONS:
	{
		sm_connection* c = (sm_connection*)record;
		fields[0] = &c->protocol;
		fields[1] = &c->local_address;
		fields[2] = &c->remote_address;
		fields[3] = &c->state;
		fields[4] = &c->process_name;
		return 5;
	}
	case SM_LIST_WINDOWS:
	{
		sm_window* w = (sm_window*)record;
		fields[0] = &w->title;
		fields[1] = &w->class_name;
		return 2;
	}
	}
	return 0;
}

static dd_status cursor_begin(sm_cursor* it, const uint32_t listing, const dd_allocator* alloc, dd_error* err)
{
	memset(it, 0, sizeof *it);
	if (alloc == NULL)
	{
		return dd_fail(err, DD_INVALID_ARGUMENT, dd_string_cstr("A listing needs an allocator."));
	}
	dd_arena_init_growable(&it->arena, alloc, 0);
	it->listing = listing;
	return DD_OK;
}

static dd_status cursor_taken(sm_cursor* it, const dd_status status, const void* records, const size_t count,
                              dd_error* err)
{
	if (status != DD_OK || it->arena.failed)
	{
		const dd_status failure = it->arena.failed ? DD_NO_MEMORY : status;
		sm_cursor_close(it);
		return dd_fail(err, failure, dd_string_cstr("The system's listing could not be read."));
	}
	it->records = records;
	it->count = count;
	it->next = 0;
	return DD_OK;
}

static bool copy_text(const dd_slice_u8 text, size_t* used, dd_string* s)
{
	if (s->len > text.len - *used)
	{
		return false;
	}
	if (s->len != 0)
	{
		memcpy(text.p + *used, s->p, s->len);
		*s = dd_string_make(text.p + *used, s->len);
	}
	*used += s->len;
	return true;
}

static dd_status cursor_next(sm_cursor* it, const uint32_t listing, void* out, const size_t cap, const dd_slice_u8 text,
                             size_t* count, dd_error* err)
{
	const size_t size = record_size(listing);
	size_t used = 0;
	size_t n = 0;
	*count = 0;
	if (it->listing != listing)
	{
		return dd_fail(err, DD_INVALID_ARGUMENT, dd_string_cstr("The cursor lists something else."));
	}
	while (n < cap && it->next < it->count)
	{
		uint8_t* record = (uint8_t*)out + n * size;
		dd_string* fields[5];
		const size_t mark = used;
		bool fits = true;
		size_t field_count;
		size_t f;
		memcpy(record, (const uint8_t*)it->records + it->next * size, size);
		field_count = strings_of(listing, record, fields);
		for (f = 0; f < field_count && fits; ++f)
		{
			fits = copy_text(text, &used, fields[f]);
		}
		if (!fits)
		{
			used = mark;
			break;
		}
		++n;
		++it->next;
	}
	if (n == 0 && it->next < it->count)
	{
		return dd_fail(err, DD_TOO_SMALL, dd_string_cstr("The buffer holds not one record and its text."));
	}
	*count = n;
	return DD_OK;
}

dd_status sm_processes_open(sm_cursor* it, const bool usage, const dd_allocator* alloc, dd_error* err)
{
	sm_process_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_PROCESSES, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_processes(&it->arena, usage, &list);
	if (status == DD_OK)
	{
		sort_processes(list.p, list.len, &it->arena);
	}
	return cursor_taken(it, status, list.p, list.len, err);
}

dd_status sm_loads_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err)
{
	sm_process_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_PROCESSES, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_loads(&it->arena, &list);
	return cursor_taken(it, status, list.p, list.len, err);
}

uint8_t sm_whole_percent(const double percent)
{
	return percent >= 100.0 ? 100 : percent > 0.0 ? (uint8_t)(percent + 0.5) : 0;
}

#ifndef _WIN32
void sm_process_sampling_stop(void)
{
}
#endif

dd_status sm_modules_open(sm_cursor* it, const uint32_t pid, const dd_allocator* alloc, dd_error* err)
{
	sm_module_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_MODULES, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_modules(pid, &it->arena, &list);
	return cursor_taken(it, status, list.p, list.len, err);
}

dd_status sm_connections_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err)
{
	sm_connection_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_CONNECTIONS, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_network(&it->arena, &list);
	return cursor_taken(it, status, list.p, list.len, err);
}

dd_status sm_windows_open(sm_cursor* it, const dd_allocator* alloc, dd_error* err)
{
	sm_window_slice list = {0};
	dd_status status = cursor_begin(it, SM_LIST_WINDOWS, alloc, err);
	if (status != DD_OK)
	{
		return status;
	}
	status = sm_snapshot_windows(&it->arena, &list);
	return cursor_taken(it, status, list.p, list.len, err);
}

dd_status sm_processes_next(sm_cursor* it, sm_process* out, const size_t cap, const dd_slice_u8 text, size_t* count,
                            dd_error* err)
{
	return cursor_next(it, SM_LIST_PROCESSES, out, cap, text, count, err);
}

dd_status sm_modules_next(sm_cursor* it, sm_module* out, const size_t cap, const dd_slice_u8 text, size_t* count,
                          dd_error* err)
{
	return cursor_next(it, SM_LIST_MODULES, out, cap, text, count, err);
}

dd_status sm_connections_next(sm_cursor* it, sm_connection* out, const size_t cap, const dd_slice_u8 text,
                              size_t* count, dd_error* err)
{
	return cursor_next(it, SM_LIST_CONNECTIONS, out, cap, text, count, err);
}

dd_status sm_windows_next(sm_cursor* it, sm_window* out, const size_t cap, const dd_slice_u8 text, size_t* count,
                          dd_error* err)
{
	return cursor_next(it, SM_LIST_WINDOWS, out, cap, text, count, err);
}

void sm_cursor_close(sm_cursor* it)
{
	if (it->arena.alloc != NULL)
	{
		dd_arena_free(&it->arena);
	}
	memset(it, 0, sizeof *it);
}

/* ---- The summary -------------------------------------------------------------------------------------------------- */

void sm_summary_add(dd_arena* arena, sm_list* rows, const char* label, const dd_string value)
{
	sm_summary_row* row = (sm_summary_row*)sm_list_push(arena, rows);
	if (row == NULL)
	{
		return;
	}
	row->label = sm_text(arena, label);
	row->value = value;
}

void sm_summary_add_disk(dd_arena* arena, sm_list* rows, const sm_hardware* hardware)
{
	char label[48];
	if (hardware->disk_total_bytes == 0)
	{
		return;
	}
	(void)snprintf(label, sizeof label, "Disk %c: Total", (char)hardware->system_drive);
	sm_summary_add(arena, rows, label, sm_format_bytes(arena, hardware->disk_total_bytes));
	(void)snprintf(label, sizeof label, "Disk %c: Free", (char)hardware->system_drive);
	sm_summary_add(arena, rows, label, sm_format_bytes(arena, hardware->disk_free_bytes));
}

/* ---- The actions every system words alike ------------------------------------------------------------------------ */

const char* sm_show_process(const sm_process* process)
{
	dd_error error = {0};
	if (process->path.len == 0)
	{
		return "The process path is unavailable.";
	}
	return sys_reveal_path(process->path, &error) == DD_OK ? NULL : "The file could not be shown.";
}

/* A module's "Show in" reveals its file, which must have a path. */
const char* sm_show_module(const sm_module* module)
{
	dd_error error = {0};
	if (module->path.len == 0)
	{
		return "The module's path is unavailable.";
	}
	return sys_reveal_path(module->path, &error) == DD_OK ? NULL : "The file could not be shown.";
}

const char* sm_open_url(const char* url)
{
	dd_error error = {0};
	if (sys_open_url(dd_string_cstr(url), &error) != DD_OK)
	{
		return "The requested action could not be started.";
	}
	return NULL;
}

/* ---- Peripheral RGB lighting codecs and helpers ------------------------------------------------------------------ */

/* clang-format off */
static const sm_lighting_mode_info evision_modes[] = {
	{SM_EVISION_MODE_STATIC + 1,           SM_EVISION_MODE_STATIC,           true,  false, false, false, DD_STR("static"),           DD_STR("Static")},
	{SM_EVISION_MODE_BREATHING + 1,        SM_EVISION_MODE_BREATHING,        true,  true,  true,  false, DD_STR("breathing"),        DD_STR("Breathing")},
	{SM_EVISION_MODE_SPECTRUM + 1,         SM_EVISION_MODE_SPECTRUM,         false, true,  false, false, DD_STR("spectrum"),         DD_STR("Spectrum Cycle")},
	{SM_EVISION_MODE_WAVE_LONG + 1,        SM_EVISION_MODE_WAVE_LONG,        true,  true,  true,  true,  DD_STR("wave"),             DD_STR("Color Wave")},
	{SM_EVISION_MODE_WAVE_SHORT + 1,       SM_EVISION_MODE_WAVE_SHORT,       true,  true,  true,  true,  DD_STR("wave_short"),       DD_STR("Wave Short")},
	{SM_EVISION_MODE_COLOR_WHEEL + 1,      SM_EVISION_MODE_COLOR_WHEEL,      true,  true,  true,  true,  DD_STR("wheel"),            DD_STR("Color Wheel")},
	{SM_EVISION_MODE_REACTIVE + 1,         SM_EVISION_MODE_REACTIVE,         true,  true,  true,  false, DD_STR("reactive"),         DD_STR("Reactive")},
	{SM_EVISION_MODE_RIPPLE + 1,           SM_EVISION_MODE_RIPPLE,           true,  true,  true,  false, DD_STR("ripple"),           DD_STR("Ripple")},
	{SM_EVISION_MODE_REACTIVE_LINE + 1,    SM_EVISION_MODE_REACTIVE_LINE,    true,  true,  true,  false, DD_STR("reactive_line"),    DD_STR("Reactive Line")},
	{SM_EVISION_MODE_STARLIGHT + 1,        SM_EVISION_MODE_STARLIGHT,        true,  true,  true,  false, DD_STR("starlight"),        DD_STR("Starlight")},
	{SM_EVISION_MODE_BLOOMING + 1,         SM_EVISION_MODE_BLOOMING,         false, true,  false, false, DD_STR("blooming"),         DD_STR("Blooming")},
	{SM_EVISION_MODE_RAINBOW_VERTICAL + 1, SM_EVISION_MODE_RAINBOW_VERTICAL, false, true,  false, true,  DD_STR("rainbow_vertical"), DD_STR("Rainbow Vertical")},
	{SM_EVISION_MODE_HURRICANE + 1,        SM_EVISION_MODE_HURRICANE,        true,  true,  true,  false, DD_STR("hurricane"),        DD_STR("Hurricane")},
	{SM_EVISION_MODE_ACCUMULATE + 1,       SM_EVISION_MODE_ACCUMULATE,       true,  true,  true,  false, DD_STR("accumulate"),       DD_STR("Accumulate")},
	{SM_EVISION_MODE_DIGITAL_RAIN + 1,     SM_EVISION_MODE_DIGITAL_RAIN,     true,  true,  true,  false, DD_STR("digital_rain"),     DD_STR("Digital Rain")},
	{SM_EVISION_MODE_VISOR + 1,            SM_EVISION_MODE_VISOR,            true,  true,  true,  false, DD_STR("visor"),            DD_STR("Visor")},
	{SM_EVISION_MODE_SURMOUNT + 1,         SM_EVISION_MODE_SURMOUNT,         false, true,  false, false, DD_STR("surmount"),         DD_STR("Surmount")},
	{SM_EVISION_MODE_RAINBOW_CIRCLE + 1,   SM_EVISION_MODE_RAINBOW_CIRCLE,   false, true,  false, true,  DD_STR("rainbow_circle"),   DD_STR("Rainbow Circle")},
	{SM_EVISION_MODE_CUSTOM + 1,           SM_EVISION_MODE_CUSTOM,           true,  false, false, false, DD_STR("custom"),           DD_STR("Custom Fill")},
	{SM_EVISION_MODE_OFF + 1,              SM_EVISION_MODE_OFF,              false, false, false, false, DD_STR("off"),              DD_STR("Off")},
};

static const sm_lighting_mode_info xenta_modes[] = {
	{SM_XENTA_MODE_STATIC + 1,        SM_XENTA_MODE_STATIC,        true,  false, false, false, DD_STR("static"),        DD_STR("Static")},
	{SM_XENTA_MODE_BREATHING + 1,     SM_XENTA_MODE_BREATHING,     true,  true,  false, false, DD_STR("breathing"),     DD_STR("Breathing")},
	{SM_XENTA_MODE_NEON + 1,          SM_XENTA_MODE_NEON,          false, true,  false, false, DD_STR("neon"),          DD_STR("Neon")},
	{SM_XENTA_MODE_COLOR_CYCLE + 1,   SM_XENTA_MODE_COLOR_CYCLE,   false, true,  false, false, DD_STR("color_cycle"),   DD_STR("Color Cycle")},
	{SM_XENTA_MODE_STATIC_DPI + 1,    SM_XENTA_MODE_STATIC_DPI,    false, false, false, false, DD_STR("static_dpi"),    DD_STR("Static DPI")},
	{SM_XENTA_MODE_BREATHING_DPI + 1, SM_XENTA_MODE_BREATHING_DPI, false, true,  false, false, DD_STR("breathing_dpi"), DD_STR("Breathing DPI")},
	{SM_XENTA_MODE_OFF + 1,           SM_XENTA_MODE_OFF,           false, false, false, false, DD_STR("off"),           DD_STR("Off")},
};

static const sm_lighting_mode_info solid_modes[] = {
	{SM_LIGHTING_SOLID_STATIC + 1, SM_LIGHTING_SOLID_STATIC, true,  false, false, false, DD_STR("static"), DD_STR("Solid")},
	{SM_LIGHTING_SOLID_OFF + 1,    SM_LIGHTING_SOLID_OFF,    false, false, false, false, DD_STR("off"),    DD_STR("Off")},
};

static const sm_rgb_color lighting_palette[SM_LIGHTING_PALETTE_COUNT] = {
	{255, 32,  48,  0}, /* Crimson Red */
	{255, 96,  0,   0}, /* Vivid Orange */
	{255, 180, 0,   0}, /* Amber Gold */
	{255, 240, 48,  0}, /* Bright Yellow */
	{128, 255, 0,   0}, /* Lime */
	{0,   216, 104, 0}, /* Emerald */
	{0,   224, 184, 0}, /* Mint */
	{0,   204, 255, 0}, /* Cyan */
	{0,   140, 255, 0}, /* Sky Blue */
	{32,  80,  255, 0}, /* Cobalt Blue */
	{112, 48,  255, 0}, /* Indigo */
	{180, 0,   255, 0}, /* Electric Purple */
	{255, 0,   200, 0}, /* Magenta */
	{255, 72,  144, 0}, /* Hot Pink */
	{255, 232, 200, 0}, /* Warm White */
	{245, 248, 255, 0}, /* Cool White */
};
/* clang-format on */

static uint8_t clamp_u8(const uint8_t value, const uint8_t lo, const uint8_t hi)
{
	return value < lo ? lo : value > hi ? hi : value;
}

static double clamp_f64(const double value, const double lo, const double hi)
{
	return value < lo ? lo : value > hi ? hi : value;
}

static int lighting_hex_digit(const uint8_t ch)
{
	if (ch >= '0' && ch <= '9')
	{
		return (int)(ch - '0');
	}
	if (ch >= 'a' && ch <= 'f')
	{
		return (int)(ch - 'a') + 10;
	}
	if (ch >= 'A' && ch <= 'F')
	{
		return (int)(ch - 'A') + 10;
	}
	return -1;
}

static uint8_t channel_byte(const double value)
{
	const long rounded = lround(value * 255.0);
	return (uint8_t)(rounded < 0 ? 0 : rounded > 255 ? 255 : rounded);
}

size_t sm_rgb_format_hex(const sm_rgb_color color, char out[8])
{
	const int n = snprintf(out, 8, "#%02X%02X%02X", (unsigned)color.r, (unsigned)color.g, (unsigned)color.b);
	return n > 0 && n < 8 ? (size_t)n : 0;
}

bool sm_rgb_parse_hex(dd_string text, sm_rgb_color* out)
{
	size_t start = 0;
	size_t end = text.len;
	int digits[6];
	size_t i;
	while (start < end && (text.p[start] == ' ' || text.p[start] == '\t'))
	{
		++start;
	}
	while (end > start && (text.p[end - 1] == ' ' || text.p[end - 1] == '\t'))
	{
		--end;
	}
	if (start < end && text.p[start] == '#')
	{
		++start;
	}
	if (end - start != 6)
	{
		return false;
	}
	for (i = 0; i < 6; ++i)
	{
		digits[i] = lighting_hex_digit(text.p[start + i]);
		if (digits[i] < 0)
		{
			return false;
		}
	}
	out->r = (uint8_t)((digits[0] << 4) | digits[1]);
	out->g = (uint8_t)((digits[2] << 4) | digits[3]);
	out->b = (uint8_t)((digits[4] << 4) | digits[5]);
	out->reserved = 0;
	return true;
}

sm_rgb_color sm_hsv_to_rgb(double hue_degrees, const double saturation, const double value)
{
	const double s = clamp_f64(saturation, 0.0, 1.0);
	const double v = clamp_f64(value, 0.0, 1.0);
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
	double c;
	double sector;
	double x;
	double m;
	hue_degrees = fmod(hue_degrees, 360.0);
	if (hue_degrees < 0.0)
	{
		hue_degrees += 360.0;
	}
	c = v * s;
	sector = hue_degrees / 60.0;
	x = c * (1.0 - fabs(fmod(sector, 2.0) - 1.0));
	m = v - c;
	if (sector < 1.0)
	{
		r = c;
		g = x;
	}
	else if (sector < 2.0)
	{
		r = x;
		g = c;
	}
	else if (sector < 3.0)
	{
		g = c;
		b = x;
	}
	else if (sector < 4.0)
	{
		g = x;
		b = c;
	}
	else if (sector < 5.0)
	{
		r = x;
		b = c;
	}
	else
	{
		r = c;
		b = x;
	}
	return (sm_rgb_color){channel_byte(r + m), channel_byte(g + m), channel_byte(b + m), 0};
}

void sm_rgb_to_hsv(const sm_rgb_color color, double* hue_degrees, double* saturation, double* value)
{
	const double r = (double)color.r / 255.0;
	const double g = (double)color.g / 255.0;
	const double b = (double)color.b / 255.0;
	const double hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	const double lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
	const double delta = hi - lo;
	double h = 0.0;
	*value = hi;
	*saturation = hi > 0.0 ? delta / hi : 0.0;
	if (delta <= 1e-6)
	{
		*hue_degrees = 0.0;
		return;
	}
	if (hi == r)
	{
		h = 60.0 * fmod((g - b) / delta, 6.0);
	}
	else if (hi == g)
	{
		h = 60.0 * (((b - r) / delta) + 2.0);
	}
	else
	{
		h = 60.0 * (((r - g) / delta) + 4.0);
	}
	if (h < 0.0)
	{
		h += 360.0;
	}
	*hue_degrees = h;
}

dd_string sm_lighting_kind_label(const sm_lighting_kind kind)
{
	switch (kind)
	{
	case SM_LIGHTING_KEYBOARD: return dd_string_cstr("Keyboard");
	case SM_LIGHTING_MOUSE: return dd_string_cstr("Mouse");
	case SM_LIGHTING_CHASSIS: return dd_string_cstr("Chassis");
	case SM_LIGHTING_PERIPHERAL: return dd_string_cstr("Peripheral");
	}
	return dd_string_cstr("Peripheral");
}

dd_string sm_lighting_protocol_label(const sm_lighting_protocol protocol)
{
	switch (protocol)
	{
	case SM_LIGHTING_EVISION_V1: return dd_string_cstr("EVision HID");
	case SM_LIGHTING_XENTA_1D57: return dd_string_cstr("Xenta 1D57 HID");
	case SM_LIGHTING_LAMP_ARRAY: return dd_string_cstr("Windows Dynamic Lighting");
	case SM_LIGHTING_RGB_FUSION: return dd_string_cstr("Gigabyte RGB Fusion HID");
	}
	return dd_string_cstr("HID");
}

dd_string sm_reactive_source_label(const sm_reactive_source source)
{
	switch (source)
	{
	case SM_REACTIVE_MANUAL: return dd_string_cstr("Manual");
	case SM_REACTIVE_CPU_LOAD: return dd_string_cstr("CPU Load");
	case SM_REACTIVE_GPU_LOAD: return dd_string_cstr("GPU Load");
	}
	return dd_string_cstr("Manual");
}

typedef struct sm_lighting_profile
{
	const sm_lighting_mode_info* modes;
	size_t count;
	uint8_t off_mode;
	uint8_t solid_mode;
	bool zero_is_off;
} sm_lighting_profile;

static const sm_lighting_profile lighting_profiles[] = {
	[SM_LIGHTING_EVISION_V1] = {evision_modes, sizeof evision_modes / sizeof evision_modes[0], SM_EVISION_MODE_OFF,
                                SM_EVISION_MODE_STATIC, true},
	[SM_LIGHTING_XENTA_1D57] = {xenta_modes, sizeof xenta_modes / sizeof xenta_modes[0], SM_XENTA_MODE_OFF,
                                SM_XENTA_MODE_STATIC, false},
	[SM_LIGHTING_LAMP_ARRAY] = {solid_modes, sizeof solid_modes / sizeof solid_modes[0], SM_LIGHTING_SOLID_OFF,
                                SM_LIGHTING_SOLID_STATIC, true},
	[SM_LIGHTING_RGB_FUSION] = {solid_modes, sizeof solid_modes / sizeof solid_modes[0], SM_LIGHTING_SOLID_OFF,
                                SM_LIGHTING_SOLID_STATIC, true},
};

bool sm_rgb_fusion_build_reports(const sm_lighting_state* state,
                                 uint8_t out[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE])
{
	enum
	{
		channels = SM_RGB_FUSION_REPORT_COUNT - 1,
		fixed_brightness_max = 90,
		brightness_max = 100
	};
	if (state->brightness > brightness_max ||
	    (state->mode != SM_LIGHTING_SOLID_STATIC && state->mode != SM_LIGHTING_SOLID_OFF))
	{
		return false;
	}
	const bool on = state->mode == SM_LIGHTING_SOLID_STATIC && state->brightness != 0;
	const uint8_t brightness = on ? (uint8_t)((state->brightness * fixed_brightness_max + brightness_max / 2) /
	                                          brightness_max)
	                              : 0;
	memset(out, 0, SM_RGB_FUSION_REPORT_COUNT * SM_RGB_FUSION_REPORT_SIZE);
	for (size_t channel = 0; channel < channels; ++channel)
	{
		uint8_t* report = out[channel];
		report[0] = SM_RGB_FUSION_REPORT_ID;
		report[1] = (uint8_t)(0x20 + channel);
		report[2] = (uint8_t)(1u << channel);
		report[11] = 0x01; /* Fixed effect, also used for off. */
		report[12] = brightness;
		report[14] = on ? state->color.b : 0;
		report[15] = on ? state->color.g : 0;
		report[16] = on ? state->color.r : 0;
	}
	out[channels][0] = SM_RGB_FUSION_REPORT_ID;
	out[channels][1] = 0x28;
	out[channels][2] = 0xFF;
	return true;
}

static const sm_lighting_profile* lighting_profile(const sm_lighting_protocol protocol)
{
	const size_t index = (size_t)protocol;
	return index < sizeof lighting_profiles / sizeof lighting_profiles[0] ? &lighting_profiles[index] : NULL;
}

const sm_lighting_mode_info* sm_lighting_modes(const sm_lighting_protocol protocol, size_t* count)
{
	const sm_lighting_profile* profile = lighting_profile(protocol);
	if (count != NULL)
	{
		*count = profile != NULL ? profile->count : 0;
	}
	return profile != NULL ? profile->modes : NULL;
}

bool sm_lighting_mode_is_off(const sm_lighting_protocol protocol, const uint8_t mode)
{
	const sm_lighting_profile* profile = lighting_profile(protocol);
	return profile != NULL && mode == profile->off_mode;
}

bool sm_lighting_state_is_off(const sm_lighting_device* device, const sm_lighting_state* state)
{
	const sm_lighting_profile* profile = lighting_profile(device->protocol);
	return profile != NULL && (state->mode == profile->off_mode || (profile->zero_is_off && state->brightness == 0));
}

static bool same_lighting_state(const sm_lighting_state* left, const sm_lighting_state* right)
{
	return left->mode == right->mode && left->color.r == right->color.r && left->color.g == right->color.g &&
	       left->color.b == right->color.b && left->brightness == right->brightness && left->speed == right->speed &&
	       left->direction == right->direction && left->random_color == right->random_color;
}

bool sm_lighting_draft_outdated(const sm_lighting_device* before, const sm_lighting_device* after,
                                const sm_lighting_state* draft)
{
	return (before->state_pending && !after->state_pending) || same_lighting_state(draft, &before->state);
}

void sm_lighting_state_off(const sm_lighting_device* device, sm_lighting_state* state)
{
	const sm_lighting_profile* profile = lighting_profile(device->protocol);
	if (profile != NULL)
	{
		state->mode = profile->off_mode;
		if (profile->zero_is_off)
		{
			state->brightness = 0;
		}
	}
}

void sm_lighting_state_solid(const sm_lighting_device* device, sm_lighting_state* state)
{
	const sm_lighting_profile* profile = lighting_profile(device->protocol);
	if (profile != NULL)
	{
		state->mode = profile->solid_mode;
		state->random_color = false;
		if (state->brightness == 0 || state->brightness < device->min_brightness)
		{
			state->brightness = device->max_brightness;
		}
	}
}

const sm_lighting_mode_info* sm_lighting_find_mode_code(const sm_lighting_protocol protocol, const uint8_t code)
{
	size_t count = 0;
	const sm_lighting_mode_info* modes = sm_lighting_modes(protocol, &count);
	size_t i;
	for (i = 0; i < count; ++i)
	{
		if (modes[i].code == code)
		{
			return &modes[i];
		}
	}
	return NULL;
}

const sm_lighting_mode_info* sm_lighting_find_mode_id(const sm_lighting_protocol protocol, const dd_string id)
{
	size_t count = 0;
	const sm_lighting_mode_info* modes = sm_lighting_modes(protocol, &count);
	size_t i;
	for (i = 0; i < count; ++i)
	{
		if (sm_compare_folded(modes[i].id, id) == 0 || sm_compare_folded(modes[i].label, id) == 0)
		{
			return &modes[i];
		}
	}
	return NULL;
}

dd_string sm_lighting_mode_label(const sm_lighting_protocol protocol, const uint8_t code)
{
	const sm_lighting_mode_info* info = sm_lighting_find_mode_code(protocol, code);
	return info != NULL ? info->label : dd_string_cstr("Unknown");
}

const sm_rgb_color* sm_lighting_palette(size_t* count)
{
	if (count != NULL)
	{
		*count = SM_LIGHTING_PALETTE_COUNT;
	}
	return lighting_palette;
}

sm_lighting_state sm_lighting_map_synced(const sm_lighting_device* source, const sm_lighting_state* source_state,
                                         const sm_lighting_device* target)
{
	sm_lighting_state result = target->state;
	const double source_max = source->max_brightness > 0 ? (double)source->max_brightness : 1.0;
	const double ratio = clamp_f64((double)source_state->brightness / source_max, 0.0, 1.0);
	const bool source_is_off = sm_lighting_state_is_off(source, source_state);
	long scaled;

	result.color = source_state->color;
	result.speed = clamp_u8(source_state->speed, target->min_speed, target->max_speed);
	result.direction = target->supports_direction ? source_state->direction : 0;
	result.random_color = target->supports_random_color && source_state->random_color;

	if (source->protocol == target->protocol)
	{
		result.mode = source_state->mode;
		scaled = lround(ratio * (double)target->max_brightness);
		if (scaled < (long)target->min_brightness)
		{
			scaled = (long)target->min_brightness;
		}
		if (scaled > (long)target->max_brightness)
		{
			scaled = (long)target->max_brightness;
		}
		result.brightness = (uint8_t)scaled;
		return result;
	}

	if (source_is_off)
	{
		result.brightness = target->min_brightness > 1 ? target->min_brightness : (uint8_t)1;
		sm_lighting_state_off(target, &result);
		return result;
	}

	{
		const long min_on = target->min_brightness > 1 ? (long)target->min_brightness : 1;
		scaled = lround(ratio * (double)target->max_brightness);
		if (scaled < min_on)
		{
			scaled = min_on;
		}
		if (scaled > (long)target->max_brightness)
		{
			scaled = (long)target->max_brightness;
		}
		result.brightness = (uint8_t)scaled;
	}

	if (source->protocol == SM_LIGHTING_EVISION_V1 && target->protocol == SM_LIGHTING_XENTA_1D57)
	{
		switch (source_state->mode)
		{
		case SM_EVISION_MODE_STATIC:
		case SM_EVISION_MODE_CUSTOM:
		case SM_EVISION_MODE_REACTIVE:
		case SM_EVISION_MODE_RIPPLE:
		case SM_EVISION_MODE_REACTIVE_LINE: result.mode = SM_XENTA_MODE_STATIC; break;
		case SM_EVISION_MODE_BREATHING:
		case SM_EVISION_MODE_STARLIGHT: result.mode = SM_XENTA_MODE_BREATHING; break;
		case SM_EVISION_MODE_SPECTRUM:
		case SM_EVISION_MODE_BLOOMING: result.mode = SM_XENTA_MODE_COLOR_CYCLE; break;
		default: result.mode = SM_XENTA_MODE_NEON; break;
		}
	}
	else if (source->protocol == SM_LIGHTING_XENTA_1D57 && target->protocol == SM_LIGHTING_EVISION_V1)
	{
		switch (source_state->mode)
		{
		case SM_XENTA_MODE_STATIC:
		case SM_XENTA_MODE_STATIC_DPI: result.mode = SM_EVISION_MODE_STATIC; break;
		case SM_XENTA_MODE_BREATHING:
		case SM_XENTA_MODE_BREATHING_DPI: result.mode = SM_EVISION_MODE_BREATHING; break;
		case SM_XENTA_MODE_COLOR_CYCLE: result.mode = SM_EVISION_MODE_SPECTRUM; break;
		default: result.mode = SM_EVISION_MODE_WAVE_LONG; break;
		}
	}
	else
	{
		sm_lighting_state_solid(target, &result);
	}
	return result;
}

int sm_lighting_load_band(const double percent, const int previous_band)
{
	static const double thresholds[3] = {30.0, 60.0, 82.0};
	static const double hysteresis = 3.0;
	const double clamped = clamp_f64(percent, 0.0, 100.0);
	int band;
	if (previous_band < 0 || previous_band > 3)
	{
		if (clamped < thresholds[0])
		{
			return 0;
		}
		if (clamped < thresholds[1])
		{
			return 1;
		}
		if (clamped < thresholds[2])
		{
			return 2;
		}
		return 3;
	}
	band = previous_band;
	while (band < 3 && clamped >= thresholds[band] + hysteresis)
	{
		++band;
	}
	while (band > 0 && clamped < thresholds[band - 1] - hysteresis)
	{
		--band;
	}
	return band;
}

sm_rgb_color sm_lighting_load_color(const int band)
{
	switch (band < 0 ? 0 : band > 3 ? 3 : band)
	{
	case 0: return (sm_rgb_color){0, 216, 150, 0};  /* Idle / low load: cool cyan-green */
	case 1: return (sm_rgb_color){0, 150, 255, 0};  /* Moderate load: electric blue */
	case 2: return (sm_rgb_color){255, 150, 0, 0};  /* High load: warm amber */
	default: return (sm_rgb_color){255, 32, 64, 0}; /* Peak load: crimson red */
	}
}

void sm_evision_build_packet(const uint8_t command, const uint16_t offset, const uint8_t length, const uint8_t* payload,
                             const size_t payload_len, uint8_t out[SM_EVISION_PACKET_SIZE])
{
	size_t copy_count = payload_len < (SM_EVISION_PACKET_SIZE - 8) ? payload_len : (SM_EVISION_PACKET_SIZE - 8);
	uint16_t sum = 0;
	size_t i;
	memset(out, 0, SM_EVISION_PACKET_SIZE);
	out[0] = 0x04;
	out[3] = command;
	out[4] = length;
	out[5] = (uint8_t)(offset & 0xFFu);
	out[6] = (uint8_t)((offset >> 8) & 0xFFu);
	if (payload != NULL && copy_count != 0)
	{
		memcpy(out + 8, payload, copy_count);
	}
	for (i = 3; i < SM_EVISION_PACKET_SIZE; ++i)
	{
		sum = (uint16_t)(sum + out[i]);
	}
	out[1] = (uint8_t)(sum & 0xFFu);
	out[2] = (uint8_t)((sum >> 8) & 0xFFu);
}

void sm_evision_encode_config(const sm_lighting_state* state, uint8_t out[SM_EVISION_CONFIG_SIZE])
{
	const bool is_off = state->mode == SM_EVISION_MODE_OFF || state->brightness == 0;
	const uint8_t ui_speed = clamp_u8(state->speed, 1, 5);
	out[0] = is_off ? (uint8_t)SM_EVISION_MODE_STATIC : state->mode;
	out[1] = is_off ? 0 : clamp_u8(state->brightness, 0, 5);
	out[2] = (uint8_t)(5 - ui_speed); /* EVision speed: 0 = fastest, 5 = slowest */
	out[3] = (uint8_t)(state->direction != 0 ? 1 : 0);
	out[4] = (uint8_t)(state->random_color ? 1 : 0);
	out[5] = state->color.r;
	out[6] = state->color.g;
	out[7] = state->color.b;
}

sm_lighting_state sm_evision_decode_config(const uint8_t* config_bytes, const size_t len)
{
	sm_lighting_state state;
	uint8_t wire_speed;
	int ui_speed;
	memset(&state, 0, sizeof state);
	state.color = (sm_rgb_color){0, 180, 255, 0};
	state.brightness = 5;
	state.speed = 3;
	if (config_bytes == NULL || len < SM_EVISION_CONFIG_SIZE)
	{
		return state;
	}
	state.brightness = clamp_u8(config_bytes[1], 0, 5);
	state.mode = state.brightness == 0 ? (uint8_t)SM_EVISION_MODE_OFF : config_bytes[0];
	wire_speed = clamp_u8(config_bytes[2], 0, 5);
	ui_speed = 5 - (int)wire_speed;
	state.speed = (uint8_t)(ui_speed < 1 ? 1 : ui_speed > 5 ? 5 : ui_speed);
	state.direction = (uint8_t)(config_bytes[3] != 0 ? 1 : 0);
	state.random_color = config_bytes[4] != 0;
	state.color = (sm_rgb_color){config_bytes[5], config_bytes[6], config_bytes[7], 0};
	return state;
}

void sm_evision_build_custom_fill_packet(const sm_rgb_color color, const size_t chunk_index,
                                         uint8_t out[SM_EVISION_PACKET_SIZE])
{
	uint8_t chunk[SM_EVISION_CUSTOM_CHUNK_SIZE];
	const size_t offset = chunk_index * SM_EVISION_CUSTOM_CHUNK_SIZE;
	size_t i;
	for (i = 0; i < SM_EVISION_CUSTOM_CHUNK_SIZE; i += 3)
	{
		chunk[i + 0] = color.r;
		chunk[i + 1] = color.g;
		chunk[i + 2] = color.b;
	}
	sm_evision_build_packet(0x11, (uint16_t)offset, (uint8_t)SM_EVISION_CUSTOM_CHUNK_SIZE, chunk, sizeof chunk, out);
}

void sm_xenta_build_read_grant(const uint8_t report_id, const uint8_t declared_length,
                               uint8_t out[SM_XENTA_GRANT_REPORT_SIZE])
{
	memset(out, 0, SM_XENTA_GRANT_REPORT_SIZE);
	out[0] = 0xA0;
	out[1] = report_id;
	out[2] = declared_length;
	out[4] = 0x01;
}

void sm_xenta_build_lighting_report(const sm_lighting_state* state, const uint8_t* base_report, const size_t base_len,
                                    const bool high_nibble_mode, uint8_t out[SM_XENTA_LIGHT_REPORT_SIZE])
{
	const uint8_t mode_code = clamp_u8(state->mode, 0, 6);
	const uint8_t speed_val = clamp_u8(state->speed, 1, 5);
	const uint8_t bright_val = clamp_u8(state->brightness, 1, 8);
	uint16_t sum = 0;
	size_t i;

	memset(out, 0, SM_XENTA_LIGHT_REPORT_SIZE);
	/* Safe defaults matching factory timers when no base read was supplied. */
	out[0] = 0x05;
	out[1] = (uint8_t)SM_XENTA_LIGHT_REPORT_SIZE;
	out[2] = 0x01;
	out[4] = 0x03;
	out[5] = 0x08;
	out[9] = 0x05;
	out[10] = 0x04;

	if (base_report != NULL && base_len >= 11 && base_report[0] == 0x05)
	{
		memcpy(out, base_report, 11);
		out[1] = (uint8_t)SM_XENTA_LIGHT_REPORT_SIZE;
	}

	out[3] = (uint8_t)(high_nibble_mode ? (mode_code << 4) & 0xF0u : mode_code & 0x0Fu);
	/* Preserve deep-sleep nibbles in the upper halves of bytes 4 and 5. */
	out[4] = (uint8_t)((out[4] & 0xF0u) | (speed_val & 0x0Fu));
	out[5] = (uint8_t)((out[5] & 0xF0u) | (bright_val & 0x0Fu));
	out[6] = state->color.r;
	out[7] = state->color.g;
	out[8] = state->color.b;

	for (i = 3; i <= 10; ++i)
	{
		sum = (uint16_t)(sum + out[i]);
	}
	out[11] = (uint8_t)((sum >> 8) & 0xFFu);
	out[12] = (uint8_t)(sum & 0xFFu);
	out[13] = 0;
	out[14] = 0;
}

bool sm_xenta_decode_lighting_report(const uint8_t* report, const size_t len, const bool high_nibble_mode,
                                     sm_lighting_state* out)
{
	uint8_t raw_mode;
	uint8_t decoded_mode;
	if (report == NULL || len < 11 || report[0] != 0x05)
	{
		return false;
	}
	raw_mode = report[3];
	if (high_nibble_mode)
	{
		decoded_mode = (uint8_t)((raw_mode >> 4) & 0x0Fu);
	}
	else if (raw_mode > 0x0Fu && (raw_mode & 0x0Fu) == 0)
	{
		decoded_mode = (uint8_t)((raw_mode >> 4) & 0x0Fu);
	}
	else
	{
		decoded_mode = (uint8_t)(raw_mode & 0x0Fu);
	}
	out->mode = decoded_mode <= 6 ? decoded_mode : (uint8_t)SM_XENTA_MODE_STATIC;
	out->speed = clamp_u8((uint8_t)(report[4] & 0x0Fu), 1, 5);
	out->brightness = clamp_u8((uint8_t)(report[5] & 0x0Fu), 1, 8);
	out->color = (sm_rgb_color){report[6], report[7], report[8], 0};
	out->direction = 0;
	out->random_color = false;
	return true;
}

/* ---- Desktop entries --------------------------------------------------------------------------------------------- */

/* The next line of text from *at, without its end: false past the last. */
static bool entry_line(const dd_string text, size_t* at, dd_string* line)
{
	const size_t start = *at;
	size_t end = start;
	if (start >= text.len)
	{
		return false;
	}
	while (end < text.len && text.p[end] != '\n')
	{
		++end;
	}
	*at = end < text.len ? end + 1 : end;
	if (end > start && text.p[end - 1] == '\r')
	{
		--end;
	}
	*line = dd_string_make(text.p + start, end - start);
	return true;
}

static dd_string entry_trimmed(dd_string s)
{
	while (s.len != 0 && (s.p[0] == ' ' || s.p[0] == '\t'))
	{
		s = dd_string_make(s.p + 1, s.len - 1);
	}
	while (s.len != 0 && (s.p[s.len - 1] == ' ' || s.p[s.len - 1] == '\t'))
	{
		--s.len;
	}
	return s;
}

static bool entry_key(const dd_string line, const dd_string key, dd_string* value)
{
	size_t i = 0;
	while (i < line.len && line.p[i] != '=')
	{
		++i;
	}
	if (i == line.len || !dd_string_eq(entry_trimmed(dd_string_make(line.p, i)), key))
	{
		return false;
	}
	*value = entry_trimmed(dd_string_make(line.p + i + 1, line.len - i - 1));
	return true;
}

/* Whether a line opens a group, and if so whether it is the one that describes the program. */
static bool entry_group(const dd_string line, bool* main)
{
	const dd_string trimmed = entry_trimmed(line);
	if (trimmed.len == 0 || trimmed.p[0] != '[')
	{
		return false;
	}
	*main = dd_string_eq(trimmed, dd_string_cstr("[Desktop Entry]"));
	return true;
}

dd_string sm_desktop_entry_value(const dd_string text, const dd_string key)
{
	dd_string line;
	dd_string value;
	size_t at = 0;
	bool main = false;
	while (entry_line(text, &at, &line))
	{
		if (!entry_group(line, &main) && main && entry_key(line, key, &value))
		{
			return value;
		}
	}
	return dd_string_make(NULL, 0);
}

static size_t entry_put(uint8_t* out, const size_t len, const dd_string line)
{
	if (line.len != 0)
	{
		memcpy(out + len, line.p, line.len);
	}
	out[len + line.len] = '\n';
	return len + line.len + 1;
}

dd_string sm_desktop_entry_enable(dd_arena* arena, const dd_string text, const bool enabled)
{
	const dd_string hidden = dd_string_cstr("Hidden");
	const dd_string gnome = dd_string_cstr("X-GNOME-Autostart-enabled");
	const dd_string on = dd_string_cstr(enabled ? "Hidden=false" : "Hidden=true");
	const dd_string gnome_on = dd_string_cstr(enabled ? "X-GNOME-Autostart-enabled=true"
	                                                  : "X-GNOME-Autostart-enabled=false");
	const dd_slice_u8 out = dd_arena_bytes(arena, text.len + on.len + gnome_on.len + 3);
	dd_string line;
	dd_string value;
	size_t at = 0;
	size_t len = 0;
	bool main = false;
	bool set = false;
	if (out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	while (entry_line(text, &at, &line))
	{
		const bool group = entry_group(line, &main);
		if (!group && main && (entry_key(line, hidden, &value) || entry_key(line, gnome, &value)))
		{
			continue;
		}
		len = entry_put(out.p, len, line);
		if (group && main && !set)
		{
			len = entry_put(out.p, len, on);
			len = entry_put(out.p, len, gnome_on);
			set = true;
		}
	}
	return set ? dd_string_make(out.p, len) : dd_string_make(NULL, 0);
}
