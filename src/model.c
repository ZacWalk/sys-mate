#include "model.h"

#include "libdesktop/text/utf.h"

#include "libdesktop/base/check.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

void sm_list_init(sm_list* list, size_t size, size_t align)
{
	list->items = NULL;
	list->count = 0;
	list->capacity = 0;
	list->size = size;
	list->align = align;
}

void* sm_list_push(dd_arena* arena, sm_list* list)
{
	if (list->count == list->capacity)
	{
		const size_t next = list->capacity == 0 ? 16 : list->capacity * 2;
		size_t old_bytes = 0;
		size_t new_bytes = 0;
		if (!dd_mul_size(list->count, list->size, &old_bytes) || !dd_mul_size(next, list->size, &new_bytes))
		{
			return NULL;
		}
		uint8_t* grown = (uint8_t*)dd_arena_grow(arena, list->items, old_bytes, new_bytes, list->align);
		if (grown == NULL)
		{
			return NULL;
		}
		list->items = grown;
		list->capacity = next;
	}
	uint8_t* slot = list->items + list->count * list->size;
	memset(slot, 0, list->size);
	++list->count;
	return slot;
}

void sm_filter_set(sm_filter* filter, dd_string text)
{
	size_t len = text.len < SM_FILTER_BYTES ? text.len : SM_FILTER_BYTES;
	/* a character cut in two is dropped whole */
	if (len < text.len)
	{
		while (len > 0 && (text.p[len] & 0xC0) == 0x80)
		{
			--len;
		}
	}
	if (len != 0)
	{
		memcpy(filter->text, text.p, len);
	}
	filter->len = len;
}

dd_string sm_filter_text(const sm_filter* filter)
{
	return dd_string_make(filter->text, filter->len);
}

static uint8_t fold_byte(const uint8_t c)
{
	return c >= 'A' && c <= 'Z' ? (uint8_t)(c + ('a' - 'A')) : c;
}

int32_t sm_compare_folded(const dd_string left, const dd_string right)
{
	const size_t count = left.len < right.len ? left.len : right.len;
	for (size_t i = 0; i < count; ++i)
	{
		const uint8_t l = fold_byte(left.p[i]);
		const uint8_t r = fold_byte(right.p[i]);
		if (l < r)
		{
			return -1;
		}
		if (l > r)
		{
			return 1;
		}
	}
	if (left.len < right.len)
	{
		return -1;
	}
	if (left.len > right.len)
	{
		return 1;
	}
	return 0;
}

static bool is_digit(const uint8_t c)
{
	return c >= '0' && c <= '9';
}

