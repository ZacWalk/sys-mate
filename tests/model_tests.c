/* SysMate by Zac Walker
 *
 * Model suite: cell comparisons, strict weak ordering, table sorting, filtering, selection, keyboard navigation,
 * identities and formatting helpers. All allocations come from t->alloc and go back before each case returns. */

#include "sm_test.h"

#include "model.h"

#include <string.h>

static dd_string text(const char* s)
{
	return dd_string_cstr(s);
}

static bool less(const char* left, const char* right)
{
	return sm_compare_cells(text(left), text(right)) < 0;
}

static void add_sample_row(sm_table* table, uint64_t id, const char* name, uint64_t memory, uint32_t pid)
{
	sm_row* row = sm_table_add(table, SM_KIND_PROCESS);
	if (row == NULL)
	{
		return;
	}
	row->id = id;
	row->cell_count = 2;
	row->cells[SM_PROCESS_NAME] = sm_text(&table->arena, name);
	row->cells[SM_PROCESS_MEMORY] = sm_format_bytes(&table->arena, memory);
	row->data.process.pid = pid;
	row->data.process.counters = SM_PROCESS_HAS_MEMORY;
	row->data.process.memory_bytes = memory;
}

static bool shown_in_order(const sm_table* table, int32_t column, bool ascending)
{
	const size_t count = sm_table_shown_count(table);
	size_t i;
	for (i = 1; i < count; ++i)
	{
		const sm_row* prev = sm_table_shown_row(table, i - 1);
		const sm_row* curr = sm_table_shown_row(table, i);
		const int32_t order = sm_compare_cells(prev->cells[column], curr->cells[column]);
		if (ascending ? order > 0 : order < 0)
		{
			return false;
		}
	}
	return true;
}

/* ---- Sort cases -------------------------------------------------------------------------------------------------- */

static void test_sort_magnitude(dd_test* t)
{
	DD_EXPECT(t, less("9", "10"));
	DD_EXPECT(t, less("5.7 MB", "27.0 MB"));
	DD_EXPECT(t, less("512 KB", "2460 KB"));
	DD_EXPECT(t, less("-1", "0"));
	DD_EXPECT(t, less("1 x 1", "2 x 2"));
}

static void test_sort_case_folded(dd_test* t)
{
	DD_EXPECT_EQ_I64(t, 0, sm_compare_cells(text("agency.exe"), text("AGENCY.EXE")));
	DD_EXPECT_EQ_I64(t, 0, sm_compare_folded(text("SysMate"), text("sysmate")));
	DD_EXPECT(t, sm_compare_folded(text("alpha"), text("BETA")) < 0);
	DD_EXPECT(t, sm_compare_folded(text("a"), text("aa")) < 0);
}

static void test_sort_special_and_overflow(dd_test* t)
{
	double huge = 0.0;
	DD_EXPECT(t, less("7-dummy.exe", "nan-dummy.exe"));
	DD_EXPECT(t, !less("nan-dummy.exe", "7-dummy.exe"));
	DD_EXPECT(t, less("7-dummy.exe", "inf.exe"));
	DD_EXPECT(t, !less("inf.exe", "7-dummy.exe"));
	DD_EXPECT(t, !sm_cell_number(text("1e999"), &huge));
	DD_EXPECT(t, !sm_cell_number(text("-1e999"), &huge));
	DD_EXPECT(t, !sm_cell_number(text("1e999 MB"), &huge));
	DD_EXPECT(t, !sm_cell_number(text("1e999-dummy.exe"), &huge));
	DD_EXPECT(t, !sm_cell_number(text("-1e999-dummy.exe"), &huge));
	DD_EXPECT(t, !sm_cell_number(text("+5"), &huge));
	DD_EXPECT(t, !sm_cell_number(text(",1"), &huge));
}

static void test_sort_strict_weak_ordering(dd_test* t)
{
	static const char* const samples[] = {
		"nan-dummy.exe",
		"NaN",
		"7-dummy.exe",
		"inf.exe",
		"-inf",
		"1e999",
		"-1e999",
		"1e999-dummy.exe",
		"-1e999-dummy.exe",
		"0x1A",
		"",
		"agency.exe",
		"Agency.exe",
		"10",
		"9",
		"+5",
		"-1",
		",",
		"1 x 1",
		"0, 0, 1, 1",
		"0.0.0.0:135",
		"[::]:135",
		"27.0 MB",
		"5.7 MB",
		"ThumbnailDeviceHelperWnd",
		"0000000000060064",
		"0x08280088",
		"LISTENING",
		"TCPv6",
	};
	const size_t count = sizeof samples / sizeof samples[0];
	size_t i;
	size_t j;
	size_t k;

	for (i = 0; i < count; ++i)
	{
		DD_EXPECT(t, !less(samples[i], samples[i]));
		for (j = 0; j < count; ++j)
		{
			if (less(samples[i], samples[j]))
			{
				DD_EXPECT(t, !less(samples[j], samples[i]));
			}
			for (k = 0; k < count; ++k)
			{
				const bool ij_equal = !less(samples[i], samples[j]) && !less(samples[j], samples[i]);
				const bool jk_equal = !less(samples[j], samples[k]) && !less(samples[k], samples[j]);
				if (less(samples[i], samples[j]) && less(samples[j], samples[k]))
				{
					DD_EXPECT(t, less(samples[i], samples[k]));
				}
				if (ij_equal && jk_equal)
				{
					DD_EXPECT(t, !less(samples[i], samples[k]) && !less(samples[k], samples[i]));
				}
			}
		}
	}
}

static void test_sort_table_ascending_descending(dd_test* t)
{
	static const char* const samples[] = {
		"nan-dummy.exe", "7-dummy.exe", "inf.exe",     "1e999",    "",
		"agency.exe",    "Agency.exe",  "10",          "9",        "-1",
		"27.0 MB",       "5.7 MB",      "0.0.0.0:135", "[::]:135", "LISTENING",
	};
	const size_t count = sizeof samples / sizeof samples[0];
	sm_table table;
	size_t i;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	for (i = 0; i < count; ++i)
	{
		add_sample_row(&table, (uint64_t)i + 1, samples[i], 0, (uint32_t)(i + 1));
	}
	sm_table_sort(&table, dd_string_make(NULL, 0), 0, true);
	DD_EXPECT_EQ_U64(t, count, sm_table_shown_count(&table));
	DD_EXPECT(t, shown_in_order(&table, 0, true));

	sm_table_sort(&table, dd_string_make(NULL, 0), 0, false);
	DD_EXPECT_EQ_U64(t, count, sm_table_shown_count(&table));
	DD_EXPECT(t, shown_in_order(&table, 0, false));
	sm_table_free(&table);
}

