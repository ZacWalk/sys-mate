/* SysMate's Windows USB HID lighting backend: EVision V1 keyboards (e.g., SPC Gear GK530 Tournament,
   VID 0x0C45 PID 0x8508, UsagePage 0xFF1C Usage 0x0092), Xenta 1D57 wireless mice (e.g., Rapture Cobra Wireless,
   VID 0x1D57 PID 0xFA61, UsagePage 0x000B), and Gigabyte RGB Fusion motherboard controllers. Never opens Sonix ISP
   bootloader interfaces (MI_00). Zero C runtime allocations: fixed stack buffers and caller arenas only. */

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "native_internal.h"

#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum
{
	SM_VID_SONIX = 0x0C45,
	SM_VID_EVISION = 0x320F,
	SM_PID_GK530 = 0x8508,
	SM_EVISION_USAGE_PAGE = 0xFF1C,
	SM_EVISION_USAGE = 0x0092,

	SM_VID_XENTA = 0x1D57,
	SM_PID_XENTA_FA61 = 0xFA61,
	SM_PID_XENTA_FA60 = 0xFA60,
	SM_XENTA_CMD_USAGE_PAGE = 0x000B,

	SM_VID_ITE = 0x048D,
	SM_PID_ITE_5702 = 0x5702,
	SM_PID_ITE_8297 = 0x8297,
	SM_RGB_FUSION_USAGE_PAGE = 0xFF89,
	SM_RGB_FUSION_USAGE = 0x00CC,

	SM_HID_PATH_CHARS = 512,
	SM_HID_DETAIL_BYTES = 2048,
	SM_HID_FEATURE_MAX = 512
};

typedef struct sm_rgb_fusion_applied
{
	uint64_t path_key;
	sm_lighting_state state;
} sm_rgb_fusion_applied;

/* No color readback: remember a bounded number of successful requests in this process only. */
static sm_rgb_fusion_applied fusion_applied[8];
static size_t fusion_replace;

static size_t wide_len(const wchar_t* text, const size_t capacity)
{
	size_t n = 0;
	while (n < capacity && text[n] != L'\0')
	{
		++n;
	}
	return n;
}

dd_string sm_win_lighting_text(dd_arena* arena, const wchar_t* text, const size_t count)
{
	int bytes;
	dd_slice_u8 out;
	if (count == 0 || count > INT32_MAX)
	{
		return dd_string_make(NULL, 0);
	}
	bytes = WideCharToMultiByte(CP_UTF8, 0, text, (int)count, NULL, 0, NULL, NULL);
	if (bytes <= 0)
	{
		return dd_string_make(NULL, 0);
	}
	out = dd_arena_bytes(arena, (size_t)bytes);
	if (out.p == NULL)
	{
		return dd_string_make(NULL, 0);
	}
	(void)WideCharToMultiByte(CP_UTF8, 0, text, (int)count, (LPSTR)out.p, bytes, NULL, NULL);
	return dd_string_make(out.p, out.len);
}

static bool utf8_to_wide_buf(const dd_string text, wchar_t* out, const size_t capacity)
{
	int written;
	if (text.len == 0 || text.len > INT32_MAX || capacity < 2)
	{
		return false;
	}
	written = MultiByteToWideChar(CP_UTF8, 0, (LPCCH)text.p, (int)text.len, out, (int)(capacity - 1));
	if (written <= 0 || (size_t)written >= capacity)
	{
		return false;
	}
	out[written] = L'\0';
	return true;
}

static dd_string query_product_string(dd_arena* arena, const HANDLE handle)
{
	wchar_t buffer[128];
	size_t n;
	memset(buffer, 0, sizeof buffer);
	if (!HidD_GetProductString(handle, buffer, (ULONG)sizeof buffer))
	{
		return dd_string_make(NULL, 0);
	}
	buffer[127] = L'\0';
	n = wide_len(buffer, 128);
	while (n > 0 && (buffer[n - 1] == L' ' || buffer[n - 1] == L'\0'))
	{
		--n;
	}
	return sm_win_lighting_text(arena, buffer, n);
}

