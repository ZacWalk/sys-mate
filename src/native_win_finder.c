/* SysMate's window finder, as Spy++'s: the window under the pointer while the finder is dragged, and a frame round it
   on screen. Everything here runs on the application's one thread, between the press on the finder and its release; the
   frame is four bars of its own, which the pointer passes through and which are gone when the drag ends. */

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "native.h"

#include <windows.h>
#include <dwmapi.h>
#include <shellscalingapi.h>

#include <string.h>

enum
{
	FINDER_DEPTH = 64,      /* how deep the walk through children goes */
	FINDER_SIBLINGS = 4096, /* how many children of one window it looks at */
	FINDER_BAR_DIPS = 3,    /* the frame's thickness */
	FINDER_TITLE = 512,     /* characters of a title, as the Windows tab reads them */
	FINDER_CLASS = 256      /* characters of a class name: the system's limit */
};

static const wchar_t finder_class[] = L"SysMateFinderFrame";

/* The frame: its four bars, made at the first window found and destroyed when the drag ends, the window it is round and
   where. failed: the bars could not be made, and the finder works without them. */
static struct
{
	HWND bars[4];
	HWND framed;
	RECT rect;
	bool failed;
} finder;

/* The pointer passes through the bars to the window under them. */
static LRESULT CALLBACK bar_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_NCHITTEST)
	{
		return HTTRANSPARENT;
	}
	return DefWindowProcW(hwnd, message, wparam, lparam);
}

static bool make_bars(void)
{
	if (finder.bars[0] != NULL)
	{
		return true;
	}
	if (finder.failed)
	{
		return false;
	}
	HINSTANCE instance = GetModuleHandleW(NULL);
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.lpfnWndProc = bar_proc;
	wc.hInstance = instance;
	wc.hbrBackground = (HBRUSH)(UINT_PTR)(COLOR_HIGHLIGHT + 1);
	wc.lpszClassName = finder_class;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
	{
		finder.failed = true;
		return false;
	}
	for (size_t i = 0; i < 4; ++i)
	{
		HWND bar = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
		                               WS_EX_NOACTIVATE,
		                           finder_class, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, instance, NULL);
		if (bar == NULL)
		{
			for (size_t j = 0; j < i; ++j)
			{
				DestroyWindow(finder.bars[j]);
				finder.bars[j] = NULL;
			}
			finder.failed = true;
			return false;
		}
		SetLayeredWindowAttributes(bar, 0, 255, LWA_ALPHA);
		finder.bars[i] = bar;
	}
	return true;
}

