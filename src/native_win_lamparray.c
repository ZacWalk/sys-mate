/* Windows owns LampArray arbitration and I/O, including vendor-backed virtual HID devices. */

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include "native_internal.h"

#include <libdesktop/platform/app.h>
#include <windows.h>
#include <hidsdi.h>
#include <roapi.h>
#include <windows.devices.enumeration.h>
#include <windows.devices.lights.h>
#include <winstring.h>

#include <inttypes.h>
#include <stdio.h>
#include <wchar.h>

typedef __x_ABI_CWindows_CDevices_CLights_CILampArray sm_lamp_array;
typedef __x_ABI_CWindows_CDevices_CLights_CILampArray2 sm_lamp_availability;
typedef __x_ABI_CWindows_CDevices_CLights_CILampArrayStatics sm_lamp_statics;
typedef __FIAsyncOperation_1_Windows__CDevices__CLights__CLampArray sm_lamp_operation;
typedef enum __x_ABI_CWindows_CDevices_CLights_CLampArrayKind sm_lamp_kind;
typedef __x_ABI_CWindows_CDevices_CEnumeration_CIDeviceInformationStatics sm_device_statics;
typedef __x_ABI_CWindows_CDevices_CEnumeration_CIDeviceInformation sm_device_info;
typedef __FIAsyncOperation_1_Windows__CDevices__CEnumeration__CDeviceInformationCollection sm_device_search;
typedef __FIVectorView_1_Windows__CDevices__CEnumeration__CDeviceInformation sm_device_list;