static bool evision_exchange(const HANDLE handle, const uint8_t request[SM_EVISION_PACKET_SIZE],
                             uint8_t response[SM_EVISION_PACKET_SIZE], const char** error_out)
{
	const HANDLE write_event = CreateEventW(NULL, TRUE, FALSE, NULL);
	HANDLE read_event;
	OVERLAPPED ov_write;
	DWORD written = 0;
	BOOL ok;
	int attempt;

	if (write_event == NULL)
	{
		*error_out = "Could not create HID write event.";
		return false;
	}

	memset(&ov_write, 0, sizeof ov_write);
	ov_write.hEvent = write_event;
	ok = WriteFile(handle, request, SM_EVISION_PACKET_SIZE, &written, &ov_write);
	if (!ok)
	{
		if (GetLastError() != ERROR_IO_PENDING)
		{
			CloseHandle(write_event);
			*error_out = "Could not write to keyboard HID interface.";
			return false;
		}
		if (WaitForSingleObject(write_event, 500) != WAIT_OBJECT_0 ||
		    !GetOverlappedResult(handle, &ov_write, &written, FALSE))
		{
			/* The kernel owns ov_write until the cancelled write completes: wait for it before leaving the frame. */
			CancelIo(handle);
			(void)GetOverlappedResult(handle, &ov_write, &written, TRUE);
			CloseHandle(write_event);
			*error_out = "Timed out writing to keyboard HID interface.";
			return false;
		}
	}
	CloseHandle(write_event);

	read_event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (read_event == NULL)
	{
		*error_out = "Could not create HID read event.";
		return false;
	}

	for (attempt = 0; attempt < 4; ++attempt)
	{
		OVERLAPPED ov_read;
		DWORD read_bytes = 0;
		ResetEvent(read_event);
		memset(&ov_read, 0, sizeof ov_read);
		ov_read.hEvent = read_event;
		memset(response, 0, SM_EVISION_PACKET_SIZE);
		ok = ReadFile(handle, response, SM_EVISION_PACKET_SIZE, &read_bytes, &ov_read);
		if (!ok)
		{
			if (GetLastError() != ERROR_IO_PENDING)
			{
				CloseHandle(read_event);
				*error_out = "Could not read from keyboard HID interface.";
				return false;
			}
			if (WaitForSingleObject(read_event, 500) != WAIT_OBJECT_0 ||
			    !GetOverlappedResult(handle, &ov_read, &read_bytes, FALSE))
			{
				/* As for the write: ov_read and response are the kernel's until the cancelled read completes. */
				CancelIo(handle);
				(void)GetOverlappedResult(handle, &ov_read, &read_bytes, TRUE);
				CloseHandle(read_event);
				*error_out = "Timed out waiting for keyboard HID acknowledgement.";
				return false;
			}
		}
		if (read_bytes == SM_EVISION_PACKET_SIZE && response[0] == 0x04)
		{
			CloseHandle(read_event);
			return true;
		}
	}

	CloseHandle(read_event);
	*error_out = "Unexpected HID reply from EVision keyboard.";
	return false;
}

static bool read_evision_state(const wchar_t* path, sm_lighting_state* state_out)
{
	const HANDLE handle = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
	                                  OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
	uint8_t req[SM_EVISION_PACKET_SIZE];
	uint8_t reply[SM_EVISION_PACKET_SIZE];
	const char* ignored = NULL;
	bool ok;
	if (handle == INVALID_HANDLE_VALUE)
	{
		return false;
	}
	sm_evision_build_packet(0x05, 0, 8, NULL, 0, req);
	ok = evision_exchange(handle, req, reply, &ignored);
	CloseHandle(handle);
	if (!ok)
	{
		return false;
	}
	*state_out = sm_evision_decode_config(reply + 8, SM_EVISION_CONFIG_SIZE);
	return true;
}

