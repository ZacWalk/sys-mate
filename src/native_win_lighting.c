/* SysMate's Windows USB HID lighting backend: EVision V1 keyboards (e.g., SPC Gear GK530 Tournament,
   VID 0x0C45 PID 0x8508, UsagePage 0xFF1C Usage 0x0092), Xenta 1D57 wireless mice (e.g., Rapture Cobra Wireless,
   VID 0x1D57 PID 0xFA61, UsagePage 0x000B), and Gigabyte RGB Fusion motherboard controllers. Never opens Sonix ISP
   bootloader interfaces (MI_00). Zero C runtime allocations: fixed stack buffers and caller arenas only.

   The UI thread enumerates devices and reads their descriptors, which return at once. Every feature report, and every
   wait those reports make, runs on a background strand: a read or an apply is a request with a number, its result is
   applied by poll only while that number is still the device's latest, and a failure is the status the device shows. */

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "native_internal.h"

#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/tasks.h"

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
	SM_HID_FEATURE_MAX = 512,
	SM_HID_JOBS = 8 /* requests queued or running at once: one past them is refused */,
	SM_HID_RETRY_MS = 2000 /* a read that could not be made is tried again no sooner than this after it began */
};

typedef enum sm_hid_op
{
	SM_HID_NONE = 0,
	SM_HID_READ,
	SM_HID_APPLY
} sm_hid_op;

/* What a request asks of a device: plain values copied when it is made, never a string an arena owns. */
typedef struct sm_hid_request
{
	sm_hid_op op;
	uint32_t protocol; /* sm_lighting_protocol */
	uint16_t vendor_id;
	uint16_t product_id;
	bool high_nibble_mode;
	sm_lighting_state state; /* what an apply sets */
	wchar_t path[SM_HID_PATH_CHARS];
} sm_hid_request;

/* What the worker answers: the state the device holds afterwards, whether a readback gave it, and the literal reason a
   request failed, or null. */
typedef struct sm_hid_outcome
{
	sm_lighting_state state;
	bool high_nibble_mode;
	bool verified;
	const char* error;
} sm_hid_outcome;

/* A request in a slot. The UI thread fills request and clears ready; the worker writes outcome, then sets ready with
   sys_atomic, so the UI thread reads outcome only once it sees ready. */
typedef struct sm_hid_job
{
	uint32_t ready;
	bool queued;
	uint64_t key;
	uint64_t number;
	sm_hid_request request;
	sm_hid_outcome outcome;
} sm_hid_job;

/* What the backend knows of one device, from its latest completed request. Only the UI thread reads or writes it. */
typedef struct sm_hid_device
{
	uint64_t key;
	sm_hid_op pending; /* the request not yet completed, or none */
	bool known;        /* state came from the device, or was applied to it */
	bool tried;        /* a request for the device has completed, whatever came of it */
	bool stale;        /* a rescan asked for a known state to be read again */
	bool failed;       /* the last request for the device failed: status says why */
	bool high_nibble_mode;
	uint64_t retry_at; /* GetTickCount64 from which a device not known may be read again */
	sm_lighting_state state;
	const char* status;
} sm_hid_device;

static struct
{
	const dd_allocator* alloc;
	sys_tasks* tasks;
	sys_strand strand;
	sys_queue queue;
	sys_queue* queues[1];
	sys_task items[SM_HID_JOBS];
	sm_hid_job jobs[SM_HID_JOBS];
	sm_currency currency; /* each device's latest request number */
	sm_hid_device devices[SM_CURRENCY_KEYS];
	size_t device_count;
} hid;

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

