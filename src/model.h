#ifndef SYSMATE_MODEL_H
#define SYSMATE_MODEL_H

/* What SysMate's lists, charts and summary are made of, with no window and no system call: comparisons that order a
   column, identities that keep a row's place through refreshes, the sizes and rates the screen shows, growable lists
   over an arena, and the table model - filtering, sorting and the selection by identity. A table's rows are the
   records its list control binds. */

#include "native.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum
{
	SM_CELLS = 6,
	SM_FILTER_BYTES = 1024
};

/* A list of records that grows inside an arena: each growth moves it to a bigger block and copies what it holds, so an
   arena of one list's records and text takes a few coarse blocks rather than one per record. */
typedef struct sm_list
{
	uint8_t* items;
	size_t count;
	size_t capacity;
	size_t size;
	size_t align;
} sm_list;

void sm_list_init(sm_list* list, size_t size, size_t align);
/* A zeroed slot at the end of the list, or null when the arena refuses it. */
void* sm_list_push(dd_arena* arena, sm_list* list);

typedef enum sm_kind
{
	SM_KIND_NONE = 0,
	SM_KIND_PROCESS,
	SM_KIND_MODULE,
	SM_KIND_CONNECTION,
	SM_KIND_OWNER,
	SM_KIND_WINDOW,
	SM_KIND_PROPERTY,
	SM_KIND_LIGHTING
} sm_kind;

typedef enum sm_process_column
{
	SM_PROCESS_NAME = 0,
	SM_PROCESS_MEMORY,
	SM_PROCESS_CPU,
	SM_PROCESS_DISK,
	SM_PROCESS_GPU,
	SM_PROCESS_NETWORK
} sm_process_column;

typedef struct sm_process_usage
{
	double cpu_percent;
	double bytes_per_second;
	double gpu_percent;
	double network_bytes_per_second;
} sm_process_usage;

/* One row of a list: the record its control binds, its key (id), the control's state byte, and its cells. A tree
   table's finish sets its parent and depth. */
typedef struct sm_row
{
	uint64_t id;
	uint32_t kind;       /* sm_kind */
	uint32_t cell_count; /* at most SM_CELLS */
	uint8_t state;       /* the list control's: UI_ITEM_* */
	uint8_t marks;       /* finish's own, while it decides what shows */
	uint8_t dns_slot;    /* Network: one-based index in the current name cache, zero for none */
	uint8_t reserved;
	uint32_t depth;  /* a tree table's: how many shown ancestors the row has */
	uint32_t parent; /* a tree table's: its parent's index in rows, SM_NO_PARENT for none */
	uint32_t icon;
	dd_string cells[SM_CELLS];
	sm_process_usage usage;
	union
	{
		sm_process process;
		sm_module module;
		sm_connection connection;
		sm_window window;
		sm_lighting_device lighting;
	} data;
} sm_row;

#define SM_NO_PARENT UINT32_MAX

/* One table: its rows, the order they are shown in, the sort, and the selected row's identity. Everything a refresh makes
   lives in its arena, which the next refresh frees whole.

   A tree table's rows have parents: a process's is the process that started it, a child window's its parent window.
   It shows the rows the filter matches with their ancestors, in depth-first order, each row's children sorted
   together under it. A table is shown whole or not at all: where its arena refuses what showing it takes, failed is
   set, no row is in view, and the table says so rather than show part of its rows. */
typedef struct sm_table
{
	dd_arena arena;
	sm_list rows;
	sm_list shown;       /* uint32_t indices into rows, the rows in view in the order shown */
	int32_t sort_column; /* -1: the order the rows came in */
	bool sort_ascending;
	bool tree;
	bool failed;
	uint64_t selected;
} sm_table;

/* A filter typed on a tab, kept as the user typed it. */
typedef struct sm_filter
{
	uint8_t text[SM_FILTER_BYTES];
	size_t len;
} sm_filter;

void sm_filter_set(sm_filter* filter, dd_string text);
dd_string sm_filter_text(const sm_filter* filter);

/* Orders two texts ignoring ASCII case: negative, zero or positive. */
int32_t sm_compare_folded(dd_string left, dd_string right);
/* Orders two cells the way the lists sort: numbers first, by their value in base units, then text ignoring ASCII case,
   which also orders numbers of equal value. */
int32_t sm_compare_cells(dd_string left, dd_string right);
/* A cell's value when its text is a number and nothing else: digits with an optional point and exponent, then either a
   percent sign or a unit - B, KB, MB, GB, TB or PB, optionally with /s - scaling it to bytes. "1.5 MB", "900 KB/s" and
   "12.5%" are numbers; "127.0.0.1:443", "1 x 1" and "n/a" are text. */
bool sm_cell_number(dd_string text, double* value);
/* The bytes of the number a text starts with - an optional minus sign, digits with an optional point, and an optional
   exponent - and its value; 0 where it starts with none, or with one too large to be finite. */
size_t sm_number_prefix(dd_string text, double* value);
bool sm_contains_folded(dd_string text, dd_string needle);

/* Identities hash a row's key, never zero, so a row keeps its place and its selection through a refresh. A key of
   several pieces is hashed piece by piece, whole: never a copy cut short to fit a buffer. */
