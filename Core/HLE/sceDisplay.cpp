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

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <vector>

// TODO: Move this somewhere else, cleanup.
#ifndef _WIN32
#include <unistd.h>
#include <sys/time.h>
#endif

#include "Common/Data/Text/I18n.h"
#include "Common/Data/Text/StringWriter.h"
#include "Common/Profiler/Profiler.h"
#include "Common/System/System.h"
#include "Common/System/OSD.h"
#include "Common/Serialize/Serializer.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/Serialize/SerializeMap.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/CoreTiming.h"
#include "Core/CoreParameter.h"
#include "Core/FrameTiming.h"
#include "Core/Reporting.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/ErrorCodes.h"
#include "Core/HLE/FunctionWrappers.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HLE/sceKernel.h"
#include "Core/HLE/sceNet.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/HLE/scePower.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceKernelInterrupt.h"
#include "Core/HW/Display.h"
#include "Core/Util/PPGeDraw.h"
#include "Core/RetroAchievements.h"
#include "Core/ControlMapper.h"

#include "GPU/GPU.h"
#include "GPU/GPUState.h"
#include "GPU/GPUCommon.h"
#include "GPU/Common/FramebufferManagerCommon.h"
#include "GPU/Common/PostShader.h"
#include "GPU/Debugger/Record.h"

#if PPSSPP_PLATFORM(SWITCH)
#include <switch.h>
// Missing usleep in the toolchain
#define usleep(n) svcSleepThread((_s64)n * 1000)
#endif

struct FrameBufferState {
	u32 topaddr;
	GEBufferFormat fmt;
	int stride;
};

struct WaitVBlankInfo {
	WaitVBlankInfo(u32 tid) : threadID(tid), vcountUnblock(1) {}
	WaitVBlankInfo(u32 tid, int vcount) : threadID(tid), vcountUnblock(vcount) {}
	SceUID threadID;
	// Number of vcounts to block for.
	int vcountUnblock;

	void DoState(PointerWrap &p) {
		auto s = p.Section("WaitVBlankInfo", 1);
		if (!s)
			return;

		Do(p, threadID);
		Do(p, vcountUnblock);
	}
};

// STATE BEGIN
static FrameBufferState framebuf;
static FrameBufferState latchedFramebuf;
static bool framebufIsLatched;

static int enterVblankEvent = -1;
static int leaveVblankEvent = -1;
// Threads whose vblank wait is over, released a little after the vblank. They're released inside
// the interrupt now (see hleEnterVblank), so this only fills from a state saved with some pending.
static int vblankWakeEvent = -1;
static std::vector<SceUID> vblankWakePending;
static int afterFlipEvent = -1;
static int lagSyncEvent = -1;

// Lag sync keeps emulated time in step with the wall clock: lagSyncEmuBase (emulated us) was reached at
// lagSyncRealBase, and each sync waits for the wall clock to catch up from there.
static double lagSyncRealBase = 0.0;
static u64 lagSyncEmuBase = 0;
static float lagSyncScale = 1.0f;
// Added to lag sync's goals so that flips land at a fixed phase of the host's vblanks (see
// AlignLagSyncToHostVblank).
static double lagSyncAlignOffset = 0.0;
// Take the base at the next sync. Set where host time passes before emulation runs again (the rest
// of a boot or of a state load), which isn't emulation falling behind and mustn't be caught up.
static bool lagSyncRebase = false;
static bool lagSyncScheduled = false;
static const int LAG_SYNC_INTERVAL_US = 1000;
// Further behind than this (a pause, or loading), start over from now instead of catching up. Like the
// frame throttle's limit, it lets the odd slow frame be made up for.
static const double LAG_SYNC_MAX_BEHIND = 0.1;
// Only sleep once this far ahead, which keeps it to a few hundred wakeups a second.
static const double LAG_SYNC_MIN_SLEEP = 0.002;
// How late the OS wakes a lag sync sleep, on average. Sleeps ask for that much less.
static double lagSyncWakeLate = 0.0;

// Pacing every millisecond only pays while there's time to spare. A host that's nearly flat out paces
// per frame instead (bursting, with the frame throttle's waits, as without lag sync), and goes back
// once it has time to spare again. Measured over windows of wall time: the share of it
// spent waiting, either in lag sync or in the frame throttle.
static bool lagSyncBursting = false;
static double lagSyncWindowStart = 0.0;
static double lagSyncWindowIdle = 0.0;
static int lagSyncIdleWindows = 0;
static const double LAG_SYNC_WINDOW = 1.0;
static const double LAG_SYNC_BURST_BELOW = 0.10;
static const double LAG_SYNC_PACE_ABOVE = 0.25;
static const int LAG_SYNC_PACE_WINDOWS = 2;
static LagSyncStats lagSyncStats;
// How far emulation recently fell behind the wall clock while pacing, a stall in a busy frame for
// example. The audio buffer needs that much room on top. The most over the last few seconds, so
// stalls that recur keep it up while a single long one (loading a state) is soon forgotten.
// Read from the audio thread.
static const int LAG_SYNC_BEHIND_SECONDS = 5;
static double lagSyncBehind[LAG_SYNC_BEHIND_SECONDS]{};
static int lagSyncBehindSecond = 0;
static double lagSyncBehindSecondStart = 0.0;
static std::atomic<int> lagSyncBehindPeakUs{};

static int numSkippedFrames;
static bool hasSetMode;
static int resumeMode;
static int holdMode;
static int brightnessLevel;
static int mode;
static int width;
static int height;
static bool wasPaused;
static bool flippedThisFrame;

static int framerate;

// 1.001f to compensate for the classic 59.94 NTSC framerate that the PSP seems to have.
// Host time, so with "Run at the display's 60 Hz" it's the display's refresh period instead.
static double timePerVblank;
// How much faster than the PSP emulation runs at normal speed: above 1 with "Run at the display's
// 60 Hz". Read by the audio mixers, on the audio thread.
static std::atomic<double> hostSpeedRatio{ 1.0 };

// Don't include this in the state, time increases regardless of state.
static double curFrameTime;
static double lastFrameTime;
static double nextFrameTime;
static int numVBlanksSinceFlip;
// Host time when emulation of the current host frame started, for the fast-forward flip limiter in
// __DisplayFlip. Reset on boot, so the first flip of a new game isn't compared against a timestamp
// from whatever ran before.
static double hostFrameStartTime;
// The real time each frame took, waits for the GPU included, averaged over a window of host frames
// (a single one is too noisy: with frames in flight, the GPU wait doesn't land in every host frame).
constexpr double FRAME_TIME_WINDOW = 0.25;
static double frameTimeWindowStart;
static int frameTimeWindowFrames;
static double frameTimePerFrame;
// Host time the next frame may start at, to cap fast-forward speed when flips are skipped.
static double fastForwardNextTime;
// 2000%.
constexpr double FAST_FORWARD_SKIP_FLIP_MAX_SPEED = 20.0;

const int PSP_DISPLAY_MODE_LCD = 0;

std::vector<WaitVBlankInfo> vblankWaitingThreads;
// Key is the callback id it was for, or if no callback, the thread id.
// Value is the goal vcount number (in case the callback takes >= 1 vcount to return.)
std::map<SceUID, int> vblankPausedWaits;

// STATE END

// The vblank ends ~818us after its interrupt, early in line 14 (pspautotests display/vblankphase;
// display/vblanklen measures 730-740us from sceDisplayWaitVblankStart returning).
const double vblankMs = 0.818;
// These are guesses based on tests.
const double vsyncStartMs = 0.5925;
const double vsyncEndMs = 0.7265;
double frameMs;

enum {
	PSP_DISPLAY_SETBUF_IMMEDIATE = 0,
	PSP_DISPLAY_SETBUF_NEXTFRAME = 1
};

// What the vblank interrupt costs the CPU: with no handler, and around the handlers when there are
// some (pspautotests display/vblankphase).
static const int VBLANK_NO_HANDLER_US = 66;
static const int VBLANK_HANDLER_ENTRY_US = 29;
static const int VBLANK_HANDLER_EXIT_US = 40;

// For the "max 60 fps" setting.
static int lastFlipsTooFrequent = 0;
static u64 lastFlipCycles = 0;
static u64 nextFlipCycles = 0;

// For limiting the frame rate to 30fps. Not saved: after a load, pacing starts over.
static u64 lastVblankTicks = 0;
// When the GE was done with the last frame, paced or not. 0 when there's none yet.
static u64 pacedFrameDoneTicks = 0;
static bool flippedSincePacedFrame = false;
// Times the game switched to a different framebuffer: its real frame rate, for headless's
// --frame-stats. Setting the same buffer again (some games do it every vblank) doesn't count.
static u32 lastSetTopaddr = 0;
static int framebufChanges = 0;
// How far past a vblank a paced frame is done.
static const double PACE_MARGIN_MS = 1.0;

void hleEnterVblank(u64 userdata, int cyclesLate);
void hleLeaveVblank(u64 userdata, int cyclesLate);
static void hleVblankWake(u64 userdata, int cyclesLate);
void hleAfterFlip(u64 userdata, int cyclesLate);
void hleLagSync(u64 userdata, int cyclesLate);

void __DisplayVblankBeginCallback(SceUID threadID, SceUID prevCallbackId);
void __DisplayVblankEndCallback(SceUID threadID, SceUID prevCallbackId);

