#include <string_view>
#include <cstdio>

int main()
{
	constexpr std::string_view name = "sys-mate";
	std::puts("sys-mate: build-only smoke; behavioural counts come from model and offscreen suites");
	return name.empty() ? 1 : 0;
}
