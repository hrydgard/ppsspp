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

// 16 bit Stereo

// These must be powers of 2.
#define MAX_BUFSIZE_DEFAULT (4096) // 2*64ms - had to double it for nVidia Shield which has huge buffers
#define MAX_BUFSIZE_EXTRA   (8192)

#define TARGET_BUFSIZE_MARGIN 512

#define TARGET_BUFSIZE_DEFAULT 1680 // 40 ms
#define TARGET_BUFSIZE_EXTRA 3360 // 80 ms

// While lag sync paces: over the output's period, and without one to go by.
#define TARGET_BUFSIZE_LAG_SYNC_MARGIN 192 // 4.4 ms
#define TARGET_BUFSIZE_LAG_SYNC_UNKNOWN 882 // 20 ms

#define TARGET_EXCESS_DROP 220 // 5 ms
// How long a dropped excess is crossfaded over, so the skip doesn't click. Shorter than any drop.
static const int EXCESS_DROP_FADE = 128;  // 2.9 ms

#define MAX_FREQ_SHIFT  600.0f  // how far off can we be from 44100 Hz
#define CONTROL_FACTOR  0.2f // in freq_shift per fifo size offset
#define CONTROL_AVG     32.0f

#include "ppsspp_config.h"
#include <algorithm>
#include <cstring>
#include <atomic>

#include "Common/Common.h"
#include "Common/System/System.h"
#include "Common/Log.h"
#include "Common/Math/SIMDHeaders.h"
#include "Common/Math/CrossSIMD.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/HW/StereoResampler.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/Util/AudioFormat.h"  // for clamp_u16
#include "Core/System.h"

StereoResampler::StereoResampler() noexcept
		: maxBufsize_(MAX_BUFSIZE_DEFAULT)
	  , targetBufsize_(TARGET_BUFSIZE_DEFAULT) {
	// Need to have space for the worst case in case it changes.
	buffer_ = new int16_t[MAX_BUFSIZE_EXTRA * 2]();

	// Some Android devices are v-synced to non-60Hz framerates. We simply timestretch audio to fit.
	// TODO: should only do this if auto frameskip is off?
	float refresh = System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE);

	// If framerate is "close"...
	if (refresh != 60.0f && refresh > 50.0f && refresh < 70.0f) {
		int input_sample_rate = (int)(44100 * (refresh / 60.0f));
		INFO_LOG(Log::Audio, "StereoResampler: Adjusting target sample rate to %dHz", input_sample_rate);
		inputSampleRateHz_ = input_sample_rate;
	}

	UpdateBufferSize();
}

StereoResampler::~StereoResampler() {
	delete[] buffer_;
	buffer_ = nullptr;
}

int StereoResampler::TargetBufferSize() {
	if (g_Config.bExtraAudioBuffering) {
		return TARGET_BUFSIZE_EXTRA;
	}
	int systemBufsize = System_GetPropertyInt(SYSPROP_AUDIO_FRAMES_PER_BUFFER);
	int target = TARGET_BUFSIZE_DEFAULT;
	if (systemBufsize > 0 && target < systemBufsize + TARGET_BUFSIZE_MARGIN) {
		target = std::min(4096, systemBufsize + TARGET_BUFSIZE_MARGIN);
	}
	// While lag sync paces, audio arrives every millisecond or two rather than a frame's worth at
	// a time, so the buffer only has to cover the output's period, a little jitter, and how far
	// emulation has recently fallen behind (a slow display list, say).
	if (__DisplayGetLagSyncMode() == LagSyncMode::PACING) {
		const int behind = (int)(__DisplayGetLagSyncBehindPeak() * 44100.0);
		const int lagSyncTarget = (systemBufsize > 0 ? systemBufsize + TARGET_BUFSIZE_LAG_SYNC_MARGIN : TARGET_BUFSIZE_LAG_SYNC_UNKNOWN) + behind;
		target = std::min(target, lagSyncTarget);
	}
	return target;
}