static void hide_frame(void)
{
	if (finder.framed == NULL)
	{
		return;
	}
	finder.framed = NULL;
	for (size_t i = 0; i < 4; ++i)
	{
		if (finder.bars[i] != NULL)
		{
			SetWindowPos(finder.bars[i], NULL, 0, 0, 0, 0,
			             SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
		}
	}
}

static int32_t clamp_size(LONG size)
{
	return size > 0 ? (int32_t)size : 0;
}

/* The bars inside the window's bounds, as thick as the frame's dips on the monitor it is on. */
static void show_frame(HWND framed, const RECT* r)
{
	if (finder.framed == framed && EqualRect(&finder.rect, r))
	{
		return;
	}
	if (!make_bars())
	{
		return;
	}
	UINT dpi_x = 96;
	UINT dpi_y = 96;
	if (FAILED(GetDpiForMonitor(MonitorFromRect(r, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)) ||
	    dpi_x == 0)
	{
		dpi_x = 96;
	}
	const LONG thick = MulDiv(FINDER_BAR_DIPS, (int)dpi_x, 96);
	const RECT place[4] = {
		{r->left, r->top, r->right, r->top + thick},
		{r->left, r->bottom - thick, r->right, r->bottom},
		{r->left, r->top + thick, r->left + thick, r->bottom - thick},
		{r->right - thick, r->top + thick, r->right, r->bottom - thick},
	};
	int width[4];
	int height[4];
	UINT flags[4];
	for (size_t i = 0; i < 4; ++i)
	{
		width[i] = clamp_size(place[i].right - place[i].left);
		height[i] = clamp_size(place[i].bottom - place[i].top);
		flags[i] = (UINT)(SWP_NOACTIVATE | SWP_NOOWNERZORDER |
		                  (width[i] > 0 && height[i] > 0 ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	}
	/* A deferral that fails drops the moves deferred before it, so then every bar is placed alone. */
	HDWP defer = BeginDeferWindowPos(4);
	for (size_t i = 0; i < 4 && defer != NULL; ++i)
	{
		defer = DeferWindowPos(defer, finder.bars[i], HWND_TOPMOST, place[i].left, place[i].top, width[i], height[i],
		                       flags[i]);
	}
	if (defer == NULL || !EndDeferWindowPos(defer))
	{
		for (size_t i = 0; i < 4; ++i)
		{
			SetWindowPos(finder.bars[i], HWND_TOPMOST, place[i].left, place[i].top, width[i], height[i], flags[i]);
		}
	}
	finder.framed = framed;
	finder.rect = *r;
}

static bool contains(const RECT* r, POINT pt)
{
	return pt.x >= r->left && pt.x < r->right && pt.y >= r->top && pt.y < r->bottom;
}

/* The smallest visible child of parent under the point, inside parent's client area: a control in a group box, which
   the group box covers, as WindowFromPoint misses. NULL for none. */
static HWND smallest_child_at(HWND parent, POINT pt)
{
	RECT client;
	if (!GetClientRect(parent, &client))
	{
		return NULL;
	}
	MapWindowPoints(parent, HWND_DESKTOP, (POINT*)&client, 2);
	if (!contains(&client, pt))
	{
		return NULL;
	}
	HWND best = NULL;
	uint64_t best_area = UINT64_MAX;
	HWND child = GetWindow(parent, GW_CHILD);
	for (size_t n = 0; child != NULL && n < (size_t)FINDER_SIBLINGS; ++n, child = GetWindow(child, GW_HWNDNEXT))
	{
		RECT r;
		if (!IsWindowVisible(child) || !GetWindowRect(child, &r) || !contains(&r, pt))
		{
			continue;
		}
		const uint64_t area = (uint64_t)(r.right - r.left) * (uint64_t)(r.bottom - r.top);
		if (area < best_area)
		{
			best = child;
			best_area = area;
		}
	}
	return best;
}

/* The deepest window under the point, disabled controls too. WindowFromPoint sends no message to another thread's
   window, and nothing below does either. */
static HWND window_at(POINT pt)
{
	HWND h = WindowFromPoint(pt);
	if (h == NULL)
	{
		return NULL;
	}
	if ((GetWindowLongW(h, GWL_STYLE) & WS_CHILD) != 0)
	{
		HWND parent = GetAncestor(h, GA_PARENT);
		HWND better = parent != NULL && parent != GetDesktopWindow() ? smallest_child_at(parent, pt) : NULL;
		if (better != NULL)
		{
			h = better;
		}
	}
	for (size_t depth = 0; depth < (size_t)FINDER_DEPTH; ++depth)
	{
		HWND child = smallest_child_at(h, pt);
		if (child == NULL)
		{
			break;
		}
		h = child;
	}
	return h;
}

/* Where the window is drawn: a top-level window without the invisible borders DWM adds round it. */
static void visible_bounds(HWND h, RECT* out)
{
	memset(out, 0, sizeof *out);
	if (GetAncestor(h, GA_PARENT) == GetDesktopWindow() &&
	    SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, out, sizeof *out)))
	{
		return;
	}
	(void)GetWindowRect(h, out);
}

/* UTF-8 of wide text into text from at, cut at a character's boundary where it does not fit. */
static dd_string append_utf8(dd_slice_u8 text, size_t* at, const wchar_t* wide, int count)
{
	char utf8[FINDER_TITLE * 3];
	const int bytes = count > 0 ? WideCharToMultiByte(CP_UTF8, 0, wide, count, utf8, (int)sizeof utf8, NULL, NULL) : 0;
	size_t len = bytes > 0 ? (size_t)bytes : 0;
	const size_t room = text.len > *at ? text.len - *at : 0;
	if (len > room)
	{
		len = room;
		while (len > 0 && ((uint8_t)utf8[len] & 0xC0) == 0x80)
		{
			--len;
		}
	}
	if (len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	uint8_t* p = text.p + *at;
	memcpy(p, utf8, len);
	*at += len;
	return dd_string_make(p, len);
}

bool sm_can_find_windows(void)
{
	return true;
}

uint64_t sm_finder_track(sm_window* out, dd_slice_u8 text)
{
	memset(out, 0, sizeof *out);
	POINT pt;
	if (!GetCursorPos(&pt))
	{
		hide_frame();
		return 0;
	}
	HWND h = window_at(pt);
	DWORD pid = 0;
	const DWORD tid = h != NULL ? GetWindowThreadProcessId(h, &pid) : 0;
	if (h == NULL || tid == 0 || pid == GetCurrentProcessId())
	{
		hide_frame();
		return 0;
	}

	RECT shown;
	visible_bounds(h, &shown);
	show_frame(h, &shown);

	out->window_id = (uint64_t)(uintptr_t)h;
	out->pid = pid;
	out->tid = tid;
	RECT bounds;
	memset(&bounds, 0, sizeof bounds);
	(void)GetWindowRect(h, &bounds);
	out->bounds.left = bounds.left;
	out->bounds.top = bounds.top;
	out->bounds.right = bounds.right;
	out->bounds.bottom = bounds.bottom;
	out->style = (uint32_t)GetWindowLongW(h, GWL_STYLE);
	out->extended_style = (uint32_t)GetWindowLongW(h, GWL_EXSTYLE);
	if (GetAncestor(h, GA_PARENT) == GetDesktopWindow())
	{
		out->owner_id = (uint64_t)(uintptr_t)GetWindow(h, GW_OWNER);
	}
	else
	{
		out->parent_id = (uint64_t)(uintptr_t)GetAncestor(h, GA_PARENT);
	}

	size_t at = 0;
	wchar_t wide[FINDER_TITLE];
	int count = GetClassNameW(h, wide, FINDER_CLASS);
	out->class_name = append_utf8(text, &at, wide, count);
	count = GetWindowTextW(h, wide, FINDER_TITLE);
	out->title = append_utf8(text, &at, wide, count);
	return out->window_id;
}

void sm_finder_stop(void)
{
	finder.framed = NULL;
	for (size_t i = 0; i < 4; ++i)
	{
		if (finder.bars[i] != NULL)
		{
			DestroyWindow(finder.bars[i]);
			finder.bars[i] = NULL;
		}
	}
	finder.failed = false;
}