void __DisplayFlip(int cyclesLate);
static void __DisplaySetFramerate(void);

static bool UseAutoFrameSkip() {
	return g_Config.bAutoFrameSkip && !g_Config.bSkipBufferEffects;
}

static bool UseLagSync() {
	return g_Config.bForceLagSync && !UseAutoFrameSkip();
}

// Whether lag sync should be pacing right now: on, and not fallen back to bursts.
static bool WantLagSyncPacing() {
	return UseLagSync() && !lagSyncBursting;
}

static void ResetLagSyncBase() {
	lagSyncRealBase = time_now_d();
	lagSyncEmuBase = CoreTiming::GetGlobalTimeUs();
	lagSyncAlignOffset = 0.0;
	g_frameTiming.ResetVblankAlignment();
}

// Where in the host's refresh period the frame throttle wakes up to present, as a fraction of the
// period after a vblank (see FrameTiming::AlignToHostVblank). Shortly after a vblank leaves the most
// room before the next one.
constexpr double VBLANK_PHASE = 0.15;
// The same for lag sync. A flip there can come up to LAG_SYNC_MIN_SLEEP plus a sync interval (3 ms)
// before its goal, so the goal is later in the period, to keep the flip after the vblank: at least
// LAG_SYNC_MIN_VBLANK_PHASE (seconds), which matters at 120 Hz.
constexpr double LAG_SYNC_VBLANK_PHASE = 0.3;
constexpr double LAG_SYNC_MIN_VBLANK_PHASE = 0.0035;

// Called at a flip while lag sync paces: moves its schedule so the flip's goal lands at a fixed phase
// of the host's vblanks, like the frame throttle's wait. The offset changes slowly as the rates
// drift apart, and by a whole period when the alignment moves.
static void AlignLagSyncToHostVblank() {
	if (lagSyncRebase) {
		// The base is about to be set again.
		return;
	}
	const double emulated = (double)(CoreTiming::GetGlobalTimeUs() - lagSyncEmuBase) / 1000000.0;
	const double goal = lagSyncRealBase + emulated * lagSyncScale;
	lagSyncAlignOffset = g_frameTiming.AlignToHostVblank(goal, timePerVblank, LAG_SYNC_VBLANK_PHASE, LAG_SYNC_MIN_VBLANK_PHASE) - goal;
}

static void UpdateLagSyncBehind(double behind, double now) {
	if (now - lagSyncBehindSecondStart >= 1.0) {
		// A long gap (a pause) skips seconds, which all count as quiet.
		const int seconds = std::min((int)(now - lagSyncBehindSecondStart), LAG_SYNC_BEHIND_SECONDS);
		for (int i = 0; i < seconds; i++) {
			lagSyncBehindSecond = (lagSyncBehindSecond + 1) % LAG_SYNC_BEHIND_SECONDS;
			lagSyncBehind[lagSyncBehindSecond] = 0.0;
		}
		lagSyncBehindSecondStart = now;
	}
	lagSyncBehind[lagSyncBehindSecond] = std::max(lagSyncBehind[lagSyncBehindSecond], behind);
	double peak = 0.0;
	for (double b : lagSyncBehind) {
		peak = std::max(peak, b);
	}
	lagSyncBehindPeakUs.store((int)(peak * 1000000.0), std::memory_order_relaxed);
	lagSyncStats.maxBehind = std::max(lagSyncStats.maxBehind, behind);
	if (behind > 0.003) {
		lagSyncStats.stalls++;
	}
}

static void ResetLagSyncWindow(double now) {
	lagSyncWindowStart = now;
	lagSyncWindowIdle = 0.0;
}

// Starts or stops lag sync to match the setting.
static void ScheduleLagSync() {
	CoreTiming::UnscheduleEvent(lagSyncEvent, 0);
	if (!UseLagSync()) {
		lagSyncBursting = false;
	}
	lagSyncScheduled = WantLagSyncPacing();
	ResetLagSyncWindow(time_now_d());
	lagSyncIdleWindows = 0;
	if (lagSyncScheduled) {
		lagSyncRebase = true;
		CoreTiming::ScheduleEvent(usToCycles(LAG_SYNC_INTERVAL_US), lagSyncEvent, 0);
	}
}

// wakeUs: the extra exit cost of the threads this vblank released.
static void SetVblankHandlerCosts(int wakeUs) {
	__SetIntrHandlerCosts(PSP_VBLANK_INTR, (int)usToCycles(VBLANK_HANDLER_ENTRY_US), (int)usToCycles(VBLANK_HANDLER_EXIT_US + wakeUs));
}

void __DisplayInit() {
	__DisplaySetFramerate();
	SetVblankHandlerCosts(0);
	hasSetMode = false;
	mode = 0;
	resumeMode = 0;
	holdMode = 0;
	brightnessLevel = 84;
	width = 480;
	height = 272;
	numSkippedFrames = 0;
	numVBlanksSinceFlip = 0;
	flippedThisFrame = false;
	framebufIsLatched = false;
	framebuf.topaddr = 0x04000000;
	framebuf.fmt = GE_FORMAT_8888;
	framebuf.stride = 512;
	memcpy(&latchedFramebuf, &framebuf, sizeof(latchedFramebuf));
	lastFlipsTooFrequent = 0;
	lastFlipCycles = 0;
	nextFlipCycles = 0;
	lastVblankTicks = 0;
	pacedFrameDoneTicks = 0;
	flippedSincePacedFrame = false;
	wasPaused = false;

	enterVblankEvent = CoreTiming::RegisterEvent("EnterVBlank", &hleEnterVblank);
	leaveVblankEvent = CoreTiming::RegisterEvent("LeaveVBlank", &hleLeaveVblank);
	vblankWakeEvent = CoreTiming::RegisterEvent("VBlankWake", &hleVblankWake);
	vblankWakePending.clear();
	afterFlipEvent = CoreTiming::RegisterEvent("AfterFlip", &hleAfterFlip);

	lagSyncEvent = CoreTiming::RegisterEvent("LagSync", &hleLagSync);
	lagSyncBursting = false;
	lagSyncWakeLate = 0.0;
	lagSyncStats = LagSyncStats();
	std::fill(std::begin(lagSyncBehind), std::end(lagSyncBehind), 0.0);
	lagSyncBehindPeakUs = 0;
	ScheduleLagSync();

	CoreTiming::ScheduleEvent(msToCycles(frameMs - vblankMs), enterVblankEvent, 0);
	curFrameTime = 0.0;
	nextFrameTime = 0.0;
	lastFrameTime = 0.0;
	hostFrameStartTime = 0.0;
	frameTimeWindowStart = 0.0;
	frameTimeWindowFrames = 0;
	frameTimePerFrame = 0.0;
	fastForwardNextTime = 0.0;

	__KernelRegisterWaitTypeFuncs(WAITTYPE_VBLANK, __DisplayVblankBeginCallback, __DisplayVblankEndCallback);
}

struct GPUStatistics_v0 {
	int firstInts[11];
	double msProcessingDisplayLists;
	int moreInts[15];
};

// A savestate's display framebuffer, straight from the file. The stride can be anything (the PSP
// takes negative ones, and GE dump playback sets others): presenting checks that.
static void SanitizeLoadedFramebuf(FrameBufferState &fb) {
	const bool validAddr = fb.topaddr == 0 || Memory::IsRAMAddress(fb.topaddr) || Memory::IsVRAMAddress(fb.topaddr);
	if (!validAddr || fb.fmt < GE_FORMAT_565 || fb.fmt > GE_FORMAT_8888) {
		ERROR_LOG(Log::SaveState, "Savestate has an invalid display framebuffer (%08x, format %d), turning the display off", fb.topaddr, (int)fb.fmt);
		fb.topaddr = 0;
		fb.fmt = GE_FORMAT_8888;
	}
}