static const char* apply_evision_device(sm_lighting_device* device, const sm_lighting_state* state)
{
	wchar_t wpath[SM_HID_PATH_CHARS];
	HANDLE handle;
	uint8_t pkt[SM_EVISION_PACKET_SIZE];
	uint8_t reply[SM_EVISION_PACKET_SIZE];
	uint8_t encoded[SM_EVISION_CONFIG_SIZE];
	const char* err = NULL;
	const char* ignored = NULL;

	if (!utf8_to_wide_buf(device->transport_path, wpath, SM_HID_PATH_CHARS))
	{
		return "Device transport path is invalid.";
	}
	handle = CreateFileW(wpath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
	                     FILE_FLAG_OVERLAPPED, NULL);
	if (handle == INVALID_HANDLE_VALUE)
	{
		return "Could not open keyboard HID interface.";
	}

	sm_evision_build_packet(0x01, 0, 0, NULL, 0, pkt);
	if (!evision_exchange(handle, pkt, reply, &err))
	{
		CloseHandle(handle);
		return err;
	}

	if (state->mode == SM_EVISION_MODE_CUSTOM && state->brightness > 0)
	{
		size_t c;
		for (c = 0; c < SM_EVISION_CUSTOM_CHUNKS; ++c)
		{
			sm_evision_build_custom_fill_packet(state->color, c, pkt);
			if (!evision_exchange(handle, pkt, reply, &err))
			{
				sm_evision_build_packet(0x02, 0, 0, NULL, 0, pkt);
				(void)evision_exchange(handle, pkt, reply, &ignored);
				CloseHandle(handle);
				return err;
			}
		}
	}

	sm_evision_encode_config(state, encoded);
	sm_evision_build_packet(0x06, 0, SM_EVISION_CONFIG_SIZE, encoded, sizeof encoded, pkt);
	if (!evision_exchange(handle, pkt, reply, &err))
	{
		sm_evision_build_packet(0x02, 0, 0, NULL, 0, pkt);
		(void)evision_exchange(handle, pkt, reply, &ignored);
		CloseHandle(handle);
		return err;
	}

	sm_evision_build_packet(0x02, 0, 0, NULL, 0, pkt);
	if (!evision_exchange(handle, pkt, reply, &err))
	{
		CloseHandle(handle);
		return err;
	}

	/* Read back active register block to verify the keyboard stored our update. */
	sm_evision_build_packet(0x05, 0, 8, NULL, 0, pkt);
	if (evision_exchange(handle, pkt, reply, &ignored))
	{
		device->state = sm_evision_decode_config(reply + 8, SM_EVISION_CONFIG_SIZE);
	}
	else
	{
		device->state = *state;
	}
	CloseHandle(handle);
	device->status_text = dd_string_cstr("Applied");
	return NULL;
}

static bool xenta_read_lighting_raw(const HANDLE handle, const size_t feature_len,
                                    uint8_t raw_out[SM_XENTA_LIGHT_REPORT_SIZE], const char** error_out)
{
	uint8_t buf[SM_HID_FEATURE_MAX];
	uint8_t grant[SM_XENTA_GRANT_REPORT_SIZE];
	bool granted = false;
	int attempt;

	if (feature_len < SM_XENTA_LIGHT_REPORT_SIZE || feature_len > sizeof buf)
	{
		*error_out = "HID feature report size is outside the supported Xenta range.";
		return false;
	}

	memset(buf, 0, feature_len);
	sm_xenta_build_read_grant(0x05, (uint8_t)SM_XENTA_LIGHT_REPORT_SIZE, grant);
	memcpy(buf, grant, sizeof grant);
	if (!HidD_SetFeature(handle, buf, (ULONG)feature_len))
	{
		*error_out = "Mouse read-permission request failed.";
		return false;
	}

	for (attempt = 0; attempt < 8; ++attempt)
	{
		Sleep(45);
		memset(buf, 0, feature_len);
		buf[0] = 0xA0;
		if (HidD_GetFeature(handle, buf, (ULONG)feature_len) && buf[1] == 0x01)
		{
			granted = true;
			break;
		}
	}
	if (!granted)
	{
		*error_out = "Mouse did not grant read access for lighting report.";
		return false;
	}

	memset(buf, 0, feature_len);
	buf[0] = 0x05;
	if (!HidD_GetFeature(handle, buf, (ULONG)feature_len))
	{
		*error_out = "Mouse lighting read failed.";
		return false;
	}

	memcpy(raw_out, buf, SM_XENTA_LIGHT_REPORT_SIZE);
	return raw_out[0] == 0x05;
}

