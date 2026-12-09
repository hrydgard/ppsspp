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
	// refreshes at about the emulated vblank rate. phase is where in the host's refresh period, as a
	// fraction of it after a vblank. Returns the target unchanged when there's no vblank timing for the
	// host display, or its rate is too different.
	double AlignToHostVblank(double target, double emuVblankPeriod, double phase);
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
		void Notify(double time);
		// False before there's a period, or when the times stopped coming.
		bool Get(double *vblankTime, double *period) const;

	private:
		double lastVblank_ = 0.0;
		double measuredPeriod_ = 0.0;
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
