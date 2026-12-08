// Frame timing
//
// A frame on the main thread should look a bit like this:
//
// 1. -- Wait for the right time to start the frame  (alternatively, see this is step 8).
// 2. Sample inputs (on some platforms, this is done continouously during step 3)
// 3. Run CPU
// 4. Submit GPU commands (there's no reason to ever wait before this).
// 5. -- Wait for the right time to present
// 6. Send Present command
// 7. Do other end-of-frame stuff
//
// To minimize latency, we should *maximize* 1 and *minimize* 5 (while still keeping some margin to soak up hitches).
// Additionally, if too many completed frames have been buffered up, we need a feedback mechanism, so we can temporarily
// artificially increase 1 in order to "catch the CPU up".
//
// There are some other things that can influence the frame timing:
// * Unthrottling. If vsync is off or the backend can change present mode dynamically, we can simply disable all waits during unthrottle.
// * Frame skipping. This gets complicated.
// * The game not actually asking for flips, like in static loading screens

#include <algorithm>
#include <cmath>
#include "ppsspp_config.h"
#include "Common/Profiler/Profiler.h"
#include "Common/Log.h"
#include "Common/System/Display.h"
#include "Common/TimeUtil.h"

#include "Core/RetroAchievements.h"
#include "Core/CoreParameter.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "Core/Config.h"
#include "Core/HW/Display.h"
#include "Core/HLE/sceNet.h"
#include "Core/FrameTiming.h"

FrameTiming g_frameTiming;

constexpr double g_MaxSleepTime = 0.5;  // 500ms.

// Note: To avoid hang bugs, this has a maximum of 0.5 second wait time.
void WaitUntil(double now, double timestamp, const char *reason) {
#if 1
	// Use precise timing.
	sleep_precise(std::min(timestamp - now, g_MaxSleepTime), reason);
#else

#if PPSSPP_PLATFORM(WINDOWS)
	// Old method. TODO: Should we make an option?
	while (time_now_d() < timestamp) {
		sleep_ms(1, reason); // Sleep for 1ms on this thread
	}
#else
	const double left = timestamp - now;
	if (left > 0.0 && left < g_MaxSleepTime) {
		usleep((long)(left * 1000000));
	}
#endif

#endif
}

void FrameTiming::DeferWaitUntil(double until, double *curTimePtr) {
	_dbg_assert_(until > 0.0);
	waitUntil_ = until;
	curTimePtr_ = curTimePtr;
}

void FrameTiming::PostSubmit() {
	if (waitUntil_ != 0.0) {
		WaitUntil(time_now_d(), waitUntil_, "post-submit");
		if (curTimePtr_) {
			*curTimePtr_ = waitUntil_;
			curTimePtr_ = nullptr;
		}
		waitUntil_ = 0.0;
	}
}

// Where in the host's refresh period we wake up to present, as a fraction of the period after a
// vblank. Presenting shortly after a vblank leaves the most room before the next one.
constexpr double VBLANK_PHASE = 0.15;
// How far an aligned target may get from the unaligned one before it moves by a whole period. Past
// half a period so that once it has moved, noise in the vblank timestamps can't move it back.
constexpr double ALIGN_LIMIT = 0.625;

// The emulated display runs at 59.94Hz, and most host displays at about 60Hz. When the time we
// present at drifts across the point where a frame just makes or misses a host vblank, ordinary
// jitter makes frames alternate between the two for a second or more: repeated and dropped frames
// (stutter), once every 15-20 seconds. Waking at the same phase of the host's vblanks every frame
// keeps the present far from that point, and turns each crossing into a single repeated frame. The
// emulated frame rate stays the same on average, as the unaligned schedule is kept.
double FrameTiming::AlignToHostVblank(double target, double emuVblankPeriod) {
	double vblank = 0.0;
	double period = 0.0;
	if (!GetHostVblank(&vblank, &period) || vblank < 0.0 || fabs(period - emuVblankPeriod) > emuVblankPeriod * 0.03) {
		alignValid_ = false;
		return target;
	}

	const double phase = vblank + period * VBLANK_PHASE;
	// Continue from the last frame's offset, so the target only moves by a whole period when the
	// offset reaches the limit.
	const double estimate = alignValid_ ? target + alignOffset_ : target;
	double aligned = phase + std::round((estimate - phase) / period) * period;
	const double limit = alignValid_ ? period * ALIGN_LIMIT : period * 0.5;
	if (aligned - target < -limit) {
		aligned += period;
	} else if (aligned - target >= limit) {
		aligned -= period;
	}

	alignOffset_ = aligned - target;
	alignValid_ = true;
	return aligned;
}

bool FrameTiming::GetHostVblank(double *vblankTime, double *period) {
	if (hostVblankFunc_) {
		return hostVblankFunc_(vblankTime, period);
	}
	std::lock_guard<std::mutex> guard(vblankLock_);
	// Stale when the callbacks stopped (the app is in the background).
	if (measuredPeriod_ <= 0.0 || time_now_d() - lastVblank_ > 0.5) {
		return false;
	}
	*vblankTime = lastVblank_;
	*period = measuredPeriod_;
	return true;
}