void __DisplayDoState(PointerWrap &p) {
	auto s = p.Section("sceDisplay", 1, 8);
	if (!s)
		return;

	if (p.mode == p.MODE_READ) {
		// What a state from before the interrupt handlers saved their costs gets. A newer one
		// overwrites this when the handlers are loaded, which comes later.
		SetVblankHandlerCosts(0);
	}

	Do(p, framebuf);
	Do(p, latchedFramebuf);
	if (p.mode == p.MODE_READ) {
		SanitizeLoadedFramebuf(framebuf);
		SanitizeLoadedFramebuf(latchedFramebuf);
	}
	Do(p, framebufIsLatched);
	DisplayHWDoState(p, s <= 2);
	Do(p, hasSetMode);
	Do(p, mode);
	Do(p, resumeMode);
	Do(p, holdMode);
	if (s >= 4) {
		Do(p, brightnessLevel);
	}
	Do(p, width);
	Do(p, height);
	WaitVBlankInfo wvi(0);
	Do(p, vblankWaitingThreads, wvi);
	Do(p, vblankPausedWaits);

	Do(p, enterVblankEvent);
	CoreTiming::RestoreRegisterEvent(enterVblankEvent, "EnterVBlank", &hleEnterVblank);
	Do(p, leaveVblankEvent);
	CoreTiming::RestoreRegisterEvent(leaveVblankEvent, "LeaveVBlank", &hleLeaveVblank);
	Do(p, afterFlipEvent);
	CoreTiming::RestoreRegisterEvent(afterFlipEvent, "AfterFlip", &hleAfterFlip);
	if (s >= 8) {
		Do(p, vblankWakeEvent);
		Do(p, vblankWakePending);
	} else {
		vblankWakeEvent = -1;
		vblankWakePending.clear();
	}
	CoreTiming::RestoreRegisterEvent(vblankWakeEvent, "VBlankWake", &hleVblankWake);

	if (s >= 5) {
		Do(p, lagSyncEvent);
		Do(p, lagSyncScheduled);
		CoreTiming::RestoreRegisterEvent(lagSyncEvent, "LagSync", &hleLagSync);
		if (p.mode == p.MODE_READ) {
			// Start over pacing: whether this host needs to burst is measured again.
			lagSyncBursting = false;
			if (lagSyncScheduled != WantLagSyncPacing()) {
				ScheduleLagSync();
			} else {
				lagSyncRebase = true;
			}
		}
	} else {
		lagSyncEvent = -1;
		CoreTiming::RestoreRegisterEvent(lagSyncEvent, "LagSync", &hleLagSync);
		ScheduleLagSync();
	}

	Do(p, gstate);

	// TODO: GPU stuff is really not the responsibility of sceDisplay.
	// Display just displays the buffers the GPU has drawn, they are really completely distinct.
	// Maybe a bit tricky to move at this point, though...

	gstate_c.DoState(p);
	if (s < 2) {
		// This shouldn't have been savestated anyway, but it was.
		// It's unlikely to overlap with the first value in gpuStats.perFrame.
		int gpuVendorTemp = 0;
		p.ExpectVoid(&gpuVendorTemp, sizeof(gpuVendorTemp));
	}
	if (s < 6) {
		GPUStatistics_v0 oldStats;
		Do(p, oldStats);
	}

	if (s < 7) {
		u64 now = CoreTiming::GetTicks(currentMIPS);
		lastFlipCycles = now;
		nextFlipCycles = now;
	} else {
		Do(p, lastFlipCycles);
		Do(p, nextFlipCycles);
	}
	if (p.mode == p.MODE_READ) {
		// Not saved. Start counting again rather than carry over the session before the load.
		lastFlipsTooFrequent = 0;
		lastVblankTicks = 0;
		pacedFrameDoneTicks = 0;
		flippedSincePacedFrame = false;
	}

	gpu->DoState(p);

	if (p.mode == p.MODE_READ) {
		gpu->ReapplyGfxState();
		gpu->SetDisplayFramebuffer(framebuf.topaddr, framebuf.stride, framebuf.fmt);
	}
}

void __DisplayShutdown() {
	vblankWaitingThreads.clear();
	vblankWakePending.clear();
}

void __DisplayVblankBeginCallback(SceUID threadID, SceUID prevCallbackId) {
	SceUID pauseKey = prevCallbackId == 0 ? threadID : prevCallbackId;

	// Shouldn't happen: each nesting level pauses under its own key, and on hardware a callback can
	// nest only one level (a CB wait that would go deeper never returns.)
	if (vblankPausedWaits.find(pauseKey) != vblankPausedWaits.end()) {
		return;
	}

	WaitVBlankInfo waitData(0);
	for (size_t i = 0; i < vblankWaitingThreads.size(); i++) {
		WaitVBlankInfo *t = &vblankWaitingThreads[i];
		if (t->threadID == threadID) {
			waitData = *t;
			vblankWaitingThreads.erase(vblankWaitingThreads.begin() + i);
			break;
		}
	}

	if (waitData.threadID != threadID) {
		WARN_LOG(Log::sceDisplay, "sceDisplayWaitVblankCB: could not find waiting thread info.");
		return;
	}

	vblankPausedWaits[pauseKey] = __DisplayGetVCount() + waitData.vcountUnblock;
	DEBUG_LOG(Log::sceDisplay, "sceDisplayWaitVblankCB: Suspending vblank wait for callback");
}

void __DisplayVblankEndCallback(SceUID threadID, SceUID prevCallbackId) {
	SceUID pauseKey = prevCallbackId == 0 ? threadID : prevCallbackId;

	// Probably should not be possible.
	if (vblankPausedWaits.find(pauseKey) == vblankPausedWaits.end()) {
		__KernelResumeThreadFromWait(threadID, 0);
		return;
	}

	int vcountUnblock = vblankPausedWaits[pauseKey];
	vblankPausedWaits.erase(pauseKey);
	if (vcountUnblock <= __DisplayGetVCount()) {
		__KernelResumeThreadFromWait(threadID, 0);
		return;
	}

	// Still have to wait a bit longer.
	vblankWaitingThreads.push_back(WaitVBlankInfo(__KernelGetCurThread(), vcountUnblock - __DisplayGetVCount()));
	DEBUG_LOG(Log::sceDisplay, "sceDisplayWaitVblankCB: Resuming vblank wait from callback");
}

void __DisplaySetWasPaused() {
	wasPaused = true;
	ResetLagSyncWindow(time_now_d());
}

void __DisplayStartHostFrame() {
	const double now = time_now_d();
	if (now - frameTimeWindowStart >= FRAME_TIME_WINDOW) {
		if (frameTimeWindowStart != 0.0) {
			frameTimePerFrame = (now - frameTimeWindowStart) / std::max(frameTimeWindowFrames, 1);
		}
		frameTimeWindowStart = now;
		frameTimeWindowFrames = 0;
	}
	hostFrameStartTime = now;
}

// TODO: Should return 59.997?
static int FrameTimingLimit() {
	if (!NetworkAllowSpeedControl()) {
		return 60;
	}

	bool challenge = Achievements::HardcoreModeActive();

	auto fixRate = [=](int limit) {
		int minRate = challenge ? 60 : 1;
		if (limit != 0) {
			return std::max(limit, minRate);
		} else {
			return limit;
		}
	};

	// Note: Fast-forward is OK in hardcore mode.
	if (PSP_CoreParameter().fastForward)
		return 0;
	// Can't slow down in hardcore mode.
	if (PSP_CoreParameter().fpsLimit == FPSLimit::CUSTOM1)
		return fixRate(AltSpeedPercentToFps(g_Config.iAltSpeedPercent1));
	if (PSP_CoreParameter().fpsLimit == FPSLimit::CUSTOM2)
		return fixRate(AltSpeedPercentToFps(g_Config.iAltSpeedPercent2));
	if (PSP_CoreParameter().fpsLimit == FPSLimit::ANALOG)
		return fixRate(PSP_CoreParameter().analogFpsLimit);
	if (PSP_CoreParameter().fpsLimit == FPSLimit::DEBUGGER)
		return fixRate(PSP_CoreParameter().debuggerFpsLimit);
	return framerate;
}

int __DisplayGetFrameTimingLimit() {
	return FrameTimingLimit();
}

static bool FrameTimingThrottled() {
	return FrameTimingLimit() != 0;
}

static void DoFrameDropLogging(float scaledTimestep) {
	if (lastFrameTime != 0.0 && !wasPaused && lastFrameTime + scaledTimestep < curFrameTime) {
		const double actualTimestep = curFrameTime - lastFrameTime;

		char stats[4096];
		StringWriter w(stats);
		__DisplayGetDebugStats(w);
		NOTICE_LOG(Log::sceDisplay, "Dropping frames - budget = %.2fms / %.1ffps, actual = %.2fms (+%.2fms) / %.1ffps\n%s", scaledTimestep * 1000.0, 1.0 / scaledTimestep, actualTimestep * 1000.0, (actualTimestep - scaledTimestep) * 1000.0, 1.0 / actualTimestep, stats);
	}
}