static bool read_evision_state(const wchar_t* path, sm_lighting_state* state_out, const char** error_out)
{
	const HANDLE handle = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
	                                  OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
	uint8_t req[SM_EVISION_PACKET_SIZE];
	uint8_t reply[SM_EVISION_PACKET_SIZE];
	const char* ignored = NULL;
	bool ok;
	if (handle == INVALID_HANDLE_VALUE)
	{
		*error_out = "Could not open keyboard HID interface.";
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

static void apply_evision(const sm_hid_request* request, sm_hid_outcome* out)
{
	HANDLE handle;
	uint8_t pkt[SM_EVISION_PACKET_SIZE];
	uint8_t reply[SM_EVISION_PACKET_SIZE];
	uint8_t encoded[SM_EVISION_CONFIG_SIZE];
	const char* err = NULL;
	const char* ignored = NULL;

	handle = CreateFileW(request->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
	                     OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
	if (handle == INVALID_HANDLE_VALUE)
	{
		out->error = "Could not open keyboard HID interface.";
		return;
	}

	sm_evision_build_packet(0x01, 0, 0, NULL, 0, pkt);
	if (!evision_exchange(handle, pkt, reply, &err))
	{
		CloseHandle(handle);
		out->error = err;
		return;
	}

	if (request->state.mode == SM_EVISION_MODE_CUSTOM && request->state.brightness > 0)
	{
		size_t c;
		for (c = 0; c < SM_EVISION_CUSTOM_CHUNKS; ++c)
		{
			sm_evision_build_custom_fill_packet(request->state.color, c, pkt);
			if (!evision_exchange(handle, pkt, reply, &err))
			{
				sm_evision_build_packet(0x02, 0, 0, NULL, 0, pkt);
				(void)evision_exchange(handle, pkt, reply, &ignored);
				CloseHandle(handle);
				out->error = err;
				return;
			}
		}
	}

	sm_evision_encode_config(&request->state, encoded);
	sm_evision_build_packet(0x06, 0, SM_EVISION_CONFIG_SIZE, encoded, sizeof encoded, pkt);
	if (!evision_exchange(handle, pkt, reply, &err))
	{
		sm_evision_build_packet(0x02, 0, 0, NULL, 0, pkt);
		(void)evision_exchange(handle, pkt, reply, &ignored);
		CloseHandle(handle);
		out->error = err;
		return;
	}

	sm_evision_build_packet(0x02, 0, 0, NULL, 0, pkt);
	if (!evision_exchange(handle, pkt, reply, &err))
	{
		CloseHandle(handle);
		out->error = err;
		return;
	}

	/* Read back active register block to verify the keyboard stored our update. */
	sm_evision_build_packet(0x05, 0, 8, NULL, 0, pkt);
	out->state = request->state;
	if (evision_exchange(handle, pkt, reply, &ignored))
	{
		out->state = sm_evision_decode_config(reply + 8, SM_EVISION_CONFIG_SIZE);
		out->verified = true;
	}
	CloseHandle(handle);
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

static void read_xenta(const sm_hid_request* request, sm_hid_outcome* out)
{
	const HANDLE handle = CreateFileW(request->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
	                                  NULL, OPEN_EXISTING, 0, NULL);
	size_t feature_len = 0;
	uint8_t raw[SM_XENTA_LIGHT_REPORT_SIZE];
	const char* read_err = NULL;
	bool high_nibble = request->high_nibble_mode;
	out->high_nibble_mode = high_nibble;
	if (handle == INVALID_HANDLE_VALUE)
	{
		out->error = "Could not open mouse HID interface.";
		return;
	}
	memset(raw, 0, sizeof raw);
	if (query_feature_length(handle, &feature_len) && xenta_read_lighting_raw(handle, feature_len, raw, &read_err))
	{
		if (raw[3] > 0x0Fu && (raw[3] & 0x0Fu) == 0)
		{
			high_nibble = true;
		}
		out->high_nibble_mode = high_nibble;
		out->verified = sm_xenta_decode_lighting_report(raw, sizeof raw, high_nibble, &out->state);
	}
	CloseHandle(handle);
}

static void apply_xenta(const sm_hid_request* request, sm_hid_outcome* out)
{
	const HANDLE handle = CreateFileW(request->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
	                                  NULL, OPEN_EXISTING, 0, NULL);
	size_t feature_len = 0;
	uint8_t base_raw[SM_XENTA_LIGHT_REPORT_SIZE];
	uint8_t report[SM_XENTA_LIGHT_REPORT_SIZE];
	uint8_t verify_raw[SM_XENTA_LIGHT_REPORT_SIZE];
	uint8_t wire[SM_HID_FEATURE_MAX];
	const char* read_err = NULL;
	bool has_base;
	sm_lighting_state verified;

	out->high_nibble_mode = request->high_nibble_mode;
	out->state = request->state;
	if (handle == INVALID_HANDLE_VALUE)
	{
		out->error = "Could not open mouse HID interface.";
		return;
	}

	if (!query_feature_length(handle, &feature_len) || feature_len < SM_XENTA_LIGHT_REPORT_SIZE ||
	    feature_len > sizeof wire)
	{
		CloseHandle(handle);
		out->error = "Could not read mouse HID feature capabilities.";
		return;
	}

	/* Read-modify-write so onboard sleep and debounce timers stay untouched. */
	memset(base_raw, 0, sizeof base_raw);
	has_base = xenta_read_lighting_raw(handle, feature_len, base_raw, &read_err);
	sm_xenta_build_lighting_report(&request->state, has_base ? base_raw : NULL, has_base ? sizeof base_raw : 0,
	                               request->high_nibble_mode, report);

	memset(wire, 0, feature_len);
	memcpy(wire, report, sizeof report);
	if (!HidD_SetFeature(handle, wire, (ULONG)feature_len))
	{
		CloseHandle(handle);
		out->error = "Could not write mouse lighting report.";
		return;
	}

	Sleep(80);
	memset(verify_raw, 0, sizeof verify_raw);
	memset(&verified, 0, sizeof verified);
	if (xenta_read_lighting_raw(handle, feature_len, verify_raw, &read_err) &&
	    sm_xenta_decode_lighting_report(verify_raw, sizeof verify_raw, request->high_nibble_mode, &verified))
	{
		out->state = verified;
		out->verified = true;
	}
	CloseHandle(handle);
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

static const char* write_rgb_fusion(const HANDLE handle, const sm_hid_request* request,
                                    uint8_t reports[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE])
{
	HIDD_ATTRIBUTES attrs = {.Size = sizeof attrs};
	PHIDP_PREPARSED_DATA preparsed = NULL;
	HIDP_CAPS caps = {0};
	if (!HidD_GetAttributes(handle, &attrs) || attrs.VendorID != request->vendor_id ||
	    attrs.ProductID != request->product_id || !HidD_GetPreparsedData(handle, &preparsed) || preparsed == NULL)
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

static void apply_fusion(const sm_hid_request* request, sm_hid_outcome* out)
{
	uint8_t reports[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE];
	if (!sm_rgb_fusion_build_reports(&request->state, reports))
	{
		out->error = "RGB Fusion supports only solid color, off and brightness from 0 to 100.";
		return;
	}
	const HANDLE handle = CreateFileW(request->path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
	                                  OPEN_EXISTING, 0, NULL);
	if (handle == INVALID_HANDLE_VALUE)
	{
		out->error = "Could not open the RGB Fusion controller for lighting control.";
		return;
	}
	out->error = write_rgb_fusion(handle, request, reports);
	CloseHandle(handle);
	/* There is no color readback: the state written is the state held. */
	out->state = request->state;
}

/* ---- The background strand: the worker's side, which may wait; the UI thread's side follows --------------------------- */

static void execute_hid(const sm_hid_request* request, sm_hid_outcome* out)
{
	memset(out, 0, sizeof *out);
	out->state = request->state;
	out->high_nibble_mode = request->high_nibble_mode;
	switch ((sm_lighting_protocol)request->protocol)
	{
	case SM_LIGHTING_EVISION_V1:
		if (request->op == SM_HID_READ)
		{
			sm_lighting_state state;
			memset(&state, 0, sizeof state);
			out->verified = read_evision_state(request->path, &state, &out->error);
			if (out->verified)
			{
				out->state = state;
			}
		}
		else
		{
			apply_evision(request, out);
		}
		break;
	case SM_LIGHTING_XENTA_1D57:
		if (request->op == SM_HID_READ)
		{
			read_xenta(request, out);
		}
		else
		{
			apply_xenta(request, out);
		}
		break;
	case SM_LIGHTING_RGB_FUSION:
		if (request->op == SM_HID_APPLY)
		{
			apply_fusion(request, out);
		}
		break;
	case SM_LIGHTING_LAMP_ARRAY: out->error = "Windows lighting devices are not HID requests."; break;
	}
}

/* Runs on the strand: the payload is the slot the request waits in. Only the outcome and ready are written here. */
static void run_hid_job(void* ctx, dd_view_u8 payload)
{
	sm_hid_job* job;
	(void)ctx;
	if (payload.p == NULL || payload.len != 1 || payload.p[0] >= SM_HID_JOBS)
	{
		return;
	}
	job = &hid.jobs[payload.p[0]];
	execute_hid(&job->request, &job->outcome);
	sys_atomic_store_u32(&job->ready, 1);
}

/* ---- The UI thread's side: what the backend keeps of each device, and the requests made for it ---------------------- */

static sm_hid_device* hid_device_for(const uint64_t key, const bool add)
{
	for (size_t i = 0; i < hid.device_count; ++i)
	{
		if (hid.devices[i].key == key)
		{
			return &hid.devices[i];
		}
	}
	if (!add || hid.device_count == ARRAYSIZE(hid.devices))
	{
		return NULL;
	}
	sm_hid_device* device = &hid.devices[hid.device_count++];
	memset(device, 0, sizeof *device);
	device->key = key;
	device->status = "";
	return device;
}

/* The request for op on the device dev describes, from its own path and what the backend keeps of it. False where the
   path cannot be read as UTF-16. */
static bool hid_request(sm_hid_request* request, const sm_lighting_device* dev, const sm_hid_device* device,
                        const sm_hid_op op)
{
	memset(request, 0, sizeof *request);
	request->op = op;
	request->protocol = (uint32_t)dev->protocol;
	request->vendor_id = dev->vendor_id;
	request->product_id = dev->product_id;
	request->high_nibble_mode = device->high_nibble_mode;
	request->state = device->state;
	return utf8_to_wide_buf(dev->transport_path, request->path, SM_HID_PATH_CHARS);
}

/* Records why a request could not be queued for its device, so the device shows that reason, and returns it. */
static const char* refuse(sm_hid_device* device, const char* reason)
{
	device->failed = true;
	device->status = reason;
	return reason;
}

/* Queues request for its device, which makes it the device's latest: a result for an older request is then stale, and
   is dropped. Null when queued, else the literal reason, which the device shows. */
static const char* hid_queue(const sm_hid_request* request, sm_hid_device* device)
{
	size_t slot = 0;
	uint64_t number = 0;
	uint8_t index;
	sm_hid_job* job;
	if (hid.tasks == NULL)
	{
		return refuse(device, "Lighting control is not running.");
	}
	while (slot < SM_HID_JOBS && hid.jobs[slot].queued)
	{
		++slot;
	}
	if (slot == SM_HID_JOBS)
	{
		return refuse(device, "Lighting is busy with other devices. Try again.");
	}
	if (!sm_currency_next(&hid.currency, device->key, &number))
	{
		return refuse(device, "Too many RGB devices to track.");
	}
	job = &hid.jobs[slot];
	job->queued = true;
	job->ready = 0;
	job->key = device->key;
	job->number = number;
	job->request = *request;
	index = (uint8_t)slot;
	device->pending = request->op;
	if (sys_queue_post(&hid.queue, run_hid_job, NULL, dd_view_u8_make(&index, 1)) != DD_OK)
	{
		job->queued = false;
		device->pending = SM_HID_NONE;
		return refuse(device, "Could not start the lighting change. Rescan lighting devices.");
	}
	return NULL;
}

/* True while the device's first read is in flight: its state is a placeholder. A device that never answers counts as read
   once it has been asked, so its later reads do not refuse changes. */
static bool hid_first_read(const sm_hid_device* device)
{
	return device->pending == SM_HID_READ && !device->known && !device->tried;
}

/* A device's row from what the backend keeps: a request in flight, a failure, or the state a request last read. */
static void hid_describe(sm_lighting_device* dev, const sm_hid_device* device)
{
	dev->state = device->state;
	dev->high_nibble_mode = device->high_nibble_mode;
	dev->state_pending = hid_first_read(device);
	if (device->pending == SM_HID_APPLY)
	{
		dev->control = SM_LIGHTING_CONNECTING;
		dev->status_text = dd_string_cstr("Applying lighting...");
	}
	else if (device->pending == SM_HID_READ)
	{
		dev->control = SM_LIGHTING_DISCOVERED;
		dev->status_text = dd_string_cstr("Reading device state...");
	}
	else if (device->failed)
	{
		dev->control = SM_LIGHTING_UNAVAILABLE;
		dev->status_text = dd_string_cstr(device->status);
	}
	else
	{
		dev->control = device->known ? SM_LIGHTING_READY : SM_LIGHTING_DISCOVERED;
		dev->status_text = dd_string_cstr(device->status);
	}
}

/* Fills dev from the backend. A device whose state is not known, with no request for it pending, is asked to read it
   when read is set, and again after a failed read once SM_HID_RETRY_MS has passed; a known one is asked again after a
   rescan. The listing shows "Reading device state..." until the answer arrives, never a wait. */
static void hid_snapshot(sm_lighting_device* dev, const bool read)
{
	const uint64_t key = sm_identity(dev->transport_path);
	sm_hid_device* device = hid_device_for(key, false);
	if (device == NULL)
	{
		device = hid_device_for(key, true);
		if (device == NULL)
		{
			dev->control = SM_LIGHTING_DISCOVERED;
			dev->status_text = dd_string_cstr("Not read");
			return;
		}
		device->state = dev->state;
		device->high_nibble_mode = dev->high_nibble_mode;
		device->status = dev->protocol == SM_LIGHTING_RGB_FUSION ? "Color not read" : "Not read";
	}
	const bool wanted = device->known ? device->stale : GetTickCount64() >= device->retry_at;
	if (read && wanted && device->pending == SM_HID_NONE)
	{
		sm_hid_request request;
		device->stale = false;
		device->retry_at = GetTickCount64() + SM_HID_RETRY_MS;
		if (hid_request(&request, dev, device, SM_HID_READ))
		{
			(void)hid_queue(&request, device);
		}
	}
	hid_describe(dev, device);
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
	dev->state = (sm_lighting_state){.mode = SM_LIGHTING_SOLID_STATIC, .color = {0, 180, 255, 0}, .brightness = 100};
	hid_snapshot(dev, false);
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

				hid_snapshot(dev, true);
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

				hid_snapshot(dev, true);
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

/* Queues a change for an HID device. The state changes, and the status says why, once poll applies the result. */
static const char* hid_apply(sm_lighting_device* device, const sm_lighting_state* state)
{
	uint8_t reports[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE];
	sm_hid_device* entry;
	sm_hid_request request;
	const char* error;
	if (device->protocol == SM_LIGHTING_RGB_FUSION && !sm_rgb_fusion_build_reports(state, reports))
	{
		return "RGB Fusion supports only solid color, off and brightness from 0 to 100.";
	}
	entry = hid_device_for(sm_identity(device->transport_path), true);
	if (entry == NULL)
	{
		return "Too many RGB devices to track.";
	}
	if (hid_first_read(entry))
	{
		device->busy = true;
		return "Still reading this device's state. Try again.";
	}
	if (entry->pending == SM_HID_APPLY)
	{
		device->busy = true;
		return "A lighting change for this device is already pending.";
	}
	if (!hid_request(&request, device, entry, SM_HID_APPLY))
	{
		return "Device transport path is invalid.";
	}
	request.state = *state;
	error = hid_queue(&request, entry);
	if (error != NULL)
	{
		return error;
	}
	device->control = SM_LIGHTING_CONNECTING;
	device->status_text = dd_string_cstr("Applying lighting...");
	return NULL;
}

const char* sm_lighting_apply(sm_lighting_device* device, const sm_lighting_state* state)
{
	if (device == NULL || state == NULL || device->transport_path.len == 0)
	{
		return "Device transport path is unavailable.";
	}
	device->busy = false;
	switch (device->protocol)
	{
	case SM_LIGHTING_EVISION_V1:
	case SM_LIGHTING_XENTA_1D57:
	case SM_LIGHTING_RGB_FUSION: return hid_apply(device, state);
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

/* Applies a finished request to its device, if the request is still the device's latest: an older one is stale, and
   dropped. True when the device's listing changed. */
static bool hid_finish(const sm_hid_job* job)
{
	sm_hid_device* device = hid_device_for(job->key, false);
	const sm_hid_outcome* outcome = &job->outcome;
	if (device == NULL || !sm_currency_is_latest(&hid.currency, job->key, job->number))
	{
		return false;
	}
	device->pending = SM_HID_NONE;
	device->tried = true;
	device->high_nibble_mode = outcome->high_nibble_mode;
	if (job->request.op == SM_HID_READ && !outcome->verified)
	{
		device->retry_at = GetTickCount64() + SM_HID_RETRY_MS;
	}
	if (outcome->error != NULL)
	{
		device->failed = true;
		device->status = outcome->error;
	}
	else if (job->request.op == SM_HID_READ)
	{
		if (outcome->verified)
		{
			device->known = true;
			device->state = outcome->state;
		}
		device->failed = false;
		device->status = outcome->verified ? "Connected" : "Connected (default state)";
	}
	else
	{
		device->known = true;
		device->stale = false;
		device->state = outcome->state;
		device->failed = false;
		device->status = job->request.protocol == SM_LIGHTING_RGB_FUSION ? "Applied (color not read)" : "Applied";
	}
	return true;
}

static bool poll_hid(void)
{
	bool changed = false;
	for (size_t i = 0; i < SM_HID_JOBS; ++i)
	{
		sm_hid_job* job = &hid.jobs[i];
		if (!job->queued || sys_atomic_load_u32(&job->ready) == 0)
		{
			continue;
		}
		const bool applied = hid_finish(job);
		changed = changed || applied;
		job->queued = false;
		sys_atomic_store_u32(&job->ready, 0);
	}
	return changed;
}

bool sm_lighting_initialize(const dd_allocator* alloc)
{
	const sys_tasks_config config = {.threads = 1, .max_strands = 1};
	const sys_strand_options options = {.priority = SYS_PRIORITY_BACKGROUND, .max_concurrency = 1};
	if (hid.tasks != NULL)
	{
		return true;
	}
	if (sys_tasks_create(&config, alloc, &hid.tasks, NULL) != DD_OK)
	{
		hid.tasks = NULL;
		return false;
	}
	hid.alloc = alloc;
	sys_queue_init(&hid.queue, hid.tasks, (sys_task_slice){hid.items, SM_HID_JOBS});
	hid.queues[0] = &hid.queue;
	if (sys_strand_start(hid.tasks, (sys_queue_list){hid.queues, 1}, &options, &hid.strand) != DD_OK)
	{
		sys_tasks_destroy(hid.tasks, alloc);
		hid.tasks = NULL;
		return false;
	}
	return true;
}

bool sm_lighting_poll(void)
{
	const bool hid_changed = poll_hid();
	const bool lamp_changed = sm_win_lamp_poll();
	return hid_changed || lamp_changed;
}

void sm_lighting_rescan(void)
{
	for (size_t i = 0; i < hid.device_count; ++i)
	{
		hid.devices[i].stale = true;
	}
}

void sm_lighting_stop(void)
{
	if (hid.tasks != NULL)
	{
		sys_strand_stop(&hid.strand);
		sys_tasks_destroy(hid.tasks, hid.alloc);
	}
	memset(&hid, 0, sizeof hid);
	sm_win_lamp_stop();
}
