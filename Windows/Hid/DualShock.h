#pragma once

#include <cstring>

#include "Common/CommonWindows.h"
#include "Windows/Hid/HidCommon.h"
#include "Windows/Hid/HidInputDevice.h"

enum PSDPadButton : u32 {
	PS_DPAD_UP = 1, // These dpad ones are not real, we convert from hat switch format.
	PS_DPAD_DOWN = 2,
	PS_DPAD_LEFT = 4,
	PS_DPAD_RIGHT = 8,
};

enum PSHIDButton : u32 {
	PS_BTN_SQUARE = 16,
	PS_BTN_CROSS = 32,
	PS_BTN_TRIANGLE = 64,
	PS_BTN_CIRCLE = 128,

	PS_BTN_L1 = (1 << 8),
	PS_BTN_R1 = (1 << 9),
	PS_BTN_L2 = (1 << 10),
	PS_BTN_R2 = (1 << 11),
	PS_BTN_SHARE = (1 << 12),
	PS_BTN_OPTIONS = (1 << 13),
	PS_BTN_L3 = (1 << 14),
	PS_BTN_R3 = (1 << 15),
	PS_BTN_PS_BUTTON = (1 << 16),
	PS_BTN_TOUCHPAD = (1 << 17),
};

inline u32 DecodePSHatSwitch(u8 dpad) {
	u32 buttons = 0;
	if (dpad == 0 || dpad == 1 || dpad == 7) {
		buttons |= PS_DPAD_UP;
	}
	if (dpad == 1 || dpad == 2 || dpad == 3) {
		buttons |= PS_DPAD_RIGHT;
	}
	if (dpad == 3 || dpad == 4 || dpad == 5) {
		buttons |= PS_DPAD_DOWN;
	}
	if (dpad == 5 || dpad == 6 || dpad == 7) {
		buttons |= PS_DPAD_LEFT;
	}
	return buttons;
}

struct DualShockInputReport {
	u8 lx;
	u8 ly;
	u8 rx;
	u8 ry;
	u8 buttons[3];  // note, starts at 5 so not aligned
	u8 l2_analog;
	u8 r2_analog;
	// The basic Bluetooth report ends here. The others have battery, motion and all kinds of stuff.
};

// Returns false and leaves the state alone if the report has no input data we understand.
// Inline so that the unit tests can use it.
inline bool ParseDualShockReport(const u8 *data, size_t size, HIDControllerState *state) {
	if (size < 1) {
		return false;
	}

	size_t offset;
	if (data[0] == 0x01) {
		// USB, or the basic Bluetooth report.
		offset = 1;
	} else if (data[0] >= 0x11 && data[0] <= 0x19) {
		// Extended Bluetooth reports. The pad switches to these when any program (Steam, for example)
		// asks for it. There are two more header bytes, and the top bit of the first one says if there's
		// input data. Same check as in SDL.
		if (size < 2 || !(data[1] & 0x80)) {
			return false;
		}
		offset = 3;
	} else {
		return false;
	}

	DualShockInputReport report;
	if (size < offset + sizeof(report)) {
		return false;
	}
	memcpy(&report, data + offset, sizeof(report));

	// Center the sticks.
	state->stickAxes[HID_STICK_LX] = report.lx - 128;
	state->stickAxes[HID_STICK_LY] = report.ly - 128;
	state->stickAxes[HID_STICK_RX] = report.rx - 128;
	state->stickAxes[HID_STICK_RY] = report.ry - 128;

	// Copy over the triggers.
	state->triggerAxes[HID_TRIGGER_L2] = report.l2_analog;
	state->triggerAxes[HID_TRIGGER_R2] = report.r2_analog;

	state->accValid = false;

	// The top 6 bits of the last byte are a frame counter.
	u32 buttons = report.buttons[0] | (report.buttons[1] << 8) | ((report.buttons[2] & 3) << 16);

	// Clear out and re-fill the DPAD, it's a hat switch.
	buttons &= ~0xF;
	buttons |= DecodePSHatSwitch(report.buttons[0] & 0xF);

	state->buttons = buttons;
	return true;
}

bool InitializeDualShock(HANDLE handle, int outReportSize);
bool ShutdownDualShock(HANDLE handle, int outReportSize);
bool ReadDualShockInput(HANDLE handle, HIDControllerState *state, int inReportSize);
void GetPSButtonInputMappings(const ButtonInputMapping **mappings, size_t *size);
