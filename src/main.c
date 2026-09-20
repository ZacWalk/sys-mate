/* SysMate by Zac Walker
 *
 * The entry point: sys's heap allocator, the command line turned into UTF-8 views for platform and the agent, and the
 * platform's run loop. */

#include "app.h"

#include "libdesktop/sys/heap.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static uint8_t fold_ascii(uint8_t c)
{
	return c >= 'A' && c <= 'Z' ? (uint8_t)(c - 'A' + 'a') : c;
}

static bool switch_named(dd_string part, const char* name)
{
	const size_t n = strlen(name);
	size_t dashes = 0;
	size_t i;
	if (part.len > 1 && part.p[0] == '/')
	{
		dashes = 1;
	}
	else
	{
		while (dashes < part.len && dashes < 2 && part.p[dashes] == '-')
		{
			dashes += 1;
		}
	}
	if (dashes == 0 || part.len - dashes != n)
	{
		return false;
	}
	for (i = 0; i < n; ++i)
	{
		if (fold_ascii(part.p[dashes + i]) != fold_ascii((uint8_t)name[i]))
		{
			return false;
		}
	}
	return true;
}

int main(int argc, char** argv)
{
	dd_string parts[128];
	size_t count = 0;
	bool headless = false;
	bool unseen;
	ui_agent_command_line line;
	ui_agent_options options;
	dd_view_string args;
	const dd_allocator* alloc;
	pf_config config;
	pf_app callbacks;
	int i;

	for (i = 0; i < argc && count < sizeof parts / sizeof parts[0]; ++i)
	{
		const dd_string part = dd_string_cstr(argv[i]);
		parts[count++] = part;
		if (i > 0 && (switch_named(part, "test") || switch_named(part, "fixtures")))
		{
			headless = true;
		}
	}
	args = dd_view_string_make(parts, count);
	ui_agent_command_line_parse(args, &line);
	ui_agent_command_line_options(&line, &options);
	unseen = headless ||
	         (ui_agent_command_line_wanted(&line) && options.presence != (uint32_t)UI_AGENT_PRESENCE_VISIBLE);

	alloc = sys_heap_allocator();
	config = sm_config(alloc, args, unseen);
	callbacks = sm_callbacks();
	return pf_run(&config, &callbacks);
}
