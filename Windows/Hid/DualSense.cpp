// Some info from
// https://controllers.fandom.com/wiki/Sony_DualSense
// https://github.com/ds4windowsapp/DS4Windows/blob/65609b470f53a4f832fb07ac24085d3e28ec15bd/DS4Windows/DS4Library/InputDevices/DualSenseDevice.cs#L905

// Bluetooth information
// When connecting via bluetooth, outReportSize is 547. However, you can send a smaller 78-byte format instead,
// and if you do, you'll get smaller reports back. They are organized more like the USB messages.

#include <cstring>

#include "Common/CommonWindows.h"

#include <hidsdi.h>

#include "Windows/Hid/DualShock.h"
#include "Windows/Hid/DualSense.h"
#include "Windows/Hid/HidInputDevice.h"
#include "Windows/Hid/HidCommon.h"

// The extended Bluetooth report has the same layout, but with one more header byte.
struct DualSenseInputReport {
	u8 reportId;

	u8 lx;
	u8 ly;
	u8 rx;
	u8 ry;

	u8 l2_analog;
	u8 r2_analog;

	u8 frameCounter;  // 7

	u8 buttons[3];  // 8-10
	u8 pad[5];  // 11,12,13,14,15

	s16 gyroscope[3];
	s16 accelerometer[3];

	// There's more stuff after here.
};
static_assert(sizeof(DualSenseInputReport) == 28);

#pragma pack(push,1)
struct DualSenseOutputReport {
	u8 reportId;
	u8 flags1;
	u8 flags2;
	u8 rumbleRight;
	u8 rumbleLeft;
	u8 audio[4];
	u8 muteLED;  // 9
	u8 micMute;  // 10
	u8 other[28];
	u8 flags3;  // 39
	u8 other2[2];
	u8 lightbarSetup;  // 42
	u8 brightness;
	u8 playerLights;
	u8 lightbarRed;
	u8 lightbarGreen;
	u8 lightbarBlue;
};
static_assert(sizeof(DualSenseOutputReport) == 48);

static void FillDualSenseOutputReport(DualSenseOutputReport *report, bool lightsOn) {
	report->reportId = 2;
	report->flags1 = 0x0C;
	report->flags2 = 0x15;
	report->flags3 = 0x03;  // Enable brightness and lightbarSetup.
	report->muteLED = 0;
	// Turn on the lights.
	report->playerLights = lightsOn ? 1 : 0;
	report->lightbarSetup = 2;  // Fade out the blue startup light, so that our color shows.
	report->brightness = lightsOn ? 0 : 2;  // 0 = high, 1 = medium, 2 = low
	report->lightbarRed = lightsOn ? LED_R : 0;
	report->lightbarGreen = lightsOn ? LED_G : 0;
	report->lightbarBlue = lightsOn ? LED_B : 0;
}

bool ParseDualSenseReport(const u8 *data, size_t size, HIDControllerState *state) {
	if (size < 1) {
		return false;
	}

	DualSenseInputReport report;
	if (data[0] == 0x01 && (size == 10 || size == SONY_BT_REPORT_SIZE)) {
		// Basic Bluetooth report (Windows may pad it). We get these if the pad hasn't switched to the
		// extended ones, for example if our initialization failed. Same size check as in SDL.
		DualShockInputReport basicReport;
		memcpy(&basicReport, data + 1, sizeof(basicReport));
		ApplyDualShockReport(basicReport, state);
		return true;
	} else if (data[0] == 0x01 && size >= sizeof(report)) {
		// USB.
		memcpy(&report, data, sizeof(report));
	} else if (data[0] == 0x31 && size >= SONY_BT_REPORT_SIZE) {
		// Extended Bluetooth report.
		if (!CheckSonyBTInputCRC(data)) {
			return false;
		}
		memcpy(&report, data + 1, sizeof(report));
	} else {
		return false;
	}

	// Center the sticks.
	state->stickAxes[HID_STICK_LX] = report.lx - 128;
	state->stickAxes[HID_STICK_LY] = report.ly - 128;
	state->stickAxes[HID_STICK_RX] = report.rx - 128;
	state->stickAxes[HID_STICK_RY] = report.ry - 128;

	// Copy over the triggers.
	state->triggerAxes[HID_TRIGGER_L2] = report.l2_analog;
	state->triggerAxes[HID_TRIGGER_R2] = report.r2_analog;

	const float accelScale = (1.0f / 8192.0f) * 9.81f;
	// We need to remap the axes a bit.
	state->accValid = true;
	state->accelerometer[0] = -report.accelerometer[2] * accelScale;
	state->accelerometer[1] = -report.accelerometer[0] * accelScale;
	state->accelerometer[2] = report.accelerometer[1] * accelScale;

	u32 buttons = report.buttons[0] | (report.buttons[1] << 8) | (report.buttons[2] << 16);

	// Clear out and re-fill the DPAD, it's a hat switch.
	buttons &= ~0xF;
	buttons |= DecodePSHatSwitch(report.buttons[0] & 0xF);

	state->buttons = buttons;
	return true;
}