// All the throttling and frameskipping logic is here.
// This is called just before we drop out of the main loop, in order to allow the submit and present to happen.
static void DoFrameTiming(bool throttle, bool *skipFrame, float scaledTimestep, bool endOfFrame) {
	PROFILE_THIS_SCOPE("timing");
	*skipFrame = false;

	const bool autoFrameSkip = UseAutoFrameSkip();

	// Check if the frameskipping code should be enabled. If neither throttling or frameskipping is on,
	// we have nothing to do here.
	bool doFrameSkip = g_Config.iFrameSkip != 0;
	if (!throttle && !doFrameSkip)
		return;

	if (lastFrameTime == 0.0 || wasPaused) {
		g_frameTiming.ResetVblankAlignment();
		nextFrameTime = time_now_d() + scaledTimestep;
	} else {
		// Advance lastFrameTime by a constant amount each frame,
		// but don't let it get too far behind as things can get very jumpy.
		const double maxFallBehindFrames = 5.5;

		nextFrameTime = std::max(lastFrameTime + scaledTimestep, time_now_d() - maxFallBehindFrames * scaledTimestep);
	}
	curFrameTime = time_now_d();

	if (g_Config.bLogFrameDrops) {
		DoFrameDropLogging(scaledTimestep);
	}

	// Auto-frameskip automatically if speed limit is set differently than the default.
	if (autoFrameSkip) {
		// autoframeskip
		// Argh, we are falling behind! Let's skip a frame and see if we catch up.
		if (curFrameTime > nextFrameTime && doFrameSkip) {
			*skipFrame = true;
		}
	} else {
		const int frameSkipNum = g_Config.iFrameSkip;
		if (frameSkipNum >= 1) {
			// fixed frameskip
			if (numSkippedFrames >= frameSkipNum)
				*skipFrame = false;
			else
				*skipFrame = true;
		}
	}

	// Lag sync paces emulation already. A wait here too would be out of phase with it, and it would race
	// to catch up afterwards.
	// With vsync, wake at a fixed phase of the host's vblanks (see AlignToHostVblank), or with lag sync,
	// move its schedule there. Only at the normal speed, where the emulated vblank rate is close to the
	// host's.
	double waitTarget = nextFrameTime;
	const int fpsLimit = FrameTimingLimit();
	const bool alignToHost = throttle && fpsLimit == framerate && g_frameTiming.PresentMode() != Draw::PresentMode::IMMEDIATE;
	if (g_frameTiming.TakeQueueDrainRequest() && alignToHost) {
		// Frames wait in the presentation queue a refresh or more longer than they need to (see
		// NotifyPresentFeedback). Producing one a refresh later, once, drains one.
		if (lagSyncScheduled) {
			lagSyncRealBase += timePerVblank;
		} else {
			nextFrameTime += timePerVblank;
		}
	}
	if (alignToHost && lagSyncScheduled) {
		AlignLagSyncToHostVblank();
	} else if (alignToHost) {
		waitTarget = g_frameTiming.AlignToHostVblank(nextFrameTime, timePerVblank, VBLANK_PHASE);
	} else {
		g_frameTiming.ResetVblankAlignment();
		lagSyncAlignOffset = 0.0;
	}

	if (curFrameTime < waitTarget && throttle && !lagSyncScheduled) {
		// If time gap is huge just jump (somebody fast-forwarded)
		if (nextFrameTime - curFrameTime > 2*scaledTimestep) {
			nextFrameTime = curFrameTime;
			g_frameTiming.ResetVblankAlignment();
		} else {
			lagSyncWindowIdle += waitTarget - curFrameTime;
			// Wait until we've caught up.
			// If we're ending the frame here, we'll defer the sleep until after the command buffers
			// have been handed off to the render thread, for some more overlap.
			if (endOfFrame) {
				g_frameTiming.DeferWaitUntil(waitTarget, &curFrameTime);
			} else {
				WaitUntil(curFrameTime, waitTarget, "display-wait");
				curFrameTime = time_now_d();  // I guess we could also just set it to nextFrameTime...
			}
		}
	}

	lastFrameTime = nextFrameTime;
	wasPaused = false;
}

static void DoFrameIdleTiming() {
	PROFILE_THIS_SCOPE("timing");
	if (!FrameTimingThrottled() || !g_Config.bEnableSound || wasPaused || lagSyncScheduled) {
		return;
	}

	double before = time_now_d();
	double dist = before - lastFrameTime;
	// Ignore if the distance is just crazy.  May mean wrap or pause.
	if (dist < 0.0 || dist >= 15.0 * timePerVblank) {
		return;
	}

	float scaledVblank = timePerVblank;
	int fpsLimit = FrameTimingLimit();
	if (fpsLimit != 0 && fpsLimit != framerate) {
		// 0 is handled in FrameTimingThrottled().
		scaledVblank *= (float)framerate / fpsLimit;
	}

	// If we have over at least a vblank of spare time, maintain at least 30fps in delay.
	// This prevents fast forward during loading screens.
	// Give a little extra wiggle room in case the next vblank does more work.
	const double goal = lastFrameTime + (numVBlanksSinceFlip - 1) * scaledVblank - 0.001;
	if (numVBlanksSinceFlip >= 2 && before < goal) {
		// Precise, like the frame wait. sleep_ms(1) in a loop could oversleep by a millisecond or more
		// on Windows.
		WaitUntil(before, goal, "frame-idle");
		lagSyncWindowIdle += time_now_d() - before;

		if ((DebugOverlay)g_Config.iDebugOverlay == DebugOverlay::FRAME_GRAPH || g_coreCollectDebugStats) {
			DisplayNotifySleep(time_now_d() - before);
		}
	}
}

// Picks between pacing every millisecond and bursting, once per window (see lagSyncBursting).
static void UpdateLagSyncMode() {
	if (!UseLagSync() || !FrameTimingThrottled()) {
		return;
	}
	const double now = time_now_d();
	const double length = now - lagSyncWindowStart;
	if (length < LAG_SYNC_WINDOW) {
		return;
	}
	const double idle = lagSyncWindowIdle / length;
	ResetLagSyncWindow(now);
	// A window this long had the emulator stopped in it (the debugger, say), which says nothing about
	// the host.
	if (length > LAG_SYNC_WINDOW * 2) {
		return;
	}
	if (!lagSyncBursting) {
		if (idle < LAG_SYNC_BURST_BELOW) {
			INFO_LOG(Log::sceDisplay, "Lag sync: %.0f%% idle, bursting instead", idle * 100.0);
			lagSyncBursting = true;
			lagSyncStats.bursts++;
			ScheduleLagSync();
		}
		return;
	}
	lagSyncIdleWindows = idle > LAG_SYNC_PACE_ABOVE ? lagSyncIdleWindows + 1 : 0;
	if (lagSyncIdleWindows >= LAG_SYNC_PACE_WINDOWS) {
		INFO_LOG(Log::sceDisplay, "Lag sync: %.0f%% idle, pacing again", idle * 100.0);
		lagSyncBursting = false;
		ScheduleLagSync();
	}
}

void __DisplayGetLagSyncStats(LagSyncStats *stats) {
	*stats = lagSyncStats;
	stats->bursting = lagSyncBursting;
}

void __DisplayRestartLagSyncClock() {
	lagSyncRebase = true;
}

double __DisplayGetLagSyncBehindPeak() {
	return lagSyncBehindPeakUs.load(std::memory_order_relaxed) / 1000000.0;
}

LagSyncMode __DisplayGetLagSyncMode() {
	if (lagSyncScheduled) {
		return LagSyncMode::PACING;
	}
	return UseLagSync() ? LagSyncMode::BURSTING : LagSyncMode::OFF;
}

void hleEnterVblank(u64 userdata, int cyclesLate) {
	// Counted per frame: Tools/profile_report.py compares a frame's length with the vblanks in it.
	PROFILE_THIS_SCOPE("vblank");
	int vbCount = userdata;

	UpdateLagSyncMode();

	VERBOSE_LOG(Log::sceDisplay, "Enter VBlank %i", vbCount);

	lastVblankTicks = CoreTiming::GetTicks(currentMIPS) - cyclesLate;

	__PowerCheckLockedClock();

	DisplayFireVblankStart();

	CoreTiming::ScheduleEvent(msToCycles(vblankMs) - cyclesLate, leaveVblankEvent, vbCount + 1);

	// The interrupt comes as the last line ends (the counters wrap inside it) and takes ~66us of
	// CPU, or ~78us with a handler, which runs ~29us in. It also releases the threads waiting for
	// this vblank, after the handlers: a lone waiter gets the CPU ~81us after the interrupt, or ~91us
	// with a handler, and each extra waiter holds the first back ~3us more (pspautotests
	// display/vblankphase). Which vblank a wait is for is decided here, so a thread that starts
	// waiting in between waits a whole frame.
	int released = 0;
	for (size_t i = 0; i < vblankWaitingThreads.size(); i++) {
		if (--vblankWaitingThreads[i].vcountUnblock == 0) {
			const SceUID threadID = vblankWaitingThreads[i].threadID;
			vblankWaitingThreads.erase(vblankWaitingThreads.begin() + i--);
			u32 error;
			if (__KernelGetWaitID(threadID, WAITTYPE_VBLANK, error) == 1) {
				__KernelResumeThreadFromWait(threadID, __KernelGetWaitValue(threadID, error));
				released++;
			}
		}
	}
	const int wakeUs = released > 0 ? 7 + 3 * (released - 1) : 0;
	SetVblankHandlerCosts(wakeUs);

	const bool taken = __InterruptsEnabled() && !__IsInInterrupt();
	const int handlers = __TriggerInterrupt(PSP_INTR_IMMEDIATE | PSP_INTR_ONLY_IF_ENABLED | PSP_INTR_ALWAYS_RESCHED, PSP_VBLANK_INTR, PSP_INTR_SUB_ALL);
	if (taken && handlers == 0) {
		currentMIPS->downcount -= (int)usToCycles(VBLANK_NO_HANDLER_US + wakeUs);
	} else if (released && !taken) {
		// No interrupt to return from, so nothing else will hand them the CPU.
		__KernelReSchedule("vblank waiters released");
	}

	// We use the emulation timebase here, for auto movements to be smooth as seen from the game.
	g_controlMapper.UpdateAutoMovements(CoreTiming::GetGlobalTimeUs() / 1000000.0);

	numVBlanksSinceFlip++;

	// TODO: Should this be done here or in hleLeaveVblank?
	if (framebufIsLatched) {
		DEBUG_LOG(Log::sceDisplay, "Setting latched framebuffer %08x (prev: %08x)", latchedFramebuf.topaddr, framebuf.topaddr);
		framebuf = latchedFramebuf;
		framebufIsLatched = false;
		gpu->SetDisplayFramebuffer(framebuf.topaddr, framebuf.stride, framebuf.fmt);
		__DisplayFlip(cyclesLate);
	} else if (!flippedThisFrame) {
		// Gotta flip even if sceDisplaySetFramebuf was not called.
		__DisplayFlip(cyclesLate);
	}
}