static bool query_feature_length(const HANDLE handle, size_t* feature_len_out)
{
	PHIDP_PREPARSED_DATA preparsed = NULL;
	HIDP_CAPS caps;
	if (!HidD_GetPreparsedData(handle, &preparsed) || preparsed == NULL)
	{
		return false;
	}
	memset(&caps, 0, sizeof caps);
	if (HidP_GetCaps(preparsed, &caps) != HIDP_STATUS_SUCCESS)
	{
		HidD_FreePreparsedData(preparsed);
		return false;
	}
	HidD_FreePreparsedData(preparsed);
	*feature_len_out = caps.FeatureReportByteLength;
	return *feature_len_out > 0;
}

static const char* apply_xenta_device(sm_lighting_device* device, const sm_lighting_state* state)
{
	wchar_t wpath[SM_HID_PATH_CHARS];
	HANDLE handle;
	size_t feature_len = 0;
	uint8_t base_raw[SM_XENTA_LIGHT_REPORT_SIZE];
	uint8_t report[SM_XENTA_LIGHT_REPORT_SIZE];
	uint8_t verify_raw[SM_XENTA_LIGHT_REPORT_SIZE];
	uint8_t wire[SM_HID_FEATURE_MAX];
	const char* read_err = NULL;
	bool has_base;
	sm_lighting_state verified;

	if (!utf8_to_wide_buf(device->transport_path, wpath, SM_HID_PATH_CHARS))
	{
		return "Device transport path is invalid.";
	}
	handle = CreateFileW(wpath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
	                     0, NULL);
	if (handle == INVALID_HANDLE_VALUE)
	{
		return "Could not open mouse HID interface.";
	}

	if (!query_feature_length(handle, &feature_len) || feature_len < SM_XENTA_LIGHT_REPORT_SIZE ||
	    feature_len > sizeof wire)
	{
		CloseHandle(handle);
		return "Could not read mouse HID feature capabilities.";
	}

	/* Read-modify-write so onboard sleep and debounce timers stay untouched. */
	memset(base_raw, 0, sizeof base_raw);
	has_base = xenta_read_lighting_raw(handle, feature_len, base_raw, &read_err);
	sm_xenta_build_lighting_report(state, has_base ? base_raw : NULL, has_base ? sizeof base_raw : 0,
	                               device->high_nibble_mode, report);

	memset(wire, 0, feature_len);
	memcpy(wire, report, sizeof report);
	if (!HidD_SetFeature(handle, wire, (ULONG)feature_len))
	{
		CloseHandle(handle);
		return "Could not write mouse lighting report.";
	}

	Sleep(80);
	memset(verify_raw, 0, sizeof verify_raw);
	memset(&verified, 0, sizeof verified);
	if (xenta_read_lighting_raw(handle, feature_len, verify_raw, &read_err) &&
	    sm_xenta_decode_lighting_report(verify_raw, sizeof verify_raw, device->high_nibble_mode, &verified))
	{
		device->state = verified;
	}
	else
	{
		device->state = *state;
	}
	CloseHandle(handle);
	device->status_text = dd_string_cstr("Applied");
	return NULL;
}