void StereoResampler::UpdateBufferSize() {
	targetBufsize_ = TargetBufferSize();
	if (g_Config.bExtraAudioBuffering || targetBufsize_ * 2 > MAX_BUFSIZE_DEFAULT) {
		maxBufsize_ = MAX_BUFSIZE_EXTRA;
	} else {
		maxBufsize_ = MAX_BUFSIZE_DEFAULT;
	}
}

// factor is a 0.12-bit fixed point number.
template<bool multiply>
inline void ClampBufferToS16(s16 *out, const s32 *in, size_t size, int factor) {
	if (multiply) {
		// Let's SIMD later. Unfortunately for s16 operations, SSE2 is very different and odd
		// so CrossSIMD won't be very useful.
		// LLVM autovec does an okay job with this on ARM64, it turns out.
		for (size_t i = 0; i < size; i++) {
			// A loud mix times a 12-bit factor can pass 32 bits.
			out[i] = (s16)std::clamp(((s64)in[i] * factor) >> 12, (s64)-32768, (s64)32767);
		}
	} else {
#ifdef _M_SSE
		// Size will always be 16-byte aligned as the hwBlockSize is.
		while (size >= 8) {
			__m128i in1 = _mm_loadu_si128((__m128i *)in);
			__m128i in2 = _mm_loadu_si128((__m128i *)(in + 4));
			__m128i packed = _mm_packs_epi32(in1, in2);  // pack with signed saturation, perfect.
			_mm_storeu_si128((__m128i *)out, packed);
			out += 8;
			in += 8;
			size -= 8;
		}
#elif PPSSPP_ARCH(ARM_NEON)
		// Dynamic shifts can only be left, but it's signed - negate to shift right.
		while (size >= 8) {
			int32x4_t in1 = vld1q_s32(in);
			int32x4_t in2 = vld1q_s32(in + 4);
			int16x4_t packed1 = vqmovn_s32(in1);
			int16x4_t packed2 = vqmovn_s32(in2);
			vst1_s16(out, packed1);
			vst1_s16(out + 4, packed2);
			out += 8;
			in += 8;
			size -= 8;
		}
#endif
		// This does the remainder if SIMD was used, otherwise it does it all.
		for (size_t i = 0; i < size; i++) {
			out[i] = clamp_s16(in[i]);
		}
	}
}

inline void ClampBufferToS16WithVolume(s16 *out, const s32 *in, size_t size, int volume) {
	// The last parameter to ClampBufferToS16 is no longer a shift, now it's a 12-bit multiplier.
	if (volume >= 4096) {
		ClampBufferToS16<false>(out, in, size, 0);
	} else if (volume <= 0) {
		memset(out, 0, size * sizeof(s16));
	} else {
		ClampBufferToS16<true>(out, in, size, volume);
	}
}

void StereoResampler::Clear() {
	memset(buffer_, 0, maxBufsize_ * 2 * sizeof(int16_t));
}

inline int16_t MixSingleSample(int16_t s1, int16_t s2, uint16_t frac) {
	// The difference is up to 17 bits and frac 16, so the product needs 64 bits.
	int32_t value = s1 + (int32_t)(((int64_t)(s2 - s1) * frac) >> 16);
	if (value < -32767)
		return -32767;
	else if (value > 32767)
		return 32767;
	else
		return (int16_t)value;
}

void StereoResampler::DeclickRamp::Apply(int16_t &l, int16_t &r) {
	l = clamp_s16(l + off[0] * left / DECLICK_RAMP);
	r = clamp_s16(r + off[1] * left / DECLICK_RAMP);
	left--;
}

