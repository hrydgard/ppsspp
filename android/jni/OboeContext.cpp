// Audio output and microphone input through Oboe, which uses AAudio where it's
// available (Android 8.1+) and falls back to OpenSL ES on older devices.

#include <algorithm>
#include <mutex>
#include <vector>

#include <oboe/Oboe.h>

#include "Common/Log.h"
#include "Common/System/System.h"
#include "Common/Thread/ThreadUtil.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "android/jni/OboeContext.h"

// Owns the streams. Held by shared_ptr since after a disconnect, Oboe calls the error
// callback on a thread of its own that can outlive the OboeContext.
class OboeContext::Streams : public oboe::AudioStreamDataCallback, public oboe::AudioStreamErrorCallback, public std::enable_shared_from_this<OboeContext::Streams> {
public:
	Streams(AndroidAudioCallback cb, int sampleRate)
		: audioCallback_(cb), sampleRate_(sampleRate) {
		// The setting isn't offered before Android 8.1, where AAudio isn't stable.
		if (g_Config.iAndroidAudioApi == (int)AndroidAudioApi::AAUDIO && oboe::AudioStreamBuilder::isAAudioRecommended()) {
			audioApi_ = oboe::AudioApi::AAudio;
		}
		// Global in Oboe, and only read when an AAudio stream is opened. Never enable it beyond what
		// the device's aaudio.mmap_policy allows: setMMapEnabled(true) forces the policy to AUTO, and
		// a Xiaomi Pad 5 Pro (Android 13) got stuck on a blank screen at launch after we started doing that.
		oboe::OboeExtensions::setMMapEnabled(g_Config.bAndroidAudioMMap && oboe::OboeExtensions::isMMapSupported());
	}

	bool StartOutput() {
		std::lock_guard<std::mutex> guard(mutex_);
		return OpenOutput();
	}

	bool StartInput(int sampleRate) {
		std::lock_guard<std::mutex> guard(mutex_);
		CloseStream(input_);
		// The PSP mic runs at 44100, 22050 or 11025 Hz. Oboe resamples from whatever the device has.
		inputSampleRate_ = sampleRate > 0 ? sampleRate : 44100;
		return OpenInput();
	}

	void StopInput() {
		std::lock_guard<std::mutex> guard(mutex_);
		CloseStream(input_);
		inputSampleRate_ = 0;
	}

	void Shutdown() {
		std::lock_guard<std::mutex> guard(mutex_);
		shutdown_ = true;
		CloseOutput();
		CloseStream(input_);
	}

	oboe::DataCallbackResult onAudioReady(oboe::AudioStream *stream, void *audioData, int32_t numFrames) override {
		if (stream->getDirection() == oboe::Direction::Output) {
			// Grows the buffer a burst at a time when we underrun.
			if (outputTuner_) {
				outputTuner_->tune();
			}
			audioCallback_((short *)audioData, numFrames, stream->getSampleRate(), nullptr);
		} else {
			// This is the audio thread, so just buffer it. The CPU thread picks it up.
			AndroidAudio_Recording_Push((const int16_t *)audioData, numFrames);
		}
		return oboe::DataCallbackResult::Continue;
	}

	// On Oboe's error thread, which closes the stream next. See AudioControlThread for why it has to be attached.
	void onErrorBeforeClose(oboe::AudioStream *stream, oboe::Result error) override {
		AttachThreadToJNI();
	}