static bool is_rgb_fusion(const HIDD_ATTRIBUTES* attrs, const HIDP_CAPS* caps, PHIDP_PREPARSED_DATA preparsed)
{
	char report[SM_RGB_FUSION_REPORT_SIZE];
	return attrs->VendorID == SM_VID_ITE &&
	       (attrs->ProductID == SM_PID_ITE_5702 || attrs->ProductID == SM_PID_ITE_8297) &&
	       caps->UsagePage == SM_RGB_FUSION_USAGE_PAGE && caps->Usage == SM_RGB_FUSION_USAGE &&
	       caps->FeatureReportByteLength == sizeof report &&
	       HidP_InitializeReportForID(HidP_Feature, SM_RGB_FUSION_REPORT_ID, preparsed, report, sizeof report) ==
	           HIDP_STATUS_SUCCESS;
}

static sm_rgb_fusion_applied* find_fusion_applied(const uint64_t path_key)
{
	for (size_t i = 0; i < ARRAYSIZE(fusion_applied); ++i)
	{
		if (fusion_applied[i].path_key == path_key)
		{
			return &fusion_applied[i];
		}
	}
	return NULL;
}

static const char* write_rgb_fusion(const HANDLE handle, const sm_lighting_device* device,
                                    uint8_t reports[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE])
{
	HIDD_ATTRIBUTES attrs = {.Size = sizeof attrs};
	PHIDP_PREPARSED_DATA preparsed = NULL;
	HIDP_CAPS caps = {0};
	if (!HidD_GetAttributes(handle, &attrs) || attrs.VendorID != device->vendor_id ||
	    attrs.ProductID != device->product_id || !HidD_GetPreparsedData(handle, &preparsed) || preparsed == NULL)
	{
		return "RGB Fusion controller changed or is no longer available. Rescan lighting devices.";
	}
	const bool matches = HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS &&
	                     is_rgb_fusion(&attrs, &caps, preparsed);
	HidD_FreePreparsedData(preparsed);
	if (!matches)
	{
		return "RGB Fusion HID reports do not match a supported controller.";
	}
	for (size_t i = 0; i < SM_RGB_FUSION_REPORT_COUNT; ++i)
	{
		if (!HidD_SetFeature(handle, reports[i], SM_RGB_FUSION_REPORT_SIZE))
		{
			return i == SM_RGB_FUSION_REPORT_COUNT - 1 ? "RGB Fusion could not apply the staged lighting settings."
			                                           : "RGB Fusion could not stage lighting; apply was not sent.";
		}
	}
	return NULL;
}

static const char* apply_rgb_fusion(sm_lighting_device* device, const sm_lighting_state* state)
{
	wchar_t path[SM_HID_PATH_CHARS];
	uint8_t reports[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE];
	if (!sm_rgb_fusion_build_reports(state, reports))
	{
		return "RGB Fusion supports only solid color, off and brightness from 0 to 100.";
	}
	if (!utf8_to_wide_buf(device->transport_path, path, ARRAYSIZE(path)))
	{
		return "RGB Fusion device path is invalid.";
	}
	const HANDLE handle = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0,
	                                  NULL);
	if (handle == INVALID_HANDLE_VALUE)
	{
		return "Could not open the RGB Fusion controller for lighting control.";
	}
	const char* error = write_rgb_fusion(handle, device, reports);
	CloseHandle(handle);
	if (error != NULL)
	{
		return error;
	}
	const uint64_t path_key = sm_identity(device->transport_path);
	sm_rgb_fusion_applied* applied = find_fusion_applied(path_key);
	if (applied == NULL)
	{
		applied = &fusion_applied[fusion_replace];
		fusion_replace = (fusion_replace + 1) % ARRAYSIZE(fusion_applied);
	}
	*applied = (sm_rgb_fusion_applied){.path_key = path_key, .state = *state};
	device->state = *state;
	device->control = SM_LIGHTING_READY;
	device->status_text = dd_string_cstr("Applied (color not read)");
	return NULL;
}

