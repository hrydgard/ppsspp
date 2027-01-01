// This file in particular along with its cpp file is public domain, use it for whatever you want.

// Internal common header for Hid input stuff.

#pragma once

#include <set>
#include <unordered_set>

#include "Common/CommonTypes.h"
#include "Common/Input/InputState.h"
#include "Windows/InputDevice.h"
#include "Common/CommonWindows.h"

enum class HIDControllerType {
	DualShock,
	DualSense,
	SwitchPro,
};

struct HIDControllerState {
	// Analog sticks
	s8 stickAxes[4];  // LX LY RX RY
	// Analog triggers
	u8 triggerAxes[2];
	// Buttons. Here the mapping is specific to the controller type and resolved
	// later.
	u32 buttons;  // Bitmask, PSButton enum

	bool accValid = false;
	bool gyroValid = false;
	float accelerometer[3];  // X, Y, Z
	float gyro[3];

	// How many more extended Bluetooth reports had a good CRC than a bad one (DualShock 4 only).
	int validCRCs = 0;
};

struct ButtonInputMapping {
	u32 button;
	InputKeyCode keyCode;
};

// Supports a few specific HID input devices, namely DualShock and DualSense.
// More may be added later. Just picks the first one available, for now.
class HidInputDevice : public InputDevice {
public:
	void Init() override;
	int UpdateState() override;
	void Shutdown() override;
	void StopRumble() override;
	void ReleaseInput() override;

	static void AddSupportedDevices(std::set<u32> *deviceVIDPIDs);
	bool HasAccelerometer() const override {
		switch (subType_) {
		case HIDControllerType::DualSense:
		case HIDControllerType::SwitchPro:
			return true;
		default:
			break;
		}
		return false;
	}
private:
	void ReleaseAllKeys();
	void Disconnect();
	void UpdateRumble();
	void SetRumble(u8 left, u8 right);
	InputDeviceID DeviceID(int pad);
	HIDControllerState prevState_{};
	HIDControllerType subType_{};
	HANDLE controller_ = nullptr;
	std::string name_;
	std::unordered_set<std::wstring> ignoreHidDevicePaths_;
	int pad_ = 0;
	int pollCount_ = 0;
	int inReportSize_ = 0;
	int outReportSize_ = 0;
	bool flushReports_ = false;
	bool rumbleV2_ = false;
	u8 rumbleLeft_ = 0;
	u8 rumbleRight_ = 0;
	double lastRumbleTime_ = 0.0;
	enum {
		POLL_FREQ = 709,  // a prime number.
	};
};
