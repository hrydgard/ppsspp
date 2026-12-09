#pragma once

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

private:
	// For use on the next Present. These two are set by ComputePresentMode.
	Draw::PresentMode presentMode_;
	bool fastForwardSkipFlip_;

	double waitUntil_;
	double *curTimePtr_;

	bool GetHostVblank(double *vblankTime, double *period);

	HostVblankFunc hostVblankFunc_ = nullptr;

	// From NotifyHostVblank.
	std::mutex vblankLock_;
	double lastVblank_ = 0.0;
	double measuredPeriod_ = 0.0;
	// Checkpoints (time, vblank count) over the last minute or so. The period is measured across all of
	// them, so a callback arriving late or early barely changes it.
	enum { VBLANK_CHECKPOINTS = 64, VBLANKS_PER_CHECKPOINT = 64 };
	double checkpointTime_[VBLANK_CHECKPOINTS]{};
	int64_t checkpointCount_[VBLANK_CHECKPOINTS]{};
	int numCheckpoints_ = 0;
	int nextCheckpoint_ = 0;
	int64_t vblankCount_ = 0;
	// How far the last aligned target was from the unaligned one.
	double alignOffset_ = 0.0;
	bool alignValid_ = false;
};

extern FrameTiming g_frameTiming;


void WaitUntil(double now, double timestamp, const char *reason);