static void test_sort_table_keeps_selection(dd_test* t)
{
	sm_table table;
	const sm_row* first;
	const sm_row* selected;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 10, "bravo.exe", 20, 1);
	add_sample_row(&table, 20, "alpha.exe", 5, 2);
	sm_table_finish(&table, dd_string_make(NULL, 0));

	DD_EXPECT(t, sm_table_select(&table, 10));
	sm_table_sort(&table, dd_string_make(NULL, 0), 0, true);
	first = sm_table_shown_row(&table, 0);
	DD_EXPECT_EQ_U64(t, 20, first->id);
	DD_EXPECT_EQ_U64(t, 2, first->data.process.pid);
	selected = sm_table_selected_row(&table);
	DD_EXPECT(t, selected != NULL);
	if (selected != NULL)
	{
		DD_EXPECT_EQ_U64(t, 10, table.selected);
		DD_EXPECT_EQ_U64(t, 1, selected->data.process.pid);
	}

	sm_table_sort(&table, dd_string_make(NULL, 0), 1, true);
	DD_EXPECT_EQ_U64(t, 20, sm_table_shown_row(&table, 0)->id);
	sm_table_sort(&table, dd_string_make(NULL, 0), 1, false);
	DD_EXPECT_EQ_U64(t, 10, sm_table_shown_row(&table, 0)->id);
	sm_table_free(&table);
}

static void test_sort_table_stability_and_unsorted(dd_test* t)
{
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 1, "Same.exe", 10, 101);
	add_sample_row(&table, 2, "same.exe", 10, 102);
	add_sample_row(&table, 3, "SAME.exe", 10, 103);
	sm_table_finish(&table, dd_string_make(NULL, 0));
	DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&table, 0)->id);
	DD_EXPECT_EQ_U64(t, 2, sm_table_shown_row(&table, 1)->id);
	DD_EXPECT_EQ_U64(t, 3, sm_table_shown_row(&table, 2)->id);

	sm_table_sort(&table, dd_string_make(NULL, 0), 0, true);
	DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&table, 0)->id);
	DD_EXPECT_EQ_U64(t, 2, sm_table_shown_row(&table, 1)->id);
	DD_EXPECT_EQ_U64(t, 3, sm_table_shown_row(&table, 2)->id);

	sm_table_sort(&table, dd_string_make(NULL, 0), 0, false);
	DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&table, 0)->id);
	DD_EXPECT_EQ_U64(t, 2, sm_table_shown_row(&table, 1)->id);
	DD_EXPECT_EQ_U64(t, 3, sm_table_shown_row(&table, 2)->id);
	sm_table_free(&table);
}

static void test_sort_number_prefix(dd_test* t)
{
	double value = 0.0;
	DD_EXPECT_EQ_U64(t, 5, sm_number_prefix(text("12.50 MB"), &value));
	DD_EXPECT_NEAR(t, 12.5, value, 1e-9);
	DD_EXPECT_EQ_U64(t, 4, sm_number_prefix(text("-3e2"), &value));
	DD_EXPECT_NEAR(t, -300.0, value, 1e-9);
	DD_EXPECT_EQ_U64(t, 2, sm_number_prefix(text(".5"), &value));
	DD_EXPECT_NEAR(t, 0.5, value, 1e-9);
	DD_EXPECT_EQ_U64(t, 0, sm_number_prefix(text("."), &value));
	DD_EXPECT_EQ_U64(t, 0, sm_number_prefix(text(""), &value));
}

static void test_sort_units(dd_test* t)
{
	double value = 0.0;
	/* Sizes and rates order by their value, not by their leading digits as text would. */
	DD_EXPECT(t, less("9 KB", "10 MB"));
	DD_EXPECT(t, less("900 MB", "1.5 GB"));
	DD_EXPECT(t, less("900 KB/s", "1.5 MB/s"));
	DD_EXPECT(t, less("9%", "12.5%"));
	DD_EXPECT(t, !less("1.5 MB", "1 KB"));
	/* Equal values fall back to the folded text, so the order stays total. */
	DD_EXPECT(t, less("1 KB", "1024 B"));
	DD_EXPECT(t, !less("1024 B", "1 KB"));
	DD_EXPECT(t, sm_cell_number(text("1.5 MB"), &value));
	DD_EXPECT_NEAR(t, 1572864.0, value, 1e-6);
	DD_EXPECT(t, sm_cell_number(text("900 KB/s"), &value));
	DD_EXPECT_NEAR(t, 921600.0, value, 1e-6);
	DD_EXPECT(t, sm_cell_number(text("12.5%"), &value));
	DD_EXPECT_NEAR(t, 12.5, value, 1e-9);
	DD_EXPECT(t, !sm_cell_number(text("127.0.0.1:443"), &value));
	DD_EXPECT(t, !sm_cell_number(text("1 x 1"), &value));
	DD_EXPECT(t, !sm_cell_number(text("n/a"), &value));
}

static void test_process_rates(dd_test* t)
{
	static const sm_gpu_time prior_gpu[] = {{1, 11, 100000000},
	                                        {1, 12, 800000000},
	                                        {1, 13, 200000000},
	                                        {2, 11, 100000000}};
	static const sm_gpu_time current_gpu[] = {{1, 11, 250000000},
	                                          {1, 13, 400000000},
	                                          {1, 14, 700000000},
	                                          {2, 11, 400000000}};
	static const sm_socket_bytes prior_sockets[] = {{11, 1000}, {12, 8000}, {13, 2000}};
	static const sm_socket_bytes current_sockets[] = {{11, 1400}, {13, 2200}, {14, 9000}};
	const sm_process prior = {.pid = 42,
	                          .created = 100,
	                          .counters = SM_PROCESS_HAS_CPU | SM_PROCESS_HAS_IO | SM_PROCESS_HAS_NETWORK,
	                          .cpu_ns = UINT64_C(1000000000),
	                          .io_bytes = 1000000,
	                          .gpu_times = prior_gpu,
	                          .gpu_time_count = 4,
	                          .sockets = prior_sockets,
	                          .socket_count = 3};
	sm_process current = prior;
	current.cpu_ns = UINT64_C(3000000000);
	current.io_bytes = 3000000;
	current.gpu_times = current_gpu;
	current.sockets = current_sockets;

	const uint64_t interval = UINT64_C(2000000000);
	sm_process_usage rates = sm_process_rates(&current, NULL, interval, 4);
	DD_EXPECT(t, rates.cpu_percent < 0 && rates.bytes_per_second < 0 && rates.gpu_percent < 0);
	rates = sm_process_rates(&current, &prior, interval, 4);
	DD_EXPECT_NEAR(t, 25.0, rates.cpu_percent, 1e-9);
	DD_EXPECT_NEAR(t, 1000000.0, rates.bytes_per_second, 1e-9);
	DD_EXPECT_NEAR(t, 17.5, rates.gpu_percent, 1e-9);
	DD_EXPECT_NEAR(t, 300.0, rates.network_bytes_per_second, 1e-9);

	rates = sm_process_rates(&prior, &prior, interval, 4);
	DD_EXPECT(t, rates.cpu_percent == 0 && rates.bytes_per_second == 0 && rates.gpu_percent == 0 &&
	                 rates.network_bytes_per_second == 0);
	current.io_bytes = 0;
	current.counters = SM_PROCESS_HAS_IO;
	rates = sm_process_rates(&current, &prior, interval, 4);
	DD_EXPECT(t, rates.cpu_percent < 0 && rates.bytes_per_second < 0 && rates.network_bytes_per_second < 0);

	current.created += 1;
	rates = sm_process_rates(&current, &prior, interval, 4);
	DD_EXPECT(t, rates.cpu_percent < 0 && rates.bytes_per_second < 0 && rates.gpu_percent < 0 &&
	                 rates.network_bytes_per_second < 0);
}