static void NotifyUserIfSlow() {
	// Let the user know if we're running slow, so they know to adjust settings.
	// Sometimes users just think the sound emulation is broken.
	static bool hasNotifiedSlow = false;
	if (!g_Config.bHideSlowWarnings &&
		!hasNotifiedSlow &&
		PSP_CoreParameter().fpsLimit == FPSLimit::NORMAL &&
		DisplayIsRunningSlow() && g_Config.bSoftwareRendering) {
#ifndef _DEBUG
		auto err = GetI18NCategory(I18NCat::ERRORS);
		g_OSD.Show(OSDType::MESSAGE_INFO, err->T("Running slow: Try turning off Software Rendering"), 5.0f);
#endif
		hasNotifiedSlow = true;
	}
}

static DisplayLayoutConfig g_displayLayoutConfigCached;

void __DisplaySetDisplayLayoutConfig(const DisplayLayoutConfig &config) {
	g_displayLayoutConfigCached = config;
}

void __DisplayFlip(int cyclesLate) {
	// Runs on each vblank that hasn't flipped yet, and holds the frame-idle sleep.
	PROFILE_THIS_SCOPE("flip");
	if (!gpu) {
		_dbg_assert_(gpu);
		// Something has gone wrong.
		flippedThisFrame = true;
		return;
	}

	__DisplaySetFramerate();

	flippedThisFrame = true;
	// We flip only if the framebuffer was dirty. This eliminates flicker when using
	// non-buffered rendering. The interaction with frame skipping seems to need
	// some work.
	// But, let's flip at least once every 10 vblanks, to update fps, etc.
	const bool noRecentFlip = !g_Config.bSkipBufferEffects && numVBlanksSinceFlip >= 10;
	// Also let's always flip for animated shaders.
	bool postEffectRequiresFlip = false;

	bool duplicateFrames = g_Config.bRenderDuplicateFrames && g_Config.iFrameSkip == 0;

	if (!g_Config.bSkipBufferEffects) {
		postEffectRequiresFlip = duplicateFrames || g_Config.bShaderChainRequires60FPS;
	}

	if (!FrameTimingThrottled()) {
		// NOTICE_LOG(Log::System, "Throttle: %d %d", (int)fastForwardSkipFlip, (int)postEffectRequiresFlip);
	}

	const bool fbDirty = gpu->FramebufferDirty();

	Draw::DrawContext *draw = gpu->GetDrawContext();

	bool needFlip = fbDirty || noRecentFlip || postEffectRequiresFlip;
	if (!needFlip) {
		// Okay, there's no new frame to draw, game might be sitting in a static loading screen
		// or similar, and not long enough to trigger noRecentFlip. But audio may be playing, so we need to time still.
		DoFrameIdleTiming();
		g_frameTiming.ComputePresentMode(draw, false);
		return;
	}

	// Debugger integration
	int frameSleepPos = DisplayGetSleepPos();
	double frameSleepStart = time_now_d();
	DisplayFireFlip();

	NotifyUserIfSlow();

	bool forceNoFlip = false;
	float refreshRate = System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE);
	// Avoid skipping on devices that have 58 or 59 FPS, except when alternate speed is set.
	const double fpsLimit = FrameTimingLimit();
	bool throttle = fpsLimit != 0.0;

	bool refreshRateNeedsSkip = (fpsLimit != framerate && fpsLimit > refreshRate) || !throttle;

	g_frameTiming.ComputePresentMode(draw, refreshRateNeedsSkip);

	// Fast-forward where the present would wait for vsync: keep emulating frames without flipping until
	// this host frame has used up one refresh interval. That's measured from when the host frame started
	// running the CPU, not from the last flip: after a flip, a FIFO present blocks for most of an interval,
	// and counting that let every frame flip, which held fast-forward to one emulated frame per vsync.
	if (g_frameTiming.FastForwardNeedsSkipFlip() && (!FrameTimingThrottled() || refreshRateNeedsSkip)) {
		if (!throttle && !PSP_CoreParameter().headLess) {
			// Without flips to wait for, this can run hundreds of times faster than real time, which is no
			// use to someone playing. Cap it (not in headless, which runs tests as fast as it can).
			double now = time_now_d();
			const double step = numVBlanksSinceFlip * timePerVblank / FAST_FORWARD_SKIP_FLIP_MAX_SPEED;
			// Don't build up a debt to catch up on, after a slow frame or a pause.
			fastForwardNextTime = std::max(fastForwardNextTime + step, now - step);
			if (now < fastForwardNextTime) {
				WaitUntil(now, fastForwardNextTime, "fast-forward-cap");
			}
		}
		// At most 60 flips a second, also on faster displays. Android reports the display's 120Hz while we
		// ask it (with setFrameRate) to present at 60, and a shorter interval left half of each one waiting
		// in present.
		const double flipInterval = 1.0 / std::min(refreshRate, 60.0f);
		// Skipped frames are still drawn, so when the GPU is what limits speed, skipping flips doesn't go any
		// faster. It only queues up several frames of GPU work, which then stalls emulation all at once:
		// the screen updates a few times a second and the audio stutters. So if frames have recently been
		// taking clearly longer than a flip interval each, flip every frame. When flipping every frame of a
		// fast game, a FIFO present holds each frame to exactly one interval, which stays below this.
		const bool slowFrames = frameTimePerFrame > flipInterval * 1.2;
		if (!slowFrames && time_now_d() - hostFrameStartTime < flipInterval) {
			forceNoFlip = true;
		}
	}
	frameTimeWindowFrames++;

	// Setting CORE_NEXTFRAME (which Core_NextFrame does) causes a swap.
	const bool fbReallyDirty = gpu->FramebufferReallyDirty();

	bool nextFrame = false;

	if (fbReallyDirty || noRecentFlip || postEffectRequiresFlip) {
		// Check first though, might've just quit / been paused.
		if (!forceNoFlip) {
			nextFrame = Core_NextFrame();
			if (!nextFrame) {
				WARN_LOG(Log::sceDisplay, "Core_NextFrame returned false");
			}
		}
		if (nextFrame) {
			gpu->SetCurFramebufferDirty(fbReallyDirty);
			if (fbReallyDirty) {
				DisplayFireActualFlip();
			}
		}
	}

	if (fbDirty) {
		gpuStats.totals.numFlips++;
	}

	float scaledTimestep = (float)numVBlanksSinceFlip * timePerVblank;
	if (fpsLimit > 0 && fpsLimit != framerate) {
		scaledTimestep *= (float)framerate / fpsLimit;
	}
	bool skipFrame;
	DoFrameTiming(throttle, &skipFrame, scaledTimestep, nextFrame);

	int maxFrameskip = 8;
	const int frameSkipNum = g_Config.iFrameSkip;
	if (throttle) {
		// 4 here means 1 drawn, 4 skipped - so 12 fps minimum.
		maxFrameskip = frameSkipNum;
	}
	if (numSkippedFrames >= maxFrameskip || gpu->GetRecorder()->IsActivePending()) {
		skipFrame = false;
	}

	if (skipFrame) {
		// Tell the emulated GPU to skip the next frame.
		gstate_c.skipDrawReason |= SKIPDRAW_SKIPFRAME;
		numSkippedFrames++;
	} else {
		gstate_c.skipDrawReason &= ~SKIPDRAW_SKIPFRAME;
		numSkippedFrames = 0;

		// NOTE!! It can happen that if we just toggled frameskip (especially auto), we are still in a state
		// where we don't have a framebuffer bound, from the last frame. But framebuffermanager still might think
		// that we're in non-buffered mode.
		if (gpu->GetFramebufferManagerCommon() && !gpu->GetFramebufferManagerCommon()->UseBufferedRendering() && !g_Config.bSkipBufferEffects) {
			gpu->GetFramebufferManagerCommon()->ForceUseBufferedRendering(!g_Config.bSkipBufferEffects);
			gstate_c.skipDrawReason &= ~SKIPDRAW_NON_DISPLAYED_FB;
		}
	}

	// Returning here with coreState == CORE_NEXTFRAME causes a buffer flip to happen (next frame).
	// Right after, we regain control for a little bit in hleAfterFlip. I think that's a great
	// place to do housekeeping.

	CoreTiming::ScheduleEvent(0 - cyclesLate, afterFlipEvent, 0);
	numVBlanksSinceFlip = 0;

	if ((DebugOverlay)g_Config.iDebugOverlay == DebugOverlay::FRAME_GRAPH || g_coreCollectDebugStats) {
		// Track how long we sleep (whether vsync or sleep_ms.)
		DisplayNotifySleep(time_now_d() - frameSleepStart, frameSleepPos);
	}
}

void hleAfterFlip(u64 userdata, int cyclesLate) {
	gpu->PSPFrame();

	PPGeNotifyFrame();

	// This seems like as good a time as any to check if the config changed.
	if (lagSyncScheduled != WantLagSyncPacing()) {
		ScheduleLagSync();
	}
}

static void hleVblankWake(u64 userdata, int cyclesLate) {
	u32 error;
	bool wokeThreads = false;
	for (SceUID threadID : vblankWakePending) {
		// Only wake it if it wasn't already released by someone else.
		SceUID waitID = __KernelGetWaitID(threadID, WAITTYPE_VBLANK, error);
		if (waitID == 1) {
			__KernelResumeThreadFromWait(threadID, __KernelGetWaitValue(threadID, error));
			wokeThreads = true;
		}
	}
	vblankWakePending.clear();
	if (wokeThreads) {
		__KernelReSchedule("vblank waiters released");
	}
}

