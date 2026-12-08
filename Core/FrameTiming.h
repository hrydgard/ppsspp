#pragma once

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
	// refreshes at about the emulated vblank rate. Returns the target unchanged when there's no vblank
	// timing for the host display, or its rate is too different.
	double AlignToHostVblank(double target, double emuVblankPeriod);
	void ResetVblankAlignment() {
		alignValid_ = false;
	}

	// Gives the time (as time_now_d()) of a recent host vblank, and the refresh period. Platforms
	// that can provide that set this.
	typedef bool (*HostVblankFunc)(double *vblankTime, double *period);
	void SetHostVblankFunc(HostVblankFunc func) {
		hostVblankFunc_ = func;
	}

private:
	// For use on the next Present. These two are set by ComputePresentMode.
	Draw::PresentMode presentMode_;
	bool fastForwardSkipFlip_;

	double waitUntil_;
	double *curTimePtr_;

	HostVblankFunc hostVblankFunc_ = nullptr;
	// How far the last aligned target was from the unaligned one.
	double alignOffset_ = 0.0;
	bool alignValid_ = false;
};

extern FrameTiming g_frameTiming;


void WaitUntil(double now, double timestamp, const char *reason);
