
// Headless version of PPSSPP, for testing using http://code.google.com/p/pspautotests/ .
// See headless/README.md.
// To build on non-windows systems, just run CMake in the SDL directory, it will build both a normal ppsspp and the headless version.
//
// Example command line to run a test in the VS debugger (useful to debug failures):
// > --root pspautotests/tests/../ --compare --timeout-wall=5 --graphics=software pspautotests/tests/cpu/cpu_alu/cpu_alu.prx
// Example command line for taking screenshots from a frame dump:
// > -l --graphics=vulkan --screenshot-save=vt_ref.bmp "D:\PSP ISO\dump\Depth\11578 Virtua Tennis pause menu ULES00126_0002.zip" --resolution-scale=2
// Example command line for messing with the vsh:
// > -l --vsh --memread=break --memwrite=break --break=break
// Example command line for looking at crash output:
// > -l --graphics=software pspautotests/tests/cpu/crash/crash_read_f32.prx
//
// NOTE: In MSVC, don't forget to set the working directory to $ProjectDir\.. in debug settings.

#include "ppsspp_config.h"
#include <atomic>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <thread>
#if PPSSPP_PLATFORM(ANDROID)
#include <jni.h>
#endif

#include <algorithm>

#include "Common/Profiler/Profiler.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"

#include "Common/CommonWindows.h"
#if PPSSPP_PLATFORM(WINDOWS)
#if PPSSPP_API(ANY_GL)
#include "Windows/GPU/WindowsGLContext.h"
#endif
#include "Windows/GPU/D3D11Context.h"
#else
#include <csignal>
#endif
#include "Common/CPUDetect.h"
#include "Common/ExceptionHandlerSetup.h"
#include "Common/File/VFS/VFS.h"
#include "Common/File/VFS/DirectoryReader.h"
#include "Common/File/FileUtil.h"
#include "GPU/Debugger/Playback.h"
#include "Common/GPU/GraphicsContext.h"
#include "Common/Net/Resolve.h"
#include "Common/TimeUtil.h"
#include "Common/StringUtils.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/GPU/Vulkan/VulkanGraphicsContext.h"
#if PPSSPP_API(METAL)
#include "Common/GPU/Metal/MetalGraphicsContext.h"
#endif
#include "Core/CmdLine.h"
#include "Common/Net/HTTPRequest.h"
#include "Common/Net/URL.h"
#include "Core/Config.h"
#include "Core/Instance.h"
#include "Core/ConfigValues.h"
#include "Core/Core.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/CoreTiming.h"
#include "Core/EmuThread.h"
#include "Core/FrameTiming.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/__sceAudio.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HW/Display.h"
#include "Core/HW/GranularMixer.h"
#include "Core/HW/StereoResampler.h"
#include "Core/MIPS/MIPSTables.h"
#include "Core/System.h"
#include "Core/Util/PSARUnpack.h"
#include "Core/Util/PkgUnpack.h"
#include "headless/ReverseEngineer.h"
#include "Core/WebServer.h"
#include "Core/HLE/sceUtility.h"
#include "Core/Instance.h"
#include "Core/SaveState.h"
#include "GPU/GPUCommon.h"
#include "GPU/Common/FramebufferManagerCommon.h"
#include "Common/Log.h"
#include "Common/Log/LogManager.h"

#include "Compare.h"
#if defined(_WIN32)
#include "WindowsHeadlessHost.h"
#elif defined(SDL)
#include "SDLHeadlessGLGraphicsContext.h"
#elif PPSSPP_PLATFORM(ANDROID)
#include "AndroidHeadlessGLContext.h"
#endif

static Path g_comparisonScreenshot;
static Path g_screenshotSavePath;
static Path g_screenshotDir;
static Path g_depthSavePath;
static Path g_stencilSavePath;
static bool g_screenshotRenderTarget = false;
static Path g_screenshotDiffPath;
static bool g_screenshotSaveKeepAlpha = false;
static bool g_screenshotSaved = false;
static double g_maxScreenshotError = 0.0;
static bool g_screenshotFailed = false;
static std::string g_debugOutputBuffer;
// Set when a run was asked for a configuration that couldn't be honoured. That isn't a test result,
// so it fails the process whether or not this run was comparing anything.
static bool g_configRefused = false;
// Set when a test or game failed to boot. Like g_configRefused, this fails the process even when not comparing.
static bool g_bootFailed = false;
static bool g_writeFailureScreenshot = true;
// --results: a line per test, flushed as each finishes, so a crash leaves the earlier ones.
static FILE *g_resultsFile = nullptr;
// Shader compiles the draw context reported as failed (only OpenGL reports them), counted per test.
static std::atomic<int> g_shaderErrors{};
// --ignore-gpu-bugs, as Draw::Bugs values.
static std::vector<uint32_t> g_ignoredGPUBugs;
static bool g_writeDebugOutput = true;
// Whether the emulated program's stdout/stderr are forwarded to ours. On by default - just running
// a homebrew and seeing what it prints is the most basic thing headless does. Off for test runs,
// where the only output that should reach the console is what the comparison produces.
static bool g_forwardHostOutput = true;
// Set from the savestate callback on the emu thread, read after it has been joined.
static bool g_stateLoadFailed = false;
static bool g_stateLoadPending = false;
// Set by --save-state. Saving needs the game to actually be running, so it happens from the run
// loop rather than up front like a load does.
static std::string g_stateToSave;

#if PPSSPP_PLATFORM(ANDROID)
JNIEnv *getEnv() {
	return nullptr;
}

jclass findClass(const char *name) {
	return nullptr;
}

// Defined in app-android.cpp for the app itself, which this doesn't link.
jobject Android_GetActivity(JNIEnv *env) {
	return nullptr;
}

bool System_AudioRecordingIsAvailable() { return false; }
#endif

#if PPSSPP_PLATFORM(IOS)
// Defined by the iOS app (ios/main.mm), which this doesn't link.
bool System_AudioRecordingIsAvailable() { return false; }
#endif

// Temporary hacks around annoying linking errors.
void NativeFrame(GraphicsContext *graphicsContext) { }
void NativeResized() { }

void System_LaunchUrl(LaunchUrlType urlType, std::string_view url) {}
std::string System_GetProperty(SystemProperty prop) { return ""; }
std::vector<std::string> System_GetPropertyStringVec(SystemProperty prop) { return std::vector<std::string>(); }
// --audio-sink: pulls audio through the resampler on a steady clock, the way an output device's
// callback does, to see how full the buffer runs and how often it runs dry.
class AudioSink {
public:
	static constexpr int SAMPLE_RATE = 48000;

	void Start(int periodFrames, bool granular) {
		periodFrames_ = periodFrames;
		if (granular) {
			granular_ = std::make_unique<GranularMixer>();
		} else {
			resampler_ = std::make_unique<StereoResampler>();
		}
		thread_ = std::thread([this] { Run(); });
	}
	void Stop() {
		if (thread_.joinable()) {
			stop_ = true;
			thread_.join();
		}
	}
	bool Active() const { return periodFrames_ > 0; }
	int PeriodFrames() const { return periodFrames_; }
	// Counting starts once the game runs in real time, not while a state loads.
	void StartCounting() { counting_ = true; }
	void Push(const s32 *audio, int numSamples, float volume) {
		if (granular_) {
			granular_->PushSamples(audio, numSamples, volume);
		} else {
			resampler_->PushSamples(audio, numSamples, volume);
		}
	}
	// Like the app, which has nothing to clear in the granular mixer.
	void Clear() {
		if (resampler_) {
			resampler_->Clear();
		}
	}

	void Print() const {
		const double toMs = 1000.0 / 44100.0;
		const double avg = pulls_ ? (double)sumBuffered_ / pulls_ * toMs : 0.0;
		if (granular_) {
			fprintf(stderr, "Audio sink (granular): %d pulls of %d frames, %d with an underrun (%d underruns), queue before a pull %.1f/%.1f/%.1f ms min/avg/max, cap %.1f/%.1f/%.1f ms min/avg/max, %d overruns\n",
				pulls_, periodFrames_, shortPulls_, underruns_, minBuffered_ * toMs, avg, maxBuffered_ * toMs,
				minCap_ * toMs, pulls_ ? (double)sumCap_ / pulls_ * toMs : 0.0, maxCap_ * toMs, overruns_);
			return;
		}
		fprintf(stderr, "Audio sink: %d pulls of %d frames, %d short (%d frames missing), buffer before a pull %.1f/%.1f/%.1f ms min/avg/max, target %.1f ms, %.1f ms of excess dropped\n",
			pulls_, periodFrames_, shortPulls_, missingFrames_, minBuffered_ * toMs, avg,
			maxBuffered_ * toMs, resampler_->CurrentTargetBufferSize() * toMs, resampler_->DroppedExcess() * toMs);
	}

private:
	void Run() {
		std::vector<s16> out(periodFrames_ * 2);
		const double period = (double)periodFrames_ / SAMPLE_RATE;
		double next = time_now_d();
		while (!stop_) {
			next += period;
			const double now = time_now_d();
			if (next > now) {
				sleep_precise(next - now, "audio-sink");
			} else if (now - next > 0.1) {
				// Stalled (the debugger, say), start over rather than pulling a backlog.
				next = now;
			}
			int buffered;
			bool isShort;
			if (granular_) {
				buffered = granular_->QueuedSamples();
				const int underrunsBefore = granular_->Underruns();
				const int overrunsBefore = granular_->Overruns();
				// As the app does, see NativeMix.
				float vps, fpsEstimate, actualFps;
				__DisplayGetFPS(&vps, &fpsEstimate, &actualFps);
				granular_->Mix(out.data(), periodFrames_, SAMPLE_RATE, fpsEstimate);
				const int newUnderruns = granular_->Underruns() - underrunsBefore;
				isShort = newUnderruns > 0;
				if (counting_) {
					underruns_ += newUnderruns;
					overruns_ += granular_->Overruns() - overrunsBefore;
					const int cap = granular_->QueueCapSamples();
					sumCap_ += cap;
					minCap_ = std::min(minCap_, cap);
					maxCap_ = std::max(maxCap_, cap);
				}
			} else {
				buffered = resampler_->BufferedSamples();
				const int mixed = resampler_->Mix(out.data(), periodFrames_, false, SAMPLE_RATE);
				isShort = mixed < periodFrames_;
				if (counting_ && isShort) {
					missingFrames_ += periodFrames_ - mixed;
				}
			}
			if (!counting_) {
				continue;
			}
			pulls_++;
			if (isShort) {
				shortPulls_++;
			}
			sumBuffered_ += buffered;
			minBuffered_ = std::min(minBuffered_, buffered);
			maxBuffered_ = std::max(maxBuffered_, buffered);
		}
	}

	std::unique_ptr<StereoResampler> resampler_;
	std::unique_ptr<GranularMixer> granular_;
	std::thread thread_;
	std::atomic<bool> stop_{};
	std::atomic<bool> counting_{};
	int periodFrames_ = 0;
	int pulls_ = 0;
	int shortPulls_ = 0;
	int missingFrames_ = 0;
	int64_t sumBuffered_ = 0;
	int minBuffered_ = INT_MAX;
	int maxBuffered_ = 0;
	// Granular only.
	int underruns_ = 0;
	int overruns_ = 0;
	int64_t sumCap_ = 0;
	int minCap_ = INT_MAX;
	int maxCap_ = 0;
};

static AudioSink g_audioSink;