void hleLeaveVblank(u64 userdata, int cyclesLate) {
	flippedThisFrame = false;
	VERBOSE_LOG(Log::sceDisplay,"Leave VBlank %i", (int)userdata - 1);
	CoreTiming::ScheduleEvent(msToCycles(frameMs - vblankMs) - cyclesLate, enterVblankEvent, userdata);

	// Fire the vblank listeners after the vblank completes.
	DisplayFireVblankEnd();
}

void hleLagSync(u64 userdata, int cyclesLate) {
	// The goal here is to prevent network, audio, and input lag from the real world.
	// Our normal timing is very "stop and go".  This is efficient, but causes real world lag.
	// This event (optionally) runs every 1ms to sync with the real world.
	PROFILE_THIS_SCOPE("timing");

	if (!FrameTimingThrottled()) {
		lagSyncScheduled = false;
		return;
	}

	float scale = 1.0f;
	int fpsLimit = FrameTimingLimit();
	if (fpsLimit != 0 && fpsLimit != framerate) {
		// 0 is handled in FrameTimingThrottled().
		scale = (float)framerate / fpsLimit;
	} else {
		scale = (float)(1.0 / __DisplayGetHostSpeedRatio());
	}

	// The display's measured refresh period moves a little all the time, which shouldn't restart
	// the clock every time.
	if (fabsf(scale - lagSyncScale) > 2e-5f * lagSyncScale || lagSyncRebase) {
		lagSyncScale = scale;
		lagSyncRebase = false;
		ResetLagSyncBase();
	}

	// Measured from a fixed base rather than from the previous sync, so oversleeping doesn't add up.
	const double emulated = (double)(CoreTiming::GetGlobalTimeUs() - lagSyncEmuBase) / 1000000.0;
	const double goal = lagSyncRealBase + emulated * scale + lagSyncAlignOffset;
	const double before = time_now_d();
	double now = before;
	if (before > goal + LAG_SYNC_MAX_BEHIND || goal > before + LAG_SYNC_MAX_BEHIND) {
		ResetLagSyncBase();
		lagSyncStats.resets++;
	} else if (goal - before >= LAG_SYNC_MIN_SLEEP) {
		// Being late doesn't add up (the goal is measured from the base), so there's no need to spin
		// for the exact time.
		sleep_approx(goal - before - lagSyncWakeLate, "lag-sync");
		now = time_now_d();
		lagSyncWakeLate = std::clamp(lagSyncWakeLate + (now - goal) * 0.125, 0.0, LAG_SYNC_MIN_SLEEP * 0.5);
		lagSyncWindowIdle += now - before;
		lagSyncStats.sleeps++;
		lagSyncStats.slept += now - before;
		lagSyncStats.late += now - goal;
		UpdateLagSyncBehind(0.0, now);
	} else {
		UpdateLagSyncBehind(before - goal, before);
	}

	lagSyncScheduled = WantLagSyncPacing();
	if (lagSyncScheduled) {
		CoreTiming::ScheduleEvent(usToCycles(LAG_SYNC_INTERVAL_US) - cyclesLate, lagSyncEvent, 0);
	}

	if ((DebugOverlay)g_Config.iDebugOverlay == DebugOverlay::FRAME_GRAPH || g_coreCollectDebugStats) {
		DisplayNotifySleep(now - before);
	}
}

static u32 sceDisplayIsVblank() {
	return hleLogDebug(Log::sceDisplay, DisplayIsVblank());
}

void __DisplayWaitForVblanks(const char *reason, int vblanks, bool callbacks, u32 returnValue) {
	// Nothing can wait in an interrupt handler or with dispatch disabled, and sceDisplaySetMode
	// then returns 0 without waiting (pspautotests intr/waits). Gods Eater Burst calls it from its
	// vblank handler, and the wait went to the idle thread the handler runs on. Once both idle
	// threads were waiting there was nothing left to schedule.
	if (__IsInInterrupt() || !__KernelIsDispatchEnabled()) {
		return;
	}

	const s64 ticksIntoFrame = CoreTiming::GetTicks(currentMIPS) - DisplayFrameStartTicks();
	const s64 cyclesToNextVblank = msToCycles(frameMs) - ticksIntoFrame;

	// These syscalls take about 115 us, so if the next vblank is before then, we're waiting extra.
	// At least, on real firmware a wait >= 16500 into the frame will wait two.
	if (cyclesToNextVblank <= usToCycles(115)) {
		++vblanks;
	}

	vblankWaitingThreads.push_back(WaitVBlankInfo(__KernelGetCurThread(), vblanks));
	// Threads that wait again straight after a vblank take turns ~12us apart (display/vblankphase).
	hleEatMicro(6);
	__KernelWaitCurThread(WAITTYPE_VBLANK, 1, returnValue, 0, callbacks, reason);
}

static u32 sceDisplaySetMode(int displayMode, int displayWidth, int displayHeight) {
	if (displayMode != PSP_DISPLAY_MODE_LCD || displayWidth != 480 || displayHeight != 272) {
		WARN_LOG(Log::sceDisplay, "Video out requested, not supported: mode=%d size=%d,%d", displayMode, displayWidth, displayHeight);
	}
	if (displayMode != PSP_DISPLAY_MODE_LCD) {
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_MODE, "invalid mode");
	}
	if (displayWidth != 480 || displayHeight != 272) {
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_SIZE, "invalid size");
	}

	hasSetMode = true;
	mode = displayMode;
	width = displayWidth;
	height = displayHeight;

	// On success, this implicitly waits for a vblank start.
	__DisplayWaitForVblanks("display mode", 1);
	return hleLogDebug(Log::sceDisplay, 0);
}

void __DisplaySetFramebuf(u32 topaddr, int linesize, int pixelFormat, int sync) {
	FrameBufferState fbstate = {0};
	fbstate.topaddr = topaddr;
	fbstate.fmt = (GEBufferFormat)pixelFormat;
	fbstate.stride = linesize;

	if (sync == PSP_DISPLAY_SETBUF_IMMEDIATE) {
		// Write immediately to the current framebuffer parameters.
		framebuf = fbstate;
		// Also update latchedFramebuf for any sceDisplayGetFramebuf() after this.
		latchedFramebuf = fbstate;
		gpu->SetDisplayFramebuffer(framebuf.topaddr, framebuf.stride, framebuf.fmt);
		// IMMEDIATE means that the buffer is fine. We can just flip immediately.
		// Doing it in non-buffered though creates problems (black screen) on occasion though
		// so let's not.
		if (!flippedThisFrame && !g_Config.bSkipBufferEffects) {
			const double before_flip = time_now_d();
			__DisplayFlip(0);
			const double after_flip = time_now_d();
			// Ignore for debug stats.
			hleSetFlipTime(after_flip - before_flip);
		}
	} else {
		// Delay the write until vblank
		latchedFramebuf = fbstate;
		framebufIsLatched = true;

		// If we update the format or stride, this affects the current framebuf immediately.
		framebuf.fmt = latchedFramebuf.fmt;
		framebuf.stride = latchedFramebuf.stride;
	}
}

// Some games (GTA) never call this during gameplay, so bad place to put a framerate counter.
int sceDisplaySetFramebuf(MIPSState *mips, u32 topaddr, int linesize, int pixelformat, int sync) {
	if (sync != PSP_DISPLAY_SETBUF_IMMEDIATE && sync != PSP_DISPLAY_SETBUF_NEXTFRAME) {
		return hleLogError(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_MODE, "invalid sync mode");
	}
	if (topaddr != 0 && !Memory::IsRAMAddress(topaddr) && !Memory::IsVRAMAddress(topaddr)) {
		return hleLogError(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_POINTER, "invalid address");
	}
	if ((topaddr & 0xF) != 0) {
		return hleLogError(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_POINTER, "misaligned address");
	}
	if ((linesize & 0x3F) != 0 || (linesize == 0 && topaddr != 0)) {
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_SIZE, "invalid stride");
	}
	if (pixelformat < 0 || pixelformat > GE_FORMAT_8888) {
		return hleLogError(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_FORMAT, "invalid format");
	}

	if (sync == PSP_DISPLAY_SETBUF_IMMEDIATE) {
		if ((GEBufferFormat)pixelformat != latchedFramebuf.fmt || linesize != latchedFramebuf.stride) {
			// WWE SmackDown vs. RAW 2011 does this constantly while playing video.
			return hleLogDebug(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_MODE, "must change latched framebuf first");
		}
	}

	hleEatCycles(290);

	s64 delayCycles = 0;
	// Don't count transitions between display off and display on.
	if (topaddr != 0 &&
		(topaddr != framebuf.topaddr || PSP_CoreParameter().compat.flags().SplitFramebufferMargin) &&
		framebuf.topaddr != 0 &&
		PSP_CoreParameter().compat.flags().ForceMax60FPS) {
		// sceDisplaySetFramebuf() isn't supposed to delay threads at all.  This is a hack.
		// So let's only delay when it's more than 1ms.
		const s64 FLIP_DELAY_CYCLES_MIN = usToCycles(1000);
		// Some games (like Final Fantasy 4) only call this too much in spurts.
		// The goal is to fix games where this would result in a consistent overhead.
		const int FLIP_DELAY_MIN_FLIPS = 30;
		// Since we move nextFlipCycles forward a whole frame each time, we allow it to be a little ahead.
		// Otherwise it'll always be ahead if the game messes up even once.
		const s64 LEEWAY_CYCLES_PER_FLIP = usToCycles(10);

		u64 now = CoreTiming::GetTicks(mips);
		s64 cyclesAhead = nextFlipCycles - now;
		if (cyclesAhead > FLIP_DELAY_CYCLES_MIN) {
			if (lastFlipsTooFrequent >= FLIP_DELAY_MIN_FLIPS) {
				delayCycles = cyclesAhead;
			} else {
				++lastFlipsTooFrequent;
			}
		} else if (-lastFlipsTooFrequent < FLIP_DELAY_MIN_FLIPS) {
			--lastFlipsTooFrequent;
		}

		// 1001 to account for NTSC timing (59.94 fps.)
		u64 expected = msToCycles(1001) / framerate - LEEWAY_CYCLES_PER_FLIP;
		lastFlipCycles = now;
		nextFlipCycles = std::max(lastFlipCycles, nextFlipCycles) + expected;
	}

	__DisplaySetFramebuf(topaddr, linesize, pixelformat, sync);

	if (topaddr != 0) {
		flippedSincePacedFrame = true;
		if (topaddr != lastSetTopaddr) {
			framebufChanges++;
			lastSetTopaddr = topaddr;
		}
	}

	// No delaying while inside an interrupt.  It'll cause idle threads to starve.
	if (delayCycles > 0 && !__IsInInterrupt()) {
		// Okay, the game is going at too high a frame rate.  God of War and Fat Princess both do this.
		// Simply eating the cycles works and is fast, but breaks other games (like Jeanne d'Arc.)
		// So, instead, we delay this HLE thread only (a small deviation from correct behavior.)
		return hleDelayResult(hleLogDebug(Log::sceDisplay, 0, "delaying frame thread"), "set framebuf", cyclesToUs(delayCycles));
	} else {
		if (topaddr == 0) {
			return hleLogDebug(Log::sceDisplay, 0, "disabling display");
		} else {
			return hleLogDebug(Log::sceDisplay, 0);
		}
	}
}