// Executed from sound stream thread, pulling sound out of the buffer.
int StereoResampler::Mix(s16 *samples, unsigned int numSamples, bool consider_framelimit, int sample_rate) {
	if (!samples)
		return 0;

	if (!buffer_) {
		return 0;
	}

	unsigned int currentSample;

	// Cache access in non-volatile variable
	// This is the only function changing the read value, so it's safe to
	// cache it locally although it's written here.
	// The writing pointer will be modified outside, but it will only increase,
	// so we will just ignore new written data while interpolating (until it wraps...).
	// Without this cache, the compiler wouldn't be allowed to optimize the
	// interpolation loop.
	u32 indexR = indexR_.load();
	u32 indexW = indexW_.load();

	const int INDEX_MASK = (maxBufsize_ * 2 - 1);

	// This is only for debug visualization, not used for anything.
	lastBufSize_ = ((indexW - indexR) & INDEX_MASK) / 2;

	// Drift prevention mechanism.
	float numLeft = (float)(((indexW - indexR) & INDEX_MASK) / 2);
	// If we had to discard samples the last frame due to underrun,
	// apply an adjustment here. Otherwise we'll overestimate how many
	// samples we need.
	numLeft -= droppedSamples_;
	droppedSamples_ = 0;

	// The rate adjustment below can only drain a full buffer slowly (taking around ten seconds from
	// a startup fill down to a small target), so drop a lasting excess in one go. The lowest level
	// over a window only stays high when there's an excess: when emulation bursts a frame of audio
	// at a time, the level swings, and its troughs fall below the target.
	windowMin_ = std::min(windowMin_, (int)numLeft);
	windowSamples_ += numSamples;
	if (windowSamples_ >= (u32)sample_rate / 4) {
		const int excess = windowMin_ - targetBufsize_;
		if (excess > TARGET_EXCESS_DROP) {
			// Jumping straight ahead puts a step in the waveform, which is a click. So the start of
			// what follows the skip is crossfaded in place, from what would have played next into
			// itself: the join continues the waveform, and the skip is only heard as a few
			// milliseconds of the sound missing. The producer only writes past indexW, so this part
			// of the buffer is ours.
			const u32 skipTo = indexR + excess * 2;
			const int fade = std::min(EXCESS_DROP_FADE, (int)(((indexW - skipTo) & INDEX_MASK) / 2));
			for (int i = 0; i < fade; i++) {
				const int64_t newWeight = (int64_t)i * 65536 / fade;
				for (int c = 0; c < 2; c++) {
					const int64_t from = buffer_[(indexR + i * 2 + c) & INDEX_MASK];
					int16_t &to = buffer_[(skipTo + i * 2 + c) & INDEX_MASK];
					to = (int16_t)((from * (65536 - newWeight) + to * newWeight) >> 16);
				}
			}
			indexR = skipTo;
			numLeft -= excess;
			numLeftI_ -= excess;
			droppedExcess_ += excess;
		}
		windowMin_ = INT32_MAX;
		windowSamples_ = 0;
	}

	// numLeftI_ here becomes a lowpass filtered version of numLeft.
	numLeftI_ = (numLeft + numLeftI_ * (CONTROL_AVG - 1.0f)) / CONTROL_AVG;

	// Here we try to keep the buffer size around m_lowwatermark (which is
	// really now more like desired_buffer_size) by adjusting the speed.
	// Note that the speed of adjustment here does not take the buffer size into
	// account. Since this is called once per "output frame", the frame size
	// will affect how fast this algorithm reacts, which can't be a good thing.
	float offset = (numLeftI_ - (float)targetBufsize_) * CONTROL_FACTOR;
	if (offset > MAX_FREQ_SHIFT) offset = MAX_FREQ_SHIFT;
	if (offset < -MAX_FREQ_SHIFT) offset = -MAX_FREQ_SHIFT;

	outputSampleRateHz_ = (float)(inputSampleRateHz_ + offset);
	const u32 ratio = (u32)(65536.0 * outputSampleRateHz_ / (double)sample_rate);
	ratio_ = ratio;
	// TODO: consider a higher-quality resampling algorithm.
	// TODO: Add a fast path for 1:1.
	u32 frac = frac_;
	for (currentSample = 0; currentSample < numSamples * 2; currentSample += 2) {
		if (((indexW - indexR) & INDEX_MASK) <= 2) {
			// Ran out!
			// int missing = numSamples * 2 - currentSample;
			// ILOG("Resampler underrun: %d (numSamples: %d, currentSample: %d)", missing, numSamples, currentSample / 2);
			underrunCount_++;
			break;
		}
		u32 indexR2 = indexR + 2; //next sample
		s16 l1 = buffer_[indexR & INDEX_MASK]; //current
		s16 r1 = buffer_[(indexR + 1) & INDEX_MASK]; //current
		s16 l2 = buffer_[indexR2 & INDEX_MASK]; //next
		s16 r2 = buffer_[(indexR2 + 1) & INDEX_MASK]; //next
		samples[currentSample] = MixSingleSample(l1, l2, (u16)frac);
		samples[currentSample + 1] = MixSingleSample(r1, r2, (u16)frac);
		frac += ratio;
		indexR += 2 * (frac >> 16);
		frac &= 0xffff;
	}
	frac_ = frac;

	// Let's not count the underrun padding here.
	const int mixed = currentSample / 2;
	outputSampleCount_ += mixed;

	// After running dry, ease from the last sample sent into the new data instead of jumping to it.
	if (rampInPending_ && mixed > 0) {
		rampIn_.Start(lastOut_[0] - samples[0], lastOut_[1] - samples[1]);
		rampInPending_ = false;
	}
	for (int i = 0; i < mixed && rampIn_.left > 0; i++) {
		rampIn_.Apply(samples[i * 2], samples[i * 2 + 1]);
	}

	// Running dry: fade the last sample to silence. Holding it and then jumping back to the new data clicks.
	if (currentSample < numSamples * 2) {
		const int startL = mixed > 0 ? samples[(mixed - 1) * 2] : lastOut_[0];
		const int startR = mixed > 0 ? samples[(mixed - 1) * 2 + 1] : lastOut_[1];
		for (int i = 0; currentSample < numSamples * 2; currentSample += 2, i++) {
			const int w = std::max(0, DECLICK_RAMP - i);
			samples[currentSample] = (s16)(startL * w / DECLICK_RAMP);
			samples[currentSample + 1] = (s16)(startR * w / DECLICK_RAMP);
		}
		rampIn_.left = 0;
		rampInPending_ = true;
	}
	if (numSamples > 0) {
		lastOut_[0] = samples[(numSamples - 1) * 2];
		lastOut_[1] = samples[(numSamples - 1) * 2 + 1];
	}

	// Flush cached variable
	indexR_.store(indexR);
	return mixed;
}

