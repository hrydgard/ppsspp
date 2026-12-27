#pragma once

#include "Common/CommonWindows.h"

bool InitializeDualSense(HANDLE handle, int outReportSize);
bool ShutdownDualsense(HANDLE handle, int outReportSize);
bool DualSenseHasRumbleV2(HANDLE handle);
bool SetDualSenseRumble(HANDLE handle, int outReportSize, bool rumbleV2, u8 left, u8 right);
bool ReadDualSenseInput(HANDLE handle, HIDControllerState *state, int inReportSize);
