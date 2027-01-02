// Copyright (c) 2012- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

#pragma once

#include "Core/MemMap.h"

enum GEBufferFormat : uint8_t;

void __DisplayInit();
void __DisplayDoState(PointerWrap &p);
void __DisplayShutdown();

void Register_sceDisplay();

// Get information about the current framebuffer.
bool __DisplayGetFramebuf(PSPPointer<u8> *topaddr, u32 *linesize, GEBufferFormat *pixelFormat, int mode);
void __DisplaySetFramebuf(u32 topaddr, int linesize, int pixelformat, int sync);

// Whether to limit the frame rate to 30fps, from the setting and the compat flag.
bool __DisplayLimitTo30FPS();
// For that: when the GE should be done with a list that started at listStartTicks and would be done
// at doneTicks, so its frame goes up every other vblank. Returns doneTicks or later.
u64 __DisplayPaceFrameEnd(u64 listStartTicks, u64 doneTicks);
// How many times the game has switched to a different framebuffer, its real frame rate (headless's
// --frame-stats). Setting the same one again doesn't count.
int __DisplayGetFramebufChanges();

// Call this when resuming to avoid a small speedup burst
void __DisplaySetWasPaused();
// Called when the CPU starts running for a new host frame. Fast-forward skips flips until a refresh
// interval has passed since then.
void __DisplayStartHostFrame();

// The frame rate throttling is actually aiming for right now, after fast-forward, the alternative
// speeds, and the netplay/achievement restrictions have all had their say. 0 means unlimited.
int __DisplayGetFrameTimingLimit();

struct LagSyncStats {
	int sleeps = 0;
	double slept = 0.0;
	// Summed over the sleeps: how late they woke up for the time they were waiting for.
	double late = 0.0;
	// Times it started over, too far behind or ahead.
	int resets = 0;
	// Times it fell back to bursting.
	int bursts = 0;
	// The furthest behind the wall clock it was while pacing, in seconds (usually after loading a
	// state), and how many times it was more than 3 ms behind.
	double maxBehind = 0.0;
	int stalls = 0;
	bool bursting = false;
};
void __DisplayGetLagSyncStats(LagSyncStats *stats);

enum class LagSyncMode {
	OFF,
	PACING,
	// Fallen back to bursting, the host being nearly flat out.
	BURSTING,
};
LagSyncMode __DisplayGetLagSyncMode();
// How much faster than the PSP emulation runs at normal speed (see "Run at the display's 60 Hz").
// 1.0 normally. Safe to call from the audio thread.
double __DisplayGetHostSpeedRatio();
// How far emulation recently fell behind the wall clock while pacing, in seconds (a decaying peak).
double __DisplayGetLagSyncBehindPeak();
// Starts lag sync's clock over at its next sync. For when host time has passed without emulation
// running (the end of a boot: GPU init, the shader cache), which isn't a stall to catch up on.
void __DisplayRestartLagSyncClock();

void Register_sceDisplay_driver();
// The thread gets returnValue when the wait ends.
void __DisplayWaitForVblanks(const char* reason, int vblanks, bool callbacks = false, u32 returnValue = 0);

// Kinda hacky, but what can you do... we can't pass it through the jit etc.
struct DisplayLayoutConfig;
void __DisplaySetDisplayLayoutConfig(const DisplayLayoutConfig &config);
