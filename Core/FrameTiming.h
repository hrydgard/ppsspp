#pragma once

#include <atomic>
#include <mutex>

#include "Common/GPU/thin3d.h"

// See big comment in the CPP file.

namespace Draw {
class DrawContext;
}

class FrameTiming {
public:
	void DeferWaitUntil(double until, double *curTimePtr);
	void PostSubmit();
	void ComputePresentMode(Draw::DrawContext *draw, bool fastForward);

	bool FastForwardNeedsSkipFlip() const {
		return fastForwardSkipFlip_;
	}
	Draw::PresentMode PresentMode() const {
		return presentMode_;
	}

	// Moves a frame's wait target onto a fixed phase of the host display's vblanks, for when the host
	// refreshes at about the emulated vblank rate, or twice it where that's allowed (see
	// HalfRefreshAllowed). phase is where in the host's refresh period, as a fraction of it after a
	// vblank, but at least minPhase seconds after. Returns the target unchanged when there's no vblank
	// timing for the host display, or its rate doesn't fit.
	double AlignToHostVblank(double target, double emuVblankPeriod, double phase, double minPhase = 0.0);
	void ResetVblankAlignment() {
		alignValid_ = false;
	}

	// Gives the host display's refresh period, and the time (as time_now_d()) of a recent vblank, or
	// a negative time if that isn't known. Returns false if the period isn't known either. Platforms
	// that can provide these set this.
	typedef bool (*HostVblankFunc)(double *vblankTime, double *period);
	void SetHostVblankFunc(HostVblankFunc func) {
		hostVblankFunc_ = func;
	}
	bool GetHostRefreshPeriod(double *period) {
		double vblankTime;
		return GetHostVblank(&vblankTime, period);
	}
	// The host's refresh period, or twice it where HalfRefreshAllowed, whichever is within tolerance
	// (a fraction) of framePeriod.
	bool GetHostFramePeriod(double framePeriod, double tolerance, double *hostFramePeriod);
	// 1 or 2 refreshes per frame, or 0 if neither fits.
	static int RefreshesPerFrame(double refreshPeriod, double framePeriod, double tolerance, bool allowTwo);
	// Whether a frame may span two host refreshes (60 fps at 120 Hz). Not on desktop monitors that may
	// be VRR, unless VK_EXT_present_timing says the refresh rate is fixed.
	bool HalfRefreshAllowed();
	// For platforms that get a callback on each vblank (Choreographer, CADisplayLink) instead of
	// setting a HostVblankFunc: the vblank's time, as time_now_d(). Callable from any thread. The
	// refresh period is measured from these.
	void NotifyHostVblank(double time);
	// From backends that report when each present was displayed (VK_EXT_present_timing,
	// VK_GOOGLE_display_timing). Callable from any thread. The display times are preferred to
	// NotifyHostVblank's as vblank times, and the delay from queueing to display moves the alignment's
	// phase off the presentation deadline, and finds frames queued for longer than needed.
	void NotifyPresentFeedback(const PresentFeedback &feedback);
	// True once after NotifyPresentFeedback found frames queued a refresh or more longer than they
	// need (after a stall, say). The frame timing then waits one refresh longer, once, so the queue
	// drains.
	bool TakeQueueDrainRequest() {
		return drainRequested_.exchange(false);
	}

private:
	// For use on the next Present. These two are set by ComputePresentMode.
	Draw::PresentMode presentMode_;
	bool fastForwardSkipFlip_;

	double waitUntil_;
	double *curTimePtr_;

	bool GetHostVblank(double *vblankTime, double *period, double *phaseShift = nullptr);
	void EndDelaySecond(double now);

	// Measures the refresh period from vblank times, which can skip vblanks.
	class VblankTracker {
	public:
		// periodHint: the refresh period, where the presentation engine says (0 if not). With it, times
		// that are always several vblanks apart (presents in a 30 fps game) still measure the refresh.
		void Notify(double time, double periodHint = 0.0);
		// False before there's a period, or when the times stopped coming.
		bool Get(double *vblankTime, double *period) const;

	private:
		void Restart(double time);

		double lastVblank_ = 0.0;
		double measuredPeriod_ = 0.0;
		// Consecutive times two or more vblanks apart.
		int skippingRun_ = 0;
		// Checkpoints (time, vblank count) over the last minute or so. The period is measured across all
		// of them, so a time arriving late or early barely changes it.
		enum { CHECKPOINTS = 64, VBLANKS_PER_CHECKPOINT = 64 };
		double checkpointTime_[CHECKPOINTS]{};
		int64_t checkpointCount_[CHECKPOINTS]{};
		int numCheckpoints_ = 0;
		int nextCheckpoint_ = 0;
		int64_t vblankCount_ = 0;
	};

	HostVblankFunc hostVblankFunc_ = nullptr;

	// Guards the trackers and the present delay state.
	std::mutex vblankLock_;
	VblankTracker callbackVblanks_;
	VblankTracker presentVblanks_;
	// The presentation engine said the display's refresh rate is variable (VRR), at this time. There's
	// nothing to align to then.
	double variableRefreshReported_ = -100.0;
	// And when it last said the refresh rate is fixed.
	double fixedRefreshReported_ = -100.0;

	// From NotifyPresentFeedback: the delay from queueing a present to its display, per second.
	enum { DELAY_SECONDS = 8 };
	double delayMin_[DELAY_SECONDS]{};
	int delaySecond_ = 0;
	int delaySecondsFilled_ = 0;
	double delaySecondStart_ = 0.0;
	double lastDelay_ = -1.0;
	// Consecutive presents whose delays differed by half a refresh or more, this second.
	int delaySwitches_ = 0;
	int excessSeconds_ = 0;
	double lastDrain_ = -100.0;
	// Seconds the delay pattern checks are off for, after something changed the delays on purpose.
	double delayChecksFrom_ = 0.0;
	std::atomic<bool> drainRequested_{ false };
	// Added to the alignment's phase (seconds), moved by half a refresh when the presents turn out to
	// be at the presentation deadline.
	double phaseShift_ = 0.0;
	double lastPhaseShift_ = -100.0;
	// Phase moves less than 10 seconds apart. Something else must be moving the presents if moving the
	// phase keeps not helping.
	int phaseShiftStreak_ = 0;

	// How far the last aligned target was from the unaligned one.
	double alignOffset_ = 0.0;
	bool alignValid_ = false;
};

extern FrameTiming g_frameTiming;


void WaitUntil(double now, double timestamp, const char *reason);