static void test_process_rate_sort(dd_test* t)
{
	static const double rates[] = {-1.0, 850000.0, 1048576.0, 1048575.0, 0.0};
	static const uint64_t descending[] = {3, 4, 2, 5, 1};
	static const uint64_t ascending[] = {5, 2, 4, 3, 1};
	sm_table table = {.sort_column = -1};
	sm_table_begin(&table, t->alloc);
	const size_t count = sizeof rates / sizeof rates[0];
	for (size_t i = 0; i < count; ++i)
	{
		sm_row* row = sm_table_add(&table, SM_KIND_PROCESS);
		if (DD_EXPECT(t, row != NULL))
		{
			row->id = (uint64_t)i + 1;
			row->usage.bytes_per_second = rates[i];
			row->usage.network_bytes_per_second = rates[i];
		}
	}
	sm_table_sort(&table, text(""), SM_PROCESS_DISK, false);
	if (DD_EXPECT_EQ_U64(t, count, sm_table_shown_count(&table)))
	{
		for (size_t i = 0; i < count; ++i)
		{
			DD_EXPECT_EQ_U64(t, descending[i], sm_table_shown_row(&table, i)->id);
		}
		sm_table_sort(&table, text(""), SM_PROCESS_DISK, true);
		for (size_t i = 0; i < count; ++i)
		{
			DD_EXPECT_EQ_U64(t, ascending[i], sm_table_shown_row(&table, i)->id);
		}
		sm_table_sort(&table, text(""), SM_PROCESS_NETWORK, false);
		for (size_t i = 0; i < count; ++i)
		{
			DD_EXPECT_EQ_U64(t, descending[i], sm_table_shown_row(&table, i)->id);
		}
	}
	sm_table_free(&table);
}

static void test_process_memory_sort(dd_test* t)
{
	sm_table table = {.sort_column = -1};
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 1, "higher.exe", 1049600, 1);
	add_sample_row(&table, 2, "lower.exe", 1048576, 2);
	add_sample_row(&table, 3, "zero.exe", 0, 3);
	sm_row* missing = sm_table_add(&table, SM_KIND_PROCESS);
	if (DD_EXPECT(t, missing != NULL))
	{
		missing->id = 4;
		missing->cell_count = 2;
		missing->cells[SM_PROCESS_MEMORY] = text("n/a");
		sm_table_sort(&table, text(""), SM_PROCESS_MEMORY, true);
		if (DD_EXPECT_EQ_U64(t, 4, sm_table_shown_count(&table)))
		{
			DD_EXPECT_EQ_U64(t, 3, sm_table_shown_row(&table, 0)->id);
			DD_EXPECT_EQ_U64(t, 2, sm_table_shown_row(&table, 1)->id);
			DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&table, 2)->id);
			DD_EXPECT_EQ_U64(t, 4, sm_table_shown_row(&table, 3)->id);
			sm_table_sort(&table, text(""), SM_PROCESS_MEMORY, false);
			DD_EXPECT_EQ_U64(t, 1, sm_table_shown_row(&table, 0)->id);
			DD_EXPECT_EQ_U64(t, 4, sm_table_shown_row(&table, 3)->id);
		}
	}
	sm_table_free(&table);
}

/* ---- Filter cases ------------------------------------------------------------------------------------------------ */

static void test_filter_matches_any_cell(dd_test* t)
{
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 10, "bravo.exe", 20, 1);
	add_sample_row(&table, 20, "alpha.exe", 5, 2);

	sm_table_finish(&table, text("alpha"));
	DD_EXPECT_EQ_U64(t, 1, sm_table_shown_count(&table));
	DD_EXPECT_EQ_U64(t, 20, sm_table_shown_row(&table, 0)->id);
	DD_EXPECT_EQ_U64(t, 2, sm_table_shown_row(&table, 0)->data.process.pid);

	sm_table_finish(&table, text("5"));
	DD_EXPECT_EQ_U64(t, 1, sm_table_shown_count(&table));
	DD_EXPECT_EQ_U64(t, 20, sm_table_shown_row(&table, 0)->id);
	sm_table_free(&table);
}

static void test_filter_case_insensitive(dd_test* t)
{
	DD_EXPECT(t, sm_contains_folded(text("alpha-\xE7\x8C\xAB.exe"), text("ALPHA")));
	DD_EXPECT(t, sm_contains_folded(text("zeta-\xC3\xA9.exe"), text("\xC3\xA9.EXE")));
	DD_EXPECT(t, sm_contains_folded(text("anything"), text("")));
	DD_EXPECT(t, !sm_contains_folded(text("abc"), text("abcd")));
	DD_EXPECT(t, !sm_contains_folded(text("abc"), text("xyz")));
}

static void test_filter_clears_hidden_selection(dd_test* t)
{
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 10, "bravo.exe", 20, 1);
	add_sample_row(&table, 20, "alpha.exe", 5, 2);
	sm_table_finish(&table, dd_string_make(NULL, 0));
	DD_EXPECT(t, sm_table_select(&table, 10));

	sm_table_finish(&table, text("alpha"));
	DD_EXPECT_EQ_U64(t, 0, table.selected);
	DD_EXPECT(t, sm_table_selected_row(&table) == NULL);
	sm_table_free(&table);
}

static void test_filter_keeps_visible_selection(dd_test* t)
{
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 10, "bravo.exe", 20, 1);
	add_sample_row(&table, 20, "alpha.exe", 5, 2);
	sm_table_finish(&table, dd_string_make(NULL, 0));
	DD_EXPECT(t, sm_table_select(&table, 20));

	sm_table_finish(&table, text("ALPHA"));
	DD_EXPECT_EQ_U64(t, 20, table.selected);
	DD_EXPECT(t, sm_table_selected_row(&table) != NULL);
	sm_table_free(&table);
}

static void test_filter_empty_result(dd_test* t)
{
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 10, "bravo.exe", 20, 1);
	sm_table_finish(&table, text("missing"));
	DD_EXPECT_EQ_U64(t, 0, sm_table_shown_count(&table));
	DD_EXPECT(t, sm_table_selected_row(&table) == NULL);
	sm_table_free(&table);
}