int64_t System_GetPropertyInt(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_SYSTEMVERSION:
		return 31;
	case SYSPROP_AUDIO_SAMPLE_RATE:
		return g_audioSink.Active() ? AudioSink::SAMPLE_RATE : -1;
	case SYSPROP_AUDIO_FRAMES_PER_BUFFER:
		return g_audioSink.Active() ? g_audioSink.PeriodFrames() : -1;
	default:
		return -1;
	}
}
float System_GetPropertyFloat(SystemProperty prop) { return -1.0f; }
bool System_GetPropertyBool(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_IS_HEADLESS: return true;
#if PPSSPP_PLATFORM(IOS)
	// Not without a debugger attached, which a devicectl launch doesn't have.
	case SYSPROP_CAN_JIT: return false;
#else
	case SYSPROP_CAN_JIT: return true;
#endif
	default:
		return false;
	}
}
void System_Notify(SystemNotification notification) {}
void System_PostUIMessage(UIMessage message, std::string_view param) {}
void System_RunOnMainThread(std::function<void()>) {}
std::vector<std::string> System_GetCameraDeviceList() { return std::vector<std::string>(); }
void System_AskForPermission(SystemPermission permission) {}
PermissionStatus System_GetPermissionStatus(SystemPermission permission) { return PERMISSION_STATUS_GRANTED; }
void System_AudioGetDebugStats(char *buf, size_t bufSize) { if (buf) buf[0] = '\0'; }
void System_AudioClear() {
	if (g_audioSink.Active()) {
		g_audioSink.Clear();
	}
}
void System_AudioPushSamples(const s32 *audio, int numSamples, float volume) {
	if (g_audioSink.Active()) {
		g_audioSink.Push(audio, numSamples, volume);
	}
}
bool System_MakeRequest(SystemRequestType type, int requestId, const std::string &param1, const std::string &param2, int64_t param3, int64_t param4) { return false; }

// TODO: To avoid having to define these here, these should probably be turned into system "requests".
bool NativeSaveSecret(std::string_view nameOfSecret, std::string_view data) { return false; }
std::string NativeLoadSecret(std::string_view nameOfSecret) {
	return "";
}

int printUsage(const CommandLineOptions &options, const char *progname, const char *reason) {
	options.PrintUsage(progname, reason);
	fprintf(stderr, "  --flash0=DIR          use DIR as flash0: instead of the bundled assets (e.g. a real dump)\n");
	return 1;
}

void FlushDebugOutput() {
	if (!g_debugOutputBuffer.empty()) {
		fwrite(g_debugOutputBuffer.data(), sizeof(char), g_debugOutputBuffer.length(), stdout);
		g_debugOutputBuffer.clear();
	}
}

void SetComparisonScreenshot(const Path &filename, double maxError) {
	g_comparisonScreenshot = filename;
	g_maxScreenshotError = maxError;
}
void SetScreenshotSavePath(const Path &filename) {
	g_screenshotSavePath = filename;
}
void SetWriteFailureScreenshot(bool flag) {
	g_writeFailureScreenshot = flag;
}

void SendDebugOutput(DebugOutputChannel channel, std::string_view output) {
	if (channel != DebugOutputChannel::Debug) {
		if (!g_forwardHostOutput)
			return;
		// Straight through, unmodified - and flushed, so it interleaves with the debug channel in
		// the order the program actually wrote it.
		FlushDebugOutput();
		fflush(stdout);
		FILE *stream = channel == DebugOutputChannel::StdErr ? stderr : stdout;
		fwrite(output.data(), sizeof(char), output.length(), stream);
		fflush(stream);
		return;
	}

	if (!g_writeDebugOutput)
		return;
#ifdef _WIN32
	std::string str(output);
	OutputDebugStringUTF8(str.c_str());
#endif
	if (output.find('\n') != output.npos) {
		g_debugOutputBuffer += output;
		FlushDebugOutput();
	} else {
		g_debugOutputBuffer += output;
	}
}

void SendAndCollectOutput(std::string_view output) {
	SendDebugOutput(DebugOutputChannel::Debug, output);
	if (PSP_CoreParameter().collectDebugOutput) {
		*PSP_CoreParameter().collectDebugOutput += output;
	}
}

// Writes u32 width, u32 height, then a depth per PSP pixel: u16, or float with a .f32 extension.
// The hardware backends store depth as z / 65536 (z / 65535 for clears) in a 24-bit or float buffer
// without the PSP's rounding, so z is floor(d * 65536), as in ReadbackDepthbuffer. The .f32 version
// keeps the fraction, to see how close two draws came.
static void SaveDepthBuffer(const GPUDebugBuffer &depth, const Path &path) {
	const bool isFloat = depth.GetFormat() == GPU_DBG_FORMAT_FLOAT;
	const bool saveFloat = path.GetFileExtension() == ".f32";
	const int scale = std::max(1, depth.GetScaleFactor());
	const u32 w = depth.GetStride() / scale;
	const u32 h = depth.GetHeight() / scale;

	std::vector<float> values(w * h);
	for (u32 y = 0; y < h; y++) {
		const u32 srcY = depth.GetFlipped() ? depth.GetHeight() - 1 - y * scale : y * scale;
		for (u32 x = 0; x < w; x++) {
			const u32 offset = srcY * depth.GetStride() + x * scale;
			float z;
			if (isFloat) {
				z = ((const float *)depth.GetData())[offset] * 65536.0f;
			} else {
				z = ((const u16 *)depth.GetData())[offset];
			}
			values[y * w + x] = z;
		}
	}

	FILE *f = File::OpenCFile(path, "wb");
	if (!f) {
		return;
	}
	const u32 header[2] = { w, h };
	fwrite(header, sizeof(header), 1, f);
	if (saveFloat) {
		fwrite(values.data(), sizeof(float), values.size(), f);
	} else {
		std::vector<u16> z16(values.size());
		for (size_t i = 0; i < values.size(); i++) {
			z16[i] = (u16)std::clamp(floorf(values[i]), 0.0f, 65535.0f);
		}
		fwrite(z16.data(), sizeof(u16), z16.size(), f);
	}
	fclose(f);
}

// Writes u32 width, u32 height, then a u8 per PSP pixel.
static void SaveStencilBuffer(const GPUDebugBuffer &stencil, const Path &path) {
	const int scale = std::max(1, stencil.GetScaleFactor());
	const u32 w = stencil.GetStride() / scale;
	const u32 h = stencil.GetHeight() / scale;

	std::vector<u8> values(w * h);
	for (u32 y = 0; y < h; y++) {
		const u32 srcY = stencil.GetFlipped() ? stencil.GetHeight() - 1 - y * scale : y * scale;
		for (u32 x = 0; x < w; x++) {
			values[y * w + x] = stencil.GetData()[srcY * stencil.GetStride() + x * scale];
		}
	}

	FILE *f = File::OpenCFile(path, "wb");
	if (!f) {
		return;
	}
	const u32 header[2] = { w, h };
	fwrite(header, sizeof(header), 1, f);
	fwrite(values.data(), 1, values.size(), f);
	fclose(f);
}

// At the render scale. pixels is the 1x readback, used when there's no scaling.
static bool SaveDisplayScreenshot(const Path &path, const std::vector<u32> &pixels) {
	const static u32 FRAME_STRIDE = 512;
	const static u32 FRAME_WIDTH = 480;
	const static u32 FRAME_HEIGHT = 272;
	const GPUDebugFramebufferType type = g_screenshotRenderTarget ? GPU_DBG_FRAMEBUF_RENDER : GPU_DBG_FRAMEBUF_DISPLAY;
	GPUDebugBuffer full;
	const int scale = gpu->GetCurrentFramebuffer(full, type, -1) ? std::max(full.GetScaleFactor(), 1) : 1;
	const u32 w = FRAME_WIDTH * scale;
	const u32 h = FRAME_HEIGHT * scale;
	const std::vector<u32> fullPixels = scale > 1 ? TranslateDebugBufferToCompare(&full, w, h) : pixels;
	ScreenshotComparer saver(fullPixels, scale > 1 ? w : FRAME_STRIDE, w, h);
	bool saved = path.GetFileExtension() == ".png" ? saver.SaveActualPNG(path, g_screenshotSaveKeepAlpha) : saver.SaveActualBitmap(path);
	if (saved) {
		SendAndCollectOutput("Screenshot saved to: " + path.ToVisualString() + "\n");
	}
	return saved;
}

static void SaveScreenshotNow(const Path &path) {
	if (!gpu) {
		return;
	}
	const GPUDebugFramebufferType type = g_screenshotRenderTarget ? GPU_DBG_FRAMEBUF_RENDER : GPU_DBG_FRAMEBUF_DISPLAY;
	GPUDebugBuffer buffer;
	gpu->GetCurrentFramebuffer(buffer, type, 1);
	SaveDisplayScreenshot(path, TranslateDebugBufferToCompare(&buffer, 512, 272));
}

void SendDebugScreenshot(const DebugScreenshotDesc &desc) {
	const u8 *pixbuf = (const u8 *)desc.data;
	u32 w = desc.stride;
	u32 h = desc.height;

	// We ignore the current framebuffer parameters and just grab the full screen.
	// TOOD: Uh, why not use them? They should be the same.
	const static u32 FRAME_STRIDE = 512;
	const static u32 FRAME_WIDTH = 480;
	const static u32 FRAME_HEIGHT = 272;

	const GPUDebugFramebufferType type = g_screenshotRenderTarget ? GPU_DBG_FRAMEBUF_RENDER : GPU_DBG_FRAMEBUF_DISPLAY;
	// Comparisons are against PSP-sized references, so read back at 1x whatever the render scale.
	GPUDebugBuffer buffer;
	gpu->GetCurrentFramebuffer(buffer, type, 1);
	const std::vector<u32> pixels = TranslateDebugBufferToCompare(&buffer, FRAME_STRIDE, FRAME_HEIGHT);

	// If a screenshot save path is set, save unconditionally, at the render scale.
	if (!g_screenshotSavePath.empty()) {
		bool saved = SaveDisplayScreenshot(g_screenshotSavePath, pixels);
		g_screenshotSaved = g_screenshotSaved || saved;
	}

	if (!g_stencilSavePath.empty()) {
		GPUDebugBuffer stencil;
		if (gpu->GetCurrentStencilbuffer(stencil) && stencil.GetFormat() == GPU_DBG_FORMAT_8BIT) {
			SaveStencilBuffer(stencil, g_stencilSavePath);
		} else {
			SendAndCollectOutput("Stencil buffer not saved: couldn't read it back\n");
		}
	}

	if (!g_depthSavePath.empty()) {
		GPUDebugBuffer depth;
		if (gpu->GetCurrentDepthbuffer(depth) && (depth.GetFormat() == GPU_DBG_FORMAT_16BIT || depth.GetFormat() == GPU_DBG_FORMAT_FLOAT)) {
			SaveDepthBuffer(depth, g_depthSavePath);
		} else {
			SendAndCollectOutput("Depth buffer not saved: couldn't read it back\n");
		}
	}

	// Only compare if we have a reference.
	if (g_comparisonScreenshot.empty()) {
		return;
	}

	ScreenshotComparer comparer(pixels, FRAME_STRIDE, FRAME_WIDTH, FRAME_HEIGHT);
	double errors = comparer.Compare(g_comparisonScreenshot);
	if (errors < 0) {
		SendAndCollectOutput(comparer.GetError() + "\n");
		g_screenshotFailed = true;
	}

	if (errors > g_maxScreenshotError) {
		SendAndCollectOutput(StringFromFormat("Screenshot MSE: %f\n", errors));
		g_screenshotFailed = true;
	}

	if (errors > g_maxScreenshotError && g_writeFailureScreenshot) {
		if (comparer.SaveActualBitmap(Path("__testfailure.bmp")))
			SendAndCollectOutput("Actual output written to: __testfailure.bmp\n");
		comparer.SaveVisualComparisonPNG(Path("__testcompare.png"));
	}

	// If a diff path is set, always save the visual comparison (regardless of pass/fail).
	if (!g_screenshotDiffPath.empty() && errors >= 0) {
		if (comparer.SaveVisualComparisonPNG(g_screenshotDiffPath))
			SendAndCollectOutput("Screenshot comparison saved to: " + g_screenshotDiffPath.ToVisualString() + "\n");
	}
}