uint64_t sm_identity_begin(void);
uint64_t sm_identity_add(uint64_t hash, dd_string text);
uint64_t sm_identity_end(uint64_t hash);
uint64_t sm_identity(dd_string text);

/* A shortest interval a rate is taken over. A reading closer to the last than this is too short to measure a counter by:
   a refresh that follows a sample at once would turn a few microseconds of work into a spike or a clamp at 100%. */
enum
{
	SM_MIN_RATE_NS = 250000000
};

/* How far a cumulative counter moved from before to now. A counter that moved back is taken to have wrapped at 32 bits
   when before is in the upper half of that range and now in the lower, and to have been reset otherwise, which counts
   nothing. */
uint64_t sm_counter_delta(uint64_t now, uint64_t before);
/* The rate, per second, of a counter that rose by delta over elapsed_ns. Negative where the interval is shorter than
   SM_MIN_RATE_NS: no rate is taken. */
double sm_counter_rate(uint64_t delta, uint64_t elapsed_ns);

/* Which request is the latest for each key, for work whose results come back later: a result is applied only while its
   request is still its key's latest. A key past SM_CURRENCY_KEYS is refused. A zeroed table is empty. */
enum
{
	SM_CURRENCY_KEYS = 16
};

typedef struct sm_currency
{
	uint64_t keys[SM_CURRENCY_KEYS];
	uint64_t latest[SM_CURRENCY_KEYS];
	size_t count;
} sm_currency;

/* The next request for key, numbered from 1 and now its latest. False where the table is full. */
bool sm_currency_next(sm_currency* currency, uint64_t key, uint64_t* number);
/* Whether number is still key's latest: a result for an older request is stale. */
bool sm_currency_is_latest(const sm_currency* currency, uint64_t key, uint64_t number);

/* Text in the arena: a copy of text, or a size, rate or number formatted as the lists and the summary write them. */
dd_string sm_text(dd_arena* arena, const char* text);
dd_string sm_format_bytes(dd_arena* arena, uint64_t bytes);
dd_string sm_format_rate(dd_arena* arena, double bytes_per_second);
dd_string sm_format_hex(dd_arena* arena, uint32_t value);
dd_string sm_format_handle(dd_arena* arena, uint64_t value);
dd_string sm_format_uint(dd_arena* arena, uint64_t value);

int sm_gpu_time_compare(const void* left, const void* right);
/* The usage of a process from two readings of it, over elapsed_ns: negative where a rate is unavailable - no earlier
   reading of the same process, or an interval shorter than SM_MIN_RATE_NS. */
sm_process_usage sm_process_rates(const sm_process* current, const sm_process* previous, uint64_t elapsed_ns,
                                  uint32_t logical_cores);
/* The usage a row shows after a refresh. A refresh that follows the last reading by less than SM_MIN_RATE_NS keeps the
   usage it showed (shown, null for none) rather than a rate over a moment; every other refresh is sm_process_rates. */
sm_process_usage sm_process_usage_next(const sm_process* current, const sm_process* previous,
                                       const sm_process_usage* shown, uint64_t elapsed_ns, uint32_t logical_cores);

/* The table model. begin empties the table, keeping its sort and selection, its arena growing from alloc; finish sets
   which rows are in view, or sets failed with none in view where the arena refuses it; fail gives up a table whose
   rows could not be made; free gives the arena back. A zeroed table is empty. */
void sm_table_begin(sm_table* table, const dd_allocator* alloc);
void sm_table_finish(sm_table* table, dd_string filter);
bool sm_group_connections(sm_table* table, dd_arena* scratch);
void sm_table_fail(sm_table* table);
void sm_table_free(sm_table* table);
void sm_table_sort(sm_table* table, dd_string filter, int32_t column, bool ascending);
bool sm_table_select(sm_table* table, uint64_t id);
/* Moves the selection by step rows of those in view; INT64_MIN and INT64_MAX go to the first and last. */
void sm_table_navigate(sm_table* table, int64_t step);
size_t sm_table_shown_count(const sm_table* table);
const sm_row* sm_table_shown_row(const sm_table* table, size_t index);
const sm_row* sm_table_selected_row(const sm_table* table);
/* The row whose identity is id, shown or not; null for none. */
const sm_row* sm_table_find(const sm_table* table, uint64_t id);
/* A new row of kind at the end of the table, its cells to be filled: null when the arena refuses it. */
sm_row* sm_table_add(sm_table* table, sm_kind kind);

/* Which rows of a tree table are open, by identity, through refreshes: the rows that differ from the default, sorted,
   in memory from the application's allocator. A zeroed set is empty. */
typedef struct sm_expansion
{
	uint64_t* ids;
	size_t count;
	size_t capacity;
	bool open_by_default;
} sm_expansion;

bool sm_expansion_is_open(const sm_expansion* expansion, uint64_t id);
/* Remembers a row open or closed: false where the allocator refuses what that takes, the row then as it was. */
bool sm_expansion_set(sm_expansion* expansion, const dd_allocator* alloc, uint64_t id, bool open);
/* Forgets the rows the table no longer has, using scratch for the while; all are kept where scratch is refused. */
void sm_expansion_keep(sm_expansion* expansion, const sm_table* table, dd_arena* scratch);
void sm_expansion_free(sm_expansion* expansion, const dd_allocator* alloc);

#endif