static void test_filter_utf8_truncation(dd_test* t)
{
	uint8_t oversized[SM_FILTER_BYTES + 8];
	sm_filter filter;
	dd_string kept;
	memset(&filter, 0, sizeof filter);
	memset(oversized, 'a', sizeof oversized);
	/* Put a 3-byte UTF-8 sequence across the SM_FILTER_BYTES boundary so truncation must drop it whole. */
	oversized[SM_FILTER_BYTES - 1] = 0xE7;
	oversized[SM_FILTER_BYTES] = 0x8C;
	oversized[SM_FILTER_BYTES + 1] = 0xAB;
	sm_filter_set(&filter, dd_string_make(oversized, sizeof oversized));
	kept = sm_filter_text(&filter);
	DD_EXPECT_EQ_U64(t, (uint64_t)SM_FILTER_BYTES - 1, kept.len);

	sm_filter_set(&filter, text("\xC3\xA9\xE7\x8C\xAB"));
	DD_EXPECT_STR(t, "\xC3\xA9\xE7\x8C\xAB", sm_filter_text(&filter));
}

/* ---- Select and navigate cases ----------------------------------------------------------------------------------- */

static void test_select_and_find(dd_test* t)
{
	sm_table table;
	const sm_row* found;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 10, "bravo.exe", 20, 1);
	add_sample_row(&table, 20, "alpha.exe", 5, 2);
	sm_table_finish(&table, text("alpha"));

	DD_EXPECT(t, !sm_table_select(&table, 10));
	DD_EXPECT_EQ_U64(t, 0, table.selected);
	found = sm_table_find(&table, 10);
	DD_EXPECT(t, found != NULL && found->data.process.pid == 1);
	DD_EXPECT(t, sm_table_find(&table, 999) == NULL);

	DD_EXPECT(t, sm_table_select(&table, 20));
	DD_EXPECT_EQ_U64(t, 20, table.selected);
	DD_EXPECT(t, !sm_table_select(&table, 0));
	DD_EXPECT_EQ_U64(t, 0, table.selected);
	sm_table_free(&table);
}

static void test_navigate_steps(dd_test* t)
{
	sm_table table;
	const sm_row* selected;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 10, "bravo.exe", 20, 1);
	add_sample_row(&table, 20, "alpha.exe", 5, 2);
	sm_table_sort(&table, dd_string_make(NULL, 0), 0, true);

	DD_EXPECT(t, sm_table_select(&table, 20));
	sm_table_navigate(&table, 1);
	selected = sm_table_selected_row(&table);
	DD_EXPECT(t, selected != NULL && selected->id == 10 && selected->data.process.pid == 1);

	sm_table_navigate(&table, -1);
	DD_EXPECT_EQ_U64(t, 20, table.selected);
	sm_table_navigate(&table, -1);
	DD_EXPECT_EQ_U64(t, 20, table.selected);
	sm_table_navigate(&table, INT64_MAX);
	DD_EXPECT_EQ_U64(t, 10, table.selected);
	sm_table_navigate(&table, INT64_MIN);
	DD_EXPECT_EQ_U64(t, 20, table.selected);
	sm_table_free(&table);
}

static void test_navigate_edges_and_empty(dd_test* t)
{
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	sm_table_finish(&table, dd_string_make(NULL, 0));
	sm_table_navigate(&table, 1);
	DD_EXPECT_EQ_U64(t, 0, table.selected);

	add_sample_row(&table, 10, "first.exe", 1, 1);
	add_sample_row(&table, 20, "second.exe", 2, 2);
	sm_table_finish(&table, dd_string_make(NULL, 0));

	/* From no selection, stepping forward selects the first row and stepping back selects the last. */
	sm_table_navigate(&table, 1);
	DD_EXPECT_EQ_U64(t, 10, table.selected);
	(void)sm_table_select(&table, 0);
	sm_table_navigate(&table, -1);
	DD_EXPECT_EQ_U64(t, 20, table.selected);
	sm_table_free(&table);
}

static void test_plain_row_without_payload(dd_test* t)
{
	sm_table plain;
	sm_row* r1;
	sm_row* r2;
	const sm_row* selected;
	memset(&plain, 0, sizeof plain);
	plain.sort_column = -1;
	sm_table_begin(&plain, t->alloc);
	r1 = sm_table_add(&plain, SM_KIND_PROPERTY);
	if (DD_EXPECT(t, r1 != NULL))
	{
		r1->id = 1;
		r1->cell_count = 2;
		r1->cells[0] = sm_text(&plain.arena, "Title");
		r1->cells[1] = sm_text(&plain.arena, "SysMate");
	}
	r2 = sm_table_add(&plain, SM_KIND_PROPERTY);
	if (DD_EXPECT(t, r2 != NULL))
	{
		r2->id = 2;
		r2->cell_count = 2;
		r2->cells[0] = sm_text(&plain.arena, "Class");
		r2->cells[1] = sm_text(&plain.arena, "Main");
	}
	sm_table_finish(&plain, dd_string_make(NULL, 0));
	DD_EXPECT(t, sm_table_select(&plain, 2));
	selected = sm_table_selected_row(&plain);
	DD_EXPECT(t, selected != NULL);
	if (selected != NULL)
	{
		DD_EXPECT_STR(t, "Main", selected->cells[1]);
	}
	sm_table_free(&plain);
}

static void test_counter_wrap_and_rate(dd_test* t)
{
	/* A 32-bit counter that wrapped moved on by the distance across the wrap, a 64-bit one by its difference, and one
	   that went back otherwise was reset and counts nothing. */
	DD_EXPECT_EQ_U64(t, 0x20, sm_counter_delta(0x10, UINT64_C(0xFFFFFFF0)));
	DD_EXPECT_EQ_U64(t, 5, sm_counter_delta(UINT64_C(0x100000005), UINT64_C(0x100000000)));
	DD_EXPECT_EQ_U64(t, 0, sm_counter_delta(10, 1000));
	DD_EXPECT_NEAR(t, 1000.0, sm_counter_rate(1000, UINT64_C(1000000000)), 1e-9);
	DD_EXPECT_NEAR(t, 500.0, sm_counter_rate(1000, UINT64_C(2000000000)), 1e-9);
	DD_EXPECT(t, sm_counter_rate(1000, SM_MIN_RATE_NS - 1) < 0.0);
}