	// Oboe has already closed the stream by now. A disconnect (headphones unplugged, a Bluetooth
	// device going away) means the route changed, so open a new stream on the new default device.
	void onErrorAfterClose(oboe::AudioStream *stream, oboe::Result error) override {
		// Attached in onErrorBeforeClose. Declared first, so that it detaches last.
		struct Detacher {
			~Detacher() { DetachThreadFromJNI(); }
		} detacher;
		// Deleting the stream can drop the last other reference to us, so these go after the lock is released.
		std::shared_ptr<Streams> self = shared_from_this();
		std::shared_ptr<oboe::AudioStream> dead;
		std::lock_guard<std::mutex> guard(mutex_);
		auto pending = std::find_if(pendingError_.begin(), pendingError_.end(), [stream](const auto &s) { return s.get() == stream; });
		if (pending != pendingError_.end()) {
			// We closed it ourselves already.
			dead = std::move(*pending);
			pendingError_.erase(pending);
			return;
		}
		if (shutdown_) {
			return;
		}
		const bool isOutput = stream == output_.get();
		const bool isInput = stream == input_.get();
		if (!isOutput && !isInput) {
			return;
		}
		WARN_LOG(Log::Audio, "Oboe: %s stream closed with error: %s", isOutput ? "output" : "input", oboe::convertToText(error));
		if (isOutput) {
			outputTuner_.reset();
			dead = std::move(output_);
		} else {
			dead = std::move(input_);
		}
		if (error != oboe::Result::ErrorDisconnected) {
			OboeContext::SetErrorString(std::string("Stream error: ") + oboe::convertToText(error));
			return;
		}
		if (isOutput) {
			OpenOutput();
		} else if (inputSampleRate_) {
			OpenInput();
		}
	}

private:
	// The ones below are called with mutex_ held.
	bool OpenOutput() {
		oboe::AudioStreamBuilder builder;
		builder.setDirection(oboe::Direction::Output)
			->setAudioApi(audioApi_)
			->setPerformanceMode(oboe::PerformanceMode::LowLatency)
			->setSharingMode(oboe::SharingMode::Shared)
			->setUsage(oboe::Usage::Game)
			->setFormat(oboe::AudioFormat::I16)
			->setFormatConversionAllowed(true)
			->setChannelCount(oboe::ChannelCount::Stereo)
			->setChannelConversionAllowed(true)
			->setSampleRate(sampleRate_)
			->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Medium)
			// No setFramesPerDataCallback: NativeMix takes any size, and forcing one makes Oboe add a
			// block adapter, which holds back an extra buffer when it doesn't match the burst (MMAP
			// streams often have a smaller burst than PROPERTY_OUTPUT_FRAMES_PER_BUFFER).
			->setDataCallback(this)
			->setErrorCallback(shared_from_this());
		oboe::Result result = builder.openStream(output_);
		if (result != oboe::Result::OK) {
			output_.reset();
			return Fail("Failed to open output stream", result);
		}
		// Ask before starting. Once started, a disconnect makes Oboe close the AAudio stream on its own error
		// thread, without our mutex, and asking a closed stream crashes. Only ask AAudio: an OpenSL ES stream
		// has no AAudio stream underneath.
		const bool mmap = output_->getAudioApi() == oboe::AudioApi::AAudio && output_->getUnderlyingStream() && oboe::OboeExtensions::isMMapUsed(output_.get());
		// Starts at two bursts.
		outputTuner_ = std::make_unique<oboe::LatencyTuner>(*output_);
		result = output_->requestStart();
		if (result != oboe::Result::OK) {
			CloseOutput();
			return Fail("Failed to start output stream", result);
		}
		char info[256];
		snprintf(info, sizeof(info), "%s%s, %d Hz, burst %d, buffer %d, %s, device %d",
			oboe::convertToText(output_->getAudioApi()),
			mmap ? " (MMAP)" : "",
			output_->getSampleRate(), output_->getFramesPerBurst(), output_->getBufferSizeInFrames(),
			oboe::convertToText(output_->getPerformanceMode()), output_->getDeviceId());
		INFO_LOG(Log::Audio, "Oboe: Output stream open: %s", info);
		OboeContext::SetInfoString(info);
		return true;
	}

	bool OpenInput() {
		oboe::AudioStreamBuilder builder;
		builder.setDirection(oboe::Direction::Input)
			->setAudioApi(audioApi_)
			->setSharingMode(oboe::SharingMode::Shared)
			->setFormat(oboe::AudioFormat::I16)
			->setFormatConversionAllowed(true)
			->setChannelCount(oboe::ChannelCount::Mono)
			->setChannelConversionAllowed(true)
			->setSampleRate(inputSampleRate_)
			->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Medium)
			->setDataCallback(this)
			->setErrorCallback(shared_from_this());
		oboe::Result result = builder.openStream(input_);
		if (result != oboe::Result::OK) {
			input_.reset();
			return Fail("Failed to open input stream", result);
		}
		result = input_->requestStart();
		if (result != oboe::Result::OK) {
			CloseStream(input_);
			return Fail("Failed to start input stream", result);
		}
		INFO_LOG(Log::Audio, "Oboe: Input stream open: %d Hz", input_->getSampleRate());
		return true;
	}

	void CloseOutput() {
		if (output_) {
			oboe::ResultWithValue<int32_t> xruns = output_->getXRunCount();
			INFO_LOG(Log::Audio, "Oboe: Closing output stream, buffer %d, underruns %d", output_->getBufferSizeInFrames(), xruns ? xruns.value() : -1);
		}
		// Stopped first, so the callback is done with the tuner.
		CloseStream(output_);
		outputTuner_.reset();
	}

	void CloseStream(std::shared_ptr<oboe::AudioStream> &stream) {
		if (stream) {
			stream->stop();
			stream->close();
			// If it has had an error, Oboe's error thread is on its way to onErrorAfterClose with it. That thread
			// only holds a reference if the error came after openStream was done, so keep it until then.
			if (stream->getLastErrorCallbackResult() != oboe::Result::OK) {
				pendingError_.push_back(std::move(stream));
			}
			stream.reset();
		}
	}

	static bool Fail(const char *what, oboe::Result result) {
		ERROR_LOG(Log::Audio, "Oboe: %s: %s", what, oboe::convertToText(result));
		OboeContext::SetErrorString(std::string(what) + ": " + oboe::convertToText(result));
		return false;
	}

	AndroidAudioCallback audioCallback_;
	int sampleRate_;
	oboe::AudioApi audioApi_ = oboe::AudioApi::OpenSLES;

	std::mutex mutex_;
	bool shutdown_ = false;
	std::shared_ptr<oboe::AudioStream> output_;
	// Only touched by the audio callback while output_ is running.
	std::unique_ptr<oboe::LatencyTuner> outputTuner_;
	std::shared_ptr<oboe::AudioStream> input_;
	int inputSampleRate_ = 0;
	// Closed streams whose error callback is still to come.
	std::vector<std::shared_ptr<oboe::AudioStream>> pendingError_;
};

OboeContext::OboeContext(AndroidAudioCallback cb, int _FramesPerBuffer, int _SampleRate)
	: AudioContext(cb, _FramesPerBuffer, _SampleRate) {
	// Only used by the OpenSL ES fallback, which can't query the device's native values itself.
	oboe::DefaultStreamValues::SampleRate = sampleRate;
	oboe::DefaultStreamValues::FramesPerBurst = framesPerBuffer;
	streams_ = std::make_shared<Streams>(cb, sampleRate);
}

bool OboeContext::Init() {
	return streams_->StartOutput();
}

bool OboeContext::AudioRecord_Start(int sampleRate) {
	return streams_->StartInput(sampleRate);
}

bool OboeContext::AudioRecord_Stop() {
	streams_->StopInput();
	return true;
}

OboeContext::~OboeContext() {
	streams_->Shutdown();
	INFO_LOG(Log::Audio, "Oboe: Shutdown - finished");
}
