// This file in particular along with its header is public domain, use it for whatever you want.

#include <windows.h>
#include <hidsdi.h>
#include <setupapi.h>
#include <initguid.h>
#include <vector>

#include "Windows/Hid/HidInputDevice.h"
#include "Windows/Hid/SwitchPro.h"
#include "Windows/Hid/DualSense.h"
#include "Windows/Hid/DualShock.h"
#include "Windows/Hid/HidCommon.h"
#include "Common/CommonTypes.h"
#include "Common/TimeUtil.h"
#include "Common/Math/math_util.h"
#include "Common/Log.h"
#include "Common/Input/InputState.h"
#include "Common/Common.h"
#include "Common/System/NativeApp.h"
#include "Common/System/OSD.h"
#include "Core/KeyMap.h"
#include "Core/Config.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "Core/HLE/sceCtrl.h"

struct HidStickMapping {
	HidStickAxis stickAxis;
	InputAxis inputAxis;
};

// This is the same mapping as DInput etc.
static const HidStickMapping g_psStickMappings[] = {
	{HID_STICK_LX, JOYSTICK_AXIS_X},
	{HID_STICK_LY, JOYSTICK_AXIS_Y},
	{HID_STICK_RX, JOYSTICK_AXIS_Z},
	{HID_STICK_RY, JOYSTICK_AXIS_RZ},
};

struct HidTriggerMapping {
	HidTriggerAxis triggerAxis;
	InputAxis inputAxis;
};

static const HidTriggerMapping g_psTriggerMappings[] = {
	{HID_TRIGGER_L2, JOYSTICK_AXIS_LTRIGGER},
	{HID_TRIGGER_R2, JOYSTICK_AXIS_RTRIGGER},
};

struct HIDControllerInfo {
	u16 vendorId;
	u16 productId;
	HIDControllerType type;
	const char *name;
};

constexpr u16 SONY_VID = 0x054C;
constexpr u16 NINTENDO_VID = 0x57e;
constexpr u16 SWITCH_PRO_PID = 0x2009;
constexpr u16 DS4_WIRELESS = 0x0BA0;
constexpr u16 PS_CLASSIC = 0x0CDA;
constexpr u16 DUALSENSE_EDGE = 0x0DF2;

// We pick a few ones from here to support, let's add more later.
// https://github.com/ds4windowsapp/DS4Windows/blob/65609b470f53a4f832fb07ac24085d3e28ec15bd/DS4Windows/DS4Library/DS4Devices.cs#L126
static const HIDControllerInfo g_psInfos[] = {
	{SONY_VID, 0x05C4, HIDControllerType::DualShock, "DS4 v.1"},
	{SONY_VID, 0x09CC, HIDControllerType::DualShock, "DS4 v.2"},
	{SONY_VID, 0x0CE6, HIDControllerType::DualSense, "DualSense"},
	{SONY_VID, DUALSENSE_EDGE, HIDControllerType::DualSense, "DualSense Edge"},
	{SONY_VID, PS_CLASSIC, HIDControllerType::DualShock, "PS Classic"},
	{NINTENDO_VID, SWITCH_PRO_PID, HIDControllerType::SwitchPro, "Switch Pro"},
	// {PSSubType::DS4, DS4_WIRELESS},
	// {PSSubType::DS5, DUALSENSE_WIRELESS},
	// {PSSubType::DS5, DUALSENSE_EDGE_WIRELESS},
};

static const HIDControllerInfo *GetGamepadInfo(const HIDD_ATTRIBUTES &attr) {
	for (const auto &info : g_psInfos) {
		if (attr.VendorID == info.vendorId && attr.ProductID == info.productId) {
			return &info;
		}
	}
	return nullptr;
}