int StereoResampler::BufferedSamples() const {
	return ((indexW_.load() - indexR_.load()) & (maxBufsize_ * 2 - 1)) / 2;
}

// Executes on the emulator thread, pushing sound into the buffer.
void StereoResampler::PushSamples(const s32 *samples, unsigned int numSamples, float multiplier) {
	inputSampleCount_ += numSamples;

	UpdateBufferSize();
	const int INDEX_MASK = (maxBufsize_ * 2 - 1);
	// Cache access in non-volatile variable
	// indexR isn't allowed to cache in the audio throttling loop as it
	// needs to get updates to not deadlock.
	u32 indexW = indexW_.load();

	u32 cap = maxBufsize_ * 2;
	// If fast-forwarding, no need to fill up the entire buffer, just screws up timing after releasing the fast-forward button.
	if (PSP_CoreParameter().fastForward) {
		cap = targetBufsize_ * 2;
	}

	// Check if we have enough free space
	// indexW == indexR_ results in empty buffer, so indexR must always be smaller than indexW
	if (numSamples * 2 + ((indexW - indexR_.load()) & INDEX_MASK) >= cap) {
		if (!PSP_CoreParameter().fastForward) {
			overrunCount_++;
		}
		// TODO: "Timestretch" by doing a windowed overlap with existing buffer content?
		// The next block written must not jump from what is already queued.
		rampWritePending_ = true;
		return;
	}

	// 12-bit volume.
	int volume = (int)(multiplier * 4096.0f);

	// Check if we need to roll over to the start of the buffer during the copy.
	unsigned int indexW_left_samples = maxBufsize_ * 2 - (indexW & INDEX_MASK);
	if (numSamples * 2 > indexW_left_samples) {
		ClampBufferToS16WithVolume(&buffer_[indexW & INDEX_MASK], samples, indexW_left_samples, volume);
		ClampBufferToS16WithVolume(&buffer_[0], samples + indexW_left_samples, numSamples * 2 - indexW_left_samples, volume);
	} else {
		ClampBufferToS16WithVolume(&buffer_[indexW & INDEX_MASK], samples, numSamples * 2, volume);
	}

	// A block was dropped: ease the new block in from the last queued sample, so the gap isn't a click.
	if (rampWritePending_ && numSamples > 0) {
		rampWrite_.Start(lastWritten_[0] - buffer_[indexW & INDEX_MASK], lastWritten_[1] - buffer_[(indexW + 1) & INDEX_MASK]);
		rampWritePending_ = false;
	}
	for (unsigned int i = 0; i < numSamples && rampWrite_.left > 0; i++) {
		rampWrite_.Apply(buffer_[(indexW + i * 2) & INDEX_MASK], buffer_[(indexW + i * 2 + 1) & INDEX_MASK]);
	}
	if (numSamples > 0) {
		lastWritten_[0] = buffer_[(indexW + (numSamples - 1) * 2) & INDEX_MASK];
		lastWritten_[1] = buffer_[(indexW + (numSamples - 1) * 2 + 1) & INDEX_MASK];
	}

	indexW_ += numSamples * 2;
	lastPushSize_ = numSamples;
}

