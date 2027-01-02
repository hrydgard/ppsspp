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

// How far an aligned target may get from the unaligned one before it moves by a whole period. Past
// half a period so that once it has moved, noise in the vblank timestamps can't move it back.
constexpr double ALIGN_LIMIT = 0.625;

// The emulated display runs at 59.94Hz, and most host displays at about 60Hz. When the time we
// present at drifts across the point where a frame just makes or misses a host vblank, ordinary
// jitter makes frames alternate between the two for a second or more: repeated and dropped frames
// (stutter), once every 15-20 seconds. Waking at the same phase of the host's vblanks every frame
// keeps the present far from that point, and turns each crossing into a single repeated frame. The
// emulated frame rate stays the same on average, as the unaligned schedule is kept.
double FrameTiming::AlignToHostVblank(double target, double emuVblankPeriod, double phaseInPeriod, double minPhase) {
	double vblank = 0.0;
	double period = 0.0;
	double shift = 0.0;
	if (!GetHostVblank(&vblank, &period, &shift) || vblank < 0.0 || RefreshesPerFrame(period, emuVblankPeriod, 0.03, HalfRefreshAllowed()) == 0) {
		alignValid_ = false;
		return target;
	}

	// At two refreshes per frame, this still aligns to each refresh: when the drift moves the target by
	// a whole refresh, one frame shows for three refreshes instead of two.
	const double phase = vblank + std::max(period * phaseInPeriod, minPhase) + shift;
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

int FrameTiming::RefreshesPerFrame(double refreshPeriod, double framePeriod, double tolerance, bool allowTwo) {
	for (int n = 1; n <= (allowTwo ? 2 : 1); n++) {
		if (fabs(refreshPeriod * n - framePeriod) <= framePeriod * tolerance) {
			return n;
		}
	}
	return 0;
}

bool FrameTiming::HalfRefreshAllowed() {
#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(IOS)
	// Phone displays that switch between 60 and 120 Hz do so as the system decides, not per frame.
	return true;
#else
	std::lock_guard<std::mutex> guard(vblankLock_);
	return time_now_d() - fixedRefreshReported_ < 1.0;
#endif
}

bool FrameTiming::GetHostFramePeriod(double framePeriod, double tolerance, double *hostFramePeriod) {
	double period;
	if (!GetHostRefreshPeriod(&period)) {
		return false;
	}
	const int n = RefreshesPerFrame(period, framePeriod, tolerance, HalfRefreshAllowed());
	*hostFramePeriod = period * n;
	return n != 0;
}

bool FrameTiming::GetHostVblank(double *vblankTime, double *period, double *phaseShift) {
	if (phaseShift) {
		*phaseShift = 0.0;
	}
	std::lock_guard<std::mutex> guard(vblankLock_);
	if (time_now_d() - variableRefreshReported_ < 1.0) {
		// VRR: no fixed refresh to align to or run at.
		return false;
	}
	// When presents were displayed, from the backend, is the most direct.
	if (presentVblanks_.Get(vblankTime, period)) {
		// The shift was found against these times, so only applies with them.
		if (phaseShift) {
			*phaseShift = phaseShift_;
		}
		return true;
	}
	if (hostVblankFunc_) {
		return hostVblankFunc_(vblankTime, period);
	}
	return callbackVblanks_.Get(vblankTime, period);
}

void FrameTiming::NotifyHostVblank(double time) {
	std::lock_guard<std::mutex> guard(vblankLock_);
	callbackVblanks_.Notify(time);
}

bool FrameTiming::VblankTracker::Get(double *vblankTime, double *period) const {
	// Stale when the times stopped coming (the app is in the background, or the backend changed).
	if (measuredPeriod_ <= 0.0 || time_now_d() - lastVblank_ > 0.5) {
		return false;
	}
	*vblankTime = lastVblank_;
	*period = measuredPeriod_;
	return true;
}

// Starts measuring over from this time.
void FrameTiming::VblankTracker::Restart(double time) {
	lastVblank_ = time;
	measuredPeriod_ = 0.0;
	skippingRun_ = 0;
	vblankCount_ = 0;
	checkpointTime_[0] = time;
	checkpointCount_[0] = 0;
	numCheckpoints_ = 1;
	nextCheckpoint_ = 1;
}

void FrameTiming::VblankTracker::Notify(double time, double periodHint) {
	// Loose, as a hint measured from callbacks is rough at first. A refresh rate change is far more.
	if (periodHint > 0.0 && measuredPeriod_ > 0.0 && fabs(measuredPeriod_ - periodHint) > periodHint * 0.05) {
		// The hint says the refresh rate changed.
		Restart(time);
		return;
	}

	const double delta = time - lastVblank_;
	// How many vblanks since the last time (some can be skipped).
	const double guessPeriod = measuredPeriod_ > 0.0 ? measuredPeriod_ : (periodHint > 0.0 ? periodHint : delta);
	const double vblanks = guessPeriod > 0.0 ? std::round(delta / guessPeriod) : 0.0;
	const bool valid = lastVblank_ != 0.0 && delta > 1.0 / 500.0 && delta < 0.25 && vblanks >= 1.0 &&
		fabs(delta - vblanks * guessPeriod) < guessPeriod * 0.25;
	if (!valid) {
		// A gap, or the refresh rate changed: start measuring over.
		Restart(time);
		return;
	}
	lastVblank_ = time;

	// Without a hint, times that keep coming two or more vblanks apart mean the display slowed down to
	// a fraction of the measured rate (120 to 60 Hz), which still fits the old period. Skipped vblanks
	// (a busy thread) don't go on for two seconds.
	if (vblanks >= 2.0 && periodHint <= 0.0) {
		if (++skippingRun_ >= 120) {
			Restart(time);
			return;
		}
	} else {
		skippingRun_ = 0;
	}

	vblankCount_ += (int64_t)vblanks;
	const int newest = (nextCheckpoint_ + CHECKPOINTS - 1) % CHECKPOINTS;
	if (vblankCount_ - checkpointCount_[newest] >= VBLANKS_PER_CHECKPOINT) {
		checkpointTime_[nextCheckpoint_] = time;
		checkpointCount_[nextCheckpoint_] = vblankCount_;
		nextCheckpoint_ = (nextCheckpoint_ + 1) % CHECKPOINTS;
		numCheckpoints_ = std::min(numCheckpoints_ + 1, (int)CHECKPOINTS);
	}

	const int oldest = numCheckpoints_ < CHECKPOINTS ? 0 : nextCheckpoint_;
	const int64_t count = vblankCount_ - checkpointCount_[oldest];
	if (count >= 30) {
		measuredPeriod_ = (time - checkpointTime_[oldest]) / (double)count;
	} else if (measuredPeriod_ <= 0.0) {
		// A first guess, until there's enough to measure across.
		measuredPeriod_ = delta / vblanks;
	}
}

// A present is displayed at the first vblank whose deadline it makes, so its delay (queue to display)
// is the time to that deadline plus a fixed lead. With the alignment, every present comes at the same
// phase, so the delay stays the same, unless:
// - The phase is at the deadline. Jitter then makes presents alternate between two vblanks: delays a
//   refresh apart that switch back and forth, or with FIFO a queue that keeps growing by a frame.
//   Moving the phase by half a refresh puts it as far from the deadline as it gets.
// - Frames were queued after a stall and the queue stayed that deep: the delay stays a refresh or
//   more over the lowest. Waiting one refresh longer, once, drains a frame.
void FrameTiming::NotifyPresentFeedback(const PresentFeedback &feedback) {
	const double queuePresent = feedback.queuePresent;
	const double actualPresent = feedback.actualPresent;
	std::lock_guard<std::mutex> guard(vblankLock_);
	if (feedback.refreshRateKnown && feedback.variableRefresh) {
		// Presents show when they come, so the delay checks don't apply either.
		variableRefreshReported_ = actualPresent;
		lastDelay_ = -1.0;
		delaySecondsFilled_ = 0;
		return;
	}
	if (feedback.refreshRateKnown) {
		fixedRefreshReported_ = actualPresent;
	}
	// The refresh period, as presents can be several refreshes apart. Callbacks measure it where the
	// presentation engine doesn't say.
	double periodHint = feedback.refreshPeriod;
	double callbackVblank;
	if (periodHint <= 0.0 && callbackVblanks_.Get(&callbackVblank, &periodHint) == false) {
		periodHint = 0.0;
	}
	presentVblanks_.Notify(actualPresent, periodHint);

	const double delay = actualPresent - queuePresent;
	double vblank;
	double period;
	if (delay < 0.0 || delay > 0.5 || !presentVblanks_.Get(&vblank, &period)) {
		lastDelay_ = -1.0;
		return;
	}

	if (lastDelay_ >= 0.0 && fabs(delay - lastDelay_) > period * 0.5) {
		delaySwitches_++;
	}
	lastDelay_ = delay;

	if (delaySecondsFilled_ == 0) {
		delaySecondStart_ = actualPresent;
		delayMin_[0] = delay;
		delaySecond_ = 0;
		delaySecondsFilled_ = 1;
		return;
	}
	if (actualPresent - delaySecondStart_ >= 1.0) {
		EndDelaySecond(actualPresent);
		delaySecond_ = (delaySecond_ + 1) % DELAY_SECONDS;
		delayMin_[delaySecond_] = delay;
		delaySecondsFilled_ = std::min(delaySecondsFilled_ + 1, (int)DELAY_SECONDS);
		delaySecondStart_ = actualPresent;
		delaySwitches_ = 0;
	} else {
		delayMin_[delaySecond_] = std::min(delayMin_[delaySecond_], delay);
	}
}

void FrameTiming::EndDelaySecond(double now) {
	double vblank;
	double period;
	if (!presentVblanks_.Get(&vblank, &period) || now < delayChecksFrom_) {
		excessSeconds_ = 0;
		return;
	}

	// Presents alternating between two vblanks: at the deadline.
	bool atDeadline = delaySwitches_ >= 4;

	double lowest = delayMin_[delaySecond_];
	for (int i = 0; i < delaySecondsFilled_; i++) {
		lowest = std::min(lowest, delayMin_[i]);
	}
	if (delaySecondsFilled_ >= 3 && delayMin_[delaySecond_] > lowest + period * 0.75) {
		excessSeconds_++;
	} else {
		excessSeconds_ = 0;
	}
	if (excessSeconds_ >= 2) {
		excessSeconds_ = 0;
		// With FIFO, presents at the deadline show up as a queue that keeps growing by a frame.
		if (now - lastDrain_ < 10.0) {
			atDeadline = true;
		}
		INFO_LOG(Log::System, "Frame timing: presents are displayed %0.1f ms later than they can be, waiting a refresh to drain the queue", (delayMin_[delaySecond_] - lowest) * 1000.0);
		lastDrain_ = now;
		drainRequested_ = true;
		// Restart the delay history, as draining changes it.
		delaySecondsFilled_ = 0;
		delayChecksFrom_ = now + 2.0;
	}

	if (atDeadline) {
		phaseShiftStreak_ = now - lastPhaseShift_ < 10.0 ? phaseShiftStreak_ + 1 : 1;
		lastPhaseShift_ = now;
		if (phaseShiftStreak_ > 3) {
			WARN_LOG(Log::System, "Frame timing: moving the phase didn't keep presents off the deadline, not trying for a minute");
			phaseShiftStreak_ = 0;
			delayChecksFrom_ = now + 60.0;
			return;
		}
		phaseShift_ = std::fmod(phaseShift_ + period * 0.5, period);
		INFO_LOG(Log::System, "Frame timing: presents are at the presentation deadline, moving the phase by half a refresh (now %0.1f ms)", phaseShift_ * 1000.0);
		delayChecksFrom_ = now + 2.0;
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