static GraphicsContext *CreateGraphicsContext(GPUCore gpuCore, std::string **deviceSetting) {
#ifdef SDL
	*deviceSetting = nullptr;
	switch (gpuCore) {
	case GPUCORE_GLES:
		return new SDLHeadlessGLGraphicsContext();
	default:
		return nullptr;
	}
#elif PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)
	switch (gpuCore) {
#if PPSSPP_API(ANY_GL)
	case GPUCORE_GLES:
		*deviceSetting = nullptr;
		return new WindowsGLContext();
#endif
	case GPUCORE_DIRECTX11:
		*deviceSetting = &g_Config.sD3D11Device;
		return new D3D11Context();
	case GPUCORE_SOFTWARE:
	default:
		return nullptr;
	}
#elif defined(HEADLESS_NO_SDL)
	// A HEADLESS_CROSS build (see CMakeLists.txt): the loongarch64 and riscv64 cross-compilation
	// sysroots have no SDL3, and a build for another architecture than the host's has no matching
	// one either. These still run fine with --graphics=software, which needs no graphics context.
	*deviceSetting = nullptr;
	return nullptr;
#elif PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(IOS)
	// The hardware backends are created up front, with no window (see the caller).
	*deviceSetting = nullptr;
	return nullptr;
#else
#error The Headless build is not supported on this platform. Please use SDL (Mac/Linux) or Windows (non-UWP).
	return nullptr;
#endif
}

// Whether what we're booting is homebrew rather than a retail disc. The two want opposite
// defaults for the graduated HLE modules - see where this is used.
//
// This runs before the loaders are up, and Identify_File can't even see the file yet.
// pspautotests is .prx, with .elf as its fallback.
static bool BootTargetIsHomebrewExecutable(const std::string &filename) {
	const std::string ext = Path(filename).GetFileExtension();
	return ext == ".prx" || ext == ".elf";
}

struct AutoTestOptions {
	// Both in effect at once; whichever is reached first ends the run. Infinity means "no limit".
	double timeoutWall;
	double timeoutEmulated;
	double maxScreenshotError;
	bool compare;
	bool verbose;
	bool bench;
	bool printEqualLines;
	bool frameStats;
	// Keep emulated time from running ahead of the wall clock (--realtime).
	bool realtime;
	// What --disable-hle asked for, or 0 if it was not passed. Only an explicit request binds:
	// sceMpeg and sceMp4 run the firmware module by default now and fall back to the HLE wherever
	// none is installed, which must not fail every run on such a machine.
	int requiredDisableHLE;
	// The WebSocket debugger is on (--debugger or --debugger-run), so a stop is its to resume.
	bool debugger;
	// --press, in emulated seconds.
	struct Press {
		double start;
		double duration;
		u32 buttons;
	};
	std::vector<Press> presses;
	std::vector<std::pair<double, Path>> screenshotsAt;
	std::vector<std::pair<double, Path>> dumpsAt;
};

// Ends a frame of the draw context the way the app does, presenting it. Unpresented frames never
// finish: with Vulkan, presenting is what returns a frame's image, and OpenGL's render thread only
// finishes a frame when it's presented, so either would eventually wait forever. Neither waits for
// vsync here (Vulkan and, on macOS, OpenGL render offscreen, and the hidden-window OpenGL context
// swaps with interval 0). D3D11 presents to a hidden window, which could.
static void EndDrawFrame(Draw::DrawContext *draw) {
	draw->EndFrame();
	if (GetGPUBackend() == GPUBackend::VULKAN || GetGPUBackend() == GPUBackend::OPENGL || GetGPUBackend() == GPUBackend::METAL) {
		draw->Present(Draw::PresentMode::FIFO);
	}
}