static bool add_rgb_fusion(dd_arena* arena, sm_list* devices, const wchar_t* path, const HIDD_ATTRIBUTES* attrs)
{
	sm_lighting_device* dev = (sm_lighting_device*)sm_list_push(arena, devices);
	if (dev == NULL)
	{
		return false;
	}
	dev->transport_path = sm_win_lighting_text(arena, path, wcslen(path));
	const uint64_t path_key = sm_identity(dev->transport_path);
	char id[32];
	(void)snprintf(id, sizeof id, "fusion:%016" PRIx64, path_key);
	dev->id = sm_text(arena, id);
	if (dev->transport_path.len == 0 || dev->id.len == 0)
	{
		return false;
	}
	dev->name = dd_string_cstr("Gigabyte RGB Fusion Motherboard");
	dev->vendor_label = dd_string_cstr("Gigabyte / ITE");
	dev->kind = SM_LIGHTING_CHASSIS;
	dev->protocol = SM_LIGHTING_RGB_FUSION;
	dev->vendor_id = attrs->VendorID;
	dev->product_id = attrs->ProductID;
	dev->max_brightness = 100;
	const sm_rgb_fusion_applied* applied = find_fusion_applied(path_key);
	dev->state = applied != NULL ? applied->state
	                             : (sm_lighting_state){.mode = SM_LIGHTING_SOLID_STATIC,
	                                                   .color = {0, 180, 255, 0},
	                                                   .brightness = 100};
	dev->control = applied != NULL ? SM_LIGHTING_READY : SM_LIGHTING_DISCOVERED;
	dev->status_text = applied != NULL ? dd_string_cstr("Applied (color not read)") : dd_string_cstr("Color not read");
	return true;
}

static bool lighting_before(const sm_lighting_device* left, const sm_lighting_device* right)
{
	if (left->kind != right->kind)
	{
		return left->kind < right->kind;
	}
	return sm_compare_folded(left->name, right->name) < 0;
}

static void sort_lighting_devices(sm_lighting_device* devices, const size_t count)
{
	size_t i;
	for (i = 1; i < count; ++i)
	{
		const sm_lighting_device item = devices[i];
		size_t j = i;
		while (j > 0 && lighting_before(&item, &devices[j - 1]))
		{
			devices[j] = devices[j - 1];
			--j;
		}
		devices[j] = item;
	}
}

bool sm_lighting_supported(void)
{
	return true;
}