static void test_process_fast_refresh(dd_test* t)
{
	const sm_process prior = {.pid = 42,
	                          .created = 100,
	                          .counters = SM_PROCESS_HAS_CPU,
	                          .cpu_ns = UINT64_C(1000000000)};
	sm_process current = prior;
	const sm_process_usage shown = {50.0, 10.0, -1.0, -1.0};
	sm_process_usage usage;
	current.cpu_ns = UINT64_C(1500000000);

	/* A refresh a few milliseconds after the last reading keeps what the row shows: a rate over that moment spikes. */
	usage = sm_process_usage_next(&current, &prior, &shown, UINT64_C(5000000), 4);
	DD_EXPECT_NEAR(t, 50.0, usage.cpu_percent, 1e-9);
	DD_EXPECT_NEAR(t, 10.0, usage.bytes_per_second, 1e-9);
	/* No interval at all (the first refresh after a tab opens) shows no rate, never the old one. */
	usage = sm_process_usage_next(&current, &prior, &shown, 0, 4);
	DD_EXPECT(t, usage.cpu_percent < 0.0 && usage.bytes_per_second < 0.0);
	/* Past the minimum a rate is taken: 0.5 s of CPU in 1 s on 4 cores is 12.5%. */
	usage = sm_process_usage_next(&current, &prior, &shown, UINT64_C(1000000000), 4);
	DD_EXPECT_NEAR(t, 12.5, usage.cpu_percent, 1e-9);
	/* With no earlier reading of the process there is nothing to keep. */
	usage = sm_process_usage_next(&current, NULL, &shown, UINT64_C(5000000), 4);
	DD_EXPECT(t, usage.cpu_percent < 0.0);
}

/* ---- Formatting and helper cases --------------------------------------------------------------------------------- */

static void test_format_bytes_and_rate(dd_test* t)
{
	dd_arena arena;
	dd_arena_init_growable(&arena, t->alloc, 0);
	DD_EXPECT_STR(t, "0 B", sm_format_bytes(&arena, 0));
	DD_EXPECT_STR(t, "512 B", sm_format_bytes(&arena, 512));
	DD_EXPECT_STR(t, "1.0 KB", sm_format_bytes(&arena, 1024));
	DD_EXPECT_STR(t, "1.5 MB", sm_format_bytes(&arena, (uint64_t)1536 * 1024));
	DD_EXPECT_STR(t, "2.0 GB", sm_format_bytes(&arena, (uint64_t)2 * 1024 * 1024 * 1024));
	DD_EXPECT_STR(t, "0 B/s", sm_format_rate(&arena, -10.0));
	DD_EXPECT_STR(t, "1.5 KB/s", sm_format_rate(&arena, 1536.0));
	dd_arena_free(&arena);
}

static void test_format_numbers(dd_test* t)
{
	dd_arena arena;
	dd_arena_init_growable(&arena, t->alloc, 0);
	DD_EXPECT_STR(t, "0x00000010", sm_format_hex(&arena, 0x10));
	DD_EXPECT_STR(t, "0x1234", sm_format_handle(&arena, 0x1234));
	DD_EXPECT_STR(t, "41001", sm_format_uint(&arena, 41001));
	DD_EXPECT_STR(t, "hello", sm_text(&arena, "hello"));
	dd_arena_free(&arena);
}

static void test_identity_and_list_push(dd_test* t)
{
	dd_arena arena;
	sm_list list;
	uint32_t i;
	const uint64_t a = sm_identity(text("alpha"));
	const uint64_t b = sm_identity(text("beta"));
	DD_EXPECT(t, a != 0 && b != 0 && a != b);
	DD_EXPECT_EQ_U64(t, a, sm_identity(text("alpha")));
	DD_EXPECT(t, sm_identity(text("")) != 0);

	dd_arena_init_growable(&arena, t->alloc, 0);
	sm_list_init(&list, sizeof(uint32_t), _Alignof(uint32_t));
	for (i = 0; i < 40; ++i)
	{
		uint32_t* slot = (uint32_t*)sm_list_push(&arena, &list);
		if (DD_EXPECT(t, slot != NULL))
		{
			*slot = i * 3;
		}
	}
	DD_EXPECT_EQ_U64(t, 40, list.count);
	DD_EXPECT_EQ_U64(t, 39 * 3, ((const uint32_t*)list.items)[39]);
	dd_arena_free(&arena);
}

/* ---- Tree cases -------------------------------------------------------------------------------------------------- */

static void add_child_row(sm_table* table, uint64_t id, const char* name, uint32_t pid, uint32_t parent_pid,
                          uint64_t created)
{
	const size_t before = table->rows.count;
	add_sample_row(table, id, name, 0, pid);
	if (table->rows.count == before + 1)
	{
		sm_row* row = (sm_row*)table->rows.items + before;
		row->data.process.parent_pid = parent_pid;
		row->data.process.created = created;
	}
}

static bool tree_shows(dd_test* t, const sm_table* table, const uint64_t* ids, const uint32_t* depths, size_t count)
{
	bool same = DD_EXPECT_EQ_U64(t, count, sm_table_shown_count(table));
	for (size_t i = 0; same && i < count; ++i)
	{
		const sm_row* row = sm_table_shown_row(table, i);
		same = DD_EXPECT_EQ_U64(t, ids[i], row->id) && DD_EXPECT_EQ_U64(t, depths[i], row->depth);
	}
	return same;
}

/* A child lists under its parent, depth first, the roots and each row's children sorted among themselves. */
static void test_tree_depth_first_sorted(dd_test* t)
{
	static const uint64_t ascending[] = {5, 1, 3, 4, 2};
	static const uint32_t ascending_depths[] = {0, 0, 1, 2, 1};
	static const uint64_t descending[] = {1, 2, 3, 4, 5};
	static const uint32_t descending_depths[] = {0, 1, 1, 2, 0};
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	table.tree = true;
	sm_table_begin(&table, t->alloc);
	add_child_row(&table, 1, "init", 1, 0, 1);
	add_child_row(&table, 2, "zsh", 2, 1, 2);
	add_child_row(&table, 3, "bash", 3, 1, 3);
	add_child_row(&table, 4, "vim", 4, 3, 4);
	add_child_row(&table, 5, "aardvark", 5, 0, 5);
	sm_table_sort(&table, dd_string_make(NULL, 0), SM_PROCESS_NAME, true);
	(void)tree_shows(t, &table, ascending, ascending_depths, 5);
	sm_table_sort(&table, dd_string_make(NULL, 0), SM_PROCESS_NAME, false);
	(void)tree_shows(t, &table, descending, descending_depths, 5);
	sm_table_free(&table);
}

/* A match shows with every row above it, which the filter does not match. */
static void test_tree_filter_shows_ancestors(dd_test* t)
{
	static const uint64_t vim[] = {1, 3, 4};
	static const uint32_t vim_depths[] = {0, 1, 2};
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = SM_PROCESS_NAME;
	table.sort_ascending = true;
	table.tree = true;
	sm_table_begin(&table, t->alloc);
	add_child_row(&table, 1, "init", 1, 0, 1);
	add_child_row(&table, 2, "zsh", 2, 1, 2);
	add_child_row(&table, 3, "bash", 3, 1, 3);
	add_child_row(&table, 4, "vim", 4, 3, 4);
	sm_table_finish(&table, text("vim"));
	(void)tree_shows(t, &table, vim, vim_depths, 3);
	DD_EXPECT(t, sm_table_select(&table, 3));
	sm_table_finish(&table, text("zsh"));
	DD_EXPECT_EQ_U64(t, 2, sm_table_shown_count(&table));
	DD_EXPECT_EQ_U64(t, 0, table.selected);
	sm_table_free(&table);
}