// The start of the vblank that ticks falls in (it can be in the future, for a list the GE isn't done with).
static s64 VblankAtOrBefore(u64 ticks, s64 frameCycles) {
	s64 offset = (s64)(ticks - lastVblankTicks);
	s64 frames = offset >= 0 ? offset / frameCycles : -((-offset + frameCycles - 1) / frameCycles);
	return (s64)lastVblankTicks + frames * frameCycles;
}

int __DisplayGetFramebufChanges() {
	return framebufChanges;
}

bool __DisplayLimitTo30FPS() {
	switch ((FrameRateLimit30)g_Config.iLimitFrameRateTo30) {
	case FrameRateLimit30::ALWAYS: return true;
	case FrameRateLimit30::OFF: return false;
	default:
	{
		const CompatFlags &flags = PSP_CoreParameter().compat.flags();
		return flags.LimitFrameRateTo30 || (flags.LimitFrameRateTo30InAdhoc && __NetAdhocInGroup());
	}
	}
}

u64 __DisplayPaceFrameEnd(u64 listStartTicks, u64 doneTicks) {
	if (lastVblankTicks == 0) {
		return doneTicks;
	}
	const s64 frameCycles = msToCycles(frameMs);
	// The first list after a flip starts a new frame. Some games (Midnight Club) never flip during
	// gameplay, and enqueue each frame's list from the vblank interrupt instead, so a list that starts
	// after a vblank does too. Other lists are part of the frame before.
	if (pacedFrameDoneTicks != 0 && !flippedSincePacedFrame && (s64)listStartTicks < VblankAtOrBefore(pacedFrameDoneTicks, frameCycles) + frameCycles) {
		return doneTicks;
	}
	u64 endTicks = doneTicks;
	if (pacedFrameDoneTicks != 0) {
		// Just after the vblank two on from the one the previous frame was done in. Whether the game flips
		// as soon as it's done or waits for a vblank, latched or not, the flip lands every other vblank.
		const s64 paceTicks = VblankAtOrBefore(pacedFrameDoneTicks, frameCycles) + 2 * frameCycles + msToCycles(PACE_MARGIN_MS);
		endTicks = std::max(endTicks, (u64)paceTicks);
	}
	pacedFrameDoneTicks = endTicks;
	flippedSincePacedFrame = false;
	return endTicks;
}

bool __DisplayGetFramebuf(PSPPointer<u8> *topaddr, u32 *linesize, GEBufferFormat *pixelFormat, int latchedMode) {
	const FrameBufferState &fbState = latchedMode == PSP_DISPLAY_SETBUF_NEXTFRAME ? latchedFramebuf : framebuf;
	if (topaddr != nullptr)
		(*topaddr).ptr = fbState.topaddr;
	if (linesize != nullptr)
		*linesize = fbState.stride;
	if (pixelFormat != nullptr)
		*pixelFormat = fbState.fmt;

	return true;
}

static u32 sceDisplayGetFramebuf(u32 topaddrPtr, u32 linesizePtr, u32 pixelFormatPtr, int latchedMode) {
	const FrameBufferState &fbState = latchedMode == PSP_DISPLAY_SETBUF_NEXTFRAME ? latchedFramebuf : framebuf;

	if (Memory::IsValid4AlignedAddress(topaddrPtr))
		Memory::WriteUnchecked_U32(fbState.topaddr, topaddrPtr);
	if (Memory::IsValid4AlignedAddress(linesizePtr))
		Memory::WriteUnchecked_U32(fbState.stride, linesizePtr);
	if (Memory::IsValid4AlignedAddress(pixelFormatPtr))
		Memory::WriteUnchecked_U32(fbState.fmt, pixelFormatPtr);

	return hleLogDebug(Log::sceDisplay, 0);
}

static void __DisplayWaitForVblanksCB(const char *reason, int vblanks) {
	__DisplayWaitForVblanks(reason, vblanks, true);
}

static int sceDisplayWaitVblankStart() {
	__DisplayWaitForVblanks("vblank start waited", 1);
	return hleLogDebug(Log::sceDisplay, 0);
}

static int sceDisplayWaitVblank() {
	if (!DisplayIsVblank()) {
		__DisplayWaitForVblanks("vblank waited", 1);
		return hleLogDebug(Log::sceDisplay, 0);
	} else {
		hleEatCycles(1110);
		hleReSchedule("vblank wait skipped");
		return hleLogDebug(Log::sceDisplay, 1, "not waiting since in vblank");
	}
}

static int sceDisplayWaitVblankStartMulti(int vblanks) {
	if (vblanks <= 0) {
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_VALUE, "invalid number of vblanks");
	}
	if (!__KernelIsDispatchEnabled())
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_CAN_NOT_WAIT, "dispatch disabled");
	if (__IsInInterrupt())
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "in interrupt");

	__DisplayWaitForVblanks("vblank start multi waited", vblanks);
	return hleLogDebug(Log::sceDisplay, 0);
}

static int sceDisplayWaitVblankCB() {
	if (!DisplayIsVblank()) {
		__DisplayWaitForVblanksCB("vblank waited", 1);
		return hleLogDebug(Log::sceDisplay, 0);
	} else {
		hleEatCycles(1110);
		hleReSchedule("vblank wait skipped");
		return hleLogDebug(Log::sceDisplay, 1, "not waiting since in vblank");
	}
}

static int sceDisplayWaitVblankStartCB() {
	__DisplayWaitForVblanksCB("vblank start waited", 1);
	return hleLogDebug(Log::sceDisplay, 0);
}

static int sceDisplayWaitVblankStartMultiCB(int vblanks) {
	if (vblanks <= 0) {
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_VALUE, "invalid number of vblanks");
	}
	if (!__KernelIsDispatchEnabled())
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_CAN_NOT_WAIT, "dispatch disabled");
	if (__IsInInterrupt())
		return hleLogWarning(Log::sceDisplay, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "in interrupt");

	__DisplayWaitForVblanksCB("vblank start multi waited", vblanks);
	return hleLogDebug(Log::sceDisplay, 0);
}

static int sceDisplayGetVcount() {
	hleEatCycles(150);
	hleReSchedule("get vcount");
	return hleLogVerbose(Log::sceDisplay, __DisplayGetVCount());
}

static int sceDisplayGetCurrentHcount() {
	hleEatCycles(275);
	return hleLogDebug(Log::sceDisplay, __DisplayGetCurrentHcount());
}

static int sceDisplayAdjustAccumulatedHcount(int value) {
	if (value < 0) {
		return hleLogError(Log::sceDisplay, SCE_KERNEL_ERROR_INVALID_VALUE, "invalid value");
	}

	// Since it includes the current hCount, find the difference to apply to the base.
	u32 accumHCount = __DisplayGetAccumulatedHcount();
	int diff = value - accumHCount;
	DisplayAdjustAccumulatedHcount(diff);

	return hleLogDebug(Log::sceDisplay, 0);
}

static int sceDisplayGetAccumulatedHcount() {
	u32 accumHCount = __DisplayGetAccumulatedHcount();
	hleEatCycles(235);
	return hleLogDebug(Log::sceDisplay, accumHCount);
}

static float sceDisplayGetFramePerSec() {
	const static float framePerSec = 59.9400599f;
	return hleLogVerbose(Log::sceDisplay, framePerSec);	// (9MHz * 1)/(525 * 286)
}