void StereoResampler::GetAudioDebugStats(char *buf, size_t bufSize) {
	double elapsed = time_now_d() - startTime_;

	double effective_input_sample_rate = (double)inputSampleCount_ / elapsed;
	double effective_output_sample_rate = (double)outputSampleCount_ / elapsed;

	double bufferLatencyMs = 1000.0 * (double)lastBufSize_ / (double)inputSampleRateHz_;
	double targetMs = 1000.0 * (double)targetBufsize_ / (double)inputSampleRateHz_;
	char lagSync[64] = "off";
	switch (__DisplayGetLagSyncMode()) {
	case LagSyncMode::PACING:
		snprintf(lagSync, sizeof(lagSync), "pacing (small target, %0.1fms of it for stalls)", __DisplayGetLagSyncBehindPeak() * 1000.0);
		break;
	case LagSyncMode::BURSTING:
		snprintf(lagSync, sizeof(lagSync), "on, but bursting (host too busy)");
		break;
	default:
		break;
	}
	snprintf(buf, bufSize,
		"Audio buffer: %d/%d (%0.1fms, target: %d = %0.1fms)\n"
		"Lag sync: %s\n"
		"Filtered: %0.2f\n"
		"Underruns: %d\n"
		"Overruns: %d\n"
		"Excess dropped: %d\n"
		"Sample rate: %d (input: %d)\n"
		"Effective input sample rate: %0.2f\n"
		"Effective output sample rate: %0.2f\n"
		"Push size: %d\n"
		"Ratio: %0.6f\n",
		lastBufSize_,
		maxBufsize_,
		bufferLatencyMs,
		targetBufsize_,
		targetMs,
		lagSync,
		numLeftI_,
		underrunCountTotal_,
		overrunCountTotal_,
		droppedExcess_,
		(int)outputSampleRateHz_,
		inputSampleRateHz_,
		effective_input_sample_rate,
		effective_output_sample_rate,
		lastPushSize_,
		(float)ratio_ / 65536.0f);
	underrunCountTotal_ += underrunCount_;
	overrunCountTotal_ += overrunCount_;
	underrunCount_ = 0;
	overrunCount_ = 0;

	// Use this to remove the bias from the startup.
	// if (elapsed > 3.0) {
		//ResetStatCounters();
	// }
}

void StereoResampler::ResetStatCounters() {
	underrunCount_ = 0;
	overrunCount_ = 0;
	underrunCountTotal_ = 0;
	overrunCountTotal_ = 0;
	droppedExcess_ = 0;
	inputSampleCount_ = 0;
	outputSampleCount_ = 0;
	startTime_ = time_now_d();
}