static bool RunAutoTest(GraphicsContext *graphicsContext, CoreParameter &coreParameter, const AutoTestOptions &opt) {
	using namespace Draw;

	// Kinda ugly, trying to guesstimate the test name from filename...
	currentTestName = GetTestName(coreParameter.fileToStart);
	g_screenshotFailed = false;
	// Per test, so a test that emits one of its own doesn't stop the next one getting the end-of-run
	// capture below.
	g_screenshotSaved = false;

	std::string output;
	if (opt.compare || opt.bench) {
		coreParameter.collectDebugOutput = &output;
	}

	if (!PSP_InitStart(coreParameter)) {
		// Shouldn't really happen anymore, the errors happen later in PSP_InitUpdate.
		fprintf(stderr, "Failed to start '%s'.\n", coreParameter.fileToStart.c_str());
		printf("TESTERROR\n");
		GitHubActionsPrint("error", "PRX/ELF missing for %s", currentTestName.c_str());
		return false;
	}

	if (opt.compare) {
		SetComparisonScreenshot(ExpectedScreenshotFromFilename(coreParameter.fileToStart), opt.maxScreenshotError);
	}

	std::string error_string;
	while (PSP_InitUpdate(&error_string) == BootState::Booting) {
		sleep_ms(1, "auto-test");
	}

	if (!PSP_IsInited()) {
		// Without this, a failed boot outside --compare printed nothing and exited 0.
		fprintf(stderr, "Failed to boot '%s': %s\n", coreParameter.fileToStart.c_str(), error_string.c_str());
		GitHubActionsPrint("error", "Test init failed for %s", currentTestName.c_str());
		g_bootFailed = true;
		return false;
	}

	// Running a different configuration than the one asked for measures the wrong thing without
	// saying so, which is worse in a test tool than not running at all.
	const int missingHLE = (int)HLEGetUnavailableDisableFlags() & opt.requiredDisableHLE;
	if (missingHLE) {
		for (int i = 0; i < (int)DisableHLEFlags::Count; i++) {
			if (!(missingHLE & (1 << i))) {
				continue;
			}
			const HLEModuleMeta *meta = GetHLEModuleMetaByFlag((DisableHLEFlags)(1 << i));
			fprintf(stderr, "--disable-hle asked for %s, but no firmware module for it is installed "
				"or on the disc - our HLE would run instead.\n", meta ? meta->modname : "an unknown module");
		}
		// Nearly always because headless defaulted the memory stick to one beside the exe rather than
		// the app's, so the firmware installed through the app isn't the firmware it looked at.
		fprintf(stderr, "Looked in %s (memory stick %s).\n",
			(g_Config.nandRootDirectory / "flash0" / "kd").c_str(), g_Config.memStickDirectory.c_str());
		GitHubActionsPrint("error", "Requested --disable-hle unavailable for %s", currentTestName.c_str());
		g_configRefused = true;
		// Booted, so it has to come down the same way a finished run does.
		PSP_Shutdown(true);
		return false;
	}

	System_Notify(SystemNotification::BOOT_DONE);

	PSP_UpdateDebugStats((DebugOverlay)g_Config.iDebugOverlay == DebugOverlay::DEBUG_STATS || g_Config.bLogFrameDrops);

	if (gpu) {
		gpu->BeginHostFrame(g_Config.GetDisplayLayoutConfig(DeviceOrientation::Landscape));
	}
	Draw::DrawContext *draw = coreParameter.graphicsContext ? coreParameter.graphicsContext->GetDrawContext() : nullptr;
	if (draw) {
		draw->BeginFrame(Draw::DebugFlags::NONE);
	}

	bool passed = true;
	const double startTime = time_now_d();
	// Emulated time is what you want for "has the game had long enough" - a heavy scene runs many
	// times slower than real time and a near-idle one much faster, so a wall-clock budget says
	// something quite different depending on what's on screen. Wall-clock is what stops a hang from
	// hanging the machine. Either, both or neither may be set.
	const double wallDeadline = startTime + opt.timeoutWall;
	// Late enough that the game is past booting, early enough to leave the run some time after -
	// against whichever limit is actually set, and the earlier of the two if both are.
	const double wallSaveStateAt = startTime + opt.timeoutWall * 0.7;
	// Emulated time is accumulated rather than measured from a fixed start, because loading a
	// savestate sets the emulated clock to whatever it read when the state was written, which can
	// be a long way either side of where this run is. One iteration of the loop below advances the
	// clock by 0.1 seconds of emulated time at most, plus whatever an idle skip jumps to the next
	// scheduled event - bounded in practice by vblank, so tens of milliseconds. A step of a whole
	// second is therefore the clock being moved rather than time passing, and doesn't count.
	const double emulatedStepLimit = 1.0;
	double emulatedElapsed = 0.0;
	double lastEmulatedTime = CoreTiming::GetGlobalTimeUs() / 1000000.0;
	// The wall clock time --realtime paces emulatedElapsed from.
	double paceStart = startTime;
	// --frame-stats: flips in each emulated second, starting once the state (if any) is loaded.
	std::vector<int> flipsPerSecond;
	// Switches to a different framebuffer, the game's own frame rate. The flips above are the vblanks
	// that had something new to present, which is what the app's FPS counter shows.
	std::vector<int> pageFlipsPerSecond;
	double statsStart = -1.0;
	double statsStartWall = 0.0;
	int statsStartFlips = 0;
	int statsLastFlips = 0;
	int statsLastPageFlips = 0;
	std::vector<std::pair<double, Path>> screenshotsAt = opt.screenshotsAt;
	std::vector<std::pair<double, Path>> dumpsAt = opt.dumpsAt;
	// Hold the game until a --state has been applied. Otherwise it keeps booting while the state is
	// read, which on a slow host can reach a different point (even a crash) before the state lands.
	while (g_stateLoadPending && time_now_d() < wallDeadline) {
		SaveState::Process();
		if (g_stateLoadPending) {
			sleep_ms(1, "state-load");
		}
	}
	coreState = coreParameter.startBreak ? CORE_STEPPING_CPU : CORE_RUNNING_CPU;

	// The XMB starting a game, or a game going back to it: boot that, the way the app does, and keep
	// going on the same clocks. False if nothing asked for it, or the boot failed.
	bool rebootFailed = false;
	auto rebootIfRequested = [&]() -> bool {
		BootRequest request;
		if (coreState != CORE_POWERDOWN || !PSP_TakeBootRequest(&request)) {
			return false;
		}
		if (gpu) {
			gpu->EndHostFrame();
		}
		if (draw) {
			EndDrawFrame(draw);
		}
		PSP_Shutdown(true);
		request.ApplyTo(&coreParameter);
		std::string error;
		if (PSP_InitStart(coreParameter)) {
			while (PSP_InitUpdate(&error) == BootState::Booting) {
				sleep_ms(1, "auto-test");
			}
		}
		if (!PSP_IsInited()) {
			fprintf(stderr, "Failed to boot '%s': %s\n", coreParameter.fileToStart.c_str(), error.c_str());
			g_bootFailed = true;
			rebootFailed = true;
			return false;
		}
		System_Notify(SystemNotification::BOOT_DONE);
		draw = coreParameter.graphicsContext ? coreParameter.graphicsContext->GetDrawContext() : nullptr;
		if (draw) {
			draw->BeginFrame(Draw::DebugFlags::NONE);
		}
		if (gpu) {
			gpu->BeginHostFrame(g_Config.GetDisplayLayoutConfig(DeviceOrientation::Landscape));
		}
		lastEmulatedTime = CoreTiming::GetGlobalTimeUs() / 1000000.0;
		// Like the first boot. A debugger script's pending stop didn't survive the reboot, so it
		// gets a fresh one here.
		coreState = coreParameter.startBreak ? CORE_STEPPING_CPU : CORE_RUNNING_CPU;
		return true;
	};

	while (coreState == CORE_RUNNING_CPU || coreState == CORE_STEPPING_CPU || rebootIfRequested()) {
		// Savestate loads/saves are queued and applied here, same as EmuScreen::render does in the
		// app. Without this, --state silently did nothing at all.
		SaveState::Process();

		if (opt.frameStats && !g_stateLoadPending) {
			if (statsStart < 0.0) {
				statsStart = emulatedElapsed;
				statsStartWall = time_now_d();
				statsStartFlips = gpuStats.totals.numFlips;
				statsLastFlips = gpuStats.totals.numFlips;
				statsLastPageFlips = __DisplayGetFramebufChanges();
			} else if (emulatedElapsed - statsStart >= flipsPerSecond.size() + 1.0) {
				flipsPerSecond.push_back(gpuStats.totals.numFlips - statsLastFlips);
				statsLastFlips = gpuStats.totals.numFlips;
				pageFlipsPerSecond.push_back(__DisplayGetFramebufChanges() - statsLastPageFlips);
				statsLastPageFlips = __DisplayGetFramebufChanges();
			}
		}

		const double emulatedNow = CoreTiming::GetGlobalTimeUs() / 1000000.0;
		const double emulatedStep = emulatedNow - lastEmulatedTime;
		lastEmulatedTime = emulatedNow;
		// With --state, count from when the state lands. Until then the game boots, for however long
		// reading and decompressing the state takes on the host, which made runs end on different frames.
		if (emulatedStep > 0.0 && emulatedStep < emulatedStepLimit && !g_stateLoadPending) {
			emulatedElapsed += emulatedStep;
		}
		// The first seconds compile JIT blocks and shaders.
		if (g_audioSink.Active() && emulatedElapsed > 2.0) {
			g_audioSink.StartCounting();
		}

		if (!g_stateToSave.empty() && (time_now_d() > wallSaveStateAt || emulatedElapsed > opt.timeoutEmulated * 0.7)) {
			const std::string filename = g_stateToSave;
			g_stateToSave.clear();
			SaveState::Save(Path(filename), -1, [](SaveState::Status status, std::string_view message, std::string_view) {
				fprintf(stderr, "%.*s\n", (int)message.size(), message.data());
			});
		}

		// Overlapping presses don't release each other's buttons.
		if (!opt.presses.empty()) {
			u32 held = 0, released = 0;
			for (const auto &press : opt.presses) {
				if (emulatedElapsed >= press.start && emulatedElapsed < press.start + press.duration) {
					held |= press.buttons;
				} else {
					released |= press.buttons;
				}
			}
			__CtrlUpdateButtons(held, released & ~held);
		}
		for (auto &shot : screenshotsAt) {
			if (!shot.second.empty() && emulatedElapsed >= shot.first) {
				SaveScreenshotNow(shot.second);
				shot.second.clear();
			}
		}
		// The recorder takes one dump at a time, so a later one waits until the previous is written.
		for (auto &dump : dumpsAt) {
			if (!dump.second.empty() && emulatedElapsed >= dump.first && gpu) {
				const Path dest = dump.second;
				if (gpu->GetRecorder()->RecordNextFrame([dest](const Path &dumpPath) {
					if (!File::Copy(dumpPath, dest)) {
						fprintf(stderr, "Failed to copy the frame dump to %s\n", dest.c_str());
					}
				})) {
					dump.second.clear();
				}
				break;
			}
		}

		// Finer steps when input is scripted, so short presses land.
		int blockTicks = (int)usToCycles(1000000 / (opt.presses.empty() ? 10 : 60));
		if (opt.realtime) {
			// Display flips are the only thing that paces headless otherwise, and a test that doesn't
			// draw never flips, so the emulated clock would race ahead of instances it talks to. The JIT
			// cores only return at the end of a frame, so like the app, this paces once per frame.
			blockTicks = (int)usToCycles(1000);
			// At an alternate speed (--speed), the emulated clock runs that much faster than the wall clock.
			const int frameLimit = __DisplayGetFrameTimingLimit();
			const double speed = frameLimit > 0 ? frameLimit / 60.0 : 1.0;
			double ahead = (emulatedElapsed - (time_now_d() - paceStart) * speed) / speed;
			// Wall time the emulated clock stood still (at the instance sync, or waiting for the
			// network) isn't made up afterwards. Running flat out to catch up would turn the real
			// latency of the next exchange into emulated seconds, and blocking calls would time out.
			const double maxBehind = 0.005;
			if (ahead < -maxBehind) {
				paceStart += -maxBehind - ahead;
				ahead = -maxBehind;
			}
			// While lag sync paces every emulated millisecond (--lag-sync), two pacers out of phase would
			// undo each other.
			LagSyncStats lagSync;
			__DisplayGetLagSyncStats(&lagSync);
			if (ahead > 0.001 && (!g_Config.bForceLagSync || lagSync.bursting)) {
				sleep_ms((int)(std::min(ahead, 0.05) * 1000.0), "realtime");
			}
		}
		PSP_RunLoopFor(blockTicks);

		// If we were rendering, this might be a nice time to do something about it.
		if (coreState == CORE_NEXTFRAME) {
			// INFO_LOG(Log::System, "(frame)");
			coreState = CORE_RUNNING_CPU;
			// Close and reopen the frame, which is what the app does once per displayed frame.
			// All the GPU's per-frame work hangs off BeginHostFrame - the texture cache's
			// StartFrame and the framebuffer manager's DecimateFBOs - so with a single host frame
			// spanning the whole run, none of it ever ran here, and a long test decayed nothing.
			//
			// The draw context's frame has to turn over too, and for the same reason one level up:
			// Vulkan's push buffers are recycled by BeginFrame, so one frame spanning the run means
			// nothing is ever reused and every allocation takes a fresh 8MB block - about 13MB a
			// second, which runs a long test out of device memory. Draw frame outside, host frame
			// inside, the way the app nests them.
			if (gpu) {
				gpu->EndHostFrame();
			}
			if (draw) {
				EndDrawFrame(draw);
				draw->BeginFrame(Draw::DebugFlags::NONE);
			}
			// The frame throttle's wait, which DoFrameTiming defers to after the submit, as NativeFrame does.
			g_frameTiming.PostSubmit();
			if (gpu) {
				gpu->BeginHostFrame(g_Config.GetDisplayLayoutConfig(DeviceOrientation::Landscape));
			}
			// As the app does in NativeFrame: the profiler's frames are host frames (--profile-log).
			PROFILE_END_FRAME();
		}
		// Without a debugger nothing can resume a stop, so it ends the run.
		if (coreState == CORE_STEPPING_CPU && !opt.debugger) {
			break;
		}
		bool debugger = false;
#ifdef _WIN32
		if (IsDebuggerPresent())
			debugger = true;
#endif
		// The debugger exemption is only for the wall-clock limit: sitting at a native breakpoint
		// burns real seconds but no emulated ones, so the emulated limit can't misfire that way.
		const bool wallTimedOut = time_now_d() > wallDeadline && !debugger;
		const bool emulatedTimedOut = emulatedElapsed > opt.timeoutEmulated;
		if (wallTimedOut || emulatedTimedOut) {
			// Don't compare, print the output at least up to this point, and bail.
			if (!opt.bench) {
				printf("%s", output.c_str());

				SendDebugOutput(DebugOutputChannel::Debug, wallTimedOut ? "TIMEOUT\n" : "TIMEOUT (emulated)\n");
				GitHubActionsPrint("error", "Test %s timeout for %s",
					wallTimedOut ? "wall-clock" : "emulated-time", currentTestName.c_str());
			}

			passed = false;
			Core_Stop();
		}
	}

	if (rebootFailed) {
		return false;
	}
	if (gpu) {
		gpu->EndHostFrame();
	}

	if (opt.frameStats) {
		// All flips, including those after the last whole second, over the same time. So wall / flips is the time per flip.
		const bool started = statsStart >= 0.0;
		const int total = started ? gpuStats.totals.numFlips - statsStartFlips : 0;
		const double emulated = started ? emulatedElapsed - statsStart : 0.0;
		const double wall = started ? time_now_d() - statsStartWall : 0.0;
		std::string perSecond;
		for (int flips : flipsPerSecond) {
			perSecond += StringFromFormat(" %d", flips);
		}
		fprintf(stderr, "Frame stats: %d flips in %.1f emulated seconds, wall %.3fs, %.2f ms per flip, per second:%s\n", total, emulated, wall, total ? wall * 1000.0 / total : 0.0, perSecond.c_str());
		int pageTotal = 0;
		std::string pagePerSecond;
		for (int flips : pageFlipsPerSecond) {
			pageTotal += flips;
			pagePerSecond += StringFromFormat(" %d", flips);
		}
		fprintf(stderr, "Frame stats: %d switches to a different framebuffer, per second:%s\n", pageTotal, pagePerSecond.c_str());
		if (g_Config.bForceLagSync) {
			LagSyncStats lagSync;
			__DisplayGetLagSyncStats(&lagSync);
			fprintf(stderr, "Lag sync: %d sleeps, %.2fs slept, %.0fus late on average, %d syncs over 3ms behind (%.1fms at most), %d resets, %d fallbacks to bursting%s\n",
				lagSync.sleeps, lagSync.slept, lagSync.sleeps ? lagSync.late / lagSync.sleeps * 1e6 : 0.0, lagSync.stalls, lagSync.maxBehind * 1000.0, lagSync.resets, lagSync.bursts, lagSync.bursting ? " (bursting now)" : "");
		}
	}
	if (g_audioSink.Active()) {
		g_audioSink.Stop();
		g_audioSink.Print();
	}
	// What shader compiles cost the run, which the times include.
	if (gpuStats.totals.numPipelinesCreated > 0) {
		fprintf(stderr, "Pipelines created: %d\n", gpuStats.totals.numPipelinesCreated);
	}
	if (coreParameter.bootFromState) {
		// Counted from the state's load. More than a few, and the game has gone off its usual path.
		fprintf(stderr, "Failed disc reads: %d\n", pspFileSystem.FailedDiscReads());
	}

	// Before EndDrawFrame: Vulkan can only read back a framebuffer inside a frame.
	if (!g_screenshotSavePath.empty() && !g_screenshotSaved) {
		// SendDebugScreenshot ignores the descriptor and reads the display framebuffer from the GPU
		// itself, so there's nothing to fill in here.
		SendDebugScreenshot(DebugScreenshotDesc{});
	}

	if (draw) {
		// Vulkan may get angry if we don't do a final present.
		if (gpu) {
			gpu->SetCurFramebufferDirty(true);
			gpu->PrepareCopyDisplayToOutput(g_Config.GetDisplayLayoutConfig(DeviceOrientation::Landscape));
			draw->BindFramebufferAsRenderTarget(draw->GetPrimarySwapchain(), {RPAction::CLEAR, RPAction::DONT_CARE, RPAction::DONT_CARE}, "BackBuffer");
			gpu->CopyDisplayToOutput(g_Config.GetDisplayLayoutConfig(DeviceOrientation::Landscape));
		}

		EndDrawFrame(draw);
	}

	PSP_Shutdown(true);

	if (!opt.bench) {
		FlushDebugOutput();
	}

	if (opt.compare && passed) {
		passed = CompareOutput(coreParameter.fileToStart, output, opt.verbose, opt.printEqualLines);
	}

	// Screenshot comparison failures are recorded in SendDebugScreenshot.
	if (!g_comparisonScreenshot.empty() && g_screenshotFailed) {
		passed = false;
	}

	return passed;
}