static bool is_letter(const uint8_t c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* The number a text starts with, as from_chars reads one: an optional minus sign, digits with an optional point,
   and an optional exponent. No sign of plus, no hexadecimal, nothing that overflows or is not finite: those are text.
   The digits are summed as they come and scaled once by the power of ten the point and the exponent make, which is
   as near as an ordering of cells needs. */
size_t sm_number_prefix(const dd_string text, double* value)
{
	size_t i = 0;
	size_t digits = 0;
	int32_t scale = 0;
	double mantissa = 0.0;
	bool negative = false;
	double parsed;
	if (i < text.len && text.p[i] == '-')
	{
		negative = true;
		++i;
	}
	while (i < text.len && is_digit(text.p[i]))
	{
		mantissa = mantissa * 10.0 + (double)(text.p[i] - '0');
		++i;
		++digits;
	}
	if (i < text.len && text.p[i] == '.')
	{
		size_t j = i + 1;
		size_t fraction = 0;
		double extended = mantissa;
		while (j < text.len && is_digit(text.p[j]))
		{
			extended = extended * 10.0 + (double)(text.p[j] - '0');
			++j;
			++fraction;
		}
		if (digits + fraction > 0)
		{
			i = j;
			digits += fraction;
			mantissa = extended;
			scale -= fraction > 400 ? 400 : (int32_t)fraction;
		}
	}
	if (digits == 0)
	{
		return 0;
	}
	if (i < text.len && (text.p[i] == 'e' || text.p[i] == 'E'))
	{
		size_t j = i + 1;
		size_t exponent_digits = 0;
		int32_t exponent = 0;
		bool exponent_negative = false;
		if (j < text.len && (text.p[j] == '+' || text.p[j] == '-'))
		{
			exponent_negative = text.p[j] == '-';
			++j;
		}
		while (j < text.len && is_digit(text.p[j]))
		{
			if (exponent < 10000)
			{
				exponent = exponent * 10 + (int32_t)(text.p[j] - '0');
			}
			++j;
			++exponent_digits;
		}
		if (exponent_digits > 0)
		{
			i = j;
			scale += exponent_negative ? -exponent : exponent;
		}
	}
	parsed = scale == 0 ? mantissa : mantissa * pow(10.0, (double)scale);
	if (!isfinite(parsed))
	{
		return 0;
	}
	*value = negative ? -parsed : parsed;
	return i;
}

/* The scale of a size unit - B, KB, MB, GB, TB or PB, without regard to case - in bytes. False for any other word. */
static bool unit_scale(const dd_string unit, double* scale)
{
	static const char* const names[] = {"B", "KB", "MB", "GB", "TB", "PB"};
	double factor = 1.0;
	size_t i;
	for (i = 0; i < sizeof names / sizeof names[0]; ++i)
	{
		if (sm_compare_folded(unit, dd_string_cstr(names[i])) == 0)
		{
			*scale = factor;
			return true;
		}
		factor *= 1024.0;
	}
	return false;
}

bool sm_cell_number(const dd_string text, double* value)
{
	double number = 0.0;
	size_t i = sm_number_prefix(text, &number);
	if (i == 0)
	{
		return false;
	}
	while (i < text.len && text.p[i] == ' ')
	{
		++i;
	}
	if (i < text.len && text.p[i] == '%')
	{
		++i;
	}
	else
	{
		const size_t unit = i;
		double scale = 0.0;
		while (i < text.len && is_letter(text.p[i]))
		{
			++i;
		}
		if (i != unit)
		{
			if (!unit_scale(dd_string_make(text.p + unit, i - unit), &scale))
			{
				return false;
			}
			number *= scale;
			if (i + 2 <= text.len && text.p[i] == '/' && (text.p[i + 1] == 's' || text.p[i + 1] == 'S'))
			{
				i += 2;
			}
		}
	}
	if (i != text.len || !isfinite(number))
	{
		return false;
	}
	*value = number;
	return true;
}

int32_t sm_compare_cells(const dd_string left, const dd_string right)
{
	double left_number = 0.0;
	double right_number = 0.0;
	const bool left_is_number = sm_cell_number(left, &left_number);
	const bool right_is_number = sm_cell_number(right, &right_number);
	if (left_is_number != right_is_number)
	{
		return left_is_number ? -1 : 1;
	}
	if (left_is_number && left_number != right_number)
	{
		return left_number < right_number ? -1 : 1;
	}
	return sm_compare_folded(left, right);
}

bool sm_contains_folded(const dd_string text, const dd_string needle)
{
	if (needle.len == 0)
	{
		return true;
	}
	if (needle.len > text.len)
	{
		return false;
	}
	for (size_t start = 0; start + needle.len <= text.len; ++start)
	{
		const dd_string window = dd_string_make(text.p + start, needle.len);
		if (sm_compare_folded(window, needle) == 0)
		{
			return true;
		}
	}
	return false;
}

uint64_t sm_identity_begin(void)
{
	return UINT64_C(14695981039346656037);
}

uint64_t sm_identity_add(uint64_t hash, const dd_string text)
{
	for (size_t i = 0; i < text.len; ++i)
	{
		hash ^= text.p[i];
		hash *= UINT64_C(1099511628211);
	}
	return hash;
}

uint64_t sm_identity_end(const uint64_t hash)
{
	return hash != 0 ? hash : 1;
}

uint64_t sm_identity(const dd_string text)
{
	return sm_identity_end(sm_identity_add(sm_identity_begin(), text));
}

uint64_t sm_counter_delta(const uint64_t now, const uint64_t before)
{
	const uint64_t top = UINT32_MAX;
	if (now >= before)
	{
		return now - before;
	}
	if (before > top / 2 && before <= top && now <= top / 2)
	{
		return (uint64_t)(uint32_t)(now - before);
	}
	return 0;
}

double sm_counter_rate(const uint64_t delta, const uint64_t elapsed_ns)
{
	if (elapsed_ns < SM_MIN_RATE_NS)
	{
		return -1.0;
	}
	return (double)delta * 1e9 / (double)elapsed_ns;
}

static size_t currency_slot(const sm_currency* currency, const uint64_t key)
{
	size_t i;
	for (i = 0; i < currency->count; ++i)
	{
		if (currency->keys[i] == key)
		{
			return i;
		}
	}
	return currency->count;
}

bool sm_currency_next(sm_currency* currency, const uint64_t key, uint64_t* number)
{
	const size_t slot = currency_slot(currency, key);
	if (slot < currency->count)
	{
		*number = ++currency->latest[slot];
		return true;
	}
	if (currency->count == SM_CURRENCY_KEYS)
	{
		return false;
	}
	currency->keys[currency->count] = key;
	currency->latest[currency->count] = 1;
	++currency->count;
	*number = 1;
	return true;
}

bool sm_currency_is_latest(const sm_currency* currency, const uint64_t key, const uint64_t number)
{
	const size_t slot = currency_slot(currency, key);
	return slot < currency->count && currency->latest[slot] == number;
}

dd_string sm_text(dd_arena* arena, const char* text)
{
	return dd_arena_string(arena, dd_string_cstr(text));
}

static dd_string format_scaled(dd_arena* arena, double value, const char* suffix)
{
	static const char* const units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
	size_t unit = 0;
	while (value >= 1024.0 && unit + 1 < sizeof units / sizeof units[0])
	{
		value /= 1024.0;
		++unit;
	}
	char buffer[64];
	const int length = unit == 0 ? snprintf(buffer, sizeof buffer, "%.0f %s%s", value, units[unit], suffix)
	                             : snprintf(buffer, sizeof buffer, "%.1f %s%s", value, units[unit], suffix);
	if (length < 0 || (size_t)length >= sizeof buffer)
	{
		return dd_string_make(NULL, 0);
	}
	return dd_arena_string(arena, dd_string_make((const uint8_t*)buffer, (size_t)length));
}

dd_string sm_format_bytes(dd_arena* arena, const uint64_t bytes)
{
	return format_scaled(arena, (double)bytes, "");
}

dd_string sm_format_rate(dd_arena* arena, const double bytes_per_second)
{
	return format_scaled(arena, bytes_per_second > 0.0 ? bytes_per_second : 0.0, "/s");
}

static dd_string arena_text(dd_arena* arena, const char* buffer, const int length, const size_t capacity)
{
	if (length < 0 || (size_t)length >= capacity)
	{
		return dd_string_make(NULL, 0);
	}
	return dd_arena_string(arena, dd_string_make((const uint8_t*)buffer, (size_t)length));
}

dd_string sm_format_hex(dd_arena* arena, const uint32_t value)
{
	char buffer[40];
	const int length = snprintf(buffer, sizeof buffer, "0x%08" PRIX32, value);
	return arena_text(arena, buffer, length, sizeof buffer);
}

dd_string sm_format_handle(dd_arena* arena, const uint64_t value)
{
	char buffer[40];
	const int length = snprintf(buffer, sizeof buffer, "0x%" PRIX64, value);
	return arena_text(arena, buffer, length, sizeof buffer);
}

dd_string sm_format_uint(dd_arena* arena, const uint64_t value)
{
	char buffer[40];
	const int length = snprintf(buffer, sizeof buffer, "%" PRIu64, value);
	return arena_text(arena, buffer, length, sizeof buffer);
}

void sm_table_begin(sm_table* table, const dd_allocator* alloc)
{
	sm_table_free(table);
	dd_arena_init_growable(&table->arena, alloc, 0);
	sm_list_init(&table->rows, sizeof(sm_row), _Alignof(sm_row));
	sm_list_init(&table->shown, sizeof(uint32_t), _Alignof(uint32_t));
}

void sm_table_free(sm_table* table)
{
	if (table->arena.alloc != NULL)
	{
		dd_arena_free(&table->arena);
	}
	memset(&table->arena, 0, sizeof table->arena);
	sm_list_init(&table->rows, sizeof(sm_row), _Alignof(sm_row));
	sm_list_init(&table->shown, sizeof(uint32_t), _Alignof(uint32_t));
	table->failed = false;
}

void sm_table_fail(sm_table* table)
{
	table->rows.count = 0;
	table->shown.count = 0;
	table->selected = 0;
	table->failed = true;
}

sm_row* sm_table_add(sm_table* table, const sm_kind kind)
{
	sm_row* row = (sm_row*)sm_list_push(&table->arena, &table->rows);
	if (row != NULL)
	{
		row->kind = (uint32_t)kind;
	}
	return row;
}

const sm_row* sm_table_find(const sm_table* table, const uint64_t id)
{
	size_t i;
	for (i = 0; i < table->rows.count; ++i)
	{
		const sm_row* row = (const sm_row*)table->rows.items + i;
		if (row->id == id)
		{
			return row;
		}
	}
	return NULL;
}

static const sm_row* row_at(const sm_table* table, const uint32_t index)
{
	return (const sm_row*)table->rows.items + index;
}

static dd_string cell_of(const sm_row* row, const int32_t column)
{
	if (column < 0 || (uint32_t)column >= row->cell_count)
	{
		return dd_string_make(NULL, 0);
	}
	LD_CHECK(column < SM_CELLS);
	return row->cells[column];
}

static bool row_matches(const sm_row* row, const dd_string filter)
{
	if (filter.len == 0)
	{
		return true;
	}
	const uint32_t count = row->kind == SM_KIND_PROCESS && row->cell_count > SM_PROCESS_CPU ? SM_PROCESS_CPU
	                                                                                        : row->cell_count;
	for (uint32_t i = 0; i < count; ++i)
	{
		if (sm_contains_folded(row->cells[i], filter))
		{
			return true;
		}
	}
	return row->kind == SM_KIND_CONNECTION && sm_contains_folded(row->data.connection.process_name, filter);
}

static bool shown_contains(const sm_table* table, const uint64_t id)
{
	for (size_t i = 0; i < table->shown.count; ++i)
	{
		if (row_at(table, ((const uint32_t*)table->shown.items)[i])->id == id)
		{
			return true;
		}
	}
	return false;
}

int sm_gpu_time_compare(const void* left, const void* right)
{
	const sm_gpu_time* a = left;
	const sm_gpu_time* b = right;
	if (a->engine != b->engine)
	{
		return a->engine < b->engine ? -1 : 1;
	}
	return a->client == b->client ? 0 : a->client < b->client ? -1 : 1;
}

/* Match live DRM clients before taking deltas: closing a client must not subtract its lifetime busy time. */
static double gpu_rate(const sm_process* current, const sm_process* previous, const double interval)
{
	double busiest = -1.0;
	double busy = 0.0;
	uint64_t engine = 0;
	size_t i = 0;
	size_t j = 0;
	while (i < current->gpu_time_count && j < previous->gpu_time_count)
	{
		const sm_gpu_time* a = &current->gpu_times[i];
		const sm_gpu_time* b = &previous->gpu_times[j];
		const int order = sm_gpu_time_compare(a, b);
		if (order <= 0)
		{
			++i;
		}
		if (order >= 0)
		{
			++j;
		}
		if (order != 0 || a->busy_ns < b->busy_ns)
		{
			continue;
		}
		if (engine != a->engine)
		{
			engine = a->engine;
			busy = 0.0;
		}
		busy += (double)(a->busy_ns - b->busy_ns);
		busiest = busiest > busy ? busiest : busy;
	}
	const double percent = busiest < 0.0 ? -1.0 : busiest / interval * 100.0;
	return percent > 100.0 ? 100.0 : percent;
}

/* The bytes a process moved between two readings: the whole counter where neither reading names sockets, else the sum
   over the sockets both name. False where a counter went back, so that no rate is taken. */
static bool network_delta(const sm_process* current, const sm_process* previous, uint64_t* bytes)
{
	if (current->socket_count == 0 && previous->socket_count == 0)
	{
		if (current->network_bytes < previous->network_bytes)
		{
			return false;
		}
		*bytes = current->network_bytes - previous->network_bytes;
		return true;
	}
	uint64_t sum = 0;
	size_t i = 0;
	size_t j = 0;
	while (i < current->socket_count && j < previous->socket_count)
	{
		const sm_socket_bytes a = current->sockets[i];
		const sm_socket_bytes b = previous->sockets[j];
		if (a.id <= b.id)
		{
			++i;
		}
		if (a.id >= b.id)
		{
			++j;
		}
		if (a.id == b.id && a.bytes >= b.bytes)
		{
			sum += a.bytes - b.bytes;
		}
	}
	*bytes = sum;
	return true;
}

static bool same_process(const sm_process* current, const sm_process* previous)
{
	return previous != NULL && current->created != 0 && current->pid == previous->pid &&
	       current->created == previous->created;
}

void sm_leaders_add(sm_leaders* leaders, const sm_process* process, const double value)
{
	uint32_t at = leaders->count;
	size_t length;
	sm_leader* slot;
	if (!(value > 0.0))
	{
		return;
	}
	while (at != 0 && leaders->items[at - 1].value < value)
	{
		--at;
	}
	if (at == SM_LEADERS)
	{
		return;
	}
	if (leaders->count < SM_LEADERS)
	{
		leaders->count += 1;
	}
	for (uint32_t i = leaders->count - 1; i > at; --i)
	{
		leaders->items[i] = leaders->items[i - 1];
	}
	slot = &leaders->items[at];
	memset(slot, 0, sizeof *slot);
	slot->pid = process->pid;
	slot->created = process->created;
	slot->value = value;
	length = process->name.len < sizeof slot->name ? process->name.len
	                                               : txt_utf8_floor(process->name, sizeof slot->name - 1);
	if (length != 0)
	{
		memcpy(slot->name, process->name.p, length);
	}
}

uint32_t sm_range_points(const sm_range range)
{
	switch (range)
	{
	case SM_RANGE_MINUTE: return 60;
	case SM_RANGE_TEN_MINUTES:
	case SM_RANGE_HOUR: return 120;
	case SM_RANGE_DAY: return 144;
	}
	return 0;
}

/* 0: every reading is a point. */
static uint64_t range_seconds(const sm_range range)
{
	switch (range)
	{
	case SM_RANGE_MINUTE: return 0;
	case SM_RANGE_TEN_MINUTES: return 5;
	case SM_RANGE_HOUR: return 30;
	case SM_RANGE_DAY: return 600;
	}
	return 0;
}

static uint32_t last_point(const sm_history* history)
{
	return (history->first + history->count - 1) % history->count;
}

void sm_history_add(sm_history* history, const sm_range range, const uint64_t now_ns, const uint64_t key,
                    const sm_reading* reading)
{
	const uint64_t seconds = range_seconds(range);
	const uint64_t step = seconds != 0 ? now_ns / (seconds * UINT64_C(1000000000)) : 0;
	const uint32_t capacity = sm_range_points(range);
	sm_point* point;
	if (seconds != 0 && history->count != 0 && history->step == step)
	{
		point = &history->points[last_point(history)];
		if (reading->value + reading->second > point->reading.value + point->reading.second)
		{
			point->reading = *reading;
		}
		return;
	}
	if (history->count < capacity)
	{
		point = &history->points[history->count];
		history->count += 1;
	}
	else
	{
		point = &history->points[history->first];
		history->first = (history->first + 1) % capacity;
	}
	history->step = step;
	point->key = key;
	point->reading = *reading;
}

const sm_point* sm_history_last(const sm_history* history)
{
	return history->count != 0 ? &history->points[last_point(history)] : NULL;
}

const sm_point* sm_history_find(const sm_history* history, const uint64_t key)
{
	for (uint32_t i = 0; i < history->count && key != 0; ++i)
	{
		if (history->points[i].key == key)
		{
			return &history->points[i];
		}
	}
	return NULL;
}

sm_process_usage sm_process_rates(const sm_process* current, const sm_process* previous, const uint64_t elapsed_ns,
                                  const uint32_t logical_cores)
{
	sm_process_usage result = {-1.0, -1.0, (current->counters & SM_PROCESS_HAS_GPU) != 0 ? current->gpu_percent : -1.0,
	                           -1.0};
	uint64_t bytes = 0;
	if (!same_process(current, previous) || elapsed_ns < SM_MIN_RATE_NS)
	{
		return result;
	}
	const uint32_t shared = current->counters & previous->counters;
	if ((shared & SM_PROCESS_HAS_CPU) != 0 && logical_cores != 0 && current->cpu_ns >= previous->cpu_ns)
	{
		const double percent = sm_counter_rate(current->cpu_ns - previous->cpu_ns, elapsed_ns) / 1e9 * 100.0 /
		                       (double)logical_cores;
		result.cpu_percent = percent > 100.0 ? 100.0 : percent;
	}
	if ((shared & SM_PROCESS_HAS_IO) != 0 && current->io_bytes >= previous->io_bytes)
	{
		result.bytes_per_second = sm_counter_rate(current->io_bytes - previous->io_bytes, elapsed_ns);
	}
	if ((current->counters & SM_PROCESS_HAS_GPU) == 0)
	{
		result.gpu_percent = gpu_rate(current, previous, (double)elapsed_ns);
	}
	if ((shared & SM_PROCESS_HAS_NETWORK) != 0 && network_delta(current, previous, &bytes))
	{
		result.network_bytes_per_second = sm_counter_rate(bytes, elapsed_ns);
	}
	return result;
}

sm_process_usage sm_process_usage_next(const sm_process* current, const sm_process* previous,
                                       const sm_process_usage* shown, const uint64_t elapsed_ns,
                                       const uint32_t logical_cores)
{
	sm_process_usage result = sm_process_rates(current, previous, elapsed_ns, logical_cores);
	if (shown != NULL && elapsed_ns != 0 && elapsed_ns < SM_MIN_RATE_NS && same_process(current, previous))
	{
		result = *shown;
		if ((current->counters & SM_PROCESS_HAS_GPU) != 0)
		{
			result.gpu_percent = current->gpu_percent;
		}
	}
	return result;
}

static double usage_of(const sm_row* row, const int32_t column)
{
	switch (column)
	{
	case SM_PROCESS_CPU: return row->usage.cpu_percent;
	case SM_PROCESS_DISK: return row->usage.bytes_per_second;
	case SM_PROCESS_GPU: return row->usage.gpu_percent;
	case SM_PROCESS_NETWORK: return row->usage.network_bytes_per_second;
	default: return -1.0;
	}
}

/* Strictly before: a stable merge keeps the order of rows that compare equal, as a stable sort does. */
static bool before(const sm_table* table, const uint32_t a, const uint32_t b)
{
	const sm_row* left = row_at(table, a);
	const sm_row* right = row_at(table, b);
	const int32_t column = table->sort_column;
	if (left->kind == SM_KIND_PROCESS && right->kind == SM_KIND_PROCESS && column == SM_PROCESS_MEMORY)
	{
		const sm_process* x = &left->data.process;
		const sm_process* y = &right->data.process;
		const bool has_x = (x->counters & SM_PROCESS_HAS_MEMORY) != 0;
		const bool has_y = (y->counters & SM_PROCESS_HAS_MEMORY) != 0;
		if (!has_x || !has_y)
		{
			return has_x && !has_y;
		}
		return table->sort_ascending ? x->memory_bytes < y->memory_bytes : x->memory_bytes > y->memory_bytes;
	}
	if (left->kind == SM_KIND_PROCESS && right->kind == SM_KIND_PROCESS && column >= SM_PROCESS_CPU)
	{
		const double x = usage_of(left, column);
		const double y = usage_of(right, column);
		if (x < 0.0 || y < 0.0)
		{
			return x >= 0.0 && y < 0.0;
		}
		return table->sort_ascending ? x < y : x > y;
	}
	const int32_t result = sm_compare_cells(cell_of(left, column), cell_of(right, column));
	return table->sort_ascending ? result < 0 : result > 0;
}

static bool sort_shown(sm_table* table)
{
	const size_t n = table->shown.count;
	if (table->sort_column < 0 || n < 2)
	{
		return true;
	}
	const dd_arena_mark mark = dd_arena_save(&table->arena);
	uint32_t* scratch = (uint32_t*)dd_arena_array(&table->arena, n, sizeof(uint32_t), _Alignof(uint32_t));
	if (scratch == NULL)
	{
		dd_arena_restore(&table->arena, mark);
		return false;
	}
	uint32_t* order = (uint32_t*)table->shown.items;
	for (size_t width = 1; width < n; width *= 2)
	{
		for (size_t lo = 0; lo < n; lo += 2 * width)
		{
			const size_t mid = lo + width < n ? lo + width : n;
			const size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
			size_t i = lo;
			size_t j = mid;
			size_t k = lo;
			while (i < mid && j < hi)
			{
				if (before(table, order[j], order[i]))
				{
					scratch[k++] = order[j++];
				}
				else
				{
					scratch[k++] = order[i++];
				}
			}
			while (i < mid)
			{
				scratch[k++] = order[i++];
			}
			while (j < hi)
			{
				scratch[k++] = order[j++];
			}
		}
		memcpy(order, scratch, n * sizeof(uint32_t));
	}
	dd_arena_restore(&table->arena, mark);
	return true;
}

/* ---- Trees ------------------------------------------------------------------------------------------------------- */

enum
{
	SM_MARK_SHOWN = 1,  /* the filter matches the row, or a row below it */
	SM_MARK_LISTED = 2, /* the row is in shown */
	SM_TREE_ROWS = 1u << 24
};

/* A row's key among its table's rows, and its parent's: 0 for none. */
static uint64_t tree_key(const sm_row* row)
{
	switch ((sm_kind)row->kind)
	{
	case SM_KIND_PROCESS: return row->data.process.pid;
	case SM_KIND_WINDOW: return row->data.window.window_id;
	case SM_KIND_OWNER: return (uint64_t)row->data.connection.pid + 1;
	case SM_KIND_NONE:
	case SM_KIND_MODULE:
	case SM_KIND_CONNECTION:
	case SM_KIND_PROPERTY:
	case SM_KIND_LIGHTING:
	case SM_KIND_STARTUP:
	case SM_KIND_CLEANUP: return 0;
	}
	return 0;
}

static uint64_t tree_parent_key(const sm_row* row)
{
	switch ((sm_kind)row->kind)
	{
	case SM_KIND_PROCESS: return row->data.process.parent_pid;
	case SM_KIND_WINDOW: return row->data.window.parent_id;
	case SM_KIND_CONNECTION: return (uint64_t)row->data.connection.pid + 1;
	case SM_KIND_NONE:
	case SM_KIND_MODULE:
	case SM_KIND_OWNER:
	case SM_KIND_PROPERTY:
	case SM_KIND_LIGHTING:
	case SM_KIND_STARTUP:
	case SM_KIND_CLEANUP: return 0;
	}
	return 0;
}

/* A connection belongs to its owner. Other rows nest within their kind, a process under one started no later. Windows gives an
   exited process's PID to another, so a child whose parent has gone may name a younger process. */
static bool tree_fits(const sm_row* child, const sm_row* parent)
{
	if (child->kind == SM_KIND_CONNECTION)
	{
		return parent->kind == SM_KIND_OWNER;
	}
	if (child == parent || child->kind != parent->kind)
	{
		return false;
	}
	if (child->kind == SM_KIND_PROCESS)
	{
		const uint64_t born = child->data.process.created;
		const uint64_t parent_born = parent->data.process.created;
		return born == 0 || parent_born == 0 || parent_born <= born;
	}
	return true;
}

/* A row by its key, in an open-addressed table whose empty slots have key 0. */
typedef struct sm_link
{
	uint64_t key;
	uint32_t index;
	uint32_t reserved;
} sm_link;

static size_t link_slot(const sm_link* links, const size_t mask, const uint64_t key)
{
	size_t slot = (size_t)((key * UINT64_C(0x9E3779B97F4A7C15)) >> 32) & mask;
	while (links[slot].key != 0 && links[slot].key != key)
	{
		slot = (slot + 1) & mask;
	}
	return slot;
}

bool sm_group_connections(sm_table* table, dd_arena* scratch)
{
	const size_t count = table->rows.count;
	if (count == 0 || count >= SM_TREE_ROWS / 2)
	{
		return count == 0;
	}
	size_t capacity = 16;
	while (capacity < count * 2)
	{
		capacity *= 2;
	}
	const dd_arena_mark mark = dd_arena_save(scratch);
	sm_link* links = dd_arena_array(scratch, capacity, sizeof(sm_link), _Alignof(sm_link));
	if (links == NULL)
	{
		dd_arena_restore(scratch, mark);
		return false;
	}
	/* Several sockets can share a local port, protocol and PID. Give each a distinct selection key. */
	sm_row* rows = (sm_row*)table->rows.items;
	for (size_t i = 0; i < count; ++i)
	{
		const uint64_t base = rows[i].id | (UINT64_C(1) << 63);
		uint64_t id = base;
		sm_link* first = &links[link_slot(links, capacity - 1, base)];
		sm_link* slot = first;
		while (slot->key != 0)
		{
			id = (base + ++first->index) | (UINT64_C(1) << 63);
			slot = &links[link_slot(links, capacity - 1, id)];
		}
		rows[i].id = id;
		slot->key = id;
	}
	memset(links, 0, capacity * sizeof *links);
	bool ok = true;
	for (size_t i = 0; ok && i < count; ++i)
	{
		/* Adding a parent can move the rows. Copy the owner's fields first. */
		const sm_row* child = row_at(table, (uint32_t)i);
		const uint64_t key = tree_parent_key(child);
		sm_link* owner = &links[link_slot(links, capacity - 1, key)];
		if (owner->key != 0)
		{
			continue;
		}
		owner->key = key;
		const dd_string name = child->data.connection.process_name;
		const dd_string pid = child->cells[4];
		sm_row* parent = sm_table_add(table, SM_KIND_OWNER);
		if (parent == NULL)
		{
			ok = false;
			break;
		}
		parent->id = key;
		parent->data.connection.pid = (uint32_t)(key - 1);
		parent->cell_count = 6;
		parent->cells[0] = name.len != 0 ? name : dd_string_cstr("Unknown process");
		parent->cells[4] = pid;
	}
	dd_arena_restore(scratch, mark);
	return ok;
}

/* Links each row to its parent's index, the first row of the parent's key, then cuts every link that closes a loop:
   the rows make a forest. False, the links not made, where the arena refuses the scratch this takes. */
static bool tree_link(sm_table* table)
{
	sm_row* rows = (sm_row*)table->rows.items;
	const uint32_t n = (uint32_t)table->rows.count;
	size_t capacity = 16;
	while (capacity < (size_t)n * 2)
	{
		capacity *= 2;
	}
	const dd_arena_mark mark = dd_arena_save(&table->arena);
	sm_link* links = (sm_link*)dd_arena_array(&table->arena, capacity, sizeof(sm_link), _Alignof(sm_link));
	uint32_t* stamps = (uint32_t*)dd_arena_array(&table->arena, n, sizeof(uint32_t), _Alignof(uint32_t));
	if (links == NULL || stamps == NULL)
	{
		dd_arena_restore(&table->arena, mark);
		return false;
	}
	const size_t mask = capacity - 1;
	for (uint32_t i = 0; i < n; ++i)
	{
		const uint64_t key = tree_key(&rows[i]);
		if (key != 0)
		{
			sm_link* link = &links[link_slot(links, mask, key)];
			if (link->key == 0)
			{
				link->key = key;
				link->index = i;
			}
		}
	}
	for (uint32_t i = 0; i < n; ++i)
	{
		const uint64_t key = tree_parent_key(&rows[i]);
		if (key != 0)
		{
			const sm_link* link = &links[link_slot(links, mask, key)];
			if (link->key == key && tree_fits(&rows[i], &rows[link->index]))
			{
				rows[i].parent = link->index;
			}
		}
	}
	/* Each walk climbs until it meets a row an earlier walk climbed, whose ancestors end, or one of its own: a loop,
	   cut there. */
	for (uint32_t from = 0; from < n; ++from)
	{
		uint32_t r = from;
		while (r != SM_NO_PARENT && stamps[r] == 0)
		{
			stamps[r] = from + 1;
			const uint32_t p = rows[r].parent;
			if (p != SM_NO_PARENT && stamps[p] == from + 1)
			{
				rows[r].parent = SM_NO_PARENT;
				break;
			}
			r = p;
		}
	}
	dd_arena_restore(&table->arena, mark);
	return true;
}

/* Whether a listed row's parent is listed too: else it shows as a root. */
static bool tree_under(const sm_row* rows, const uint32_t r)
{
	const uint32_t p = rows[r].parent;
	return p != SM_NO_PARENT && (rows[p].marks & SM_MARK_LISTED) != 0;
}

/* Puts the sorted shown rows in depth-first order, each row's children and the roots keeping their sorted order, and
   gives each row its depth. False, the order unchanged, where the arena refuses the scratch this takes. */
static bool tree_order(sm_table* table)
{
	sm_row* rows = (sm_row*)table->rows.items;
	const uint32_t n = (uint32_t)table->rows.count;
	const uint32_t m = (uint32_t)table->shown.count;
	uint32_t* order = (uint32_t*)table->shown.items;
	if (m == 0)
	{
		return true;
	}
	const dd_arena_mark mark = dd_arena_save(&table->arena);
	uint32_t* first = (uint32_t*)dd_arena_array(&table->arena, n, sizeof(uint32_t), _Alignof(uint32_t));
	uint32_t* next = (uint32_t*)dd_arena_array(&table->arena, n, sizeof(uint32_t), _Alignof(uint32_t));
	uint32_t* stack = (uint32_t*)dd_arena_array(&table->arena, m, sizeof(uint32_t), _Alignof(uint32_t));
	uint32_t* out = (uint32_t*)dd_arena_array(&table->arena, m, sizeof(uint32_t), _Alignof(uint32_t));
	if (first == NULL || next == NULL || stack == NULL || out == NULL)
	{
		dd_arena_restore(&table->arena, mark);
		return false;
	}
	for (uint32_t i = 0; i < n; ++i)
	{
		first[i] = SM_NO_PARENT;
	}
	/* Prepended in sorted order, each row's children are listed last first: pushed so, the first comes off first. */
	for (uint32_t k = 0; k < m; ++k)
	{
		const uint32_t r = order[k];
		if (tree_under(rows, r))
		{
			next[r] = first[rows[r].parent];
			first[rows[r].parent] = r;
		}
	}
	uint32_t count = 0;
	for (uint32_t k = 0; k < m; ++k)
	{
		const uint32_t root = order[k];
		uint32_t top = 0;
		if (tree_under(rows, root))
		{
			continue;
		}
		stack[top++] = root;
		while (top != 0 && count < m)
		{
			const uint32_t r = stack[--top];
			const uint32_t depth = rows[r].depth;
			out[count++] = r;
			for (uint32_t c = first[r]; c != SM_NO_PARENT && top < m; c = next[c])
			{
				/* A row's depth is below the m rows shown, so it never wraps. */
				rows[c].depth = depth + 1;
				stack[top++] = c;
			}
		}
	}
	if (count == m)
	{
		memcpy(order, out, (size_t)m * sizeof(uint32_t));
	}
	else
	{
		for (uint32_t k = 0; k < m; ++k)
		{
			rows[order[k]].depth = 0;
		}
	}
	dd_arena_restore(&table->arena, mark);
	return true;
}

/* A tree table's rows in view: those the filter matches, with their ancestors, in depth-first order. False where the
   arena refuses what that takes. */
static bool tree_finish(sm_table* table, const dd_string filter)
{
	sm_row* rows = (sm_row*)table->rows.items;
	const uint32_t n = (uint32_t)table->rows.count;
	for (uint32_t i = 0; i < n; ++i)
	{
		rows[i].depth = 0;
		rows[i].marks = 0;
		rows[i].parent = SM_NO_PARENT;
	}
	if (!tree_link(table))
	{
		return false;
	}
	/* A row's ancestors show with it: a climb ends at a row already shown, whose ancestors are. */
	for (uint32_t i = 0; i < n; ++i)
	{
		if (row_matches(&rows[i], filter))
		{
			for (uint32_t r = i; r != SM_NO_PARENT && (rows[r].marks & SM_MARK_SHOWN) == 0; r = rows[r].parent)
			{
				rows[r].marks |= SM_MARK_SHOWN;
			}
		}
	}
	for (uint32_t i = 0; i < n; ++i)
	{
		if ((rows[i].marks & SM_MARK_SHOWN) == 0)
		{
			continue;
		}
		uint32_t* slot = (uint32_t*)sm_list_push(&table->arena, &table->shown);
		if (slot == NULL)
		{
			return false;
		}
		*slot = i;
		rows[i].marks |= SM_MARK_LISTED;
	}
	return sort_shown(table) && tree_order(table);
}

/* Sets the rows in view, sorted. Where the arena refuses what that takes, the table fails: none is in view, and failed
   says so. A failed table stays failed until it is begun again. */
void sm_table_finish(sm_table* table, const dd_string filter)
{
	bool listed = !table->failed && !table->arena.failed;
	table->shown.count = 0;
	if (listed && table->rows.count != 0)
	{
		if (table->tree && table->rows.count < SM_TREE_ROWS)
		{
			listed = tree_finish(table, filter);
		}
		else
		{
			for (uint32_t i = 0; listed && i < (uint32_t)table->rows.count; ++i)
			{
				if (!row_matches(row_at(table, i), filter))
				{
					continue;
				}
				uint32_t* slot = (uint32_t*)sm_list_push(&table->arena, &table->shown);
				if (slot == NULL)
				{
					listed = false;
					break;
				}
				*slot = i;
			}
			listed = listed && sort_shown(table);
		}
	}
	if (!listed)
	{
		sm_table_fail(table);
		return;
	}
	if (table->selected != 0 && !shown_contains(table, table->selected))
	{
		table->selected = 0;
	}
}

void sm_table_sort(sm_table* table, const dd_string filter, const int32_t column, const bool ascending)
{
	table->sort_column = column;
	table->sort_ascending = ascending;
	sm_table_finish(table, filter);
}

bool sm_table_select(sm_table* table, const uint64_t id)
{
	if (id == 0 || shown_contains(table, id))
	{
		table->selected = id;
		return id != 0;
	}
	table->selected = 0;
	return false;
}

size_t sm_table_shown_count(const sm_table* table)
{
	return table->shown.count;
}

const sm_row* sm_table_shown_row(const sm_table* table, const size_t index)
{
	return row_at(table, ((const uint32_t*)table->shown.items)[index]);
}

const sm_row* sm_table_selected_row(const sm_table* table)
{
	if (table->selected == 0)
	{
		return NULL;
	}
	for (size_t i = 0; i < table->shown.count; ++i)
	{
		const sm_row* row = row_at(table, ((const uint32_t*)table->shown.items)[i]);
		if (row->id == table->selected)
		{
			return row;
		}
	}
	return NULL;
}

/* Moves the selection by step rows of those in view, as the keys do. The ends are INT64_MIN for the first row and INT64_MAX
   for the last; from no selection a step forward starts at the first row and a step back at the last. */
void sm_table_navigate(sm_table* table, const int64_t step)
{
	const size_t count = table->shown.count;
	if (count == 0)
	{
		return;
	}
	const sm_row* selected = sm_table_selected_row(table);
	size_t index = count;
	for (size_t i = 0; selected != NULL && i < count; ++i)
	{
		if (sm_table_shown_row(table, i) == selected)
		{
			index = i;
			break;
		}
	}
	size_t target = 0;
	if (step == INT64_MIN)
	{
		target = 0;
	}
	else if (step == INT64_MAX)
	{
		target = count - 1;
	}
	else if (index == count)
	{
		target = step < 0 ? count - 1 : 0;
	}
	else if (step < 0)
	{
		target = (uint64_t)(-step) >= index ? 0 : index - (size_t)(-step);
	}
	else
	{
		target = (uint64_t)step >= count - index ? count - 1 : index + (size_t)step;
	}
	table->selected = sm_table_shown_row(table, target)->id;
}

/* ---- Open rows --------------------------------------------------------------------------------------------------- */

/* Where id is in the sorted ids, or where it would go. */
static size_t expansion_place(const sm_expansion* expansion, const uint64_t id, bool* found)
{
	size_t low = 0;
	size_t high = expansion->count;
	while (low < high)
	{
		const size_t mid = low + (high - low) / 2;
		if (expansion->ids[mid] < id)
		{
			low = mid + 1;
		}
		else
		{
			high = mid;
		}
	}
	*found = low < expansion->count && expansion->ids[low] == id;
	return low;
}

bool sm_expansion_is_open(const sm_expansion* expansion, const uint64_t id)
{
	bool found = false;
	(void)expansion_place(expansion, id, &found);
	return found != expansion->open_by_default;
}

bool sm_expansion_set(sm_expansion* expansion, const dd_allocator* alloc, const uint64_t id, const bool open)
{
	bool found = false;
	const size_t at = expansion_place(expansion, id, &found);
	const bool listed = open != expansion->open_by_default;
	if (found == listed)
	{
		return true;
	}
	if (!listed)
	{
		memmove(&expansion->ids[at], &expansion->ids[at + 1], (expansion->count - at - 1) * sizeof(uint64_t));
		--expansion->count;
		return true;
	}
	if (expansion->count == expansion->capacity)
	{
		size_t capacity = expansion->capacity == 0 ? 16 : expansion->capacity;
		size_t bytes = 0;
		if ((expansion->capacity != 0 && !dd_mul_size(capacity, 2, &capacity)) ||
		    !dd_mul_size(capacity, sizeof(uint64_t), &bytes))
		{
			return false;
		}
		uint64_t* ids = (uint64_t*)dd_alloc(alloc, bytes);
		if (ids == NULL)
		{
			return false;
		}
		if (expansion->count != 0)
		{
			memcpy(ids, expansion->ids, expansion->count * sizeof(uint64_t));
		}
		dd_free(alloc, expansion->ids, expansion->capacity * sizeof(uint64_t));
		expansion->ids = ids;
		expansion->capacity = capacity;
	}
	memmove(&expansion->ids[at + 1], &expansion->ids[at], (expansion->count - at) * sizeof(uint64_t));
	expansion->ids[at] = id;
	++expansion->count;
	return true;
}

void sm_expansion_keep(sm_expansion* expansion, const sm_table* table, dd_arena* scratch)
{
	if (expansion->count == 0)
	{
		return;
	}
	const dd_arena_mark mark = dd_arena_save(scratch);
	uint8_t* keep = (uint8_t*)dd_arena_array(scratch, expansion->count, 1, 1);
	if (keep == NULL)
	{
		dd_arena_restore(scratch, mark);
		return;
	}
	for (size_t i = 0; i < table->rows.count; ++i)
	{
		bool found = false;
		const size_t at = expansion_place(expansion, row_at(table, (uint32_t)i)->id, &found);
		if (found)
		{
			keep[at] = 1;
		}
	}
	size_t count = 0;
	for (size_t i = 0; i < expansion->count; ++i)
	{
		if (keep[i] != 0)
		{
			expansion->ids[count++] = expansion->ids[i];
		}
	}
	expansion->count = count;
	dd_arena_restore(scratch, mark);
}

void sm_expansion_free(sm_expansion* expansion, const dd_allocator* alloc)
{
	dd_free(alloc, expansion->ids, expansion->capacity * sizeof(uint64_t));
	expansion->ids = NULL;
	expansion->count = 0;
	expansion->capacity = 0;
}

/* ---- What the processes' and the connections' commands ask --------------------------------------------------------- */

size_t sm_process_tree(const sm_table* table, const uint64_t root, uint32_t* out, const size_t capacity)
{
	const sm_row* rows = (const sm_row*)table->rows.items;
	const uint32_t n = (uint32_t)table->rows.count;
	uint32_t top = 0;
	size_t count = 0;
	while (top < n && rows[top].id != root)
	{
		++top;
	}
	if (top == n)
	{
		return 0;
	}
	if (capacity != 0)
	{
		out[0] = top;
	}
	count = 1;
	for (uint32_t i = 0; i < n; ++i)
	{
		uint32_t r = i == top ? SM_NO_PARENT : rows[i].parent;
		while (r != SM_NO_PARENT && r != top)
		{
			r = rows[r].parent;
		}
		if (r == top)
		{
			if (count < capacity)
			{
				out[count] = i;
			}
			++count;
		}
	}
	return count;
}

bool sm_connection_listens(const sm_connection* connection)
{
	const dd_string remote = connection->remote_address;
	if (sm_contains_folded(connection->state, dd_string_cstr("listen")))
	{
		return true;
	}
	if (!sm_contains_folded(connection->protocol, dd_string_cstr("udp")))
	{
		return false;
	}
	return remote.len < 2 ||
	       (remote.p[remote.len - 2] == ':' && (remote.p[remote.len - 1] == '*' || remote.p[remote.len - 1] == '0'));
}

bool sm_search_url(const dd_string name, char* out, const size_t capacity)
{
	static const char start[] = "https://duckduckgo.com/?q=";
	static const char end[] = "+process";
	static const char hex[] = "0123456789ABCDEF";
	size_t len = sizeof start - 1;
	if (name.len == 0 || capacity < sizeof start + sizeof end)
	{
		return false;
	}
	memcpy(out, start, len);
	for (size_t i = 0; i < name.len; ++i)
	{
		const uint8_t c = name.p[i];
		const bool plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.' ||
		                   c == '-' || c == '_';
		if (len + 3 + sizeof end > capacity)
		{
			return false;
		}
		if (plain)
		{
			out[len++] = (char)c;
		}
		else
		{
			out[len++] = '%';
			out[len++] = hex[c >> 4];
			out[len++] = hex[c & 15];
		}
	}
	memcpy(out + len, end, sizeof end);
	return true;
}

/* ---- Alerts -------------------------------------------------------------------------------------------------------- */

bool sm_alert_step(sm_alert* alert, double value, bool known, double raise_at, double clear_at, uint64_t hold_ns,
                   uint64_t now_ns)
{
	if (!known || value <= clear_at)
	{
		memset(alert, 0, sizeof *alert);
		return false;
	}
	if (value < raise_at)
	{
		alert->waiting = false;
		return false;
	}
	if (!alert->waiting)
	{
		alert->waiting = true;
		alert->since_ns = now_ns;
	}
	if (alert->raised || now_ns - alert->since_ns < hold_ns)
	{
		return false;
	}
	alert->raised = true;
	return true;
}

/* ---- CSV ----------------------------------------------------------------------------------------------------------- */

static bool runs_as_formula(dd_string s)
{
	return s.len > 1 && (s.p[0] == '=' || s.p[0] == '+' || s.p[0] == '-' || s.p[0] == '@' || s.p[0] == '\t');
}

size_t sm_csv_field(dd_string text, uint8_t* out, size_t cap)
{
	const bool formula = runs_as_formula(text);
	bool quoted = false;
	size_t len = text.len + (formula ? 1u : 0u);
	size_t n = 0;
	size_t i;
	for (i = 0; i < text.len; ++i)
	{
		quoted = quoted || text.p[i] == ',' || text.p[i] == '"' || text.p[i] == '\r' || text.p[i] == '\n';
		len += text.p[i] == '"' ? 1u : 0u;
	}
	len += quoted ? 2u : 0u;
	if (out == NULL || len > cap)
	{
		return len;
	}
	if (quoted)
	{
		out[n++] = '"';
	}
	if (formula)
	{
		out[n++] = '\'';
	}
	for (i = 0; i < text.len; ++i)
	{
		if (text.p[i] == '"')
		{
			out[n++] = '"';
		}
		out[n++] = text.p[i];
	}
	if (quoted)
	{
		out[n++] = '"';
	}
	return len;
}
