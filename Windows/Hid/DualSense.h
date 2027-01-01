#pragma once

#include "Common/CommonWindows.h"
#include "Windows/Hid/HidInputDevice.h"

// Returns false and leaves the state alone if the report has no input data we understand, or if it's
// corrupt.
bool ParseDualSenseReport(const u8 *data, size_t size, HIDControllerState *state);

bool InitializeDualSense(HANDLE handle, int outReportSize);
bool ShutdownDualsense(HANDLE handle, int outReportSize);
bool DualSenseHasRumbleV2(HANDLE handle);
bool SetDualSenseRumble(HANDLE handle, int outReportSize, bool rumbleV2, u8 left, u8 right);
bool ReadDualSenseInput(HANDLE handle, HIDControllerState *state, int inReportSize);