/* A parent started after its child is another process given a dead parent's PID; links that loop are cut, so every
   row shows once. */
static void test_tree_reused_pid_and_loops(dd_test* t)
{
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	table.tree = true;
	sm_table_begin(&table, t->alloc);
	add_child_row(&table, 1, "orphan", 10, 20, 100);
	add_child_row(&table, 2, "younger", 20, 0, 200);
	add_child_row(&table, 3, "self", 30, 30, 0);
	add_child_row(&table, 4, "left", 40, 41, 0);
	add_child_row(&table, 5, "right", 41, 40, 0);
	sm_table_finish(&table, dd_string_make(NULL, 0));
	if (DD_EXPECT_EQ_U64(t, 5, sm_table_shown_count(&table)))
	{
		uint32_t seen = 0;
		uint32_t deep = 0;
		for (size_t i = 0; i < 5; ++i)
		{
			const sm_row* row = sm_table_shown_row(&table, i);
			seen |= 1u << row->id;
			deep += row->depth;
			if (row->id <= 3)
			{
				DD_EXPECT_EQ_U64(t, 0, row->depth);
			}
		}
		DD_EXPECT_EQ_U64(t, 0x3Eu, seen);
		DD_EXPECT_EQ_U64(t, 1, deep); /* one of the loop's two rows under the other */
	}
	sm_table_free(&table);
}

/* A chain deeper than a byte can count keeps each row one level below its parent, so the deepest rows still nest. */
static void test_tree_deep_chain(dd_test* t)
{
	enum
	{
		CHAIN = 300
	};
	sm_table table;
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	table.tree = true;
	sm_table_begin(&table, t->alloc);
	for (uint32_t i = 0; i < CHAIN; ++i)
	{
		add_child_row(&table, i + 1, "link", i + 1, i, i + 1);
	}
	sm_table_finish(&table, dd_string_make(NULL, 0));
	if (DD_EXPECT_EQ_U64(t, CHAIN, sm_table_shown_count(&table)))
	{
		for (uint32_t i = 0; i < CHAIN; ++i)
		{
			const sm_row* row = sm_table_shown_row(&table, i);
			if (!DD_EXPECT_EQ_U64(t, i + 1, row->id) || !DD_EXPECT_EQ_U64(t, i, row->depth))
			{
				break;
			}
		}
	}
	sm_table_free(&table);
}

/* The open rows are remembered by identity, against the default, and forgotten when their rows go. */
static void test_tree_expansion_set(dd_test* t)
{
	sm_expansion set;
	sm_table table;
	dd_arena scratch;
	uint64_t id;
	memset(&set, 0, sizeof set);
	DD_EXPECT(t, !sm_expansion_is_open(&set, 7));
	DD_EXPECT(t, sm_expansion_set(&set, t->alloc, 7, true));
	DD_EXPECT(t, sm_expansion_set(&set, t->alloc, 7, true));
	DD_EXPECT(t, sm_expansion_is_open(&set, 7));
	DD_EXPECT_EQ_U64(t, 1, set.count);
	for (id = 100; id > 60; --id)
	{
		DD_EXPECT(t, sm_expansion_set(&set, t->alloc, id, true));
	}
	DD_EXPECT_EQ_U64(t, 41, set.count);
	for (size_t i = 1; i < set.count; ++i)
	{
		DD_EXPECT(t, set.ids[i - 1] < set.ids[i]);
	}
	DD_EXPECT(t, sm_expansion_set(&set, t->alloc, 7, false));
	DD_EXPECT(t, !sm_expansion_is_open(&set, 7));
	DD_EXPECT_EQ_U64(t, 40, set.count);

	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	sm_table_begin(&table, t->alloc);
	add_sample_row(&table, 70, "kept", 0, 70);
	add_sample_row(&table, 80, "kept too", 0, 80);
	add_sample_row(&table, 500, "never opened", 0, 500);
	dd_arena_init_growable(&scratch, t->alloc, 0);
	sm_expansion_keep(&set, &table, &scratch);
	DD_EXPECT_EQ_U64(t, 2, set.count);
	DD_EXPECT(t, sm_expansion_is_open(&set, 70) && sm_expansion_is_open(&set, 80));
	DD_EXPECT(t, !sm_expansion_is_open(&set, 90) && !sm_expansion_is_open(&set, 500));
	dd_arena_free(&scratch);
	sm_table_free(&table);
	sm_expansion_free(&set, t->alloc);

	/* Open by default, the set lists the closed rows. */
	set.open_by_default = true;
	DD_EXPECT(t, sm_expansion_is_open(&set, 7));
	DD_EXPECT(t, sm_expansion_set(&set, t->alloc, 7, false));
	DD_EXPECT(t, !sm_expansion_is_open(&set, 7));
	DD_EXPECT_EQ_U64(t, 1, set.count);
	DD_EXPECT(t, sm_expansion_set(&set, t->alloc, 7, true));
	DD_EXPECT_EQ_U64(t, 0, set.count);
	sm_expansion_free(&set, t->alloc);
}

static dd_status group_connections(dd_test* t, const dd_allocator* alloc, void* ctx)
{
	(void)ctx;
	sm_table table = {.tree = true, .sort_column = -1};
	sm_table_begin(&table, alloc);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, alloc, 0);
	for (uint32_t i = 0; i < 16; ++i)
	{
		sm_row* row = sm_table_add(&table, SM_KIND_CONNECTION);
		if (row == NULL)
		{
			sm_table_free(&table);
			return DD_NO_MEMORY;
		}
		row->id = 7;
		row->data.connection.pid = i % 2;
		row->data.connection.process_name = text("same.exe");
	}
	const bool grouped = sm_group_connections(&table, &scratch);
	if (grouped)
	{
		DD_EXPECT_EQ_U64(t, 18, table.rows.count);
		const sm_row* rows = (const sm_row*)table.rows.items;
		for (size_t i = 0; i < table.rows.count; ++i)
		{
			DD_EXPECT(t, sm_table_find(&table, rows[i].id) == &rows[i]);
		}
	}
	dd_arena_free(&scratch);
	sm_table_free(&table);
	return grouped ? DD_OK : DD_NO_MEMORY;
}

static void test_network_groups(dd_test* t)
{
	dd_test_refuse_each(t, group_connections, NULL);
}