static const IID lamp_statics_iid = {0x7bb8c98d, 0x5fc1, 0x452d, {0xbb, 0x1f, 0x4a, 0xd4, 0x10, 0xd3, 0x98, 0xff}};
static const IID lamp_availability_iid = {0x050c181f, 0x60a8, 0x4711, {0xa1, 0xaf, 0x1b, 0x1b, 0x4c, 0x65, 0x8e, 0xa2}};
static const IID device_statics_iid = {0xc17f100e, 0x3a46, 0x4a78, {0x80, 0x13, 0x76, 0x9d, 0xc9, 0xb9, 0x73, 0x90}};
static const IID async_info_iid = {0x00000036, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

enum
{
	SM_LAMP_SLOTS = 32,
	SM_LAMP_PATH_CHARS = 512,
	SM_LAMP_OPEN_MS = 5000,
	SM_LAMP_USAGE_PAGE = 0x59,
	SM_LAMP_KIND_USAGE = 0x07,
	SM_LAMP_FEATURE_BYTES = 512
};

typedef struct sm_lamp_slot
{
	HSTRING id;
	HSTRING name;
	sm_lamp_operation* opening;
	IAsyncInfo* progress;
	sm_lamp_array* lamp;
	sm_lamp_availability* availability;
	uint64_t deadline;
	sm_lighting_state state;
	sm_lighting_state requested;
	const char* problem;
	sm_lighting_kind kind;
	sm_lighting_control control;
	uint16_t vid;
	uint16_t pid;
	bool seen;
	bool applied;
} sm_lamp_slot;

static struct
{
	sm_lamp_statics* factory;
	sm_device_search* search;
	IAsyncInfo* progress;
	uint64_t search_deadline;
	uint64_t next_scan;
	bool initialized;
	bool tried;
	bool changed;
	sm_lamp_slot slots[SM_LAMP_SLOTS];
} lamps;

static const char unavailable[] =
	"Windows has not granted lighting control. Check focus and Dynamic Lighting settings.";
static const char connecting[] = "Connecting to apply your lighting change...";

static void log_scan_error(const char* message)
{
	sys_log_write(pf_log(), SYS_LOG_MESSAGE, dd_string_cstr("lighting"), dd_string_cstr(message));
}

static bool lamp_factory(void)
{
	if (!lamps.tried)
	{
		static const wchar_t class_name[] = L"Windows.Devices.Lights.LampArray";
		HSTRING_HEADER header;
		HSTRING name;
		const HRESULT hr = RoInitialize(RO_INIT_SINGLETHREADED);
		lamps.tried = true;
		lamps.initialized = SUCCEEDED(hr);
		if ((lamps.initialized || hr == RPC_E_CHANGED_MODE) &&
		    SUCCEEDED(WindowsCreateStringReference(class_name, ARRAYSIZE(class_name) - 1, &header, &name)))
		{
			if (FAILED(RoGetActivationFactory(name, &lamp_statics_iid, (void**)&lamps.factory)))
			{
				lamps.factory = NULL;
			}
		}
	}
	return lamps.factory != NULL;
}

static void close_operation(sm_lamp_slot* slot, const bool cancel)
{
	if (slot->progress != NULL)
	{
		if (cancel)
		{
			/* Cancellation is best effort; no caller memory is borrowed by the operation. */
			(void)slot->progress->lpVtbl->Cancel(slot->progress);
		}
		slot->progress->lpVtbl->Release(slot->progress);
		slot->progress = NULL;
	}
	if (slot->opening != NULL)
	{
		slot->opening->lpVtbl->Release(slot->opening);
		slot->opening = NULL;
	}
}

static void release_lamp(sm_lamp_slot* slot)
{
	if (slot->availability != NULL)
	{
		slot->availability->lpVtbl->Release(slot->availability);
		slot->availability = NULL;
	}
	if (slot->lamp != NULL)
	{
		slot->lamp->lpVtbl->Release(slot->lamp);
		slot->lamp = NULL;
	}
}

static void close_slot(sm_lamp_slot* slot)
{
	close_operation(slot, true);
	release_lamp(slot);
	(void)WindowsDeleteString(slot->id);
	(void)WindowsDeleteString(slot->name);
	memset(slot, 0, sizeof *slot);
}

static void open_slot(sm_lamp_slot* slot)
{
	slot->problem = NULL;
	slot->deadline = GetTickCount64() + SM_LAMP_OPEN_MS;
	/* Opening can start Windows' foreground handoff, so only a pending write may open a lamp.
	   FromIdAsync needs the exact ID returned by DeviceInformation, not the SetupAPI spelling. */
	const HRESULT hr = lamps.factory->lpVtbl->FromIdAsync(lamps.factory, slot->id, &slot->opening);
	if (FAILED(hr) || slot->opening == NULL ||
	    FAILED(slot->opening->lpVtbl->QueryInterface(slot->opening, &async_info_iid, (void**)&slot->progress)))
	{
		close_operation(slot, false);
		slot->problem = "Could not open the Windows lighting device. Reconnect it and rescan.";
		slot->control = SM_LIGHTING_UNAVAILABLE;
		return;
	}
	slot->control = SM_LIGHTING_CONNECTING;
}

static sm_lighting_kind lamp_kind(const sm_lamp_kind kind)
{
	switch (kind)
	{
	case LampArrayKind_Keyboard: return SM_LIGHTING_KEYBOARD;
	case LampArrayKind_Mouse: return SM_LIGHTING_MOUSE;
	case LampArrayKind_Chassis: return SM_LIGHTING_CHASSIS;
	case LampArrayKind_Undefined:
	case LampArrayKind_GameController:
	case LampArrayKind_Peripheral:
	case LampArrayKind_Scene:
	case LampArrayKind_Notification:
	case LampArrayKind_Wearable:
	case LampArrayKind_Furniture:
	case LampArrayKind_Art:
	case LampArrayKind_Headset:
	case LampArrayKind_Microphone:
	case LampArrayKind_Speaker: return SM_LIGHTING_PERIPHERAL;
	}
	return SM_LIGHTING_PERIPHERAL;
}

/* The standard HID attributes report is read-only and does not acquire Windows lighting control. */
static void read_hid_metadata(sm_lamp_slot* slot, const wchar_t* path)
{
	HANDLE probe = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (probe == INVALID_HANDLE_VALUE)
	{
		return;
	}
	HIDD_ATTRIBUTES attrs = {.Size = sizeof attrs};
	if (HidD_GetAttributes(probe, &attrs))
	{
		slot->vid = attrs.VendorID;
		slot->pid = attrs.ProductID;
	}
	PHIDP_PREPARSED_DATA data = NULL;
	if (HidD_GetPreparsedData(probe, &data))
	{
		HIDP_CAPS caps;
		HIDP_VALUE_CAPS value;
		USHORT count = 1;
		char report[SM_LAMP_FEATURE_BYTES] = {0};
		ULONG kind = 0;
		if (HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS && caps.FeatureReportByteLength != 0 &&
		    caps.FeatureReportByteLength <= sizeof report &&
		    HidP_GetSpecificValueCaps(HidP_Feature, SM_LAMP_USAGE_PAGE, 0, SM_LAMP_KIND_USAGE, &value, &count, data) ==
		        HIDP_STATUS_SUCCESS &&
		    count == 1)
		{
			report[0] = (char)value.ReportID;
			if (HidD_GetFeature(probe, report, caps.FeatureReportByteLength) &&
			    HidP_GetUsageValue(HidP_Feature, SM_LAMP_USAGE_PAGE, value.LinkCollection, SM_LAMP_KIND_USAGE, &kind,
			                       data, report, caps.FeatureReportByteLength) == HIDP_STATUS_SUCCESS)
			{
				slot->kind = lamp_kind((sm_lamp_kind)kind);
			}
		}
		HidD_FreePreparsedData(data);
	}
	CloseHandle(probe);
}

static bool lamp_connected(const sm_lamp_slot* slot)
{
	boolean connected = 0;
	return slot->lamp != NULL && SUCCEEDED(slot->lamp->lpVtbl->get_IsConnected(slot->lamp, &connected)) && connected;
}

static const char* lamp_problem(const sm_lamp_slot* slot)
{
	return slot->problem != NULL  ? slot->problem
	       : lamp_connected(slot) ? unavailable
	                              : "Lighting device disconnected. Rescan to find it again.";
}

static bool lamp_foreground(void)
{
	DWORD pid = 0;
	const HWND foreground = GetForegroundWindow();
	if (foreground != NULL)
	{
		(void)GetWindowThreadProcessId(foreground, &pid);
	}
	return pid == GetCurrentProcessId();
}

static bool lamp_ready(const sm_lamp_slot* slot)
{
	boolean available = 0;
	if (!lamp_connected(slot))
	{
		return false;
	}
	if (slot->availability == NULL)
	{
		return lamp_foreground();
	}
	return SUCCEEDED(slot->availability->lpVtbl->get_IsAvailable(slot->availability, &available)) && available;
}

static void finish_open(sm_lamp_slot* slot)
{
	sm_lamp_kind kind = LampArrayKind_Undefined;
	if (FAILED(slot->opening->lpVtbl->GetResults(slot->opening, &slot->lamp)) || slot->lamp == NULL)
	{
		slot->problem = "Windows could not open this lighting device. Reconnect it and rescan.";
		return;
	}
	if (FAILED(slot->lamp->lpVtbl->QueryInterface(slot->lamp, &lamp_availability_iid, (void**)&slot->availability)))
	{
		/* Pre-Windows 11 LampArray has no arbitration status; the OS still controls foreground access. */
		slot->availability = NULL;
	}
	if (SUCCEEDED(slot->lamp->lpVtbl->get_LampArrayKind(slot->lamp, &kind)))
	{
		slot->kind = lamp_kind(kind);
	}
	if (FAILED(slot->lamp->lpVtbl->get_HardwareVendorId(slot->lamp, &slot->vid)))
	{
		slot->vid = 0;
	}
	if (FAILED(slot->lamp->lpVtbl->get_HardwareProductId(slot->lamp, &slot->pid)))
	{
		slot->pid = 0;
	}
}

static bool write_lamp(sm_lamp_slot* slot, const sm_lighting_state* state)
{
	/* Scale the request rather than changing the user's system-wide brightness setting. */
	const uint32_t level = state->mode == SM_LIGHTING_SOLID_OFF ? 0 : state->brightness;
	const struct __x_ABI_CWindows_CUI_CColor color = {
		.A = 255,
		.R = (BYTE)((state->color.r * level + 50) / 100),
		.G = (BYTE)((state->color.g * level + 50) / 100),
		.B = (BYTE)((state->color.b * level + 50) / 100),
	};
	if (FAILED(slot->lamp->lpVtbl->SetColor(slot->lamp, color)))
	{
		slot->problem = "Windows could not set the lighting color.";
		return false;
	}
	slot->problem = NULL;
	slot->state = *state;
	slot->applied = true;
	return true;
}

static sm_lamp_slot* find_slot(const wchar_t* path)
{
	for (size_t i = 0; i < ARRAYSIZE(lamps.slots); ++i)
	{
		sm_lamp_slot* slot = &lamps.slots[i];
		if (path == NULL ? slot->id == NULL
		                 : slot->id != NULL && wcscmp(WindowsGetStringRawBuffer(slot->id, NULL), path) == 0)
		{
			return slot;
		}
	}
	return NULL;
}

static void close_search(const bool cancel)
{
	if (lamps.progress != NULL)
	{
		if (cancel)
		{
			(void)lamps.progress->lpVtbl->Cancel(lamps.progress);
		}
		lamps.progress->lpVtbl->Release(lamps.progress);
		lamps.progress = NULL;
	}
	if (lamps.search != NULL)
	{
		lamps.search->lpVtbl->Release(lamps.search);
		lamps.search = NULL;
	}
}

static void start_search(void)
{
	static const wchar_t class_name[] = L"Windows.Devices.Enumeration.DeviceInformation";
	HSTRING_HEADER header;
	HSTRING class_id;
	HSTRING selector = NULL;
	sm_device_statics* devices = NULL;
	if (lamps.search != NULL || GetTickCount64() < lamps.next_scan || !lamp_factory())
	{
		return;
	}
	lamps.next_scan = GetTickCount64() + SM_LAMP_OPEN_MS;
	lamps.search_deadline = lamps.next_scan;
	if (FAILED(WindowsCreateStringReference(class_name, ARRAYSIZE(class_name) - 1, &header, &class_id)) ||
	    FAILED(RoGetActivationFactory(class_id, &device_statics_iid, (void**)&devices)))
	{
		log_scan_error("Windows lighting device enumeration is unavailable.");
		return;
	}
	HRESULT hr = lamps.factory->lpVtbl->GetDeviceSelector(lamps.factory, &selector);
	if (SUCCEEDED(hr))
	{
		hr = devices->lpVtbl->FindAllAsyncAqsFilter(devices, selector, &lamps.search);
	}
	(void)WindowsDeleteString(selector);
	devices->lpVtbl->Release(devices);
	if (FAILED(hr) || lamps.search == NULL ||
	    FAILED(lamps.search->lpVtbl->QueryInterface(lamps.search, &async_info_iid, (void**)&lamps.progress)))
	{
		close_search(false);
		log_scan_error("Could not start Windows lighting device enumeration.");
	}
}

static bool describe_device(sm_device_info* info)
{
	static const sm_lighting_state initial = {.mode = SM_LIGHTING_SOLID_STATIC,
	                                          .color = {0, 180, 255, 0},
	                                          .brightness = 100};
	HSTRING id = NULL;
	UINT32 len = 0;
	if (FAILED(info->lpVtbl->get_Id(info, &id)))
	{
		log_scan_error("Could not read a Windows lighting device identity.");
		return false;
	}
	const wchar_t* path = WindowsGetStringRawBuffer(id, &len);
	sm_lamp_slot* slot = len != 0 && len < SM_LAMP_PATH_CHARS ? find_slot(path) : NULL;
	bool added = false;
	if (slot == NULL && len != 0 && len < SM_LAMP_PATH_CHARS)
	{
		slot = find_slot(NULL);
		if (slot != NULL)
		{
			slot->id = id;
			id = NULL;
			slot->state = initial;
			slot->kind = SM_LIGHTING_PERIPHERAL;
			slot->control = SM_LIGHTING_DISCOVERED;
			if (FAILED(info->lpVtbl->get_Name(info, &slot->name)))
			{
				log_scan_error("Could not read a Windows lighting device name.");
			}
			read_hid_metadata(slot, path);
			added = true;
		}
	}
	(void)WindowsDeleteString(id);
	if (slot == NULL)
	{
		log_scan_error("A Windows lighting device exceeded the device or identity length limit.");
		return false;
	}
	slot->seen = true;
	return added;
}

static bool finish_search(void)
{
	sm_device_list* devices = NULL;
	UINT32 count = 0;
	bool changed = false;
	bool complete = true;
	if (FAILED(lamps.search->lpVtbl->GetResults(lamps.search, &devices)) || devices == NULL)
	{
		log_scan_error("Windows did not return its lighting devices.");
		return false;
	}
	if (FAILED(devices->lpVtbl->get_Size(devices, &count)))
	{
		devices->lpVtbl->Release(devices);
		log_scan_error("Could not read the Windows lighting device count.");
		return false;
	}
	for (size_t i = 0; i < ARRAYSIZE(lamps.slots); ++i)
	{
		lamps.slots[i].seen = false;
	}
	for (UINT32 i = 0; i < count; ++i)
	{
		sm_device_info* info = NULL;
		if (FAILED(devices->lpVtbl->GetAt(devices, i, &info)) || info == NULL)
		{
			complete = false;
			log_scan_error("Could not read a Windows lighting device.");
			continue;
		}
		changed |= describe_device(info);
		info->lpVtbl->Release(info);
	}
	devices->lpVtbl->Release(devices);
	for (size_t i = 0; complete && i < ARRAYSIZE(lamps.slots); ++i)
	{
		if (!lamps.slots[i].seen && lamps.slots[i].id != NULL)
		{
			close_slot(&lamps.slots[i]);
			changed = true;
		}
	}
	return changed;
}

static bool poll_lamps(void)
{
	bool changed = false;
	if (lamps.progress != NULL)
	{
		AsyncStatus status = Error;
		const HRESULT hr = lamps.progress->lpVtbl->get_Status(lamps.progress, &status);
		if (SUCCEEDED(hr) && status == Completed)
		{
			changed = finish_search();
			close_search(false);
		}
		else if (FAILED(hr) || status != Started || GetTickCount64() >= lamps.search_deadline)
		{
			log_scan_error("Windows lighting device enumeration did not complete.");
			close_search(FAILED(hr) || status == Started);
		}
	}
	for (size_t i = 0; i < ARRAYSIZE(lamps.slots); ++i)
	{
		sm_lamp_slot* slot = &lamps.slots[i];
		if (slot->id == NULL || slot->control == SM_LIGHTING_DISCOVERED)
		{
			continue;
		}
		if (slot->progress != NULL)
		{
			AsyncStatus status = Error;
			const HRESULT hr = slot->progress->lpVtbl->get_Status(slot->progress, &status);
			if (SUCCEEDED(hr) && status == Started && GetTickCount64() < slot->deadline)
			{
				continue;
			}
			if (SUCCEEDED(hr) && status == Completed)
			{
				finish_open(slot);
			}
			else
			{
				slot->problem = SUCCEEDED(hr) && status == Started
				                    ? "Windows lighting connection timed out. Reconnect the device and rescan."
				                    : "Windows lighting connection failed. Reconnect the device and rescan.";
			}
			close_operation(slot, FAILED(hr) || status == Started);
		}
		if (slot->control == SM_LIGHTING_CONNECTING)
		{
			if (slot->problem == NULL && lamp_ready(slot) && lamp_foreground())
			{
				(void)write_lamp(slot, &slot->requested);
			}
			else if (slot->problem == NULL && lamp_connected(slot) && lamp_foreground() &&
			         GetTickCount64() < slot->deadline)
			{
				continue;
			}
			else if (slot->problem == NULL)
			{
				slot->problem = lamp_problem(slot);
			}
			if (slot->problem != NULL)
			{
				release_lamp(slot);
			}
		}
		else if (slot->lamp != NULL && !lamp_connected(slot))
		{
			slot->problem = lamp_problem(slot);
			release_lamp(slot);
			slot->applied = false;
		}
		const sm_lighting_control control = lamp_ready(slot) ? SM_LIGHTING_READY : SM_LIGHTING_UNAVAILABLE;
		if (slot->control != control)
		{
			slot->control = control;
			changed = true;
		}
	}
	return changed;
}

bool sm_win_lamp_poll(void)
{
	const bool changed = poll_lamps() || lamps.changed;
	lamps.changed = false;
	return changed;
}

void sm_win_lamp_stop(void)
{
	close_search(true);
	for (size_t i = 0; i < ARRAYSIZE(lamps.slots); ++i)
	{
		close_slot(&lamps.slots[i]);
	}
	if (lamps.factory != NULL)
	{
		lamps.factory->lpVtbl->Release(lamps.factory);
	}
	if (lamps.initialized)
	{
		RoUninitialize();
	}
	memset(&lamps, 0, sizeof lamps);
}

dd_status sm_win_lamp_snapshot(dd_arena* arena, sm_list* devices)
{
	lamps.changed |= poll_lamps();
	start_search();
	for (size_t i = 0; i < ARRAYSIZE(lamps.slots); ++i)
	{
		const sm_lamp_slot* slot = &lamps.slots[i];
		if (slot->id == NULL)
		{
			continue;
		}
		sm_lighting_device* dev = (sm_lighting_device*)sm_list_push(arena, devices);
		if (dev == NULL)
		{
			return DD_NO_MEMORY;
		}
		UINT32 len = 0;
		const wchar_t* raw = WindowsGetStringRawBuffer(slot->id, &len);
		dev->transport_path = sm_win_lighting_text(arena, raw, len);
		raw = WindowsGetStringRawBuffer(slot->name, &len);
		dev->name = len != 0 ? sm_win_lighting_text(arena, raw, len) : dd_string_cstr("Windows lighting device");
		char id[32];
		(void)snprintf(id, sizeof id, "lamp:%016" PRIx64, sm_identity(dev->transport_path));
		dev->id = sm_text(arena, id);
		if (dev->transport_path.len == 0 || dev->name.len == 0 || dev->id.len == 0)
		{
			return DD_NO_MEMORY;
		}
		dev->protocol = SM_LIGHTING_LAMP_ARRAY;
		dev->vendor_label = dd_string_cstr("Windows Dynamic Lighting");
		dev->max_brightness = 100;
		dev->control = slot->control;
		dev->kind = slot->kind;
		dev->vendor_id = slot->vid;
		dev->product_id = slot->pid;
		dev->state = slot->state;
		switch (slot->control)
		{
		case SM_LIGHTING_READY:
			dev->status_text = dd_string_cstr(slot->applied ? "Applied" : "Ready (color not read)");
			break;
		case SM_LIGHTING_CONNECTING: dev->status_text = dd_string_cstr(connecting); break;
		case SM_LIGHTING_UNAVAILABLE: dev->status_text = dd_string_cstr(lamp_problem(slot)); break;
		case SM_LIGHTING_DISCOVERED:
			dev->status_text = dd_string_cstr("Not controlled by SysMate. Apply to take control.");
			break;
		}
	}
	return DD_OK;
}

const char* sm_win_lamp_apply(const wchar_t* path, sm_lighting_device* device, const sm_lighting_state* state)
{
	sm_lamp_slot* slot = find_slot(path);
	if (slot == NULL)
	{
		return "Windows lighting device disconnected. Rescan to find it again.";
	}
	if (state->brightness > 100 || (state->mode != SM_LIGHTING_SOLID_STATIC && state->mode != SM_LIGHTING_SOLID_OFF))
	{
		return "Windows lighting supports only solid color, off and brightness from 0 to 100.";
	}
	if (!lamp_foreground())
	{
		return unavailable;
	}
	if (slot->control == SM_LIGHTING_CONNECTING)
	{
		device->busy = true;
		return "A lighting change for this device is already pending.";
	}
	if (!lamp_connected(slot))
	{
		release_lamp(slot);
		slot->applied = false;
		slot->requested = *state;
		open_slot(slot);
		if (slot->control != SM_LIGHTING_CONNECTING)
		{
			return slot->problem;
		}
		device->control = SM_LIGHTING_CONNECTING;
		device->status_text = dd_string_cstr(connecting);
		return NULL;
	}
	if (!lamp_ready(slot))
	{
		return unavailable;
	}
	if (!write_lamp(slot, state))
	{
		return slot->problem;
	}
	slot->control = SM_LIGHTING_READY;
	device->control = SM_LIGHTING_READY;
	device->state = *state;
	device->status_text = dd_string_cstr("Applied");
	return NULL;
}
