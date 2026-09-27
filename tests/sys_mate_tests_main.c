/* SysMate by Zac Walker
 *
 * The suites of SysMate, run headless: sys_mate_tests [--data tests] [suite.case patterns]. */

#include "sm_test.h"

int main(int argc, char** argv)
{
	static const dd_test_suite* const suites[] = {
		&sm_model_suite, &sm_monitoring_suite, &sm_lighting_suite, &sm_cleanup_suite, &sm_ui_suite,
	};
	return dd_test_main(argc, argv, suites, sizeof suites / sizeof suites[0]);
}

/* The crash handlers, which need the system's headers. */
#define DD_TEST_MAIN 1
#include "dd_test.h"