static void test_identity_hashes_whole_text(dd_test* t)
{
	/* Keys that differ only past a buffer's length still differ, and pieces of a key hash as one text. */
	char left[600];
	char right[600];
	memset(left, 'x', sizeof left - 1);
	left[sizeof left - 1] = '\0';
	memcpy(right, left, sizeof left);
	right[590] = 'y';
	DD_EXPECT(t, sm_identity(text(left)) != sm_identity(text(right)));
	DD_EXPECT_EQ_U64(t, sm_identity(text("abc")),
	                 sm_identity_end(sm_identity_add(sm_identity_add(sm_identity_begin(), text("ab")), text("c"))));
}

static void test_currency_latest_request(dd_test* t)
{
	sm_currency currency;
	uint64_t number = 0;
	uint64_t key;
	memset(&currency, 0, sizeof currency);
	DD_EXPECT(t, sm_currency_next(&currency, 5, &number) && number == 1);
	DD_EXPECT(t, sm_currency_next(&currency, 5, &number) && number == 2);
	DD_EXPECT(t, !sm_currency_is_latest(&currency, 5, 1));
	DD_EXPECT(t, sm_currency_is_latest(&currency, 5, 2));
	DD_EXPECT(t, sm_currency_next(&currency, 6, &number) && number == 1);
	DD_EXPECT(t, sm_currency_is_latest(&currency, 6, 1));
	for (key = 7; key < UINT64_C(7) + SM_CURRENCY_KEYS - 2; ++key)
	{
		DD_EXPECT(t, sm_currency_next(&currency, key, &number));
	}
	DD_EXPECT(t, !sm_currency_next(&currency, 99, &number));
	DD_EXPECT(t, sm_currency_next(&currency, 5, &number) && number == 3);
}

/* A table of rows listed and sorted as a refresh lists one: whole, or failed with no row in view. */
static dd_status list_rows(dd_test* t, const dd_allocator* alloc, void* ctx)
{
	const size_t rows = 40;
	sm_table table = {.sort_column = -1};
	size_t i;
	bool whole;
	(void)ctx;
	sm_table_begin(&table, alloc);
	for (i = 0; i < rows; ++i)
	{
		add_sample_row(&table, i + 1, "app.exe", (uint64_t)(i + 1) * 1024, (uint32_t)(i + 1));
	}
	sm_table_finish(&table, dd_string_make(NULL, 0));
	whole = !table.failed && table.rows.count == rows && sm_table_shown_count(&table) == rows;
	if (!whole)
	{
		DD_EXPECT(t, table.failed && sm_table_shown_count(&table) == 0);
	}
	sm_table_free(&table);
	return whole ? DD_OK : DD_NO_MEMORY;
}

static void test_table_refusal_fails_whole(dd_test* t)
{
	dd_test_refuse_each(t, list_rows, NULL);
}

/* The tree under a process is root first, whatever is filtered out, and takes no process that only reuses a PID. */
static void test_process_tree(dd_test* t)
{
	sm_table table;
	uint32_t found[8];
	memset(&table, 0, sizeof table);
	table.sort_column = -1;
	table.tree = true;
	sm_table_begin(&table, t->alloc);
	add_child_row(&table, 4, "vim", 4, 3, 40);
	add_child_row(&table, 1, "init", 1, 0, 10);
	add_child_row(&table, 3, "bash", 3, 1, 30);
	add_child_row(&table, 5, "other", 5, 0, 50);
	add_child_row(&table, 6, "older", 6, 3, 20);
	sm_table_finish(&table, text("other"));
	if (DD_EXPECT_EQ_U64(t, 3, sm_process_tree(&table, 1, found, 8)))
	{
		DD_EXPECT_EQ_U64(t, 1, found[0]);
		DD_EXPECT_EQ_U64(t, 0, found[1]);
		DD_EXPECT_EQ_U64(t, 2, found[2]);
	}
	DD_EXPECT_EQ_U64(t, 3, sm_process_tree(&table, 1, found, 1));
	DD_EXPECT_EQ_U64(t, 1, sm_process_tree(&table, 4, found, 8));
	DD_EXPECT_EQ_U64(t, 0, sm_process_tree(&table, 9, found, 8));
	sm_table_free(&table);
}

static void test_connection_listens(dd_test* t)
{
	static const struct
	{
		const char* protocol;
		const char* remote;
		const char* state;
		bool listens;
	} cases[] = {
		{"TCP", "0.0.0.0:0", "LISTENING", true},
		{"TCP", "", "Listen", true},
		{"TCP", "10.0.0.1:443", "ESTABLISHED", false},
		{"UDP", "*:*", "", true},
		{"UDPv6", "", "", true},
		{"UDP", "0.0.0.0:0", "", true},
		{"UDP", "10.0.0.1:53", "", false},
	};
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i)
	{
		sm_connection c;
		memset(&c, 0, sizeof c);
		c.protocol = text(cases[i].protocol);
		c.remote_address = text(cases[i].remote);
		c.state = text(cases[i].state);
		DD_EXPECT(t, sm_connection_listens(&c) == cases[i].listens);
	}
}

static void test_search_url(dd_test* t)
{
	char url[64];
	DD_EXPECT(t, sm_search_url(text("a b&c.exe"), url, sizeof url));
	DD_EXPECT_STR(t, "https://duckduckgo.com/?q=a%20b%26c.exe+process", text(url));
	DD_EXPECT(t, !sm_search_url(text(""), url, sizeof url));
	DD_EXPECT(t, !sm_search_url(text("a name far too long to fit in the space there is"), url, sizeof url));
}

static void test_leaders(dd_test* t)
{
	sm_leaders l = {0};
	sm_process p = {0};
	p.name = (dd_string)DD_STR("a");
	for (uint32_t i = 1; i <= 5; ++i)
	{
		static const double used[] = {0.0, 3.0, 9.0, 1.0, 5.0};
		p.pid = i;
		sm_leaders_add(&l, &p, used[i - 1]);
	}
	DD_EXPECT_EQ_U64(t, 3, l.count);
	DD_EXPECT_EQ_U64(t, 3, l.items[0].pid);
	DD_EXPECT_EQ_U64(t, 5, l.items[1].pid);
	DD_EXPECT_EQ_U64(t, 2, l.items[2].pid);
	/* 38 letters and a character of two bytes: it is left out whole. */
	p.name = (dd_string)DD_STR("abcdefghijklmnopqrstuvwxyzabcdefghijkl\xC3\xA9");
	sm_leaders_add(&l, &p, 100.0);
	DD_EXPECT_EQ_U64(t, 38, strlen(l.items[0].name));
	DD_EXPECT_EQ_U64(t, 3, l.items[1].pid);
}

