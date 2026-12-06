#include "libdesktop/ui/compose.h"
#include "libdesktop/ui/test_support.h"

#include <cstdio>
#include <memory>

namespace
{
	int failures = 0;
	int checks = 0;

	void check(const bool condition, const char* description)
	{
		++checks;
		if (!condition)
		{
			++failures;
			std::printf("FAIL: %s\n", description);
		}
	}
}

int main()
{
	// The filter in a window of its own, which finds it as a frame finds its controls and gives it the keys.
	auto edit = ui::text_input({});
	ui::test::fake_window window(*edit, {320, 30});
	edit->focus();
	window.take_keyboard_focus();

	window.type("a");
	window.type("\xC3\xA9");
	window.type("\xE7\x8C\xAB");
	check(edit->text() == "a\xC3\xA9\xE7\x8C\xAB", "UTF-8 char input is preserved");

	window.key(platform::key::left, {false, true, false});
	check(window.key(platform::key::backspace, {}), "selection backspace is handled");
	check(edit->text() == "a\xC3\xA9", "selection deletion keeps UTF-8 valid");

	window.key(platform::key::a, {true, false, false});
	window.key(platform::key::c, {true, false, false});
	const auto clipboard = platform::clipboard_text();
	edit->text({});
	window.key(platform::key::v, {true, false, false});
	check(!clipboard || edit->text() == "a\xC3\xA9", "clipboard paste preserves UTF-8");

	std::printf("filter_input: %d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