// One file name per line, so names can have spaces (most frame dumps do). Blank lines are skipped.
std::vector<std::string> ReadFromListFile(const std::string &listFilename) {
	std::vector<std::string> testFilenames;
	FILE *fp = stdin;
	if (listFilename != "-") {
		fp = File::OpenCFile(Path(listFilename), "rt");
		if (!fp) {
			fprintf(stderr, "Unable to open '%s' as a list file\n", listFilename.c_str());
			return testFilenames;
		}
	}
	// If you get stuck here in the debugger reading stdin, you passed '@-' on the command line.
	char temp[2048]{};
	while (fgets(temp, sizeof(temp), fp)) {
		std::string_view line = StripSpaces(std::string_view(temp));
		if (!line.empty()) {
			testFilenames.emplace_back(line);
		}
	}
	if (fp != stdin) {
		fclose(fp);
	}
	return testFilenames;
}

static void AddRecursively(std::vector<std::string> *tests, Path actualPath) {
	// TODO: Some file systems can optimize this.
	std::vector<File::FileInfo> fileInfo;
	if (!File::GetFilesInDir(actualPath, &fileInfo, "prx")) {
		return;
	}
	for (const auto &file : fileInfo) {
		if (file.isDirectory) {
			AddRecursively(tests, actualPath / file.name);
		} else if (file.name != "Makefile") {  // hack around filter problem
			tests->push_back((actualPath / file.name).ToString());
		}
	}
}

static void AddToTestsByPath(std::vector<std::string> *tests, std::string_view path) {
	if (endsWith(path, "/...")) {
		path = path.substr(0, path.size() - 4);
		// Recurse for tests
		AddRecursively(tests, Path(path));
	} /* else if (File::IsDirectory(Path(path))) {
		// Alternate syntax - just specify the path.
		AddRecursively(tests, Path(path));
	} */ else {
		tests->push_back(std::string(path));
	}
}

// Returns the retval that will be returned from main.
int RunTests(GraphicsContext *graphicsContext, CoreParameter &coreParameter, const AutoTestOptions &testOptions, const std::vector<std::string> &testFilenames) {
	std::vector<std::string> failedTests;
	std::vector<std::string> passedTests;
	std::vector<std::string> missingTests;

	if (!g_ignoredGPUBugs.empty()) {
		// The draw context sets its bugs when the render thread creates it, so this is the earliest point.
		Draw::DrawContext *draw = graphicsContext ? graphicsContext->GetDrawContext() : nullptr;
		if (!draw) {
			fprintf(stderr, "--ignore-gpu-bugs needs a hardware backend\n");
			return 1;
		}
		for (uint32_t bug : g_ignoredGPUBugs) {
			if (!draw->GetBugs().Has(bug)) {
				fprintf(stderr, "--ignore-gpu-bugs: %s isn't set on this GPU\n", Draw::Bugs::GetBugName(bug));
			}
			draw->CureBug(bug);
		}
	}

	if (g_resultsFile) {
		Draw::DrawContext *draw = graphicsContext ? graphicsContext->GetDrawContext() : nullptr;
		if (draw) {
			draw->SetErrorCallback([](const char *shortDesc, const char *details, void *userdata) {
				if (startsWith(shortDesc, "Shader compilation failed")) {
					g_shaderErrors++;
				}
			}, nullptr);
		}
	}

	for (size_t i = 0; i < testFilenames.size(); ++i) {
		coreParameter.fileToStart = Path(testFilenames[i]);
		// An http:// game is streamed by the loader (HTTPFileLoader), which reports its own errors.
		if (coreParameter.fileToStart.Type() != PathType::HTTP && !File::Exists(coreParameter.fileToStart)) {
			fprintf(stderr, "File not found: %s\n", coreParameter.fileToStart.c_str());
			missingTests.push_back(testFilenames[i]);
			if (g_resultsFile) {
				fprintf(g_resultsFile, "%s\tmissing\t0\t0\n", testFilenames[i].c_str());
				fflush(g_resultsFile);
			}
			continue;
		}
		if (!g_screenshotDir.empty()) {
			Path rel(coreParameter.fileToStart.IsAbsolute() ? coreParameter.fileToStart.GetFilename() : testFilenames[i]);
			if (coreParameter.fileToStart.Type() == PathType::HTTP) {
				// The file's own name (http://host:port/Some%20Game.ppdmp -> Some Game.ppdmp).
				rel = Path(UriDecode(coreParameter.fileToStart.GetFilename()));
			}
			g_screenshotSavePath = g_screenshotDir / (rel.ToString() + ".png");
			File::CreateFullPath(g_screenshotSavePath.NavigateUp());
		}
		if (testOptions.compare) {
			printf("%s:\n", coreParameter.fileToStart.c_str());
		}
		const bool bootFailedBefore = g_bootFailed;
		g_bootFailed = false;
		g_shaderErrors = 0;
		const double startTime = time_now_d();
		const bool passed = RunAutoTest(graphicsContext, coreParameter, testOptions);
		if (g_resultsFile) {
			const char *status = "ok";
			if (g_bootFailed) {
				status = "bootfailed";
			} else if (!g_screenshotSavePath.empty() && !g_screenshotSaved) {
				status = "noscreenshot";
			} else if ((testOptions.compare || !g_comparisonScreenshot.empty()) && !passed) {
				status = "failed";
			}
			fprintf(g_resultsFile, "%s\t%s\t%d\t%d\n", testFilenames[i].c_str(), status, (int)((time_now_d() - startTime) * 1000.0), g_shaderErrors.load());
			fflush(g_resultsFile);
		}
		g_bootFailed = g_bootFailed || bootFailedBefore;
		if (testOptions.bench) {
			double st = time_now_d();
			// Benchmarking repeats the run, so budget it in real seconds regardless of what the run
			// itself is limited by.
			double deadline = st + testOptions.timeoutWall;
			double runs = 0.0;
			for (int i = 0; i < 100; ++i) {
				RunAutoTest(graphicsContext, coreParameter, testOptions);
				runs++;
				if (time_now_d() > deadline) {
					break;
				}
			}
			double et = time_now_d();

			std::string testName = GetTestName(coreParameter.fileToStart);
			printf("  %s - %f seconds average\n", testName.c_str(), (et - st) / runs);
		}
		if (testOptions.compare || !g_comparisonScreenshot.empty()) {
			std::string testName = GetTestName(coreParameter.fileToStart);
			if (passed) {
				passedTests.push_back(testName);
				printf("  %s - passed!\n", testName.c_str());
			} else {
				failedTests.push_back(testName);
			}
		}
	}

	if (testOptions.compare || !g_comparisonScreenshot.empty()) {
		printf("%d tests passed, %d tests failed, %d tests missing.\n", (int)passedTests.size(), (int)failedTests.size(), (int)missingTests.size());
		if (!failedTests.empty()) {
			printf("Failed tests:\n");
			for (size_t i = 0; i < failedTests.size(); ++i) {
				printf("  %s\n", failedTests[i].c_str());
			}
			return 1;
		}
	}

	if (g_configRefused || g_bootFailed) {
		return 1;
	}

	return 0;
}

class HeadlessApplication : public Application {
public:
	bool InitGraphics(GraphicsContext *graphicsContext) override {
		Core_SetGraphicsContext(graphicsContext);
		return true;
	}
	void ShutdownGraphics(GraphicsContext *graphicsContext) override {
		graphicsContext->NotifyEmuThreadExit();
	}
};