// 48 bytes on the DualSense, probably 64 on the DualSense Edge.
static bool IsUSBOutReportSize(int outReportSize) {
	return outReportSize >= (int)sizeof(DualSenseOutputReport) && outReportSize <= 64;
}

static bool SendReport(HANDLE handle, const DualSenseOutputReport &report, int outReportSize) {
	if (IsUSBOutReportSize(outReportSize)) {
		// USB case: Just write the struct, zero-padded to the size that Windows expects.
		u8 buffer[64]{};
		memcpy(buffer, &report, sizeof(report));
		return WriteReport(handle, buffer, outReportSize);
	} else if (outReportSize >= 547) {
		_dbg_assert_(outReportSize == 547);
		// BT case. Not as fun! NOTE: We use the small size method.
		std::vector<uint8_t> buffer;
		buffer.resize(78);

		// 1. Report ID 0x31 is required for Extended Features (Rumble/LED) over BT
		buffer[0] = 0x31;
		// 2. Bluetooth Header: 0x02 sets the "tag" for the controller to process the report
		buffer[1] = 0x02;

		// We skip report.reportId because buffer[0] is already 0x31
		// Copy everything after reportId into buffer starting at index 2
		memcpy(&buffer[2], (uint8_t*)&report + 1, sizeof(DualSenseOutputReport) - 1);

		// Calculate CRC over the first 74 bytes (0 to 73)
		// This function includes the 0xA2 "hidden" seed internally
		uint32_t crc = ComputeSonyBTCRC(SONY_BT_OUTPUT_HEADER, buffer.data(), 74);

		// Append CRC in Little Endian
		memcpy(buffer.data() + 74, &crc, 4);
		return WriteReport(handle, buffer.data(), buffer.size());
	} else {
		ERROR_LOG(Log::System, "SendReport: Unexpected outReportSize: %d", outReportSize);
		return false;
	}
}

// Sends initialization packet to DualSense
bool InitializeDualSense(HANDLE handle, int outReportSize) {
	DualSenseOutputReport report{};
	FillDualSenseOutputReport(&report, true);
	return SendReport(handle, report, outReportSize);
}

bool ShutdownDualsense(HANDLE handle, int outReportSize) {
	if (!IsUSBOutReportSize(outReportSize)) {
		return false;
	}
	DualSenseOutputReport report{};
	FillDualSenseOutputReport(&report, false);
	return SendReport(handle, report, outReportSize);
}

// Firmware 2.24 and newer has a second rumble mode that feels like a regular motor (the Edge always
// has it). Same check as in SDL.
bool DualSenseHasRumbleV2(HANDLE handle) {
	u8 data[64]{};
	data[0] = 0x20;  // Firmware info
	if (!HidD_GetFeature(handle, data, sizeof(data))) {
		// Assume that it's up to date.
		return true;
	}
	const int version = data[44] | (data[45] << 8);
	return version == 0 || version >= 0x0224;
}

// Leaves the light flags at zero, so the lights stay as they are.
bool SetDualSenseRumble(HANDLE handle, int outReportSize, bool rumbleV2, u8 left, u8 right) {
	DualSenseOutputReport report{};
	report.reportId = 2;
	report.flags1 = 0x02;  // Use the motors for rumble instead of audio haptics.
	if (rumbleV2) {
		report.flags3 = 0x04;
	} else {
		report.flags1 |= 0x01;
		// The old mode is stronger.
		left >>= 1;
		right >>= 1;
	}
	report.rumbleLeft = left;
	report.rumbleRight = right;
	return SendReport(handle, report, outReportSize);
}

bool ReadDualSenseInput(HANDLE handle, HIDControllerState *state, int inReportSize) {
	if (inReportSize > 1024) {
		return false;
	}
	BYTE inputReport[1024]{};

	DWORD bytesRead = 0;
	if (!ReadFile(handle, inputReport, inReportSize, &bytesRead, nullptr)) {
		const u32 error = GetLastError();
		return false;
	}

	if (!ParseDualSenseReport(inputReport, bytesRead, state)) {
		// Not a disconnect. Keep the previous state.
		DEBUG_LOG(Log::System, "DualSense: Ignoring report %02x, %d bytes", inputReport[0], (int)bytesRead);
	}
	return true;
}