static HANDLE OpenFirstHIDController(std::unordered_set<std::wstring> &ignoreHidDevicePaths, HIDControllerType *subType, int *reportSize, int *outReportSize, const HIDControllerInfo **outInfo) {
	GUID hidGuid;
	HidD_GetHidGuid(&hidGuid);

	HDEVINFO deviceInfoSet = SetupDiGetClassDevs(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
	if (deviceInfoSet == INVALID_HANDLE_VALUE)
		return nullptr;

	SP_DEVICE_INTERFACE_DATA interfaceData;
	interfaceData.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA);

	for (DWORD i = 0; SetupDiEnumDeviceInterfaces(deviceInfoSet, nullptr, &hidGuid, i, &interfaceData); ++i) {
		DWORD requiredSize = 0;
		SetupDiGetDeviceInterfaceDetail(deviceInfoSet, &interfaceData, nullptr, 0, &requiredSize, nullptr);

		std::vector<BYTE> buffer(requiredSize);
		auto* detailData = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA>(buffer.data());
		detailData->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA);

		if (!SetupDiGetDeviceInterfaceDetail(deviceInfoSet, &interfaceData, detailData, requiredSize, nullptr, nullptr)) {
			continue;
		}

		std::wstring hidDevicePath = detailData->DevicePath;
		if (ignoreHidDevicePaths.find(hidDevicePath) != ignoreHidDevicePaths.end()) {
			continue;
		}

		HANDLE handle = CreateFile(detailData->DevicePath, GENERIC_READ | GENERIC_WRITE,
			FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (handle == INVALID_HANDLE_VALUE) {
			continue;
		}

		HIDD_ATTRIBUTES attr{sizeof(HIDD_ATTRIBUTES)};
		if (!HidD_GetAttributes(handle, &attr)) {
			CloseHandle(handle);
			continue;
		}

		const HIDControllerInfo *info = GetGamepadInfo(attr);
		*outInfo = info;
		if (!info) {
			CloseHandle(handle);
			ignoreHidDevicePaths.insert(hidDevicePath);
			continue;
		}

		*subType = info->type;
		INFO_LOG(Log::UI, "Found supported gamepad. PID: %04x", info->productId);
		HIDP_CAPS caps;
		PHIDP_PREPARSED_DATA preparsedData;

		HidD_GetPreparsedData(handle, &preparsedData);
		HidP_GetCaps(preparsedData, &caps);
		HidD_FreePreparsedData(preparsedData);

		*reportSize = caps.InputReportByteLength;
		*outReportSize = caps.OutputReportByteLength;

		INFO_LOG(Log::UI, "Initializing gamepad. out report size=%d", *outReportSize);
		bool result;
		switch (*subType) {
		case HIDControllerType::DualSense:
			result = InitializeDualSense(handle, *outReportSize);
			break;
		case HIDControllerType::DualShock:
			result = InitializeDualShock(handle, *outReportSize);
			break;
		case HIDControllerType::SwitchPro:
			result = InitializeSwitchPro(handle);
			break;
		}

		if (!result) {
			ERROR_LOG(Log::UI, "Controller initialization failed");
		}

		SetupDiDestroyDeviceInfoList(deviceInfoSet);
		return handle;
	}
	SetupDiDestroyDeviceInfoList(deviceInfoSet);
	return nullptr;
}

void HidInputDevice::AddSupportedDevices(std::set<u32> *deviceVIDPIDs) {
	for (const auto &info : g_psInfos) {
		const u32 vidpid = MAKELONG(info.vendorId, info.productId);
		deviceVIDPIDs->insert(vidpid);
	}
}

void HidInputDevice::Init() {}
void HidInputDevice::Shutdown() {
	if (controller_) {
		StopRumble();
		switch (subType_) {
		case HIDControllerType::DualShock:
			ShutdownDualShock(controller_, outReportSize_);
			break;
		case HIDControllerType::DualSense:
			ShutdownDualsense(controller_, outReportSize_);
			break;
		}
		CloseHandle(controller_);
		controller_ = nullptr;
	}
}

static void GetButtonInputMappings(HIDControllerType subType, const ButtonInputMapping **mappings, size_t *size) {
	if (subType == HIDControllerType::SwitchPro) {
		GetSwitchButtonInputMappings(mappings, size);
	} else {
		GetPSButtonInputMappings(mappings, size);
	}
}

void HidInputDevice::ReleaseInput() {
	if (controller_) {
		ReleaseAllKeys();
		// Reports will queue up until we start reading again.
		flushReports_ = true;
	}
}

void HidInputDevice::ReleaseAllKeys() {
	// Otherwise buttons that are still held when we start reading the pad again aren't sent.
	prevState_ = {};

	const ButtonInputMapping *buttonMappings = nullptr;
	size_t count = 0;
	GetButtonInputMappings(subType_, &buttonMappings, &count);
	for (size_t i = 0; i < count; i++) {
		const auto &mapping = buttonMappings[i];
		KeyInput key;
		key.deviceId = DeviceID(pad_);
		key.flags = KeyInputFlags::UP;
		key.keyCode = mapping.keyCode;
		NativeKey(key);
	}

	static const InputAxis allAxes[6] = {
		JOYSTICK_AXIS_X,
		JOYSTICK_AXIS_Y,
		JOYSTICK_AXIS_Z,
		JOYSTICK_AXIS_RZ,
		JOYSTICK_AXIS_LTRIGGER,
		JOYSTICK_AXIS_RTRIGGER,
	};

	for (const auto axisId : allAxes) {
		AxisInput axis;
		axis.deviceId = DeviceID(pad_);
		axis.axisId = axisId;
		axis.value = 0;
		NativeAxis(&axis, 1);
	}
}

InputDeviceID HidInputDevice::DeviceID(int pad) {
	return DEVICE_ID_PAD_0 + pad;
}

void HidInputDevice::Disconnect() {
	KeyMap::NotifyPadDisconnected(DeviceID(pad_));
	ReleaseAllKeys();
	CloseHandle(controller_);
	controller_ = nullptr;
	flushReports_ = false;
	rumbleLeft_ = 0;
	rumbleRight_ = 0;
	pollCount_ = POLL_FREQ;
}

void HidInputDevice::SetRumble(u8 left, u8 right) {
	if (left == rumbleLeft_ && right == rumbleRight_) {
		return;
	}
	SetDualSenseRumble(controller_, outReportSize_, rumbleV2_, left, right);
	rumbleLeft_ = left;
	rumbleRight_ = right;
}