#if PPSSPP_PLATFORM(IOS)
// An iOS app can't be a bare executable: ios/HeadlessMain.mm starts UIKit and calls this.
int HeadlessMain(int argc, const char* argv[]) {
#else
int main(int argc, const char* argv[]) {
#endif
	PROFILE_INIT();
	TimeInit();
	// Builds the pointer to setting lookup, which sceReg's registry mapping uses.
	g_Config.Init();
#if PPSSPP_PLATFORM(WINDOWS)
	if (!IsDebuggerPresent()) {
		SetCleanExitOnAssert();
	}
#else
	// Ignore sigpipe.
	if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
		perror("Unable to ignore SIGPIPE");
	}
#endif
#if PPSSPP_PLATFORM(MAC) || PPSSPP_PLATFORM(IOS)
	// MoltenVK logs its setup and every unsupported feature to the console, which mixes into the
	// test output. Only its errors, unless asked for more.
	setenv("MVK_CONFIG_LOG_LEVEL", "1", 0);
#endif

	SetupCRT(true);

	CommandLineOptions cmdLineOptions;
	CommandLineParseResult parseResult = cmdLineOptions.Parse(argc, argv, CmdLineMode::Headless);
	switch (parseResult) {
	case CommandLineParseResult::Exit:
		return 0;
	case CommandLineParseResult::Error:
		return 1;
	case CommandLineParseResult::Continue:
		break;
	}

	if (cmdLineOptions.generateInterpreterDispatch.value_or(false)) {
		std::string code = GenerateInterpreterDispatch();
		fwrite(code.data(), 1, code.size(), stdout);
		return 0;
	}

	// Needed before any sockets can be used (WSAStartup on Windows), by the WebSocket debugger
	// and by tests and games that use sceNetInet.
	net::Init();

	AutoTestOptions testOptions{};
	testOptions.compare = cmdLineOptions.compare.value_or(false);
	testOptions.bench = cmdLineOptions.bench.value_or(false);
	testOptions.timeoutWall = cmdLineOptions.timeoutWall.value_or(std::numeric_limits<double>::infinity());
	testOptions.timeoutEmulated = cmdLineOptions.timeoutEmulated.value_or(std::numeric_limits<double>::infinity());
	testOptions.verbose = cmdLineOptions.verbose.value_or(false);
	testOptions.printEqualLines = cmdLineOptions.printEqualLines.value_or(false);
	testOptions.frameStats = cmdLineOptions.frameStats.value_or(false);
	testOptions.realtime = cmdLineOptions.realtime.value_or(false);
	// BUTTONS is a sceCtrl mask (hex with 0x), DURATION defaults to 0.15s.
	if (cmdLineOptions.pressScript.has_value()) {
		std::vector<std::string> items;
		SplitString(cmdLineOptions.pressScript.value(), ',', items);
		for (const std::string &item : items) {
			std::vector<std::string> parts;
			SplitString(item, ':', parts);
			if (parts.size() < 2) {
				continue;
			}
			AutoTestOptions::Press press{ atof(parts[0].c_str()), parts.size() > 2 ? atof(parts[2].c_str()) : 0.15, (u32)strtoul(parts[1].c_str(), nullptr, 0) };
			testOptions.presses.push_back(press);
		}
	}
	if (cmdLineOptions.screenshotAt.has_value()) {
		std::vector<std::string> items;
		SplitString(cmdLineOptions.screenshotAt.value(), ',', items);
		for (const std::string &item : items) {
			const size_t colon = item.find(':');
			if (colon != std::string::npos) {
				testOptions.screenshotsAt.emplace_back(atof(item.substr(0, colon).c_str()), Path(item.substr(colon + 1)));
			}
		}
	}
	if (cmdLineOptions.recordDumpAt.has_value()) {
		std::vector<std::string> items;
		SplitString(cmdLineOptions.recordDumpAt.value(), ',', items);
		for (const std::string &item : items) {
			const size_t colon = item.find(':');
			if (colon != std::string::npos) {
				testOptions.dumpsAt.emplace_back(atof(item.substr(0, colon).c_str()), Path(item.substr(colon + 1)));
			}
		}
	}
	testOptions.maxScreenshotError = cmdLineOptions.maxScreenshotError.value_or(0.0);
	testOptions.requiredDisableHLE = cmdLineOptions.disableHLE.value_or(0);
	testOptions.debugger = cmdLineOptions.DebuggerPort().has_value();

	bool fullLog = cmdLineOptions.enableLogging.value_or(false);
	const char *stateToLoad = cmdLineOptions.stateToLoad.has_value() ? cmdLineOptions.stateToLoad.value().c_str() : nullptr;
	bool oldAtrac = false;
	bool outputDebugStringLog = cmdLineOptions.odsLog.value_or(false);

	std::vector<std::string> testFilenames;
	const std::vector<std::string> &ignoredTests = cmdLineOptions.ignoredTests;
	std::string mountIso = cmdLineOptions.mountIso.value_or("");
	std::string mountRoot;

	if (cmdLineOptions.root.has_value()) {
		mountRoot = cmdLineOptions.root.value().c_str();
	}

	for (const std::string &filename : cmdLineOptions.bootFilenames) {
		AddToTestsByPath(&testFilenames, filename);
	}

	if (testFilenames.size() == 1 && testFilenames[0][0] == '@')
		testFilenames = ReadFromListFile(testFilenames[0].substr(1));

	// Remove any ignored tests.
	testFilenames.erase(
		std::remove_if(
			testFilenames.begin(),
			testFilenames.end(),
			[&ignoredTests](const std::string& item) { return std::find(ignoredTests.begin(), ignoredTests.end(), item) != ignoredTests.end(); }
		),
		testFilenames.end()
	);

	// A savestate on its own boots without its game, and then loads.
	std::string stateBootPath;
	if (testFilenames.size() == 1 && endsWithNoCase(testFilenames[0], ".ppst")) {
		stateBootPath = testFilenames[0];
		if (stateToLoad || cmdLineOptions.stateToSave.has_value()) {
			fprintf(stderr, "--state and --save-state can't be used when booting a state\n");
			return 1;
		}
		stateToLoad = stateBootPath.c_str();
	}

	g_Config.bEnableLogging = (fullLog || outputDebugStringLog);
	g_logManager.Init(&g_Config.bEnableLogging, outputDebugStringLog);

	for (int i = 0; i < (int)Log::NUMBER_OF_LOGS; i++) {
		Log type = (Log)i;
		g_logManager.SetEnabled(type, (fullLog || outputDebugStringLog));
		g_logManager.SetLogLevel(type, LogLevel::LDEBUG);  // TODO: Make the level configurable.
	}
	if (fullLog) {
		// Only with --log, add the printfLogger.
		g_logManager.EnableOutput(LogOutput::Printf);
	}

	// Unpacking an updater is a standalone action - no emulation involved, so do it here and exit
	// before any of the setup below.
	if (cmdLineOptions.unpackUpdater.has_value()) {
		if (cmdLineOptions.bootFilenames.size() != 1) {
			fprintf(stderr, "--unpack-updater takes exactly one updater, disc image or PSAR\n");
			return 1;
		}

		PSARUnpackOptions unpackOptions;
		unpackOptions.verbose = testOptions.verbose;
		if (cmdLineOptions.unpackUpdaterFilter.has_value()) {
			unpackOptions.prefixFilter = cmdLineOptions.unpackUpdaterFilter.value();
		}
		if (cmdLineOptions.unpackUpdaterModel.has_value() &&
			!PSPModelGenerationFromString(cmdLineOptions.unpackUpdaterModel.value(), &unpackOptions.model)) {
			fprintf(stderr, "Unknown PSP model '%s' - expected 01g..12g or any\n", cmdLineOptions.unpackUpdaterModel.value().c_str());
			return 1;
		}
		// A directory that isn't there yet will be empty, so the unpack can skip checking for each file.
		unpackOptions.outputDirIsEmpty = !File::Exists(Path(cmdLineOptions.unpackUpdater.value()));
		PSARUnpackStats stats;
		std::string unpackError;
		const bool ok = UnpackUpdater(Path(cmdLineOptions.bootFilenames[0]), Path(cmdLineOptions.unpackUpdater.value()), unpackOptions, &stats, &unpackError);
		if (!ok) {
			fprintf(stderr, "Unpacking failed: %s\n", unpackError.c_str());
		}
		printf("Firmware %s (model %s): %d entries, %d files written, %d directories, %d skipped by filter, %d unresolved names, %d for other models, %d failed\n",
			stats.firmwareVersion.c_str(), PSPModelGenerationToString(unpackOptions.model), stats.entries, stats.written,
			stats.directories, stats.skippedByFilter, stats.unnamed, stats.otherModel, stats.failed);
		printf("Compression: none=%d zlib=%d KL4E=%d KL3E=%d LZR=%d unknown=%d\n",
			stats.compressionCounts[(int)PSARCompression::None],
			stats.compressionCounts[(int)PSARCompression::Zlib],
			stats.compressionCounts[(int)PSARCompression::KL4E],
			stats.compressionCounts[(int)PSARCompression::KL3E],
			stats.compressionCounts[(int)PSARCompression::LZR],
			stats.compressionCounts[(int)PSARCompression::Unknown]);
		// A walk that got to the end can still have failed on every file, so count those too.
		return ok && stats.failed == 0 ? 0 : 1;
	}

	// Same deal for installing a game update package.
	if (cmdLineOptions.installPkg.has_value()) {
		if (cmdLineOptions.bootFilenames.size() != 1) {
			fprintf(stderr, "--install-pkg takes exactly one .pkg file\n");
			return 1;
		}
		std::unique_ptr<FileLoader> loader(ConstructFileLoader(Path(cmdLineOptions.bootFilenames[0])));
		PkgReader reader;
		std::string pkgError;
		if (!loader || !reader.Open(loader.get(), &pkgError)) {
			fprintf(stderr, "Not a usable PKG: %s\n", pkgError.c_str());
			return 1;
		}
		const PkgInfo &info = reader.Info();
		printf("%s (%s)\n", info.title.c_str(), info.contentId.c_str());
		printf("Category %s, %d items, %lld bytes installed\n", info.category.c_str(),
			(int)info.items.size(), (long long)PkgInstalledSize(info));
		if (info.isGameUpdate) {
			printf("Game update for %s v%s -> app version %s (firmware %s)\n", info.discId.c_str(),
				info.discVersion.c_str(), info.appVer.c_str(), info.systemVer.c_str());
		} else {
			fprintf(stderr, "This PKG isn't a game update - nothing we know how to install\n");
			return 1;
		}
		if (!InstallPkg(reader, Path(cmdLineOptions.installPkg.value()), nullptr, &pkgError)) {
			fprintf(stderr, "Install failed: %s\n", pkgError.c_str());
			return 1;
		}
		printf("Installed into %s\n", cmdLineOptions.installPkg.value().c_str());
		return 0;
	}

	g_Config.RestoreDefaults(RestoreSettingsBits::SETTINGS | RestoreSettingsBits::CONTROLS | RestoreSettingsBits::RECENT, false);

	Core_RegisterDebugOutputListeners(&SendDebugOutput, &SendDebugScreenshot);

	// Needs to be after log so we don't interfere with test output.
	g_threadManager.Init(cpu_info.num_cores, cpu_info.logical_cpu_count);

	std::string error_string;

	// Headless never loads a config file, so without this every setting not named below keeps the
	// zero-initialized value instead of its real default, and headless runs games differently from
	// every other build (bFastMemory and bFuncReplacements are both "true" defaults that came out
	// false that way). Apply the defaults first, then force the values the tests want.
	g_Config.RestoreDefaults(RestoreSettingsBits::SETTINGS, false);

	// Force known values for deterministic test execution. This happens before
	// ApplyToConfig() below, so a matching command line flag can still override any of it -
	// ApplyToConfig() always has the final say on the settings in g_Config.

	// NOTE: In headless mode, we never save the config. This is just for this run.
	g_Config.iDumpFileTypes = 0;
	g_Config.bEnableSound = false;
	g_Config.bFirstRun = false;
	g_Config.bIgnoreBadMemAccess = false;
	// Never report from tests.
	g_Config.sReportHost.clear();
	g_Config.bAutoSaveSymbolMap = false;
	g_Config.bSkipBufferEffects = false;
	g_Config.iSkipGPUReadbackMode = (int)SkipGPUReadbackMode::NO_SKIP;
	g_Config.bHardwareTransform = true;
	g_Config.iAnisotropyLevel = 0;  // When testing mipmapping we really don't want this.
	g_Config.iMultiSampleLevel = 0;
	g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_ENGLISH;
	g_Config.iTimeFormat = PSP_SYSTEMPARAM_TIME_FORMAT_24HR;
	g_Config.bEncryptSave = true;
	g_Config.sNickName = "shadow";
	g_Config.iTimeZoneOffset = 60;
	g_Config.iDateFormat = PSP_SYSTEMPARAM_DATE_FORMAT_DDMMYYYY;
	g_Config.iButtonPreference = PSP_SYSTEMPARAM_BUTTON_CROSS;
	g_Config.iLockParentalLevel = 9;
	g_Config.iInternalResolution = cmdLineOptions.resolutionScale.value_or(1);
	g_Config.bEnableLogging = (fullLog || outputDebugStringLog);
	g_Config.bVertexDecoderJit = true;
	// Headless never loads a config file, so anything not set here keeps the zero-initialized
	// value rather than the ConfigSetting default. This one defaults to true in the app, and
	// leaving it false made headless run games differently from every other build.
	g_Config.bFuncReplacements = true;
	// Software unless --graphics picked a hardware backend (which sets softwareRendering=false).
	// Defaulting this to false silently ran everything on OpenGL, which hangs games early in boot
	// under Mesa llvmpipe on Linux/WSL.
	g_Config.bSoftwareRendering = cmdLineOptions.softwareRendering.value_or(true);
	g_Config.bHighQualityDepth = true;
	g_Config.bMemStickInserted = true;
	g_Config.iMemStickSizeGB = 16;
	g_Config.bEnableWlan = true;
	// The net tests want WLAN on, but a test run shouldn't depend on reaching a real adhoc server.
	g_Config.sProAdhocServer = "localhost";
	// Headless doesn't join the app's instance counter (InitInstanceCounter), but behaves as the only
	// instance: with the default 0, the localhost IP derived from it is 127.0.0.0, which macOS won't bind.
	PPSSPP_ID = 1;
	g_Config.sMACAddress = "12:34:56:78:9A:BC";
	g_Config.iFirmwareVersion = PSP_DEFAULT_FIRMWARE;
	g_Config.iPSPModel = PSP_MODEL_SLIM;
	// Booting an ISO shouldn't rewrite the NAND out from under a test run - and the tests want
	// whatever firmware is installed to stay put. Install one with --unpack-updater instead.
	g_Config.bAutoUpgradeFirmware = false;
	g_Config.iGameVolume = VOLUMEHI_FULL;
	g_Config.iReverbVolume = VOLUMEHI_FULL;
	g_Config.internalDataDirectory.clear();
	g_Config.bUseOldAtrac = oldAtrac;
	g_Config.bSkipDeadbeefFilling = false;

	// After the test defaults above, so the file can override them (JitDisableFlags, say), but never
	// saved: headless doesn't write a config.
	if (cmdLineOptions.appendConfig.has_value()) {
		g_Config.SetAppendedConfigIni(Path(cmdLineOptions.appendConfig.value()));
		if (!g_Config.LoadAppendedConfig(false)) {
			fprintf(stderr, "Couldn't read %s\n", cmdLineOptions.appendConfig.value().c_str());
			return 1;
		}
	}

	// ApplyToConfig() has the final say, applied after RestoreDefaults() and the headless
	// overrides above, so a matching command line flag always wins.
	cmdLineOptions.ApplyToConfig();
	// Instances talking to each other over ad hoc need their own 127.0.0.N address and MAC, which come
	// from PPSSPP_ID. Headless doesn't run the instance counter the app uses to pick one.
	PPSSPP_ID = (uint8_t)cmdLineOptions.instance.value_or(1);
	if (cmdLineOptions.syncFile.has_value()) {
		InitInstanceSync(cmdLineOptions.syncFile.value(), cmdLineOptions.instance.value_or(1), cmdLineOptions.syncCount.value_or(1));
	}

	// pspautotests is plain homebrew PRXes so do not ship user libraries that a retail disc may carry. 
	// So we must use HLE, unless we install firmware.
	// A disc brings its own copies and the app runs them for real, so
	// headless has to as well or it isn't testing what ships.
	const bool bootIsDisc = testFilenames.size() == 1 &&
		!BootTargetIsHomebrewExecutable(testFilenames[0]);
	// The VSH is firmware, and runs the firmware's modules like the app does (its video player needs the
	// real sceMpeg from mpeg_vsh.prx).
	const bool bootIsVSH = cmdLineOptions.bootVSH.value_or(false);
	if (!bootIsDisc && !bootIsVSH) {
		g_Config.iForceEnableHLE = 0xFFFFFFFF & ~g_Config.iDisableHLE;
	}

	// Where there's no JIT (iOS), allocating its executable memory gets the process killed.
	CPUCore cpuCore = System_GetPropertyBool(SYSPROP_CAN_JIT) ? CPUCore::JIT : CPUCore::IR_INTERPRETER;
	if (cmdLineOptions.cpuCore.has_value()) {
		cpuCore = cmdLineOptions.cpuCore.value();
	}

	GPUCore gpuCore = GPUCORE_SOFTWARE;
	// Translate backend to core. We probably should consider merging these enums.
	if (!g_Config.bSoftwareRendering) {
		switch ((GPUBackend)g_Config.iGPUBackend) {
		case GPUBackend::OPENGL:
			gpuCore = GPUCORE_GLES;
			break;
		case GPUBackend::DIRECT3D11:
			gpuCore = GPUCORE_DIRECTX11;
			break;
		case GPUBackend::VULKAN:
			gpuCore = GPUCORE_VULKAN;
			break;
		case GPUBackend::METAL:
			gpuCore = GPUCORE_METAL;
			break;
		}
	}
	if (cmdLineOptions.nullGraphics.value_or(false)) {
		gpuCore = GPUCORE_NULL;
	}

	// Time to set up graphics
	GraphicsContext *graphicsContext = nullptr;
	std::string *deviceSetting = nullptr;
	void *window = nullptr;
	WindowDesc windowDesc;
	if (g_Config.bSoftwareRendering || gpuCore == GPUCORE_NULL) {
		// For software rendering, we just create a dummy graphics context (to share as much code as possible).
		// We don't bother with a window. The null GPU needs no draw context either.
		graphicsContext = new NullGraphicsContext();
	} else {
#if defined(HEADLESS_NO_SDL)
		fprintf(stderr, "Headless graphics context creation is not supported on this platform.\n");
		return 1;
#else
		if (gpuCore == GPUCORE_VULKAN) {
			// Vulkan renders into images of its own, with no window or swapchain.
			VulkanGraphicsContext *vulkanContext = new VulkanGraphicsContext();
			vulkanContext->SetOffscreen(480, 272);
			graphicsContext = vulkanContext;
			deviceSetting = &g_Config.sVulkanDevice;
#if PPSSPP_API(METAL)
		} else if (gpuCore == GPUCORE_METAL) {
			MetalGraphicsContext *metalContext = new MetalGraphicsContext();
			metalContext->SetOffscreen(480, 272);
			graphicsContext = metalContext;
#endif
#if PPSSPP_PLATFORM(MAC) && defined(SDL)
		} else if (gpuCore == GPUCORE_GLES) {
			// So does OpenGL, into a framebuffer object of its own.
			graphicsContext = new CGLHeadlessGraphicsContext(480, 272);
#elif PPSSPP_PLATFORM(ANDROID)
		} else if (gpuCore == GPUCORE_GLES) {
			// Into an EGL pbuffer.
			const int glVersion = cmdLineOptions.force_gl_version;
			if (glVersion >= 0 && glVersion != 20) {
				fprintf(stderr, "Only --graphics=gles2 can force a version on Android\n");
				return 1;
			}
			graphicsContext = new AndroidHeadlessGLContext(480, 272, glVersion == 20);
#endif
		} else {
#if PPSSPP_PLATFORM(ANDROID)
			fprintf(stderr, "Only --graphics=vulkan and --graphics=gles are supported on Android\n");
			return 1;
#elif PPSSPP_PLATFORM(IOS)
			fprintf(stderr, "Only --graphics=vulkan is supported on iOS\n");
			return 1;
#else
			// TODO: Will we need a larger window for higher resolutions? Well, not if we use buffered rendering.
			window = CreateHiddenWindow(480, 272, cmdLineOptions.gpuBackend.value_or(GPUBackend::OPENGL), &windowDesc);
			if (!windowDesc.Valid()) {
				fprintf(stderr, "Failed to create a window for graphics context\n");
				return 1;
			}
			graphicsContext = CreateGraphicsContext(gpuCore, &deviceSetting);
			if (!graphicsContext) {
				// If we don't get the desired context, we DO NOT fall back.
				fprintf(stderr, "Failed to create a graphics context for GPU core\n");
				return 1;
			}
#endif
		}
#endif
	}

	if (cmdLineOptions.ignoreGPUBugs.has_value()) {
		std::vector<std::string> names;
		SplitString(cmdLineOptions.ignoreGPUBugs.value(), ',', names);
		for (const std::string &name : names) {
			uint32_t bug = 0;
			while (bug < Draw::Bugs::MAX_BUG && name != Draw::Bugs::GetBugName(bug)) {
				bug++;
			}
			if (bug == Draw::Bugs::MAX_BUG) {
				fprintf(stderr, "Unknown bug for --ignore-gpu-bugs: %s\n", name.c_str());
				return 1;
			}
			g_ignoredGPUBugs.push_back(bug);
		}
	}

	// TODO: This whole function should be refactored to set up CoreParameter in one place,
	// but not now.
	CoreParameter coreParameter;
	coreParameter.cpuCore = (CPUCore)cpuCore;
	// Like the app, decode vertices with the JIT where the host can run one.
	coreParameter.bUseVertexDecoderJit = cmdLineOptions.vertexJit.value_or(System_GetPropertyBool(SYSPROP_CAN_JIT));
	coreParameter.gpuCore = (GPUCore)gpuCore;
	coreParameter.graphicsContext = graphicsContext;
	coreParameter.enableSound = false;
	coreParameter.mountIso = mountIso.empty() ? Path() : Path(mountIso);
	coreParameter.umdAutoboot = cmdLineOptions.UmdAutoboot();
	coreParameter.mountRoot = mountRoot.empty() ? Path() : Path(mountRoot);
	coreParameter.startBreak = false;
	coreParameter.headLess = true;
	coreParameter.bootFromState = !stateBootPath.empty();
	coreParameter.dumpCompat = cmdLineOptions.dumpCompat.value_or(false);
	if (cmdLineOptions.disableGPUFeatures.has_value()) {
		std::vector<std::string> names;
		SplitString(cmdLineOptions.disableGPUFeatures.value(), ',', names);
		for (const std::string &name : names) {
			if (name == "clip-distance") {
				coreParameter.disabledGPUFeatures |= GPU_USE_CLIP_DISTANCE;
			} else if (name == "cull-distance") {
				coreParameter.disabledGPUFeatures |= GPU_USE_CULL_DISTANCE;
			} else if (name == "depth-clamp") {
				coreParameter.disabledGPUFeatures |= GPU_USE_DEPTH_CLAMP;
			} else if (name == "framebuffer-fetch") {
				coreParameter.disabledGPUFeatures |= GPU_USE_FRAMEBUFFER_FETCH;
			} else if (name == "dual-source-blend") {
				coreParameter.disabledGPUFeatures |= GPU_USE_DUALSOURCE_BLEND;
			} else if (name == "fragment-depth-write") {
				coreParameter.disabledGPUFeatures |= GPU_USE_FRAGMENT_DEPTH_WRITE;
			} else if (name == "range-culling") {
				coreParameter.disabledGPUFeatures |= GPU_USE_VS_RANGE_CULLING;
			} else {
				fprintf(stderr, "Unknown feature for --disable-gpu-features: %s (expected clip-distance, cull-distance, depth-clamp, framebuffer-fetch, dual-source-blend, fragment-depth-write or range-culling)\n", name.c_str());
				return 1;
			}
		}
	}
	coreParameter.loadGameConfigs = false;
	coreParameter.renderScaleFactor = cmdLineOptions.resolutionScale.value_or(1);
	coreParameter.renderWidth = 480 * coreParameter.renderScaleFactor;
	coreParameter.renderHeight = 272 * coreParameter.renderScaleFactor;
	coreParameter.pixelWidth = 480 * coreParameter.renderScaleFactor;
	coreParameter.pixelHeight = 272 * coreParameter.renderScaleFactor;
	// Ad hoc tests between instances wait for each other over the real network, so they need PSP speed.
	coreParameter.fastForward = !cmdLineOptions.realtime.value_or(false);
	if (cmdLineOptions.speedPercent.has_value()) {
		coreParameter.fpsLimit = FPSLimit::CUSTOM1;
	}

#if PPSSPP_PLATFORM(IOS)
	// GetExeDirectory() knows nothing on iOS, but argv[0] is the executable inside the .app,
	// next to the bundled assets.
	Path exePath = Path(std::string(argv[0])).NavigateUp();
#else
	Path exePath = File::GetExeDirectory();
#endif

	// --memstick, applied by ApplyToConfig() further up, wins. This runs after it, so without the
	// check the default below would silently overwrite whatever was asked for. Otherwise it's the app's
	// default, except on Windows (next to the exe, like a portable install) and iOS. The test runners
	// pass their own.
	if (!cmdLineOptions.memStick.has_value()) {
#if PPSSPP_PLATFORM(WINDOWS)
		// Mount a filesystem
		g_Config.memStickDirectory = exePath / "memstick";
		File::CreateDir(g_Config.memStickDirectory, true);
		CreateSysDirectories();
#elif PPSSPP_PLATFORM(IOS)
		// The app container's root isn't writable.
		g_Config.memStickDirectory = Path(std::string(getenv("HOME"))) / "Library" / "memstick";
#elif !PPSSPP_PLATFORM(ANDROID)
		g_Config.memStickDirectory = GetDefaultDesktopMemStickDirectory();
#endif
	}
	// The memstick's NAND, unless --nand says otherwise.
	if (cmdLineOptions.nand.has_value()) {
		g_Config.nandRootDirectory = Path(cmdLineOptions.nand.value());
	} else {
		g_Config.nandRootDirectory = GetSysDirectory(DIRECTORY_NAND);
	}
	coreParameter.nandRoot = g_Config.nandRootDirectory;

	// Most discs carry the firmware they shipped with - this option installs it, if one
	// isn't already installed. TODO: Check version here.
	if (cmdLineOptions.firmwareFromDisc.value_or(false)) {
		if (!bootIsDisc) {
			fprintf(stderr, "--firmware-from-disc only applies when booting a disc\n");
			return 1;
		}
		const Path disc(testFilenames[0]);
		const Path nand = g_Config.memStickDirectory / "PSP" / "NAND_FROM_DISC" / disc.GetFilename();
		if (File::Exists(nand / "flash0" / "kd")) {
			printf("Reusing the firmware already unpacked from this disc at %s\n", nand.c_str());
		} else {
			PSARUnpackOptions unpackOptions;
			unpackOptions.verbose = testOptions.verbose;
			PSARUnpackStats stats;
			std::string unpackError;
			if (!UnpackUpdater(disc, nand, unpackOptions, &stats, &unpackError)) {
				fprintf(stderr, "Couldn't install the firmware on %s: %s\n",
					disc.GetFilename().c_str(), unpackError.c_str());
				return 1;
			}
			printf("Installed firmware %s from the disc to %s (%d files)\n",
				stats.firmwareVersion.c_str(), nand.c_str(), stats.written);
		}
		g_Config.nandRootDirectory = nand;
		coreParameter.nandRoot = nand;
	}

	// The app stores the registry's category_version when it installs a firmware; headless has no
	// config to keep it in. Left at 1, every XMB boot runs the registry upgrade and rewrites the
	// defaults of every key added since 1.50, mapped settings included.
	{
		InstalledFirmwareInfo firmware;
		ReadInstalledFirmwareInfo(g_Config.nandRootDirectory, &firmware, false);
		g_Config.iSceRegCategoryVersion = SceRegCategoryVersionForFirmware(firmware.version);
	}

	// Placed here rather than with the other early-exit subcommands above, because resolving a
	// "flash0:/kd/foo.prx" module path needs nandRootDirectory, which is only settled just above.
	if (cmdLineOptions.reDecrypt.has_value()) {
		return RunDecryptFile(cmdLineOptions.reDecrypt.value(), cmdLineOptions.reDecryptOut.value_or("decrypted.bin"),
			cmdLineOptions.reDecryptKey.value_or(""), cmdLineOptions.fuseId.value_or(""));
	}
	if (cmdLineOptions.dumpFile.has_value()) {
		if (cmdLineOptions.bootFilenames.empty()) {
			fprintf(stderr, "--dump-file needs the disc image as the positional argument\n");
			return 1;
		}
		const std::string &inPath = cmdLineOptions.dumpFile.value();
		return RunDumpDiscFile(cmdLineOptions.bootFilenames[0], inPath, cmdLineOptions.dumpFileOut.value_or(Path(inPath.substr(inPath.find(':') + 1)).GetFilename()));
	}
	if (cmdLineOptions.reModule.has_value()) {
		ReverseEngineerOptions reOptions;
		reOptions.modulePath = cmdLineOptions.reModule.value();
		// A "disc0:" module path reads out of the disc image given as the positional argument.
		if (!cmdLineOptions.bootFilenames.empty()) {
			reOptions.discPath = cmdLineOptions.bootFilenames[0];
		}
		reOptions.outDir = cmdLineOptions.reOut.value_or("re-out");
		reOptions.funcFilter = cmdLineOptions.reFunc.value_or("");
		reOptions.symsFile = cmdLineOptions.reSyms.value_or("");
		// Accepts "0x08300000" or plain decimal.
		reOptions.rawBase = (u32)strtoul(cmdLineOptions.reRawBase.value_or("0").c_str(), nullptr, 0);
		reOptions.verbose = testOptions.verbose;
		return RunReverseEngineer(reOptions);
	}


	// Try to find the assets flash0 directory. Often this is from a subdirectory.
	// This is needed for our fallback fonts. On Android, push assets/ next to the executable.
	Path nextPath = exePath;
	for (int i = 0; i < 5; ++i) {
		if (File::Exists(nextPath / "assets/flash0")) {
			g_VFS.Register("", new DirectoryReader(nextPath / "assets"));
			break;
		}

		if (!nextPath.CanNavigateUp())
			break;
		nextPath = nextPath.NavigateUp();
	}

	if (cmdLineOptions.screenshotFilename.has_value()) {
		SetComparisonScreenshot(Path(std::string(cmdLineOptions.screenshotFilename.value())), testOptions.maxScreenshotError);
	}
	if (cmdLineOptions.screenshotDir.has_value()) {
		g_screenshotDir = Path(cmdLineOptions.screenshotDir.value());
	}
	if (cmdLineOptions.resultsFile.has_value()) {
		// Appended to, so a runner can restart after a crash with the tests that are left.
		g_resultsFile = File::OpenCFile(Path(cmdLineOptions.resultsFile.value()), "a");
		if (!g_resultsFile) {
			fprintf(stderr, "Can't open %s for --results\n", cmdLineOptions.resultsFile.value().c_str());
			return 1;
		}
	}
	if (cmdLineOptions.screenshotFilenameSave.has_value()) {
		SetScreenshotSavePath(Path(std::string(cmdLineOptions.screenshotFilenameSave.value())));
	}
	if (cmdLineOptions.dumpAudioFilename.has_value()) {
#ifndef MOBILE_DEVICE
		// The mixer only feeds the dump while sound is enabled.
		g_Config.bEnableSound = true;
		g_Config.bDumpAudio = true;
		__StartLogAudio(Path(std::string(cmdLineOptions.dumpAudioFilename.value())));
#else
		fprintf(stderr, "--dump-audio is not supported on this platform.\n");
#endif
	}
	if (cmdLineOptions.audioSinkPeriod.has_value() && cmdLineOptions.audioSinkPeriod.value() > 0) {
		// Sound on also changes how the frame throttle waits (DoFrameIdleTiming), as in the app.
		g_Config.bEnableSound = true;
		g_audioSink.Start(cmdLineOptions.audioSinkPeriod.value(), g_Config.iAudioPlaybackMode == (int)AudioSyncMode::GRANULAR);
	}
	if (cmdLineOptions.replayEnd.has_value()) {
		GPURecord::SetReplayDrawLimit(cmdLineOptions.replayEnd.value());
	}
	g_screenshotRenderTarget = cmdLineOptions.screenshotRenderTarget.value_or(false);
	if (cmdLineOptions.stencilFilenameSave.has_value()) {
		g_stencilSavePath = Path(std::string(cmdLineOptions.stencilFilenameSave.value()));
	}
	if (cmdLineOptions.depthFilenameSave.has_value()) {
		g_depthSavePath = Path(std::string(cmdLineOptions.depthFilenameSave.value()));
	}
	if (cmdLineOptions.screenshotFilenameDiff.has_value()) {
		g_screenshotDiffPath = Path(std::string(cmdLineOptions.screenshotFilenameDiff.value()));
	}
	if (cmdLineOptions.screenshotSaveKeepAlpha.has_value()) {
		g_screenshotSaveKeepAlpha = cmdLineOptions.screenshotSaveKeepAlpha.value();
	}

	SetWriteFailureScreenshot(!getenv("GITHUB_ACTIONS") && !testOptions.bench);
	g_writeDebugOutput = !testOptions.compare && !testOptions.bench;
	g_forwardHostOutput = !testOptions.compare && !testOptions.bench;

#if PPSSPP_PLATFORM(LINUX) && !PPSSPP_PLATFORM(ANDROID)
	g_VFS.Register("", new DirectoryReader(Path("/usr/local/share/ppsspp/assets")));
	g_VFS.Register("", new DirectoryReader(Path("/usr/local/share/games/ppsspp/assets")));
	g_VFS.Register("", new DirectoryReader(Path("/usr/share/ppsspp/assets")));
	g_VFS.Register("", new DirectoryReader(Path("/usr/share/games/ppsspp/assets")));
#endif

	UpdateUIState(UISTATE_INGAME);

	if (cmdLineOptions.bootVSH.has_value() && cmdLineOptions.bootVSH.value()) {
		AddToTestsByPath(&testFilenames, (coreParameter.nandRoot / "flash0/vsh/module/vshmain.prx").ToString());
	}

	if (testFilenames.empty()) {
		return printUsage(cmdLineOptions, argv[0], argc <= 1 ? NULL : "No executables specified");
	}

	if (cmdLineOptions.DebuggerPort().has_value()) {
		coreParameter.startBreak = cmdLineOptions.DebuggerBreaksAtStart();
		if (coreParameter.startBreak) {
			// Worth saying out loud: a run that looks frozen with zero progress is usually this,
			// not the game. Send cpu.resume, or use --debugger-run to skip the wait entirely.
			fprintf(stderr, "--debugger: breaking at the entry point, waiting for a client to "
				"resume the CPU (cpu.resume). Use --debugger-run to start running instead.\n");
		}
		WebServerSetLoopbackOnly(!cmdLineOptions.debuggerPublic.value_or(false));
		StartWebServer(WebServerFlags::DEBUGGER);
		// We break at start and wait for a debugger to drive us, so coming up without one just
		// hangs until the timeout. Better to say why and bail - see WebServerSetRequireExactPort().
		if (!WebServerWaitForStartup()) {
			fprintf(stderr, "Failed to start the debugger web server on port %d\n", cmdLineOptions.DebuggerPort().value());
			// The server thread has exited but is still joinable - without this, its std::thread
			// destructor would call std::terminate() on the way out and we'd abort instead of
			// returning a useful exit code.
			ShutdownWebServer();
			return 1;
		}
		// With port 0 the OS picks one, and a client (wsdbg --launch) can only learn it from our
		// output. Print it outside the log system so it doesn't depend on --log.
		if (cmdLineOptions.DebuggerPort().value() == 0) {
			fprintf(stderr, "Debugger listening on port %d\n", WebServerPort());
			fflush(stderr);
		}
	}

	if (cmdLineOptions.stateToSave.has_value()) {
		g_stateToSave = cmdLineOptions.stateToSave.value();
	}

	if (stateToLoad) {
		g_stateLoadPending = true;
		// Queued now, actually applied by SaveState::Process() once the game is up and running.
		SaveState::Load(Path(stateToLoad), -1, [](SaveState::Status status, std::string_view message, std::string_view metadata) {
			// The message already reads as a full sentence, e.g. "Failed to load state: <reason>".
			fprintf(stderr, "%.*s\n", STR_VIEW(message));
			if (status == SaveState::Status::FAILURE) {
				// Which version saved the state.
				if (!metadata.empty()) {
					fprintf(stderr, "%.*s\n", STR_VIEW(metadata));
				}
				g_stateLoadFailed = true;
			}
			pspFileSystem.ResetFailedDiscReads();
			g_stateLoadPending = false;
		});
	}

	std::string errorMessage;
	if (!graphicsContext->InitAPI(windowDesc.data2, deviceSetting, &errorMessage)) {
		// No fallbacks in headless - if we can't run it, we can't. Let's not get confusing.
		fprintf(stderr, "Failed to initialize graphics API: %s\n", errorMessage.c_str());
		return 1;
	}

	int retval = 0;
	if (!MainThreadFunc(graphicsContext, new HeadlessApplication(), windowDesc, [&retval, &coreParameter, &testOptions, &testFilenames](GraphicsContext *graphicsContext) {
		retval = RunTests(graphicsContext, coreParameter, testOptions, testFilenames);
		return false;
	}, &errorMessage)) {
		// No fallbacks in headless - if we can't run it, we can't. Let's not get confusing.
		fprintf(stderr, "Failed to initialize graphics surface: %s\n", errorMessage.c_str());
		retval = 1;
	}

	if (g_stateLoadFailed && retval == 0) {
		// Whatever the run itself reported, the state we were told to load never got applied.
		retval = 1;
	}

	ShutdownInstanceSync();
	graphicsContext->ShutdownAPI();

	delete graphicsContext;

	if (cmdLineOptions.DebuggerPort().has_value()) {
		ShutdownWebServer();
	}

#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(IOS) || defined(HEADLESS_NO_SDL)
	// ... see above
#else
	if (window) {
		DestroyHiddenWindow(window,	windowDesc);
	}
#endif

	// A request finishing while globals are destroyed at exit touches g_OSD, which may be gone by then.
	g_DownloadManager.CancelAll();

	g_VFS.Clear();
	g_logManager.Shutdown();
	net::Shutdown();
	TimeShutdown();

	g_threadManager.Teardown();

	return retval;
}