static void test_history_keeps_peaks(dd_test* t)
{
	static sm_history minute;
	static sm_history hour;
	memset(&minute, 0, sizeof minute);
	memset(&hour, 0, sizeof hour);
	DD_EXPECT(t, sm_history_last(&hour) == NULL && sm_history_find(&hour, 1) == NULL);
	for (uint64_t i = 1; i <= 90; ++i)
	{
		sm_reading r = {0};
		r.value = i == 40 ? 95.0 : 10.0;
		r.time = (int64_t)i;
		sm_history_add(&minute, SM_RANGE_MINUTE, i * UINT64_C(1000000000), i, &r);
		sm_history_add(&hour, SM_RANGE_HOUR, i * UINT64_C(1000000000), i, &r);
	}
	DD_EXPECT_EQ_U64(t, 60, minute.count);
	DD_EXPECT_EQ_U64(t, 31, minute.points[minute.first].key);
	DD_EXPECT_EQ_U64(t, 90, sm_history_last(&minute)->key);
	DD_EXPECT(t, sm_history_find(&minute, 30) == NULL && sm_history_find(&minute, 31) != NULL);
	/* Steps of 30 seconds: 1-29, 30-59, 60-89 and 90. */
	DD_EXPECT_EQ_U64(t, 4, hour.count);
	if (DD_EXPECT(t, sm_history_find(&hour, 30) != NULL))
	{
		DD_EXPECT_NEAR(t, 95.0, sm_history_find(&hour, 30)->reading.value, 0.0);
		DD_EXPECT_EQ_I64(t, 40, sm_history_find(&hour, 30)->reading.time);
	}
}

/* An alert waits for its hold, comes once, and comes again only after the reading has fallen well clear. */
static void test_alert_step(dd_test* t)
{
	sm_alert a = {0};
	DD_EXPECT(t, !sm_alert_step(&a, 84.0, true, 85.0, 80.0, 30, 0));
	DD_EXPECT(t, !sm_alert_step(&a, 85.0, true, 85.0, 80.0, 30, 100));
	DD_EXPECT(t, !sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 129));
	/* A dip below the level starts the wait again. */
	DD_EXPECT(t, !sm_alert_step(&a, 84.0, true, 85.0, 80.0, 30, 130));
	DD_EXPECT(t, !sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 140));
	DD_EXPECT(t, sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 170));
	DD_EXPECT(t, !sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 300));
	DD_EXPECT(t, !sm_alert_step(&a, 82.0, true, 85.0, 80.0, 30, 310));
	DD_EXPECT(t, !sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 320));
	DD_EXPECT(t, !sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 400));
	DD_EXPECT(t, !sm_alert_step(&a, 80.0, true, 85.0, 80.0, 30, 410));
	DD_EXPECT(t, !sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 420));
	DD_EXPECT(t, sm_alert_step(&a, 90.0, true, 85.0, 80.0, 30, 450));
	/* A reading lost is not a reading fallen, but nothing is known to be still true of it. */
	DD_EXPECT(t, !sm_alert_step(&a, 90.0, false, 85.0, 80.0, 30, 460));
	DD_EXPECT(t, !a.raised && !a.waiting);
	DD_EXPECT(t, sm_alert_step(&a, 90.0, true, 85.0, 80.0, 0, 470));
}

static void expect_csv(dd_test* t, const char* expected, const char* field)
{
	uint8_t out[64];
	const size_t len = sm_csv_field(text(field), out, sizeof out);
	DD_EXPECT_STR(t, expected, dd_string_make(out, len));
	DD_EXPECT_EQ_U64(t, len, sm_csv_field(text(field), NULL, 0));
}

static void test_csv_field(dd_test* t)
{
	uint8_t small[2] = {7, 7};
	expect_csv(t, "", "");
	expect_csv(t, "plain text", "plain text");
	expect_csv(t, "\"a,b\"", "a,b");
	expect_csv(t, "\"say \"\"hi\"\"\"", "say \"hi\"");
	expect_csv(t, "\"two\nlines\"", "two\nlines");
	expect_csv(t, "-", "-");
	expect_csv(t, "'=1+1", "=1+1");
	expect_csv(t, "\"'@SUM(1,2)\"", "@SUM(1,2)");
	DD_EXPECT_EQ_U64(t, 3, sm_csv_field(text("abc"), small, sizeof small));
	DD_EXPECT(t, small[0] == 7 && small[1] == 7);
}

static const dd_test_case model_cases[] = {
	{"alert_step", test_alert_step},
	{"csv_field", test_csv_field},
	{"leaders", test_leaders},
	{"history_keeps_peaks", test_history_keeps_peaks},
	{"process_tree", test_process_tree},
	{"connection_listens", test_connection_listens},
	{"search_url", test_search_url},
	{"network_groups", test_network_groups},
	{"table_refusal_fails_whole", test_table_refusal_fails_whole},
	{"sort_magnitude", test_sort_magnitude},
	{"sort_case_folded", test_sort_case_folded},
	{"sort_special_and_overflow", test_sort_special_and_overflow},
	{"sort_strict_weak_ordering", test_sort_strict_weak_ordering},
	{"sort_table_ascending_descending", test_sort_table_ascending_descending},
	{"sort_table_keeps_selection", test_sort_table_keeps_selection},
	{"sort_table_stability_and_unsorted", test_sort_table_stability_and_unsorted},
	{"sort_number_prefix", test_sort_number_prefix},
	{"sort_units", test_sort_units},
	{"counter_wrap_and_rate", test_counter_wrap_and_rate},
	{"process_rates", test_process_rates},
	{"process_rate_sort", test_process_rate_sort},
	{"process_fast_refresh", test_process_fast_refresh},
	{"process_memory_sort", test_process_memory_sort},
	{"filter_matches_any_cell", test_filter_matches_any_cell},
	{"filter_case_insensitive", test_filter_case_insensitive},
	{"filter_clears_hidden_selection", test_filter_clears_hidden_selection},
	{"filter_keeps_visible_selection", test_filter_keeps_visible_selection},
	{"filter_empty_result", test_filter_empty_result},
	{"filter_utf8_truncation", test_filter_utf8_truncation},
	{"select_and_find", test_select_and_find},
	{"navigate_steps", test_navigate_steps},
	{"navigate_edges_and_empty", test_navigate_edges_and_empty},
	{"plain_row_without_payload", test_plain_row_without_payload},
	{"format_bytes_and_rate", test_format_bytes_and_rate},
	{"format_numbers", test_format_numbers},
	{"identity_and_list_push", test_identity_and_list_push},
	{"identity_hashes_whole_text", test_identity_hashes_whole_text},
	{"currency_latest_request", test_currency_latest_request},
	{"tree_depth_first_sorted", test_tree_depth_first_sorted},
	{"tree_filter_shows_ancestors", test_tree_filter_shows_ancestors},
	{"tree_reused_pid_and_loops", test_tree_reused_pid_and_loops},
	{"tree_deep_chain", test_tree_deep_chain},
	{"tree_expansion_set", test_tree_expansion_set},
};

const dd_test_suite sm_model_suite = {"model", model_cases, sizeof model_cases / sizeof model_cases[0]};