void HidInputDevice::StopRumble() {
	if (controller_ && subType_ == HIDControllerType::DualSense) {
		SetRumble(0, 0);
	}
}

void HidInputDevice::UpdateRumble() {
	// Same rate limit as for XInput.
	const double now = time_now_d();
	if (now - lastRumbleTime_ < 1.0 / 64.0) {
		return;
	}
	lastRumbleTime_ = now;

	u8 left = 0;
	u8 right = 0;
	if (PSP_IsInited() && GetUIState() == UISTATE_INGAME && !Core_IsStepping()) {
		left = sceCtrlGetLeftVibration() >> 8;
		right = sceCtrlGetRightVibration() >> 8;
	}
	SetRumble(left, right);
}

int HidInputDevice::UpdateState() {
	const InputDeviceID deviceID = DeviceID(pad_);

	if (!g_Config.bAllowHIDInput) {
		// Don't keep the device open, or block the input thread reading it, when HID input is off.
		if (controller_) {
			StopRumble();
			Disconnect();
		}
		return 0;
	}

	if (!controller_) {
		// Poll for controllers from time to time.
		if (pollCount_ == 0) {
			pollCount_ = POLL_FREQ;
			const HIDControllerInfo *info{};
			HANDLE newController = OpenFirstHIDController(ignoreHidDevicePaths_, &subType_, &inReportSize_, &outReportSize_, &info);
			if (newController) {
				controller_ = newController;
				if (info) {
					name_ = info->name;
				}
				if (subType_ == HIDControllerType::DualSense) {
					rumbleV2_ = (info && info->productId == DUALSENSE_EDGE) || DualSenseHasRumbleV2(controller_);
				}
				KeyMap::NotifyPadConnected(deviceID, name_);
			}
		} else {
			pollCount_--;
		}
	}

	if (controller_) {
		if (flushReports_) {
			// Skip what happened while we weren't reading.
			HidD_FlushQueue(controller_);
			flushReports_ = false;
		}

		// The readers leave the state alone for reports they don't understand.
		HIDControllerState state = prevState_;
		bool result = false;
		const ButtonInputMapping *buttonMappings = nullptr;
		size_t buttonMappingsSize = 0;
		GetButtonInputMappings(subType_, &buttonMappings, &buttonMappingsSize);
		if (subType_ == HIDControllerType::DualShock) {
			result = ReadDualShockInput(controller_, &state, inReportSize_);
		} else if (subType_ == HIDControllerType::DualSense) {
			result = ReadDualSenseInput(controller_, &state, inReportSize_);
		} else if (subType_ == HIDControllerType::SwitchPro) {
			result = ReadSwitchProInput(controller_, &state);
		}

		if (result) {
			// Process the input and generate input events.
			const u32 downMask = state.buttons & (~prevState_.buttons);
			const u32 upMask = (~state.buttons) & prevState_.buttons;

			for (u32 i = 0; i < buttonMappingsSize; i++) {
				const ButtonInputMapping &mapping = buttonMappings[i];
				if (downMask & mapping.button) {
					KeyInput key;
					key.deviceId = deviceID;
					key.flags = KeyInputFlags::DOWN;
					key.keyCode = mapping.keyCode;
					NativeKey(key);
				}
				if (upMask & mapping.button) {
					KeyInput key;
					key.deviceId = deviceID;
					key.flags = KeyInputFlags::UP;
					key.keyCode = mapping.keyCode;
					NativeKey(key);
				}
			}

			for (const auto &mapping : g_psStickMappings) {
				if (state.stickAxes[mapping.stickAxis] != prevState_.stickAxes[mapping.stickAxis]) {
					AxisInput axis;
					axis.deviceId = deviceID;
					axis.axisId = mapping.inputAxis;
					axis.value = (float)state.stickAxes[mapping.stickAxis] * (1.0f / 128.0f);
					NativeAxis(&axis, 1);
				}
			}

			for (const auto &mapping : g_psTriggerMappings) {
				if (state.triggerAxes[mapping.triggerAxis] != prevState_.triggerAxes[mapping.triggerAxis]) {
					AxisInput axis;
					axis.deviceId = deviceID;
					axis.axisId = mapping.inputAxis;
					axis.value = (float)state.triggerAxes[mapping.triggerAxis] * (1.0f / 255.0f);
					NativeAxis(&axis, 1);
				}
			}

			if (state.accValid) {
				NativeAccelerometer(state.accelerometer[0], state.accelerometer[1], state.accelerometer[2]);
			}

			if (subType_ == HIDControllerType::DualSense) {
				UpdateRumble();
			}

			prevState_ = state;
			return UPDATESTATE_NO_SLEEP;  // The ReadFile sleeps for us, effectively.
		} else {
			INFO_LOG(Log::System, "Failed to read controller - assuming disconnected.");
			// might have been disconnected. retry later.
			Disconnect();
		}
	}
	return 0;
}