static u32 sceDisplayIsForeground() {
	int result = hasSetMode && framebuf.topaddr != 0 ? 1 : 0;
	return hleLogDebug(Log::sceDisplay, result);
}

static u32 sceDisplayGetMode(u32 modeAddr, u32 widthAddr, u32 heightAddr) {
	if (Memory::IsValid4AlignedAddress(modeAddr))
		Memory::WriteUnchecked_U32(mode, modeAddr);
	if (Memory::IsValid4AlignedAddress(widthAddr))
		Memory::WriteUnchecked_U32(width, widthAddr);
	if (Memory::IsValid4AlignedAddress(heightAddr))
		Memory::WriteUnchecked_U32(height, heightAddr);
	return hleLogDebug(Log::sceDisplay, 0);
}

static u32 sceDisplayIsVsync(MIPSState *mips) {
	u64 now = CoreTiming::GetTicks(mips);
	u64 start = DisplayFrameStartTicks() + msToCycles(vsyncStartMs);
	u64 end = DisplayFrameStartTicks() + msToCycles(vsyncEndMs);

	return hleLogDebug(Log::sceDisplay, now >= start && now <= end ? 1 : 0);
}

static u32 sceDisplayGetResumeMode(u32 resumeModeAddr) {
	if (Memory::IsValid4AlignedAddress(resumeModeAddr))
		Memory::WriteUnchecked_U32(resumeMode, resumeModeAddr);
	return hleLogDebug(Log::sceDisplay, 0);
}

static u32 sceDisplaySetResumeMode(u32 rMode) {
	// Not sure what this does, seems to do nothing in tests and accept all values.
	resumeMode = rMode;
	return hleReportError(Log::sceDisplay, 0, "unsupported");
}

static u32 sceDisplayGetBrightness(u32 levelAddr, u32 otherAddr) {
	// Standard levels on a PSP: 44, 60, 72, 84 (AC only)

	if (Memory::IsValid4AlignedAddress(levelAddr)) {
		Memory::WriteUnchecked_U32(brightnessLevel, levelAddr);
	}
	// Always seems to write zero?
	if (Memory::IsValid4AlignedAddress(otherAddr)) {
		Memory::WriteUnchecked_U32(0, otherAddr);
	}
	return hleLogWarning(Log::sceDisplay, 0);
}

static u32 sceDisplaySetBrightness(int level, int other) {
	// Note: Only usable in kernel mode.
	brightnessLevel = level;
	return hleLogWarning(Log::sceDisplay, 0);
}

static u32 sceDisplaySetHoldMode(u32 hMode) {
	// Not sure what this does, seems to do nothing in tests and accept all values.
	holdMode = hMode;
	return hleLogWarning(Log::sceDisplay, 0, "UNIMPL");
}

// 6.61's display_02g.prx returns a global its init sets from the LCD panel type in IdStorage:
// 0x0103000B for type 1, 0x0103020F for type 2 (sceDisplay_driver_206276C2), never 0. The VSH's
// video player polls it through vshbridge.prx, and with 0 never sets up its picture output.
static u32 sceDisplay_driver_996881D2() {
	return hleLogDebug(Log::sceDisplay, 0x0103000B);
}

const HLEFunction sceDisplay[] = {
	{0X0E20F177, &WrapU_III<sceDisplaySetMode>,               "sceDisplaySetMode",                 'x', "iii" },
	{0X289D82FE, &WrapI_UIII<sceDisplaySetFramebuf>,          "sceDisplaySetFrameBuf",             'i', "xiii"},
	{0XEEDA2E54, &WrapU_UUUI<sceDisplayGetFramebuf>,          "sceDisplayGetFrameBuf",             'x', "pppi"},
	{0X36CDFADE, &WrapI_V<sceDisplayWaitVblank>,              "sceDisplayWaitVblank",              'i', "",   HLE_NOT_DISPATCH_SUSPENDED },
	{0X984C27E7, &WrapI_V<sceDisplayWaitVblankStart>,         "sceDisplayWaitVblankStart",         'i', "",   HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED },
	{0X40F1469C, &WrapI_I<sceDisplayWaitVblankStartMulti>,    "sceDisplayWaitVblankStartMulti",    'i', "i"   },
	{0X8EB9EC49, &WrapI_V<sceDisplayWaitVblankCB>,            "sceDisplayWaitVblankCB",            'i', "",   HLE_NOT_DISPATCH_SUSPENDED },
	{0X46F186C3, &WrapI_V<sceDisplayWaitVblankStartCB>,       "sceDisplayWaitVblankStartCB",       'i', "",   HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED },
	{0X77ED8B3A, &WrapI_I<sceDisplayWaitVblankStartMultiCB>,  "sceDisplayWaitVblankStartMultiCB",  'i', "i"   },
	{0XDBA6C4C4, &WrapF_V<sceDisplayGetFramePerSec>,          "sceDisplayGetFramePerSec",          'f', ""    },
	{0X773DD3A3, &WrapI_V<sceDisplayGetCurrentHcount>,        "sceDisplayGetCurrentHcount",        'i', ""    },
	{0X210EAB3A, &WrapI_V<sceDisplayGetAccumulatedHcount>,    "sceDisplayGetAccumulatedHcount",    'i', ""    },
	{0XA83EF139, &WrapI_I<sceDisplayAdjustAccumulatedHcount>, "sceDisplayAdjustAccumulatedHcount", 'i', "i"   },
	{0X9C6EAAD7, &WrapI_V<sceDisplayGetVcount>,               "sceDisplayGetVcount",               'i', ""    },
	{0XDEA197D4, &WrapU_UUU<sceDisplayGetMode>,               "sceDisplayGetMode",                 'x', "ppp" },
	{0X7ED59BC4, &WrapU_U<sceDisplaySetHoldMode>,             "sceDisplaySetHoldMode",             'x', "x"   },
	{0XA544C486, &WrapU_U<sceDisplaySetResumeMode>,           "sceDisplaySetResumeMode",           'x', "x"   },
	{0XBF79F646, &WrapU_U<sceDisplayGetResumeMode>,           "sceDisplayGetResumeMode",           'x', "p"   },
	{0XB4F378FA, &WrapU_V<sceDisplayIsForeground>,            "sceDisplayIsForeground",            'x', ""    },
	{0X31C4BAA8, &WrapU_UU<sceDisplayGetBrightness>,          "sceDisplayGetBrightness",           'x', "pp"  },
	{0X9E3C6DC6, &WrapU_II<sceDisplaySetBrightness>,          "sceDisplaySetBrightness",           'x', "ii"  },
	{0X4D4E10EC, &WrapU_V<sceDisplayIsVblank>,                "sceDisplayIsVblank",                'x', ""    },
	{0X21038913, &WrapU_V<sceDisplayIsVsync>,                 "sceDisplayIsVsync",                 'x', ""    },
	{0X996881D2, &WrapU_V<sceDisplay_driver_996881D2>,        "sceDisplay_driver_996881D2",        'x', ""    },
};

void Register_sceDisplay() {
	RegisterHLEModule("sceDisplay", ARRAY_SIZE(sceDisplay), sceDisplay);
}

void Register_sceDisplay_driver() {
	RegisterHLEModule("sceDisplay_driver", ARRAY_SIZE(sceDisplay), sceDisplay);
}

// For "Run at the display's 60 Hz": the host display's refresh period, when it's close to 60Hz.
// 0 when the setting doesn't apply. It's off while online, where other players run at 59.94.
static double DisplaySyncedVblankPeriod() {
	if (!g_Config.bSyncToDisplayRefresh || !g_Config.bVSync || framerate != 60 || IsNetworkConnected()) {
		return 0.0;
	}
	if (System_GetPropertyInt(SYSPROP_DEVICE_TYPE) == DEVICE_TYPE_VR) {
		return 0.0;
	}
	// 59.4 to 60.6 Hz, or twice that (two refreshes per frame) where allowed.
	const double framePeriod = 1.0 / 60.0;
	double period = 0.0;
	if (g_frameTiming.GetHostFramePeriod(framePeriod, 0.01, &period)) {
		return period;
	}
	if (g_frameTiming.GetHostRefreshPeriod(&period)) {
		// Measured, and doesn't fit.
		return 0.0;
	}
	const float hz = System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE);
	if (hz <= 0.0f) {
		return 0.0;
	}
	return FrameTiming::RefreshesPerFrame(1.0 / hz, framePeriod, 0.01, g_frameTiming.HalfRefreshAllowed()) / (double)hz;
}

static void __DisplaySetFramerate(void) {
	if (System_GetPropertyInt(SYSPROP_DEVICE_TYPE) == DEVICE_TYPE_VR)
		framerate = g_Config.bForce72Hz ? 72 : 60;
	else
		framerate = g_Config.iDisplayRefreshRate;

	frameMs = 1001.0 / (double)framerate;
	const double pspVblank = 1.001 / (double)framerate;
	const double displayVblank = DisplaySyncedVblankPeriod();
	timePerVblank = displayVblank > 0.0 ? displayVblank : pspVblank;
	hostSpeedRatio.store(pspVblank / timePerVblank, std::memory_order_relaxed);
}

double __DisplayGetHostSpeedRatio() {
	return hostSpeedRatio.load(std::memory_order_relaxed);
}