dd_status sm_lighting_snapshot(dd_arena* arena, sm_lighting_slice* out)
{
	GUID hid_guid;
	HDEVINFO dev_info;
	SP_DEVICE_INTERFACE_DATA if_data;
	sm_list list;
	DWORD index;
	uint32_t evision_index = 0;
	uint32_t xenta_index = 0;

	out->p = NULL;
	out->len = 0;
	sm_list_init(&list, sizeof(sm_lighting_device), _Alignof(sm_lighting_device));

	HidD_GetHidGuid(&hid_guid);
	dev_info = SetupDiGetClassDevsW(&hid_guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
	if (dev_info == INVALID_HANDLE_VALUE)
	{
		return DD_IO;
	}

	memset(&if_data, 0, sizeof if_data);
	if_data.cbSize = sizeof if_data;

	for (index = 0; SetupDiEnumDeviceInterfaces(dev_info, NULL, &hid_guid, index, &if_data); ++index)
	{
		DWORD required = 0;
		_Alignas(8) uint8_t detail_buf[SM_HID_DETAIL_BYTES];
		SP_DEVICE_INTERFACE_DETAIL_DATA_W* detail;
		HANDLE probe;
		HIDD_ATTRIBUTES attrs;
		PHIDP_PREPARSED_DATA preparsed = NULL;
		HIDP_CAPS caps;
		char id_buf[32];

		(void)SetupDiGetDeviceInterfaceDetailW(dev_info, &if_data, NULL, 0, &required, NULL);
		if (required < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || required > sizeof detail_buf)
		{
			continue;
		}

		memset(detail_buf, 0, required);
		detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)detail_buf;
		detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
		if (!SetupDiGetDeviceInterfaceDetailW(dev_info, &if_data, detail, required, NULL, NULL))
		{
			continue;
		}

		probe = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
		if (probe == INVALID_HANDLE_VALUE)
		{
			continue;
		}

		memset(&attrs, 0, sizeof attrs);
		attrs.Size = sizeof attrs;
		if (!HidD_GetAttributes(probe, &attrs) || !HidD_GetPreparsedData(probe, &preparsed) || preparsed == NULL)
		{
			CloseHandle(probe);
			continue;
		}

		memset(&caps, 0, sizeof caps);
		if (HidP_GetCaps(preparsed, &caps) != HIDP_STATUS_SUCCESS)
		{
			HidD_FreePreparsedData(preparsed);
			CloseHandle(probe);
			continue;
		}
		const bool rgb_fusion = is_rgb_fusion(&attrs, &caps, preparsed);
		HidD_FreePreparsedData(preparsed);

		if (rgb_fusion)
		{
			const bool added = add_rgb_fusion(arena, &list, detail->DevicePath, &attrs);
			CloseHandle(probe);
			if (!added)
			{
				SetupDiDestroyDeviceInfoList(dev_info);
				return DD_NO_MEMORY;
			}
			continue;
		}

		if ((attrs.VendorID == SM_VID_SONIX || attrs.VendorID == SM_VID_EVISION) &&
		    caps.UsagePage == SM_EVISION_USAGE_PAGE && caps.Usage == SM_EVISION_USAGE &&
		    caps.InputReportByteLength == SM_EVISION_PACKET_SIZE &&
		    caps.OutputReportByteLength == SM_EVISION_PACKET_SIZE)
		{
			sm_lighting_device* dev = (sm_lighting_device*)sm_list_push(arena, &list);
			if (dev != NULL)
			{
				(void)snprintf(id_buf, sizeof id_buf, "%04X:%04X:%" PRIu32, (unsigned)attrs.VendorID,
				               (unsigned)attrs.ProductID, evision_index++);
				dev->id = sm_text(arena, id_buf);
				dev->vendor_id = attrs.VendorID;
				dev->product_id = attrs.ProductID;
				dev->kind = SM_LIGHTING_KEYBOARD;
				dev->protocol = SM_LIGHTING_EVISION_V1;
				dev->transport_path = sm_win_lighting_text(arena, detail->DevicePath, wcslen(detail->DevicePath));
				dev->min_brightness = 0;
				dev->max_brightness = 5;
				dev->min_speed = 1;
				dev->max_speed = 5;
				dev->supports_custom_fill = true;
				dev->supports_direction = true;
				dev->supports_random_color = true;
				dev->state.mode = SM_EVISION_MODE_STATIC;
				dev->state.color = (sm_rgb_color){0, 180, 255, 0};
				dev->state.brightness = 5;
				dev->state.speed = 3;

				if (attrs.VendorID == SM_VID_SONIX && attrs.ProductID == SM_PID_GK530)
				{
					dev->name = dd_string_cstr("SPC Gear GK530 Tournament");
					dev->vendor_label = dd_string_cstr("SPC Gear / EVision");
				}
				else
				{
					const dd_string product = query_product_string(arena, probe);
					dev->name = (product.len != 0 && !dd_string_eq(product, dd_string_cstr("USB DEVICE")))
					                ? product
					                : dd_string_cstr("EVision RGB Keyboard");
					dev->vendor_label = dd_string_cstr("EVision / Sonix");
				}

				dev->status_text = read_evision_state(detail->DevicePath, &dev->state)
				                       ? dd_string_cstr("Connected")
				                       : dd_string_cstr("Connected (default state)");
			}
			CloseHandle(probe);
			continue;
		}

		if (attrs.VendorID == SM_VID_XENTA &&
		    (attrs.ProductID == SM_PID_XENTA_FA61 || attrs.ProductID == SM_PID_XENTA_FA60) &&
		    caps.UsagePage == SM_XENTA_CMD_USAGE_PAGE && caps.FeatureReportByteLength >= SM_XENTA_LIGHT_REPORT_SIZE)
		{
			sm_lighting_device* dev = (sm_lighting_device*)sm_list_push(arena, &list);
			if (dev != NULL)
			{
				HANDLE rw;
				uint8_t raw[SM_XENTA_LIGHT_REPORT_SIZE];
				const char* read_err = NULL;

				(void)snprintf(id_buf, sizeof id_buf, "%04X:%04X:%" PRIu32, (unsigned)attrs.VendorID,
				               (unsigned)attrs.ProductID, xenta_index++);
				dev->id = sm_text(arena, id_buf);
				dev->vendor_id = attrs.VendorID;
				dev->product_id = attrs.ProductID;
				dev->kind = SM_LIGHTING_MOUSE;
				dev->protocol = SM_LIGHTING_XENTA_1D57;
				dev->transport_path = sm_win_lighting_text(arena, detail->DevicePath, wcslen(detail->DevicePath));
				dev->min_brightness = 1;
				dev->max_brightness = 8;
				dev->min_speed = 1;
				dev->max_speed = 5;
				dev->high_nibble_mode = attrs.ProductID == SM_PID_XENTA_FA60;
				dev->state.mode = SM_XENTA_MODE_STATIC;
				dev->state.color = (sm_rgb_color){0, 180, 255, 0};
				dev->state.brightness = 8;
				dev->state.speed = 3;

				if (attrs.ProductID == SM_PID_XENTA_FA61)
				{
					dev->name = dd_string_cstr("Rapture Cobra Wireless");
					dev->vendor_label = dd_string_cstr("Rapture / Xenta");
				}
				else
				{
					const dd_string product = query_product_string(arena, probe);
					dev->name = product.len != 0 ? product : dd_string_cstr("Xenta 2.4G Wireless Mouse");
					dev->vendor_label = dd_string_cstr("Xenta 1D57");
				}

				dev->status_text = dd_string_cstr("Connected (default state)");
				rw = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
				                 NULL, OPEN_EXISTING, 0, NULL);
				if (rw != INVALID_HANDLE_VALUE)
				{
					memset(raw, 0, sizeof raw);
					if (xenta_read_lighting_raw(rw, caps.FeatureReportByteLength, raw, &read_err))
					{
						if (raw[3] > 0x0Fu && (raw[3] & 0x0Fu) == 0)
						{
							dev->high_nibble_mode = true;
						}
						if (sm_xenta_decode_lighting_report(raw, sizeof raw, dev->high_nibble_mode, &dev->state))
						{
							dev->status_text = dd_string_cstr("Connected");
						}
					}
					CloseHandle(rw);
				}
			}
		}

		CloseHandle(probe);
	}

	const DWORD scan_error = GetLastError();
	SetupDiDestroyDeviceInfoList(dev_info);
	if (scan_error != ERROR_NO_MORE_ITEMS)
	{
		return DD_IO;
	}
	const dd_status lamp_status = sm_win_lamp_snapshot(arena, &list);
	if (lamp_status != DD_OK)
	{
		return lamp_status;
	}
	sort_lighting_devices((sm_lighting_device*)list.items, list.count);
	out->p = (sm_lighting_device*)list.items;
	out->len = list.count;
	return DD_OK;
}

const char* sm_lighting_apply(sm_lighting_device* device, const sm_lighting_state* state)
{
	if (device == NULL || state == NULL || device->transport_path.len == 0)
	{
		return "Device transport path is unavailable.";
	}
	switch (device->protocol)
	{
	case SM_LIGHTING_EVISION_V1: return apply_evision_device(device, state);
	case SM_LIGHTING_XENTA_1D57: return apply_xenta_device(device, state);
	case SM_LIGHTING_RGB_FUSION: return apply_rgb_fusion(device, state);
	case SM_LIGHTING_LAMP_ARRAY:
	{
		wchar_t path[SM_HID_PATH_CHARS];
		if (!utf8_to_wide_buf(device->transport_path, path, ARRAYSIZE(path)))
		{
			return "Windows lighting device path is invalid.";
		}
		return sm_win_lamp_apply(path, device, state);
	}
	}
	return "Unsupported lighting device protocol.";
}