void FrameTiming::NotifyHostVblank(double time) {
	std::lock_guard<std::mutex> guard(vblankLock_);
	const double delta = time - lastVblank_;
	// How many vblanks since the last callback (callbacks can be skipped when the thread is busy).
	const double guessPeriod = measuredPeriod_ > 0.0 ? measuredPeriod_ : delta;
	const double vblanks = guessPeriod > 0.0 ? std::round(delta / guessPeriod) : 0.0;
	const bool valid = lastVblank_ != 0.0 && delta > 1.0 / 500.0 && delta < 0.25 && vblanks >= 1.0 &&
		fabs(delta - vblanks * guessPeriod) < guessPeriod * 0.25;
	lastVblank_ = time;
	if (!valid) {
		// A gap, or the refresh rate changed: start measuring over.
		measuredPeriod_ = 0.0;
		vblankCount_ = 0;
		checkpointTime_[0] = time;
		checkpointCount_[0] = 0;
		numCheckpoints_ = 1;
		nextCheckpoint_ = 1;
		return;
	}

	vblankCount_ += (int64_t)vblanks;
	const int newest = (nextCheckpoint_ + VBLANK_CHECKPOINTS - 1) % VBLANK_CHECKPOINTS;
	if (vblankCount_ - checkpointCount_[newest] >= VBLANKS_PER_CHECKPOINT) {
		checkpointTime_[nextCheckpoint_] = time;
		checkpointCount_[nextCheckpoint_] = vblankCount_;
		nextCheckpoint_ = (nextCheckpoint_ + 1) % VBLANK_CHECKPOINTS;
		numCheckpoints_ = std::min(numCheckpoints_ + 1, (int)VBLANK_CHECKPOINTS);
	}

	const int oldest = numCheckpoints_ < VBLANK_CHECKPOINTS ? 0 : nextCheckpoint_;
	const int64_t count = vblankCount_ - checkpointCount_[oldest];
	if (count >= 30) {
		measuredPeriod_ = (time - checkpointTime_[oldest]) / (double)count;
	} else if (measuredPeriod_ <= 0.0) {
		// A first guess, until there's enough to measure across.
		measuredPeriod_ = delta / vblanks;
	}
}

void FrameTiming::ComputePresentMode(Draw::DrawContext *draw, bool fastForward) {
	if (!draw) {
		// This happens in headless mode.
		fastForwardSkipFlip_ = true;
		presentMode_ = Draw::PresentMode::FIFO;
		return;
	}

	_dbg_assert_(draw->GetDeviceCaps().presentModesSupported != (Draw::PresentMode)0);

	if (draw->GetDeviceCaps().presentModesSupported == Draw::PresentMode::FIFO) {
		// Only FIFO mode is supported (like on iOS and some GLES backends).
		fastForwardSkipFlip_ = true;
		presentMode_ = Draw::PresentMode::FIFO;
		return;
	}

	// More than one present mode is supported. Use careful logic.

	// The user has requested vsync off.
	if (!g_Config.bVSync) {
		if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::IMMEDIATE) {
			// Use immediate mode, whether fast-forwarding or not.
			presentMode_ = Draw::PresentMode::IMMEDIATE;
			fastForwardSkipFlip_ = false;
			return;
		}
		// Inconsistent state - vsync is off but immediate mode is not supported.
		// We will simply force on VSync.
		g_Config.bVSync = true;
	}

	// At this point, vsync is always on. What decides now is whether MAILBOX or IMMEDIATE is available,
	// and also if we need an unsynced mode.

	// OK, vsync is requested (or immediate is not available). If mailbox is supported, it works the same as IMMEDIATE above.

	if (g_Config.bLowLatencyPresent) {
		// Use mailbox if available. It works fine for both fast-forward and normal.
		if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::MAILBOX) {
			presentMode_ = Draw::PresentMode::MAILBOX;
			fastForwardSkipFlip_ = false;
			return;
		}
		// We could force off lowLatencyPresent here, but it's no good when changing between backends.
		// So let's leave it on in the background, maybe the user just went from Vulkan to OpenGL.
	}

	// At this point, low-latency mode is not available, and vsync is on. We see if we can use INSTANT
	// mode for fast-forwarding, or if we need to resort to frameskipping.
	if (draw->GetDeviceCaps().presentInstantModeChange) {
		if (fastForward) {
			presentMode_ = Draw::PresentMode::IMMEDIATE;
			fastForwardSkipFlip_ = false;
			return;
		}
	}

	// Finally, fallback to FIFO mode, with skip-flip in fast-forward.
	presentMode_ = Draw::PresentMode::FIFO;
	fastForwardSkipFlip_ = true;
}
