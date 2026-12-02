// Copyright (c) 2015- PPSSPP Project and Dolphin Project.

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

// Adapted from Dolphin.

#pragma once

#include <cstdint>
#include <atomic>

#include "Common/CommonTypes.h"

struct AudioDebugStats;

class StereoResampler {
public:
	StereoResampler() noexcept;
	~StereoResampler();

	// Called from audio threads. Returns how many of the samples came from the buffer, the rest is
	// padding after an underrun.
	int Mix(s16 *samples, unsigned int numSamples, bool consider_framelimit, int sampleRate);

	// Called from main thread
	// This clamps the samples to 16-bit before starting to work on them.
	// Volume is a multiplier from 0.0f to 1.0f.
	void PushSamples(const s32* samples, unsigned int num_samples, float volume);

	void Clear();

	void GetAudioDebugStats(char *buf, size_t bufSize);
	void ResetStatCounters();

	// The buffer fill to aim for, in 44.1 kHz stereo frames. GranularMixer sizes its queue from this too.
	static int TargetBufferSize();

	// In stereo samples at the input rate.
	int BufferedSamples() const;
	int CurrentTargetBufferSize() const { return targetBufsize_; }
	int DroppedExcess() const { return droppedExcess_; }

private:
	void UpdateBufferSize();

	int maxBufsize_;
	int targetBufsize_;

	// This can be adjusted, for the case of non-60hz output (a few hz off).
	int inputSampleRateHz_ = 44100;

	int16_t *buffer_ = nullptr;
	std::atomic<u32> indexW_{};
	std::atomic<u32> indexR_{};
	float numLeftI_ = 0.0f;

	u32 frac_ = 0;
	float outputSampleRateHz_ = 0.0;
	int lastBufSize_ = 0;
	int lastPushSize_ = 0;
	u32 ratio_ = 0;

	int underrunCount_ = 0;
	int overrunCount_ = 0;
	int underrunCountTotal_ = 0;
	int overrunCountTotal_ = 0;

	int droppedSamples_ = 0;

	// Lowest buffer level seen this window, see Mix.
	int windowMin_ = INT32_MAX;
	u32 windowSamples_ = 0;
	int droppedExcess_ = 0;

	// De-clicking. A ramp adds an offset that shrinks to zero over DECLICK_RAMP frames (about 1.5 ms),
	// continuing across calls, so that the new data starts where the old left off.
	static constexpr int DECLICK_RAMP = 64;
	struct DeclickRamp {
		int off[2]{};
		int left = 0;
		void Start(int offL, int offR) {
			off[0] = offL;
			off[1] = offR;
			left = DECLICK_RAMP;
		}
		void Apply(int16_t &l, int16_t &r);
	};
	// Output side (audio thread): the last sample sent, and easing the real data back in after
	// running dry.
	int16_t lastOut_[2]{};
	bool rampInPending_ = false;
	DeclickRamp rampIn_;
	// Input side (emulator thread): the last sample written, and easing in the block after a dropped one.
	int16_t lastWritten_[2]{};
	bool rampWritePending_ = false;
	DeclickRamp rampWrite_;

	int64_t inputSampleCount_ = 0;
	int64_t outputSampleCount_ = 0;

	double startTime_ = 0.0;
};
