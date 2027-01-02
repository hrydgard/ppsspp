// Copyright (c) 2012- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

// NativeApp implementation for platforms that will use that framework, like:
// Android, Linux, MacOSX.
//
// Native is a cross platform framework. It's not very mature and mostly
// just built according to the needs of my own apps.
//
// Windows has its own code that bypasses the framework entirely.

#include "ppsspp_config.h"

#include "ext/rcheevos/include/rc_client.h"

// Background worker threads should be spawned in NativeInit and joined
// in NativeShutdown.
#include <errno.h>

#include <clocale>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>


#include "ext/imgui/imgui.h"
#include "ext/imgui/imgui_internal.h"
#include "ext/imgui/imgui_impl_thin3d.h"
#include "ext/imgui/imgui_impl_platform.h"


#if defined(_WIN32)
#include "Windows/WindowsAudio.h"
#include "Windows/MainWindow.h"
#endif

#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
#include "Windows/CaptureDevice.h"
#endif

#include "Common/Net/HTTPClient.h"
#include "Common/Net/Resolve.h"
#include "Common/Net/URL.h"
#include "Common/Render/TextureAtlas.h"
#include "Common/Render/Text/draw_text.h"
#include "Common/GPU/OpenGL/GLFeatures.h"
#include "Common/GPU/thin3d.h"
#include "Common/GPU/Vulkan/FixedSPIRVCache.h"
#include "Common/GPU/Vulkan/VulkanDriverVars.h"
#include "Common/UI/UI.h"
#include "Common/UI/Screen.h"
#include "Common/UI/ScreenManager.h"
#include "Common/UI/Context.h"
#include "Common/UI/View.h"
#include "Common/UI/IconCache.h"

#include "android/jni/app-android.h"

#include "Common/System/Display.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Common/System/OSD.h"
#include "Common/System/NativeApp.h"

#include "Common/Data/Text/I18n.h"
#include "Common/Input/InputState.h"
#include "Common/Math/math_util.h"
#include "Common/Math/lin/matrix4x4.h"
#include "Common/Profiler/Profiler.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/File/VFS/VFS.h"
#include "Common/File/VFS/ZipFileReader.h"
#include "Common/File/VFS/DirectoryReader.h"
#include "Common/CPUDetect.h"
#include "Common/File/FileUtil.h"
#include "Common/TimeUtil.h"
#include "Common/StringUtils.h"
#include "Common/Log/LogManager.h"
#include "Common/MemArena.h"
#include "Common/GPU/GraphicsContext.h"
#include "Common/OSVersion.h"
#include "Common/GPU/ShaderTranslation.h"
#include "Common/VR/PPSSPPVR.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/Thread/Promise.h"
#include "Common/Audio/AudioBackend.h"
#include "Common/UI/PopupScreens.h"
#include "Core/CmdLine.h"
#include "Core/ControlMapper.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/Core.h"
#include "Core/Debugger/Breakpoints.h"
#include "Core/FileLoaders/DiskCachingFileLoader.h"
#include "Core/FrameTiming.h"
#include "Core/KeyMap.h"
#include "Core/Reporting.h"
#include "Core/RetroAchievements.h"
#include "Core/SaveState.h"
#include "Core/Screenshot.h"
#include "Core/System.h"
#include "Core/HLE/__sceAudio.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceUsbCam.h"
#include "Core/HLE/sceUsbGps.h"
#include "Core/HLE/proAdhoc.h"
#include "Core/HW/MemoryStick.h"
#include "Core/Util/GameManager.h"
#include "Core/Util/PortManager.h"
#include "Core/Util/AudioFormat.h"
#include "Core/Util/RecentFiles.h"
#include "Core/Util/PathUtil.h"
#include "Core/Util/PSARUnpack.h"
#include "Core/WebServer.h"
#include "Core/TiltEventProcessor.h"

#include "GPU/GPUCommon.h"
#include "GPU/Common/PresentationCommon.h"
#include "UI/ImDebugger/ImDebugger.h"
#include "UI/AudioCommon.h"
#include "UI/Background.h"
#include "UI/BackgroundAudio.h"
#include "UI/ControlMappingScreen.h"
#include "UI/VisualMappingScreen.h"
#include "UI/GamePacker.h"
#include "UI/DevScreens.h"
#include "UI/DiscordIntegration.h"
#include "UI/EmuScreen.h"
#include "UI/FirmwareScreen.h"
#include "UI/DriverManagerScreen.h"
#include "UI/GameInfoCache.h"
#include "UI/GameSettingsScreen.h"
#include "UI/GPUDriverTestScreen.h"
#include "UI/InstallPkgScreen.h"
#include "UI/InstallZipScreen.h"
#include "UI/MiscScreens.h"
#include "UI/MemStickScreen.h"
#include "UI/StorageTestScreen.h"
#include "UI/Store.h"
#include "UI/OnScreenDisplay.h"
#include "UI/SettingsPage.h"
#include "UI/RemoteISOScreen.h"
#include "UI/Theme.h"
#include "UI/PauseScreen.h"
#include "UI/UIAtlas.h"
#if PPSSPP_PLATFORM(UWP)
#include <dwrite_3.h>
#include "UWP/UWPHelpers/InputHelpers.h"
#endif
#if PPSSPP_PLATFORM(ANDROID)
#include "android/jni/app-android.h"
#endif

#if PPSSPP_ARCH(ARM) && defined(__ANDROID__)
#include "../../android/jni/ArmEmitterTest.h"
#elif PPSSPP_ARCH(ARM64) && defined(__ANDROID__)
#include "../../android/jni/Arm64EmitterTest.h"
#endif

#if PPSSPP_PLATFORM(IOS)
#include "ios/iOSCoreAudio.h"
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "Core/Util/DarwinFileSystemServices.h"

#if !defined(__LIBRETRO__)
#include "Core/Util/GameDB.h"
#endif

#include <Core/HLE/Plugins.h>

bool HandleGlobalMessage(UIMessage message, const std::string &value);
static void ProcessWheelRelease(InputKeyCode keyCode, double now, bool keyPress);
void SaveFrameDump();

ScreenManager *g_screenManager;
std::string config_filename;

// Set from any thread (on Android, the Java UI thread right after it writes g_display). Atomic, so the frame
// that consumes it also sees those writes - with a plain bool it could see the flag first and keep stale bounds.
static std::atomic<bool> resized{false};

// Secondary outputs are added, resized and removed through their own queue, not pendingMessages or
// g_pendingClosures. Those run mid-frame, after BeginFrame, but creating or destroying a Vulkan swapchain
// stops the render threads, so this runs before BeginFrame. It also runs in NativeInitGraphics before
// deviceRestored, so a removal queued while the graphics were down lands before swapchains are recreated
// (on a surface that may be gone). And it tracks completion for Native_RemoveOutputAndWait.
struct OutputRequest {
	enum class Type {
		ADD,
		RESIZE,
		REMOVE,
	};
	Type type;
	int id;
	OutputRole role;
	Draw::SwapchainDesc desc;
	int width;
	int height;
};
static std::mutex g_outputRequestLock;
static std::condition_variable g_outputRequestsDoneCond;
static std::vector<OutputRequest> g_outputRequests;
// Counts requests queued and handled, for Native_RemoveOutputAndWait. Under g_outputRequestLock.
static uint64_t g_outputRequestsQueued = 0;
static uint64_t g_outputRequestsDone = 0;
// Whether the outputs have swapchains, between NativeInitGraphics and NativeShutdownGraphics.
static bool g_outputsLive = false;
// The thread that handles the requests, which mustn't wait for them.
static std::thread::id g_outputRequestThread;
static std::atomic<int> g_nextOutputId{1};

static void ProcessOutputRequests() {
	std::vector<OutputRequest> requests;
	uint64_t queued;
	{
		std::lock_guard<std::mutex> guard(g_outputRequestLock);
		requests.swap(g_outputRequests);
		queued = g_outputRequestsQueued;
	}
	for (const OutputRequest &request : requests) {
		switch (request.type) {
		case OutputRequest::Type::ADD: g_screenManager->AddOutput(request.id, request.role, request.desc); break;
		case OutputRequest::Type::RESIZE: g_screenManager->ResizeOutput(request.id, request.width, request.height); break;
		case OutputRequest::Type::REMOVE: g_screenManager->RemoveOutput(request.id); break;
		}
	}
	std::lock_guard<std::mutex> guard(g_outputRequestLock);
	g_outputRequestsDone = queued;
	g_outputRequestThread = std::this_thread::get_id();
	g_outputRequestsDoneCond.notify_all();
}

static void SetOutputsLive(bool live) {
	std::lock_guard<std::mutex> guard(g_outputRequestLock);
	g_outputsLive = live;
	g_outputRequestsDoneCond.notify_all();
}

static int renderCounter = 0;

struct PendingMessage {
	UIMessage message;
	std::string value;
};

// Never destroyed: threads with their own global objects (like the recent files thread) can still post messages
// while exit() runs the static destructors, in an order we don't control.
static std::mutex &g_pendingMutex = *new std::mutex();
static std::vector<PendingMessage> &pendingMessages = *new std::vector<PendingMessage>();
static Draw::DrawContext *g_draw;
static Draw::Pipeline *colorPipeline;
static Draw::Pipeline *texColorPipeline;
static UIContext *uiContext;
static bool g_windowHidden = false;
static std::string g_achievementsHostOverride;
static std::string g_savedAchievementsHost;
static bool g_savedAchievementsHardcoreMode = false;
static bool g_hasSavedAchievementsSettings = false;
static bool g_nativeMainThreadReady = false;
// Kept to apply again after a config reload.
static CommandLineOptions g_cmdLineOptions;

static std::mutex g_inputEventQueueLock;
static std::vector<QueuedEvent> g_inputEventQueue;

static std::unique_ptr<ImDebugger> imDebugger_;
static ImCommand imCmd_{};  // needed to buffer commands in case imgui wasn't created yet.
static bool imguiInited_ = false;
static bool imguiWantTextInput_ = false;
static ImGuiContext *ctx_ = nullptr;

class GlobalListener : public ControlListener {
	virtual void OnVKey(VirtKey vkey, bool down) {
		switch (vkey) {
		case VIRTKEY_TOGGLE_DEBUGGER:
			if (down) {
				g_Config.bShowImDebugger = !g_Config.bShowImDebugger;
			}
			break;
		case VIRTKEY_TOGGLE_FULLSCREEN:
			if (down) {
				// TODO: Limit to platforms that can support fullscreen.
				g_Config.bFullScreen = !g_Config.bFullScreen;
				System_ApplyFullscreenState();
			}
			break;
		default:
			break;
		}
	}
};
GlobalListener g_globalListener;

// Whether the key is part of a mapping of the fullscreen toggle, which works in the menus too.
static bool IsFullscreenToggleKey(const KeyInput &key) {
	std::vector<KeyMap::MultiInputMapping> mappings;
	if (!KeyMap::InputMappingsFromPspButton(VIRTKEY_TOGGLE_FULLSCREEN, &mappings, false)) {
		return false;
	}
	const InputMapping input(key.deviceId, key.keyCode);
	for (const KeyMap::MultiInputMapping &mapping : mappings) {
		for (const InputMapping &part : mapping.mappings) {
			if (part == input) {
				return true;
			}
		}
	}
	return false;
}

static void AssertCancelCallback(const char *message, void *userdata) {
	NOTICE_LOG(Log::CPU, "Broke after assert: %s", message);
	Core_Break(BreakReason::AssertChoice);
	g_Config.bShowImDebugger = true;
	imCmd_ = ImCommand{ImCmd::SHOW_IN_CPU_DISASM, currentMIPS->pc};
}

static void ApplyAchievementsRuntimeSettings() {
	auto *client = Achievements::GetClient();
	if (!client) {
		return;
	}

	if (!g_Config.sAchievementsHost.empty()) {
		rc_client_set_host(client, g_Config.sAchievementsHost.c_str());
	} else if (!System_GetPropertyBool(SYSPROP_SUPPORTS_HTTPS)) {
		rc_client_set_host(client, "http://retroachievements.org");
	} else {
		rc_client_set_host(client, "https://retroachievements.org");
	}

	rc_client_set_hardcore_enabled(client, g_Config.bAchievementsHardcoreMode ? 1 : 0);
}

static void ApplyAchievementsHostOverride() {
	if (g_achievementsHostOverride.empty()) {
		return;
	}

	if (!g_hasSavedAchievementsSettings) {
		g_savedAchievementsHost = g_Config.sAchievementsHost;
		g_savedAchievementsHardcoreMode = g_Config.bAchievementsHardcoreMode;
		g_hasSavedAchievementsSettings = true;
	}

	g_Config.DoNotSaveSetting(&g_Config.sAchievementsHost);
	g_Config.sAchievementsHost = g_achievementsHostOverride;
	g_Config.DoNotSaveSetting(&g_Config.bAchievementsHardcoreMode);
	g_Config.bAchievementsHardcoreMode = false;
	ApplyAchievementsRuntimeSettings();
}

static void ClearAchievementsHostOverride() {
	g_achievementsHostOverride.clear();
	if (!g_hasSavedAchievementsSettings) {
		return;
	}

	g_Config.DoNotSaveSetting(&g_Config.sAchievementsHost);
	g_Config.sAchievementsHost = g_savedAchievementsHost;
	g_Config.DoNotSaveSetting(&g_Config.bAchievementsHardcoreMode);
	g_Config.bAchievementsHardcoreMode = g_savedAchievementsHardcoreMode;
	g_savedAchievementsHost.clear();
	g_savedAchievementsHardcoreMode = false;
	g_hasSavedAchievementsSettings = false;
	ApplyAchievementsRuntimeSettings();
}

static void RunAchievementsOverrideUpdate(std::function<void()> func) {
	if (g_nativeMainThreadReady) {
		System_RunOnMainThread(std::move(func));
	} else {
		func();
	}
}

void runImDebugger(Draw::DrawContext *draw) {
	bool wantTextInput = false;
	if (g_Config.bShowImDebugger) {
		if (!imguiInited_) {
			// TODO: Do this only on demand.
			IMGUI_CHECKVERSION();
			ctx_ = ImGui::CreateContext();

			ImGui_ImplPlatform_Init(GetSysDirectory(DIRECTORY_SYSTEM) / "imgui.ini");
			imDebugger_ = std::make_unique<ImDebugger>();

			// Read the TTF font
			size_t propSize = 0;
			const uint8_t *propFontData = g_VFS.ReadFile("Roboto_Condensed-Regular.ttf", &propSize);
			size_t fixedSize = 0;
			const uint8_t *fixedFontData = g_VFS.ReadFile("Inconsolata-Regular.ttf", &fixedSize);
			// This call works even if fontData is nullptr, in which case the font just won't get loaded.
			// This takes ownership of the font array.
			ImGui_ImplThin3d_Init(draw, propFontData, propSize, fixedFontData, fixedSize);
			imguiInited_ = true;
		}

		_dbg_assert_(imDebugger_);

		ImGui_ImplPlatform_NewFrame();
		ImGui_ImplThin3d_NewFrame(draw, ui_draw2d.GetDrawMatrix());

		ImGui::NewFrame();

		if (imCmd_.cmd != ImCmd::NONE) {
			imDebugger_->PostCmd(imCmd_);
			imCmd_.cmd = ImCmd::NONE;
		}

		// Update keyboard modifiers.
		auto &io = ImGui::GetIO();

		KeyModifier modifiers = NativeGetKeyModifiers();

		const bool keyCtrl = (modifiers & KeyModifier::LCTRL) || (modifiers & KeyModifier::RCTRL);
		const bool keyShift = (modifiers & KeyModifier::LSHIFT) || (modifiers & KeyModifier::RSHIFT);
		const bool keyAlt = (modifiers & KeyModifier::LALT) || (modifiers & KeyModifier::RALT);
		const bool keySuper = (modifiers & KeyModifier::LMETA) || (modifiers & KeyModifier::RMETA);
		io.AddKeyEvent(ImGuiMod_Ctrl, keyCtrl);
		io.AddKeyEvent(ImGuiMod_Shift, keyShift);
		io.AddKeyEvent(ImGuiMod_Alt, keyAlt);
		// On Mac, ImGui swaps Super and Ctrl itself (ConfigMacOSXBehaviors), so Cmd+V pastes.
		io.AddKeyEvent(ImGuiMod_Super, keySuper);

		ImGuiID dockID = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode);
		ImGuiDockNode* node = ImGui::DockBuilderGetCentralNode(dockID);

		// Not elegant! But don't know how else to pass through the bounds, without making a mess.
		Bounds centralNode(node->Pos.x, node->Pos.y, node->Size.x, node->Size.y);
		SetOverrideScreenFrame(&centralNode);

		if (uiContext) {
			uiContext->SetOverrideScreenFrame(&centralNode);
		}

		if (!io.WantCaptureKeyboard) {
			// Draw a focus rectangle to indicate inputs will be passed through.
			ImGui::GetBackgroundDrawList()->AddRect
			(
				node->Pos,
				{node->Pos.x + node->Size.x, node->Pos.y + node->Size.y},
				IM_COL32(255, 255, 255, 90),
				0.f,
				1.f,
				ImDrawFlags_None
			);
		}
		imDebugger_->Frame(currentDebugMIPS, gpu, draw);

		// Convert to drawlists.
		ImGui::Render();
		ImGui_ImplPlatform_SaveIni(false);
		wantTextInput = io.WantTextInput;
	} else {
		uiContext->SetOverrideScreenFrame(nullptr);
		SetOverrideScreenFrame(nullptr);
		if (imDebugger_) {
			imDebugger_->OnHidden();
			// Key events don't reach imgui while it's hidden, so it would miss the release of a key held when it closed.
			ImGui::GetIO().ClearInputKeys();
		}
	}

	// Enable text input (needed for KeyInputFlags::CHAR events) only while an imgui text field is active.
	// On mobile devices (specifically iOS) this would pop the keyboard, with ugly overlap problems.
#if !defined(MOBILE_DEVICE)
	if (wantTextInput != imguiWantTextInput_) {
		System_SetTextInputWanted(TextInputUser::ImDebugger, wantTextInput);
		imguiWantTextInput_ = wantTextInput;
	}
#endif
}

void renderImDebugger(Draw::DrawContext *draw) {
	if (g_Config.bShowImDebugger) {
		if (imDebugger_) {
			ImGui_ImplThin3d_RenderDrawData(ImGui::GetDrawData(), draw);
		}
	}
}


static std::vector<std::function<void()>> &g_pendingClosures = *new std::vector<std::function<void()>>();

AudioBackend *g_audioBackend = nullptr;

std::thread *graphicsLoadThread;

// Read on an IO thread, since it's on the memory stick (often a content URI) and nothing needs it at startup.
static Promise<bool> *g_iconCacheLoad;

// globals
Path boot_filename;

// Archives that LaunchFile() in MainScreen.cpp opens an install screen for, rather than booting.
static bool IsInstallableArchive(const Path &path) {
	const std::string extension = path.GetFileExtension();
	return extension == ".zip" || extension == ".7z" || extension == ".pkg";
}
Path boot_mountIso;

// This is called before NativeInit so we do a little bit of initialization here.
void NativeGetAppInfo(std::string *app_dir_name, std::string *app_nice_name, bool *landscape, std::string *version) {
	*app_nice_name = "PPSSPP";
	*app_dir_name = "ppsspp";
	*landscape = true;
	*version = PPSSPP_GIT_VERSION;
}

void PostLoadConfig() {
	if (g_Config.currentDirectory.empty()) {
		g_Config.currentDirectory = g_Config.defaultCurrentDirectory;
	}
	g_i18nrepo.LoadIni(g_Config.sLanguageIni);

#if !PPSSPP_PLATFORM(WINDOWS) || PPSSPP_PLATFORM(UWP)
	CreateSysDirectories();
#endif
}

void ReloadConfigInPlace() {
	// The graphics context was created for the backend that's running, and switching needs a restart. Keep
	// g_Config pointing at it, or anything checking the config (like screenshots' flip) gets it wrong.
	const int gpuBackend = g_Config.iGPUBackend;
	// The folders aren't in the ini. Keep them as they are, even if the command line set others at startup:
	// this can be a switch to a memory stick the user just picked.
	const Path memStickDirectory = g_Config.memStickDirectory;
	const Path nandRootDirectory = g_Config.nandRootDirectory;
	g_Config.Load(g_cmdLineOptions.configFilename.c_str(), g_cmdLineOptions.controlsConfigFilename.c_str());
	PostLoadConfig();
	// The load reset what the command line set.
	g_cmdLineOptions.ApplyToConfig();
	g_Config.iGPUBackend = gpuBackend;
	g_Config.memStickDirectory = memStickDirectory;
	g_Config.nandRootDirectory = nandRootDirectory;
}

static void CheckFailedGPUBackends() {
#ifdef _DEBUG
	// If you're in debug mode, you probably don't want a fallback. If you're in release mode, use IGNORE below.
	NOTICE_LOG(Log::Loader, "Not checking for failed graphics backends in debug mode");
	return;
#endif

	// Only a custom driver is given up on, never the backend.
	bool customDriverOnly = false;
#if PPSSPP_PLATFORM(ANDROID)
	if (System_GetPropertyInt(SYSPROP_SYSTEMVERSION) >= 30) {
		// In Android 11 or later, Vulkan is as stable as OpenGL, so the only thing to check for is a custom
		// driver that crashes. Have also seen unexplained issues with random fallbacks to OpenGL for no good
		// reason, especially when debugging.
		if (g_Config.iGPUBackend != (int)GPUBackend::VULKAN || g_Config.sCustomDriver.empty()) {
			return;
		}
		customDriverOnly = true;
	}
#endif

	// We only want to do this once per process run and backend, to detect process crashes.
	// If NativeShutdown is called before we finish, we might call this multiple times.
	static int lastBackend = -1;
	if (lastBackend == g_Config.iGPUBackend) {
		return;
	}
	lastBackend = g_Config.iGPUBackend;

	const Path failedBackendsDir = GetFailedBackendsDir();
	const Path failedBackendsFile = failedBackendsDir / "FailedGraphicsBackends.txt";

	std::string data;
	if (File::ReadTextFileToString(failedBackendsFile, &data)) {
		g_Config.sFailedGPUBackends = data;
	}

	// Use this if you want to debug a graphics crash...
	if (g_Config.sFailedGPUBackends == "IGNORE")
		return;
	else if (!g_Config.sFailedGPUBackends.empty()) {
		ERROR_LOG(Log::Loader, "Failed graphics backends: %s", g_Config.sFailedGPUBackends.c_str());
	}

#if PPSSPP_PLATFORM(ANDROID)
	// A crash in Vulkan with a custom driver gets another try with the system's driver before leaving Vulkan.
	std::vector<std::string> failed;
	SplitString(g_Config.sFailedGPUBackends, ',', failed);
	if (g_Config.iGPUBackend == (int)GPUBackend::VULKAN && ContainsNoCase(failed, "VULKAN") && VulkanDisableCustomDriver()) {
		RemoveNoCase(failed, "VULKAN");
		g_Config.sFailedGPUBackends.clear();
		for (const std::string &backend : failed) {
			if (!g_Config.sFailedGPUBackends.empty()) {
				g_Config.sFailedGPUBackends += ",";
			}
			g_Config.sFailedGPUBackends += backend;
		}
	}
#endif

	// Okay, let's not try a backend in the failed list.
	if (!customDriverOnly) {
		g_Config.iGPUBackend = g_Config.NextValidBackend();
	}
	if (lastBackend != g_Config.iGPUBackend) {
		// This is the expected path.
		std::string param = GPUBackendToString((GPUBackend)lastBackend) + " -> " + GPUBackendToString((GPUBackend)g_Config.iGPUBackend);
		System_GraphicsBackendFailedAlert(param);
		INFO_LOG(Log::Loader, "Failed graphics backend switched from %s (%d to %d)", param.c_str(), lastBackend, g_Config.iGPUBackend);
	} else {
		WARN_LOG(Log::Loader, "Did not switch failed backend! %d", g_Config.iGPUBackend);
	}

	// And then let's - for now - add the current to the failed list, in case it fails - we'll clear it again once it succeeds.
	const std::string curBackend = GPUBackendToString((GPUBackend)g_Config.iGPUBackend);
	if (g_Config.sFailedGPUBackends.empty()) {
		g_Config.sFailedGPUBackends = curBackend;
	} else if (g_Config.sFailedGPUBackends.find(curBackend) != std::string::npos) {
		// Backend already listed!
		ERROR_LOG(Log::Loader, "Unexpected: Backend already in failed backends. Should not have been attempted");
	} else if (g_Config.sFailedGPUBackends.find("ALL") == std::string::npos) {
		g_Config.sFailedGPUBackends += "," + GPUBackendToString((GPUBackend)g_Config.iGPUBackend);
	}

	// Let's try to create, in case it doesn't exist.
	File::CreateFullPath(failedBackendsDir);
	File::WriteStringToFile(true, g_Config.sFailedGPUBackends, failedBackendsFile);
}

static void ClearFailedGPUBackends() {
	if (g_Config.sFailedGPUBackends == "IGNORE")
		return;

	const Path failedBackendsDir = GetFailedBackendsDir();
	const Path failedBackendsFile = failedBackendsDir / "FailedGraphicsBackends.txt";
	// We've successfully started graphics without crashing, hurray.
	// In case they update drivers and have totally different problems much later, clear the failed list.
	g_Config.sFailedGPUBackends.clear();
	File::Delete(failedBackendsFile);
}

void NativeInit(int argc, const char *argv[], const CommandLineOptions &cmdLineOptions, const char *savegame_dir, const char *external_dir, const char *cache_dir) {
	net::Init();  // This needs to happen before we load the config. So on Windows we also run it in Main. It's fine to call multiple times.

	g_Config.Init();

	g_controlMapper.AddListener(&g_globalListener);

	SetAssertCancelCallback(&AssertCancelCallback, nullptr);

	IncrementDebugCounter(DebugCounter::APP_BOOT);

	ShaderTranslationInit();

	g_threadManager.Init(cpu_info.num_cores, cpu_info.logical_cpu_count);

	g_recentFiles.EnsureThread();

	// Make sure UI state is MENU.
	ResetUIState();

	bool skipLogo = false;
	setlocale( LC_ALL, "C" );
	std::string user_data_path = savegame_dir;
	pendingMessages.clear();
	g_pendingClosures.clear();
	g_requestManager.Clear();

	// external_dir has all kinds of meanings depending on platform.
	// on iOS it's even the path to bundled app assets. It's a mess.

	// We want this to be FIRST.
#if PPSSPP_PLATFORM(IOS) || PPSSPP_PLATFORM(MAC)
	// Packed assets are included in app
	g_VFS.Register("", new DirectoryReader(Path(external_dir)));
#endif
#if defined(ASSETS_DIR)
	g_VFS.Register("", new DirectoryReader(Path(ASSETS_DIR)));
#endif
#if !defined(MOBILE_DEVICE) && !defined(_WIN32) && !PPSSPP_PLATFORM(SWITCH)
	g_VFS.Register("", new DirectoryReader(File::GetExeDirectory() / "assets"));
	g_VFS.Register("", new DirectoryReader(File::GetExeDirectory()));
	g_VFS.Register("", new DirectoryReader(Path("/usr/local/share/ppsspp/assets")));
	g_VFS.Register("", new DirectoryReader(Path("/usr/local/share/games/ppsspp/assets")));
	g_VFS.Register("", new DirectoryReader(Path("/usr/share/ppsspp/assets")));
	g_VFS.Register("", new DirectoryReader(Path("/usr/share/games/ppsspp/assets")));
#elif defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
	const Path &exePath = File::GetExeDirectory();
	g_VFS.Register("", new DirectoryReader(exePath / "assets"));
	g_VFS.Register("", new DirectoryReader(exePath));
#endif

#if PPSSPP_PLATFORM(SWITCH)
	Path assetPath = Path(user_data_path) / "assets";
	g_VFS.Register("", new DirectoryReader(assetPath));
#else
	g_VFS.Register("", new DirectoryReader(Path("assets")));
#endif
	g_VFS.Register("", new DirectoryReader(Path(savegame_dir)));

#if PPSSPP_PLATFORM(WINDOWS) || PPSSPP_PLATFORM(MAC)
	g_Config.defaultCurrentDirectory = Path(System_GetProperty(SYSPROP_USER_DOCUMENTS_DIR));
#else
	g_Config.defaultCurrentDirectory = Path("/");
#endif

#if !PPSSPP_PLATFORM(UWP)
	g_Config.internalDataDirectory = Path(savegame_dir);
#endif

#if PPSSPP_PLATFORM(ANDROID)
#ifdef _DEBUG
	g_logManager.SetAllLogLevels(LogLevel::LINFO);
	g_logManager.SetAllLogEnable(true);
	g_logManager.SetOutputsEnabled(LogOutput::Stdio);
	INFO_LOG(Log::System, "Logging test");
#endif

	// In Android 12 with scoped storage, due to the above, the external directory
	// is no longer the plain root of external storage, but it's an app specific directory
	// on external storage (g_extFilesDir).
	if (System_GetPropertyBool(SYSPROP_ANDROID_SCOPED_STORAGE)) {
		// There's no sensible default directory. Let the user browse for files.
		g_Config.defaultCurrentDirectory.clear();
	} else {
		g_Config.memStickDirectory = Path(external_dir);
		g_Config.defaultCurrentDirectory = Path(external_dir);
	}

	Path memstickDirFile = g_Config.internalDataDirectory / "memstick_dir.txt";
	if (File::Exists(memstickDirFile)) {
		INFO_LOG(Log::System, "Reading '%s' to find memstick dir.", memstickDirFile.c_str());
		std::string memstickDir;
		if (File::ReadTextFileToString(memstickDirFile, &memstickDir)) {
			Path memstickPath(memstickDir);
			if (!memstickPath.empty() && File::Exists(memstickPath)) {
				g_Config.memStickDirectory = memstickPath;
				INFO_LOG(Log::System, "Memstick Directory from memstick_dir.txt: '%s'", g_Config.memStickDirectory.c_str());
			} else {
				ERROR_LOG(Log::System, "Couldn't read directory '%s' specified by memstick_dir.txt.", memstickDir.c_str());
				if (System_GetPropertyBool(SYSPROP_ANDROID_SCOPED_STORAGE)) {
					// Ask the user to configure a memstick directory.
					INFO_LOG(Log::System, "Asking the user.");
					g_Config.memStickDirectory.clear();
				}
			}
		}
	} else {
		INFO_LOG(Log::System, "No memstick directory file found (tried to open '%s')", memstickDirFile.c_str());
	}

	// Attempt to create directories after reading the path.
	if (!System_GetPropertyBool(SYSPROP_ANDROID_SCOPED_STORAGE)) {
		CreateSysDirectories();
	}
#elif PPSSPP_PLATFORM(UWP) && !defined(__LIBRETRO__)
	Path memstickDirFile = g_Config.internalDataDirectory / "memstick_dir.txt";
	if (File::Exists(memstickDirFile)) {
		INFO_LOG(Log::System, "Reading '%s' to find memstick dir.", memstickDirFile.c_str());
		std::string memstickDir;
		if (File::ReadTextFileToString(memstickDirFile, &memstickDir)) {
			Path memstickPath(memstickDir);
			if (!memstickPath.empty() && File::Exists(memstickPath)) {
				g_Config.memStickDirectory = memstickPath;
				g_Config.SetSearchPath(GetSysDirectory(DIRECTORY_SYSTEM));
				g_Config.Reload();
				INFO_LOG(Log::System, "Memstick Directory from memstick_dir.txt: '%s'", g_Config.memStickDirectory.c_str());
			} else {
				ERROR_LOG(Log::System, "Couldn't read directory '%s' specified by memstick_dir.txt.", memstickDir.c_str());
				g_Config.memStickDirectory.clear();
			}
		}
	}
	else {
		INFO_LOG(Log::System, "No memstick directory file found (tried to open '%s')", memstickDirFile.c_str());
	}
#elif PPSSPP_PLATFORM(IOS)
	g_Config.defaultCurrentDirectory = g_Config.internalDataDirectory;
	g_Config.memStickDirectory = DarwinFileSystemServices::appropriateMemoryStickDirectoryToUse();
#elif PPSSPP_PLATFORM(MAC)
	g_Config.memStickDirectory = DarwinFileSystemServices::appropriateMemoryStickDirectoryToUse();
#elif PPSSPP_PLATFORM(SWITCH)
	g_Config.memStickDirectory = g_Config.internalDataDirectory / "config/ppsspp";
#elif PPSSPP_PLATFORM(WINDOWS)
	// ...
#else
	g_Config.memStickDirectory = GetDefaultDesktopMemStickDirectory();
	if (getenv("HOME") != nullptr) {
		g_Config.defaultCurrentDirectory = Path(getenv("HOME"));
	} else {
		// Hm, should probably actually explicitly set the current directory..
		// Though it's not many platforms that'll land us here.
		g_Config.currentDirectory = Path(".");
	}
#endif

	if (g_Config.currentDirectory.empty()) {
		g_Config.currentDirectory = g_Config.defaultCurrentDirectory;
	}

	// --memstick replaces the memory stick, the config in it included, so it has to be in place before the config
	// is loaded. ApplyToConfig() below sets it again, which changes nothing.
	if (cmdLineOptions.memStick.has_value()) {
		g_Config.memStickDirectory = Path(cmdLineOptions.memStick.value());
		File::CreateFullPath(g_Config.memStickDirectory);
		CreateSysDirectories();
	}

	// Mount a filesystem
	g_Config.nandRootDirectory = GetSysDirectory(DIRECTORY_NAND);

	if (cache_dir && strlen(cache_dir)) {
		g_Config.appCacheDirectory = Path(cache_dir);
		DiskCachingFileLoaderCache::SetCacheDir(g_Config.appCacheDirectory);
	}

	g_logManager.Init(&g_Config.bEnableLogging);

	g_Config.SetSearchPath(GetSysDirectory(DIRECTORY_SYSTEM));

	// Note that if we don't have storage permission here, loading the config will
	// fail and it will be set to the default. Later, we load again when we get permission.
	g_Config.Load(cmdLineOptions.configFilename.c_str(), cmdLineOptions.controlsConfigFilename.c_str());
	System_Notify(SystemNotification::CONFIG_LOADED);

	// Apply parsed command line options to config.
	cmdLineOptions.ApplyToConfig();
	g_cmdLineOptions = cmdLineOptions;

	// A debugger client drives the app from a script, and the logo only gets in its way.
	if (cmdLineOptions.skipLogo.value_or(false) || cmdLineOptions.DebuggerPort().has_value()) {
		skipLogo = true;
	}

	boot_filename.clear();
	// No XMB to boot (like from an Android XMB shortcut before installing a firmware), so show where to get one.
	bool noVSHToBoot = false;
	if (boot_filename.empty() && cmdLineOptions.bootVSH.value_or(false)) {
		boot_filename = GetVSHBootPath();
		noVSHToBoot = boot_filename.empty();
		skipLogo = true;
	}
	boot_mountIso = cmdLineOptions.mountIso.has_value() ? Path(cmdLineOptions.mountIso.value()) : Path();

	if (cmdLineOptions.appendConfig.has_value()) {
		g_Config.SetAppendedConfigIni(Path(cmdLineOptions.appendConfig.value()));
		g_Config.LoadAppendedConfig();
	}

	// Has to be after the config is loaded: it only starts a service thread if UPnP is enabled,
	// and g_Config.Init() above doesn't read the ini, it just builds a lookup table.
	// Probably an excessive timeout. It only causes delays on shutdown, though.
	__UPnPInit(2000);

	// This parameter should be a boot filename. Only accept it if we
	// don't already have one.
	if (!cmdLineOptions.bootFilenames.empty()) {
		std::string bootFilename = cmdLineOptions.bootFilenames[0];
		INFO_LOG(Log::System, "Boot filename found in args: '%s'", bootFilename.c_str());

		bool okToLoad = true;
		bool okToCheck = true;
		if (System_GetPropertyBool(SYSPROP_SUPPORTS_PERMISSIONS)) {
			PermissionStatus status = System_GetPermissionStatus(SYSTEM_PERMISSION_STORAGE);
			if (status == PERMISSION_STATUS_DENIED) {
				ERROR_LOG(Log::IO, "Storage permission denied. Launching without argument.");
				okToLoad = false;
				okToCheck = false;
			} else if (status != PERMISSION_STATUS_GRANTED) {
				ERROR_LOG(Log::IO, "Storage permission not granted. Launching without argument check.");
				okToCheck = false;
			} else {
				INFO_LOG(Log::IO, "Storage permission granted.");
			}
		}
		if (okToLoad) {
			// Handle file:/// URIs, since you get those when creating shortcuts on some Android systems.
			if (startsWith(bootFilename, "file:///")) {
				bootFilename = UriDecode(bootFilename.substr(7));
				INFO_LOG(Log::IO, "Decoding '%s' to '%s'", cmdLineOptions.bootFilenames[0].c_str(), bootFilename.c_str());
			}

			boot_filename = Path(bootFilename);
			skipLogo = true;
		}
		// This is needed on iOS, to fixup the path to match the current app directory, if it's stored in it.
		TryUpdateSavedPath(&boot_filename);
		if (okToLoad && okToCheck) {
			std::unique_ptr<FileLoader> fileLoader(ConstructFileLoader(boot_filename));
			if (!fileLoader->Exists()) {
				fprintf(stderr, "File not found: %s\n", boot_filename.c_str());

#if defined(_WIN32) || defined(__ANDROID__) || PPSSPP_PLATFORM(IOS)
				boot_filename.clear();
#else
				// Bail.
				exit(1);
#endif
			}
		}
	}

	// Like --vsh, when there's nothing else to start with. Without an XMB installed, it's ignored, and a
	// debugger client expects the app as it normally starts.
	if (boot_filename.empty() && g_Config.bLaunchXmbAtStartup && !cmdLineOptions.startScreen.has_value() && !cmdLineOptions.DebuggerPort().has_value()) {
		boot_filename = GetVSHBootPath();
		if (!boot_filename.empty()) {
			INFO_LOG(Log::System, "Launching the XMB at startup");
			skipLogo = true;
		}
	}

	if (cmdLineOptions.log.has_value() && !cmdLineOptions.log.value().empty()) {
		// Start logging immediately.
		g_logManager.EnableOutput(LogOutput::File);
		g_logManager.SetFileLogPath(Path(cmdLineOptions.log.value()));
	} else {
		// Set a default file logging path, in case the user enables it with the checkbox later.
		g_logManager.SetFileLogPath(GetSysDirectory(DIRECTORY_DUMP) / "log.txt");
	}

	PostLoadConfig();

#if PPSSPP_PLATFORM(ANDROID)
	// Stdio is used for Android logging too.
	g_logManager.EnableOutput(LogOutput::Stdio);
#elif (defined(MOBILE_DEVICE) && !defined(_DEBUG))
	// Enable basic logging for any kind of mobile device, since LogManager doesn't.
	// The MOBILE_DEVICE/_DEBUG condition matches LogManager.cpp.
	// TODO: Why not use stdio?
	// Not on top of Stdio (the SDL build turns that on): both write each line to stderr.
	if (!(g_logManager.GetOutputsEnabled() & LogOutput::Stdio)) {
		g_logManager.EnableOutput(LogOutput::Printf);
	}
#endif

	if (System_GetPropertyBool(SYSPROP_SUPPORTS_PERMISSIONS)) {
		if (System_GetPermissionStatus(SYSTEM_PERMISSION_STORAGE) != PERMISSION_STATUS_GRANTED) {
			System_AskForPermission(SYSTEM_PERMISSION_STORAGE);
		}
	}

	g_BackgroundAudio.SFX().Init();

	UI::SetDisabledActivationCallback(&ShowWhyViewDisabled);

	g_emuScreenAutomation.loadNewestState = cmdLineOptions.loadNewestState.value_or(false);
	g_emuScreenAutomation.explicitStateLoad = cmdLineOptions.stateToLoad.has_value();
	g_emuScreenAutomation.screenshotRequested = cmdLineOptions.screenshotFilenameSave.has_value();
	g_emuScreenAutomation.noRecent = cmdLineOptions.noRecent.value_or(false);
	g_emuScreenAutomation.pauseScreenAfter = cmdLineOptions.pauseScreenAfter.value_or(-1.0);

	if (!boot_filename.empty() && cmdLineOptions.stateToLoad.has_value()) {
		SaveState::Load(Path(cmdLineOptions.stateToLoad.value()), -1, &ShowMessageAfterSaveStateAction);
	}

	if (g_Config.bAchievementsEnable && !g_iconCacheLoad) {
		const Path iconCachePath = GetSysDirectory(DIRECTORY_CACHE) / "icon.cache";
		g_iconCacheLoad = Promise<bool>::Spawn(&g_threadManager, [iconCachePath]() {
			FILE *iconCacheFile = File::OpenCFile(iconCachePath, "rb");
			if (!iconCacheFile) {
				return false;
			}
			const bool success = g_iconCache.LoadFromFile(iconCacheFile);
			fclose(iconCacheFile);
			return success;
		}, TaskType::IO_BLOCKING);
	}

	g_DownloadManager.SetCacheDir(GetSysDirectory(DIRECTORY_APP_CACHE));

#if !PPSSPP_PLATFORM(UWP)
	// The SPIR-V of thin3d's shaders and other fixed ones. Only read on first use, so only by Vulkan.
	if (g_Config.bShaderCache) {
		File::CreateFullPath(GetSysDirectory(DIRECTORY_APP_CACHE));
		// About twice what a session compiles (menu and a game: 10, a few more with post-processing
		// or texture upscaling), so it's flushed once outdated entries have piled up.
		SetFixedSPIRVCachePath(GetSysDirectory(DIRECTORY_APP_CACHE) / "vulkan_spirv.cache", 32);
	}
#endif

	ApplyAchievementsHostOverride();

	g_screenManager = new ScreenManager();
	if (g_Config.memStickDirectory.empty()) {
		INFO_LOG(Log::System, "No memstick directory! Asking for one to be configured.");
		g_screenManager->switchScreen(new LogoScreen(AfterLogoScreen::MEMSTICK_SCREEN_INITIAL_SETUP));
	} else if (cmdLineOptions.startScreen.has_value()) {
		// Launch into specified start screen. This is useful for testing UI, more screens can be easily added here.
		if (equals(cmdLineOptions.startScreen.value(), "touchscreentest")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new TouchTestScreen(Path()));
		} else if (equals(cmdLineOptions.startScreen.value(), "colortest")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new ColorTestScreen());
		} else if (equals(cmdLineOptions.startScreen.value(), "gamesettings")) {
			if (skipLogo && boot_filename.empty()) {
				g_screenManager->switchScreen(new MainScreen());
				g_screenManager->push(new GameSettingsScreen(Path()));
			} else {
				g_screenManager->switchScreen(new LogoScreen(AfterLogoScreen::TO_GAME_SETTINGS));
			}
		} else if (equals(cmdLineOptions.startScreen.value(), "developertools")) {
			g_screenManager->switchScreen(new MainScreen());
			GameSettingsScreen *settings = new GameSettingsScreen(Path());
			settings->OpenDeveloperTools();
			g_screenManager->push(settings);
		} else if (equals(cmdLineOptions.startScreen.value(), "firmware")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new FirmwareScreen(Path()));
		} else if (equals(cmdLineOptions.startScreen.value(), "memsticksetup")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new MemStickScreen(true));
		} else if (equals(cmdLineOptions.startScreen.value(), "memstick")) {
			// As opened from the settings, to move an existing memory stick.
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new MemStickScreen(false));
		} else if (equals(cmdLineOptions.startScreen.value(), "storagetest")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new StorageTestScreen());
		} else if (equals(cmdLineOptions.startScreen.value(), "credits")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new CreditsScreen());
		} else if (equals(cmdLineOptions.startScreen.value(), "driver")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new DriverManagerScreen(Path()));
		} else if (equals(cmdLineOptions.startScreen.value(), "visualmapping")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new VisualMappingScreen(Path()));
		} else if (equals(cmdLineOptions.startScreen.value(), "store")) {
			g_screenManager->switchScreen(new MainScreen());
			g_screenManager->push(new StoreScreen());
		} else {
			WARN_LOG(Log::System, "Unknown start screen '%s'", cmdLineOptions.startScreen.value().c_str());
			g_screenManager->switchScreen(new LogoScreen(AfterLogoScreen::DEFAULT));
		}
	} else if (noVSHToBoot && boot_filename.empty()) {
		INFO_LOG(Log::System, "--vsh: No bootable XMB installed, opening the firmware screen");
		g_screenManager->switchScreen(new MainScreen());
		g_screenManager->push(new FirmwareScreen(Path()));
	} else if (skipLogo && IsInstallableArchive(boot_filename)) {
		// Not something to boot. Open its install screen over the main screen, like the game browser does.
		INFO_LOG(Log::System, "Opening install screen for '%s'", boot_filename.c_str());
		const Path archive = boot_filename;
		boot_filename.clear();
		g_screenManager->switchScreen(new MainScreen());
		if (archive.GetFileExtension() == ".pkg") {
			g_screenManager->push(new InstallPkgScreen(archive));
		} else {
			g_screenManager->push(new InstallZipScreen(archive));
		}
	} else if (skipLogo && !boot_filename.empty()) {
		INFO_LOG(Log::System, "Launching EmuScreen with boot filename '%s'", boot_filename.c_str());
		g_screenManager->switchScreen(new EmuScreen(boot_filename, boot_mountIso, g_cmdLineOptions.UmdAutoboot()));
	} else if (!skipLogo) {
		g_screenManager->switchScreen(new LogoScreen(AfterLogoScreen::DEFAULT));
	} else {
		g_screenManager->switchScreen(new MainScreen());
	}

	g_screenManager->SetBackgroundOverlayScreens(new BackgroundScreen(), new OSDOverlayScreen());

	// Easy testing
	// screenManager->push(new GPUDriverTestScreen());

	WebServerFlags flags = (WebServerFlags)0;
	if (g_Config.bRemoteShareOnStartup) {
		flags |= WebServerFlags::DISCS;
	}
	if (g_Config.bRemoteDebuggerOnStartup) {
		flags |= WebServerFlags::DEBUGGER;
	}
	if (flags != WebServerFlags::NONE) {
		// Both are for other devices to connect to.
		System_RequestLocalNetworkPermission();
		StartWebServer(flags);
	}

	std::string sysName = System_GetProperty(SYSPROP_NAME);

	// We do this here, instead of in NativeInitGraphics, because the display may be reset.
	// When it's reset we don't want to forget all our managed things.
	CheckFailedGPUBackends();
	SetGPUBackend((GPUBackend)g_Config.iGPUBackend);
	renderCounter = 0;

	// Initialize retro achievements runtime.
	Achievements::Initialize();

	// Must be done restarting by now.
	g_nativeMainThreadReady = true;
}

void NativeSetAchievementsHostOverride(std::string_view host) {
	std::string hostCopy(host);
	RunAchievementsOverrideUpdate([host = std::move(hostCopy)] {
		g_achievementsHostOverride = host;
		ApplyAchievementsHostOverride();
	});
}

void NativeClearAchievementsHostOverride() {
	RunAchievementsOverrideUpdate([] {
		ClearAchievementsHostOverride();
	});
}

bool CreateGlobalPipelines();

// TODO: Add faster special case for channels == 2.
static void NativeMixWrapper(float *dest, int framesToWrite, int sampleRateHz, void *userdata) {
	static std::vector<int16_t> buffer;
	if ((int)buffer.size() < framesToWrite * 2) {
		buffer.resize(framesToWrite * 2);
	}

	NativeMix(buffer.data(), framesToWrite, sampleRateHz, userdata);

	for (int i = 0; i < framesToWrite * 2; i++) {
		dest[i] = (float)buffer[i] * (float)(1.0f / 32767.0f);
	}
}

bool NativeInitGraphics(GraphicsContext *graphicsContext) {
	INFO_LOG(Log::System, "NativeInitGraphics");

	_assert_msg_(g_screenManager, "No screenmanager, bad init order. Backend = %d", g_Config.iGPUBackend);

	// We set this now so any resize during init is processed later.
	resized = false;

	Core_SetGraphicsContext(graphicsContext);
	g_draw = graphicsContext->GetDrawContext();

	_assert_(g_draw);

	if (!CreateGlobalPipelines()) {
		ERROR_LOG(Log::G3D, "Failed to create global pipelines");
		return false;
	}

	ui_draw2d.SetAtlas(GetUIAtlas());
	ui_draw2d.SetFontAtlas(GetFontAtlas());

	uiContext = new UIContext();
	uiContext->SetTheme(GetTheme());
	uiContext->SetAtlasProvider(&AtlasProvider);
	UpdateTheme();

	ui_draw2d.Init(g_draw, texColorPipeline);

	uiContext->Init(g_draw, texColorPipeline, colorPipeline, &ui_draw2d);

	g_screenManager->setUIContext(uiContext);
	// Live before the queue is processed: a removal that comes in while the outputs' swapchains are being
	// recreated has to wait for the next frame, as its surface may be gone once it returns.
	SetOutputsLive(true);
	// An output removed while there was no device can't be recreated, its surface may be gone.
	ProcessOutputRequests();
	g_screenManager->deviceRestored(g_draw);

	g_audioBackend = System_CreateAudioBackend();
	if (g_audioBackend) {
		g_audioBackend->SetRenderCallback(&NativeMixWrapper, nullptr);
		bool reverted = false;
		g_audioBackend->InitOutputDevice(g_Config.sAudioDevice, LatencyMode::Aggressive, &reverted);
		if (reverted) {
			g_Config.sAudioDevice.clear();
		}
	}

#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
	if (IsWin7OrHigher()) {
		winCamera = new WindowsCaptureDevice(CAPTUREDEVICE_TYPE::VIDEO);
	}
#endif

	// Warn about low refresh rates on desktop. Might add other platforms later.
#if PPSSPP_PLATFORM(WINDOWS) || PPSSPP_PLATFORM(MAC)
	const double displayHz = System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE);
	if (displayHz < 55.0f) {
		// This is a warning, not an error.
		auto g = GetI18NCategory(I18NCat::GRAPHICS);
		g_OSD.Show(OSDType::MESSAGE_WARNING, ApplySafeSubstitutions(g->T("Your display is set to a low refresh rate: %1 Hz. 60 Hz or higher is recommended."), (int)displayHz), 8.0f, "low_refresh");
		g_OSD.SetClickCallback("low_refresh", []() {
			// Open the display settings.
			System_OpenDisplaySettings();
		});
	}
#endif

	g_gameInfoCache = new GameInfoCache();

	if (gpu) {
		PSP_CoreParameter().pixelWidth = g_display.pixel_xres;
		PSP_CoreParameter().pixelHeight = g_display.pixel_yres;
		gpu->DeviceRestore(g_draw);
	}

	if (imguiInited_) {
		ImGui_ImplThin3d_CreateDeviceObjects(g_draw);
	}

#if !PPSSPP_PLATFORM(UWP)
	// Now, rather than only at shutdown: on mobile the app can be killed without one.
	SaveFixedSPIRVCache();
#endif

	INFO_LOG(Log::System, "NativeInitGraphics completed");

	return true;
}

bool CreateGlobalPipelines() {
	using namespace Draw;

	ShaderModule *vs_color_2d = g_draw->GetVshaderPreset(VS_COLOR_2D);
	ShaderModule *fs_color_2d = g_draw->GetFshaderPreset(FS_COLOR_2D);
	ShaderModule *vs_texture_color_2d = g_draw->GetVshaderPreset(VS_TEXTURE_COLOR_2D);
	ShaderModule *fs_texture_color_2d = g_draw->GetFshaderPreset(FS_TEXTURE_COLOR_2D);

	if (!vs_color_2d || !fs_color_2d || !vs_texture_color_2d || !fs_texture_color_2d) {
		ERROR_LOG(Log::G3D, "Failed to get shader preset");
		return false;
	}

	InputLayout *inputLayout = ui_draw2d.CreateInputLayout(g_draw);
	// Premultiplied "over" for alpha too, so an opaque UI leaves the backbuffer opaque.
	BlendState *blendNormal = g_draw->CreateBlendState({ true, 0xF, BlendFactor::ONE, BlendFactor::ONE_MINUS_SRC_ALPHA, BlendOp::ADD, BlendFactor::ONE, BlendFactor::ONE_MINUS_SRC_ALPHA, BlendOp::ADD });
	DepthStencilState *depth = g_draw->CreateDepthStencilState({ false, false, Comparison::LESS });
	RasterState *rasterNoCull = g_draw->CreateRasterState({});

	PipelineDesc colorDesc{
		Primitive::TRIANGLE_LIST,
		{ vs_color_2d, fs_color_2d },
		inputLayout, depth, blendNormal, rasterNoCull, &vsColBufDesc,
	};
	PipelineDesc texColorDesc{
		Primitive::TRIANGLE_LIST,
		{ vs_texture_color_2d, fs_texture_color_2d },
		inputLayout, depth, blendNormal, rasterNoCull, &vsTexColBufDesc,
	};

	colorPipeline = g_draw->CreateGraphicsPipeline(colorDesc, "global_color");
	if (!colorPipeline) {
		_dbg_assert_(false);
		// Something really critical is wrong, don't care much about correct releasing of the states.
		return false;
	}

	texColorPipeline = g_draw->CreateGraphicsPipeline(texColorDesc, "global_texcolor");
	if (!texColorPipeline) {
		_dbg_assert_(false);
		// Something really critical is wrong, don't care much about correct releasing of the states.
		return false;
	}

	// Release these now, reference counting should ensure that they get completely released
	// once we delete both pipelines.
	inputLayout->Release();
	rasterNoCull->Release();
	blendNormal->Release();
	depth->Release();
	return true;
}

void NativeShutdownGraphics(GraphicsContext *graphicsContext) {
	INFO_LOG(Log::System, "NativeShutdownGraphics begin");

#if !PPSSPP_PLATFORM(UWP)
	SaveFixedSPIRVCache();
#endif

	graphicsContext->NotifyEmuThreadExit();

	if (g_screenManager) {
		g_screenManager->deviceLost();
	}
	SetOutputsLive(false);
	g_iconCache.ClearTextures();

	if (gpu) {
		gpu->DeviceLost();
	}

	// The imgui context and the debugger outlive the graphics, so that their state survives Android
	// switching away from the app. Save now anyway, since the app may be killed in the background.
	if (imguiInited_) {
		imDebugger_->DeviceLost();
		imDebugger_->SaveConfig();
		ImGui_ImplPlatform_SaveIni(true);
		ImGui_ImplThin3d_DestroyDeviceObjects();
	}

#if PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)
	if (winCamera) {
		winCamera->waitShutDown();
		delete winCamera;
		winCamera = nullptr;
	}
#endif

#if PPSSPP_PLATFORM(IOS)
	DarwinFileSystemServices::terminate();
#endif

	if (g_audioBackend) {
		delete g_audioBackend;
		g_audioBackend = nullptr;
	}

	UIBackgroundShutdown();

	delete g_gameInfoCache;
	g_gameInfoCache = nullptr;

	delete uiContext;
	uiContext = nullptr;

	ui_draw2d.Shutdown();

	if (colorPipeline) {
		colorPipeline->Release();
		colorPipeline = nullptr;
	}
	if (texColorPipeline) {
		texColorPipeline->Release();
		texColorPipeline = nullptr;
	}

	INFO_LOG(Log::System, "NativeShutdownGraphics end");
}

static void SendMouseDeltaAxis();

// Reads out the focused view, or just its value if that's all that changed.
static void SpeakFocusedView() {
	static const UI::View *lastView = nullptr;
	static std::string lastText;
	static std::string lastValue;

	const UI::View *view = System_GetPropertyBool(SYSPROP_SCREEN_READER_ACTIVE) ? UI::GetFocusedView() : nullptr;
	const std::string text = view ? view->DescribeText() : "";
	const std::string value = view ? view->DescribeValue() : "";
	// Still loading, the real text follows.
	if (text == "...") {
		return;
	}
	if (view == lastView && text == lastText && value == lastValue) {
		return;
	}

	std::string spoken = value;
	if (view != lastView || text != lastText) {
		spoken = value.empty() ? text : text + ", " + value;
	}
	if (!spoken.empty()) {
		System_ScreenReaderSpeak(spoken);
	}
	lastView = view;
	lastText = text;
	lastValue = value;
}

void NativeFrame(GraphicsContext *graphicsContext) {
	PROFILE_END_FRAME();

	if (!(Core_IsActive() || Core_IsStepping()))
		UpdateUIState(UISTATE_MENU);
	Core_StateProcessed();

	if (System_GetPropertyInt(SYSPROP_DEVICE_TYPE) == DEVICE_TYPE_DESKTOP) {
		if (g_windowHidden && g_Config.bPauseWhenMinimized) {
			sleep_ms(16, "window-hidden");
			return;
		}
	}

	double startTime = time_now_d();

	// --screenshot-save: one screenshot of the window's contents, then exit.
	// With a game, the delay counts from when it's ready instead of from the first frame.
	if (g_cmdLineOptions.screenshotFilenameSave.has_value()) {
		static double firstFrameTime = 0.0;
		static const bool waitForGame = !boot_filename.empty();
		if (firstFrameTime == 0.0) {
			firstFrameTime = startTime;
		}
		const double clockStart = waitForGame ? g_emuScreenAutomation.screenshotClockStart : firstFrameTime;
		if (clockStart != 0.0 && startTime - clockStart >= g_cmdLineOptions.screenshotDelay.value_or(0.5)) {
			const Path path(g_cmdLineOptions.screenshotFilenameSave.value());
			g_cmdLineOptions.screenshotFilenameSave.reset();
			ScheduleScreenshot(path, ScreenshotFormat::PNG, ScreenshotType::Output, -1, [path](ScreenshotResult result) {
				if (result != ScreenshotResult::Success) {
					ERROR_LOG(Log::System, "Failed to save screenshot to '%s'", path.c_str());
				}
				System_ExitApp();
			});
		}
	}

	ProcessWheelRelease(NKCODE_EXT_MOUSEWHEEL_UP, startTime, false);
	ProcessWheelRelease(NKCODE_EXT_MOUSEWHEEL_DOWN, startTime, false);

	// it's ok to call this redundantly with DoFrame from EmuScreen
	Achievements::Idle();

	g_DownloadManager.Update();

	g_Discord.Update();

	g_OSD.Update();

	_dbg_assert_(graphicsContext != nullptr);
	_dbg_assert_(g_screenManager != nullptr);

	g_GameManager.Update();

	GamePacker::UpdateOnUIThread();

	if (GetUIState() != UISTATE_INGAME) {
		// Note: We do this from NativeFrame so that the graphics context is
		// guaranteed valid, to be safe - g_gameInfoCache messes around with textures.
		g_BackgroundAudio.Update();
	}

	g_iconCache.FrameUpdate();

	if (g_audioBackend) {
		g_audioBackend->FrameUpdate(g_Config.bAutoSwitchAudioDevice);
	}

	// Resize before drawing anything, so the first frame at a new size isn't drawn into the old backbuffer.
	const bool resizedThisFrame = resized.exchange(false);
	if (resizedThisFrame) {
		INFO_LOG(Log::G3D, "Resized flag set - recalculating bounds (%dx%d dp)", g_display.dp_xres, g_display.dp_yres);

		if (uiContext) {
			uiContext->SetBounds(Bounds(0, 0, g_display.dp_xres, g_display.dp_yres));
		}

		graphicsContext->Resize();
		g_screenManager->resized();

		// TODO: Move this to the GraphicsContext objects for each backend.
		// (Android used to be left out here, since every size change there was a full graphics restart,
		// and DeviceRestore covers it. Rotation and window resizing are in-place now.)
#if !PPSSPP_PLATFORM(WINDOWS)
		PSP_CoreParameter().pixelWidth = g_display.pixel_xres;
		PSP_CoreParameter().pixelHeight = g_display.pixel_yres;
		System_PostUIMessage(UIMessage::GPU_DISPLAY_RESIZED);
#endif
	}

	ProcessOutputRequests();

	// NOTE: We must begin the frame before update, so we can do texture size queries and stuff in Measure etc.
	Draw::DebugFlags debugFlags = Draw::DebugFlags::NONE;
	if ((DebugOverlay)g_Config.iDebugOverlay == DebugOverlay::GPU_PROFILE)
		debugFlags |= Draw::DebugFlags::PROFILE_TIMESTAMPS;
	if (g_Config.bGpuLogProfiler)
		debugFlags |= Draw::DebugFlags::PROFILE_SCOPES;
	g_draw->BeginFrame(debugFlags);

	g_screenManager->ProcessScreenSwitches();

	// Process queued events.
	std::vector<QueuedEvent> inputEvents;
	{
		std::lock_guard<std::mutex> eventGuard(g_inputEventQueueLock);
		inputEvents = std::move(g_inputEventQueue);
		g_inputEventQueue.clear();
	}

	for (auto &event : inputEvents) {
		bool filterTouch = false;
		bool filterKey = false;
		if (g_Config.bShowImDebugger && imguiInited_) {
			// Let ImGui handle input if it's active.
			if (ImGui::GetIO().WantCaptureMouse) {
				filterTouch = true;
			}
			if (ImGui::GetIO().WantCaptureKeyboard) {
				filterKey = true;
			}
		}

		switch (event.type) {
		case QueuedEventType::KEY:
			// Let through up events to avoid stuck keys.
			if (!filterKey || (event.key.flags & KeyInputFlags::UP)) {
				g_screenManager->ProcessInputEvent(event);
			}
			break;
		case QueuedEventType::TOUCH:
			if (!filterTouch) {
				g_screenManager->ProcessInputEvent(event);
			}
			break;
		default:
			g_screenManager->ProcessInputEvent(event);
			break;
		}

		if (g_Config.bShowImDebugger && imguiInited_) {
			switch (event.type) {
			case QueuedEventType::KEY:
				ImGui_ImplPlatform_KeyEvent(event.key);
				break;
			case QueuedEventType::TOUCH:
				ImGui_ImplPlatform_TouchEvent(event.touch);
				break;
			default:
				break;
			}
		}
	}

	g_screenManager->Update();  // This must happen *after* input event processing!

	SpeakFocusedView();

	// Do this after g_screenManager.update() so we can receive setting changes before rendering.
	{
		std::vector<PendingMessage> toProcess;
		std::vector<std::function<void()>> toRun;
		{
			std::lock_guard<std::mutex> lock(g_pendingMutex);
			toProcess = std::move(pendingMessages);
			toRun = std::move(g_pendingClosures);
			pendingMessages.clear();
			g_pendingClosures.clear();
		}

		for (auto &item : toRun) {
			item();
		}

		for (const auto &item : toProcess) {
			// Hack.
			if (item.message == UIMessage::WINDOW_RESTORED && graphicsContext) {
				graphicsContext->NotifyWindowRestored();
			}

			if (HandleGlobalMessage(item.message, item.value)) {
				// TODO: Add a to-string thingy.
				VERBOSE_LOG(Log::System, "Handled global message: %d / %s", (int)item.message, item.value.c_str());
			}

			if (item.message == UIMessage::LOST_FOCUS) {
				// This is a bit of a hack, but we need to do this here so that the graphics context is valid.
				TouchInput input{};
				input.x = -50000.0f;
				input.y = -50000.0f;
				input.flags = TouchInputFlags::RELEASE_ALL;
				input.timestamp = time_now_d();
				input.id = 0;
				std::lock_guard<std::mutex> eventGuard(g_inputEventQueueLock);
				QueuedEvent q{};
				q.type = QueuedEventType::TOUCH;
				q.touch = input;
				g_inputEventQueue.push_back(q);
			}

			g_screenManager->sendMessage(item.message, item.value.c_str());
		}
	}

	g_requestManager.ProcessRequests();

	// Guards the span where we actually touch CPU-thread-owned debugger state (breakpoints,
	// symbol map, registers, memory, etc.) against unsynchronized reads from other threads' paint
	// handlers - see g_frameMutex in Core.h.
	ScreenRenderFlags renderFlags = ScreenRenderFlags::NONE;
	{
		std::lock_guard<std::mutex> emuStateGuard(g_frameMutex);

		// Apply the UIContext bounds as a 2D transformation matrix.
		// NOTE: We compensate for the Y and Z conventions in the shaders, so we can use the same matrices in all backends.
		Matrix4x4 ortho = ComputeOrthoMatrix(g_display.dp_xres, g_display.dp_yres, g_draw->GetDeviceCaps().coordConvention);

		// Can be overridden by sceDisplay which may pass true for the second argument.
		g_frameTiming.ComputePresentMode(g_draw, false);

		ui_draw2d.PushDrawMatrix(ortho);

		g_screenManager->getUIContext()->SetTintSaturation(g_Config.fUITint, g_Config.fUISaturation);

		if (GetUIState() != UISTATE_INGAME) {
			// In case there are any cross thread requests outside the game.
			Core_ProcessCPUQueue();
		}

		// All actual rendering (and also emulation) happens in this render() call.
		renderFlags = g_screenManager->Render([]() {
			runImDebugger(g_draw);
		});
		renderImDebugger(g_draw);
		int cursorX, cursorY, cursorW, cursorH;
		if (IsVREnabled() && GetVRMouseCursorRect(&cursorX, &cursorY, &cursorW, &cursorH)) {
			UIContext *uiContext = g_screenManager->getUIContext();
			uiContext->Begin();
			uiContext->FillRect(UI::Drawable(0xFFFFFFFF), Bounds(cursorX * g_display.dpi_scale_x, cursorY * g_display.dpi_scale_y, cursorW * g_display.dpi_scale_x, cursorH * g_display.dpi_scale_y));
			uiContext->Flush();
		}
		// Last, since the readback ends the backbuffer pass. Nothing can draw after it.
		ScreenshotNotifyEndOfFrame(g_draw);
		if (g_screenManager->getUIContext()->Text()) {
			g_screenManager->getUIContext()->Text()->OncePerFrame();
		}
		ui_draw2d.PopDrawMatrix();
	}
	g_draw->EndFrame();

	// This, between EndFrame and Present, is where we should actually wait to do present time management.
	// There might not be a meaningful distinction here for all backends..
	g_frameTiming.PostSubmit();

	if (renderCounter < 10 && ++renderCounter == 10) {
		// We're rendering fine, clear out failure info.
		ClearFailedGPUBackends();
	}

	g_draw->Present(g_frameTiming.PresentMode());

	// Not done if we resized at the start of the frame, the swapchain is new.
	if (!resizedThisFrame) {
		graphicsContext->Poll();
	}

	SendMouseDeltaAxis();

	if (!(renderFlags & ScreenRenderFlags::HANDLED_THROTTLING)) {
		// TODO: We should ideally mix this with game audio.
		g_BackgroundAudio.Play();

		float refreshRate = System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE);
		static double lastTime = 0.0;
		if (lastTime > 0.0) {
			double now = time_now_d();
			// Simple throttling to not burn the GPU in the menu.
			// TODO: This should move into NativeFrame.
			double diffTime = now - lastTime;
			int sleepTimeUs = (int)(1000000 * ((1.0 / refreshRate) - diffTime));
			// printf("sleep: %0.3f ms (diff: %0.3f) %f\n", (double)sleepTimeUs / 1000, diffTime * 1000.0, refreshRate);

			// If presentation mode is FIFO, we don't need to sleep a lot, we'll be throttled by
			// presentation. But still, let's sleep a bit.
			// Actually, for some reason this increases latency a lot, to the degree that the UI
			// gets hard to use.. Commenting out for now.
			// if (g_frameTiming.PresentMode() == Draw::PresentMode::FIFO) {
			//    sleepTimeUs = std::min(2000, sleepTimeUs); // 2 ms
			// }

			if (sleepTimeUs > 0)
				sleep_us(sleepTimeUs, "fallback-throttle");
		}
		lastTime = time_now_d();
	}
}

bool HandleGlobalMessage(UIMessage message, const std::string &value) {
	if (message == UIMessage::RESTART_GRAPHICS) {
		return true;
	} else if (message == UIMessage::SAVESTATE_DISPLAY_SLOT) {
		auto sy = GetI18NCategory(I18NCat::SYSTEM);
		std::string msg = StringFromFormat("%s: %d", sy->T_cstr("Savestate Slot"), SaveState::GetCurrentSlot() + 1);
		// Show for the same duration as the preview.
		g_OSD.Show(OSDType::MESSAGE_INFO, msg, 2.0f, "savestate_slot");
		return true;
	}
	else if (message == UIMessage::GPU_DISPLAY_RESIZED) {
		if (gpu) {
			gpu->NotifyDisplayResized();
		}
		return true;
	}
	else if (message == UIMessage::GPU_RENDER_RESIZED) {
		if (gpu) {
			DisplayLayoutConfig &config = g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation());
			gpu->NotifyRenderResized(config);
		}
		return true;
	}
	else if (message == UIMessage::GPU_CONFIG_CHANGED) {
		if (gpu) {
			gpu->NotifyConfigChanged();
		}
		Reporting::UpdateConfig();
		return true;
	}
	else if (message == UIMessage::POWER_SAVING) {
		const bool powerSaving = value != "false";
		// Android can send this again without a change, so only warn when it turns on.
		if (powerSaving && !Core_GetPowerSaving() && g_Config.bShowPowerSavingWarning) {
			auto sy = GetI18NCategory(I18NCat::SYSTEM);
#if PPSSPP_PLATFORM(ANDROID)
			g_OSD.Show(OSDType::MESSAGE_WARNING, sy->T("WARNING: Android battery save mode is on"), 2.0f, "core_powerSaving");
#else
			g_OSD.Show(OSDType::MESSAGE_WARNING, sy->T("WARNING: Battery save mode is on"), 2.0f, "core_powerSaving");
#endif
		}
		Core_SetPowerSaving(powerSaving);
		return true;
	}
	else if (message == UIMessage::PERMISSION_GRANTED && value == "storage") {
		// Android reports the permission at every startup too (sendInitialGrants). If the config loaded, we had
		// access all along, and there's nothing to redo: reloading it and creating the directories again cost
		// half a second of every startup with a memory stick on a content URI.
		if (g_Config.LoadedFromFile()) {
			return true;
		}
		CreateSysDirectories();
		// We must have failed to load the config before, so load it now to avoid overwriting the old config
		// with a freshly generated one.
		INFO_LOG(Log::IO, "Reloading config after storage permission grant.");
		ReloadConfigInPlace();
		return true;
	} else if (message == UIMessage::APP_RESUMED || message == UIMessage::GOT_FOCUS) {
		// Assume that the user may have modified things.
		MemoryStick_NotifyWrite();
		return true;
	} else if (message == UIMessage::SAVE_FRAME_DUMP) {
		SaveFrameDump();
		return true;
	} else if (message == UIMessage::SOFT_KEYBOARD_HIDDEN) {
		if (imDebugger_) {
			imDebugger_->OnSoftKeyboardHidden();
		}
		return true;
	} else if (message == UIMessage::GAME_FILE_CHANGED) {
		if (g_gameInfoCache) {
			g_gameInfoCache->Forget(Path(value));
		}
		return true;
	} else {
		return false;
	}
}

bool NativeIsAtTopLevel() {
	// Called from the Android UI thread, while screens may be getting deleted on the render thread,
	// so this reads a flag cached by ScreenManager::Update() instead of the screen stack.
	if (!g_screenManager) {
		ERROR_LOG(Log::System, "No screen manager active");
		return false;
	}
	return g_screenManager->IsTopScreenTopLevel();
}

void NativeTouch(const TouchInput &touch) {
	if (!g_screenManager) {
		return;
	}

	// Brute force prevent NaNs from getting into the UI system.
	// Don't think this is actually necessary in practice.
	if (my_isnan(touch.x) || my_isnan(touch.y)) {
		return;
	}

	QueuedEvent ev{};
	ev.type = QueuedEventType::TOUCH;
	ev.touch = touch;
	std::lock_guard<std::mutex> guard(g_inputEventQueueLock);
	g_inputEventQueue.push_back(ev);
}

// up, down. Presses arrive on the input thread, timed releases on the UI thread.
static std::mutex g_wheelReleaseLock;
static double g_wheelReleaseTime[2]{};

static void ProcessWheelRelease(InputKeyCode keyCode, double now, bool keyPress) {
	int dir = keyCode - NKCODE_EXT_MOUSEWHEEL_UP;
	bool release = false;
	{
		std::lock_guard<std::mutex> guard(g_wheelReleaseLock);
		if (g_wheelReleaseTime[dir] != 0.0 && (keyPress || now >= g_wheelReleaseTime[dir])) {
			g_wheelReleaseTime[dir] = 0.0;
			release = true;
		}
		if (keyPress) {
			float releaseTime = (float)g_Config.iMouseWheelUpDelayMs * (1.0f / 1000.0f);
			g_wheelReleaseTime[dir] = now + releaseTime;
		}
	}

	if (release) {
		KeyInput key{};
		key.deviceId = DEVICE_ID_MOUSE;
		key.keyCode = keyCode;
		key.flags = KeyInputFlags::UP;
		NativeKey(key);
	}
}

KeyModifier g_modifiersPressed{};

KeyModifier NativeGetKeyModifiers() {
	return g_modifiersPressed;
}

bool NativeKey(const KeyInput &key) {
	double now = time_now_d();

	System_Notify(SystemNotification::ACTIVITY);

	// VR actions
	if (IsVREnabled() && !UpdateVRKeys(key)) {
		return false;
	}

#if PPSSPP_PLATFORM(UWP)
	// Ignore if key sent from OnKeyDown/OnKeyUp/XInput while text edit active
	// it's already handled by `OnCharacterReceived`
	if (key.deviceId == DEVICE_ID_KEYBOARD && IgnoreInput(key.keyCode) && !(key.flags & KeyInputFlags::CHAR)) {
		return false;
	}
#endif

	// INFO_LOG(Log::System, "Key code: %i flags: %i", key.keyCode, key.flags);
#if !defined(MOBILE_DEVICE)
	if (g_Config.bPauseExitsEmulator) {
		std::vector<int> pspKeys;
		pspKeys.clear();
		if (KeyMap::InputMappingToPspButton(InputMapping(key.deviceId, key.keyCode), &pspKeys)) {
			if (std::find(pspKeys.begin(), pspKeys.end(), VIRTKEY_PAUSE) != pspKeys.end()) {
				System_ExitApp();
				return true;
			}
		}
	}
#endif

	HLEPlugins::SetKey(key.keyCode, (key.flags & KeyInputFlags::DOWN) ? 1 : 0);

	// Handle releases of mousewheel keys.
	if ((key.flags & KeyInputFlags::DOWN) && key.deviceId == DEVICE_ID_MOUSE && (key.keyCode == NKCODE_EXT_MOUSEWHEEL_UP || key.keyCode == NKCODE_EXT_MOUSEWHEEL_DOWN)) {
		ProcessWheelRelease(key.keyCode, now, true);
	}

	if (!g_screenManager) {
		return false;
	}

	// Filtering, detailed rules needed for good imgui behavior without having to ask the screen about what to do.
	InputMode inputMode = g_screenManager->PassInputToMapper();

	bool imguiHasKeyboard = false;
	if (g_Config.bShowImDebugger && imguiInited_) {
		if (ImGui::GetIO().WantCaptureKeyboard) {
			inputMode &= ~InputMode::Keyboard;
			imguiHasKeyboard = true;
		}
		if (ImGui::GetIO().WantCaptureMouse) {
			inputMode &= ~InputMode::Mouse;
		}
	}

	bool passKeyThrough = false;
	// The debugger toggle also goes through while imgui has the keyboard, so it can always be closed again.
	if (((inputMode & InputMode::ImDebuggerToggle) || imguiHasKeyboard) && (key.flags & (KeyInputFlags::UP | KeyInputFlags::DOWN))) {
		InputMapping mapping(key.deviceId, key.keyCode);
		std::vector<int> pspButtons;
		bool mappingFound = KeyMap::InputMappingToPspButton(mapping, &pspButtons);
		if (mappingFound) {
			for (auto b : pspButtons) {
				if (b == VIRTKEY_TOGGLE_DEBUGGER || (b == VIRTKEY_PAUSE && (inputMode & InputMode::ImDebuggerToggle))) {
					passKeyThrough = true;
				}
			}
		}
	}

	// Outside the game, the mapper otherwise only gets key releases. Not while a key is being mapped.
	if (!(inputMode & InputMode::AllKeys) && !imguiHasKeyboard && (key.flags & (KeyInputFlags::UP | KeyInputFlags::DOWN)) && IsFullscreenToggleKey(key)) {
		passKeyThrough = true;
	}

	if (inputMode != InputMode::None) {
		if (key.deviceId == DEVICE_ID_MOUSE) {
			if (inputMode & InputMode::Mouse) {
				passKeyThrough = true;
			}
		} else if (key.deviceId == DEVICE_ID_KEYBOARD) {
			if (inputMode & InputMode::Keyboard) {
				passKeyThrough = true;
			}
		} else if (inputMode & InputMode::Other) {
			// yes this is different
			passKeyThrough = true;
		}
	} else {
		// Pass through only up events.
		if (key.flags & KeyInputFlags::UP) {
			passKeyThrough = true;
		}
	}

	if (passKeyThrough) {
		g_controlMapper.Key(key);
	}

	// Leave volume keys to the OS, unless they're mapped (to L/R for example). Then they also reach the menus,
	// and in game we consume them, repeats included, so the OS doesn't change the volume as well.
	// The key mapping dialog gets them all (to be able to map them), and consumes them too.
	bool volumeKey = false;
	bool consumeVolumeKey = false;
	switch (key.keyCode) {
	case NKCODE_VOLUME_DOWN:
	case NKCODE_VOLUME_UP:
	case NKCODE_VOLUME_MUTE:
		if (!(inputMode & InputMode::AllKeys) && !KeyMap::InputMappingToPspButton(InputMapping(key.deviceId, key.keyCode), nullptr)) {
			return false;
		}
		volumeKey = true;
		consumeVolumeKey = inputMode & (InputMode::Other | InputMode::AllKeys);
		break;
	default:
		break;
	}

	// Track modifier keys.
	if (key.flags & KeyInputFlags::DOWN) {
		switch (key.keyCode) {
		case NKCODE_CTRL_LEFT: g_modifiersPressed |= KeyModifier::LCTRL; break;
		case NKCODE_CTRL_RIGHT: g_modifiersPressed |= KeyModifier::RCTRL; break;
		case NKCODE_SHIFT_LEFT: g_modifiersPressed |= KeyModifier::LSHIFT; break;
		case NKCODE_SHIFT_RIGHT: g_modifiersPressed |= KeyModifier::RSHIFT; break;
		case NKCODE_ALT_LEFT: g_modifiersPressed |= KeyModifier::LALT; break;
		case NKCODE_ALT_RIGHT: g_modifiersPressed |= KeyModifier::RALT; break;
		case NKCODE_META_LEFT: g_modifiersPressed |= KeyModifier::LMETA; break;
		case NKCODE_META_RIGHT: g_modifiersPressed |= KeyModifier::RMETA; break;
		default:
			break;
		}
	}
	if (key.flags & KeyInputFlags::UP) {
		switch (key.keyCode) {
		case NKCODE_CTRL_LEFT: g_modifiersPressed &= ~KeyModifier::LCTRL; break;
		case NKCODE_CTRL_RIGHT: g_modifiersPressed &= ~KeyModifier::RCTRL; break;
		case NKCODE_SHIFT_LEFT: g_modifiersPressed &= ~KeyModifier::LSHIFT; break;
		case NKCODE_SHIFT_RIGHT: g_modifiersPressed &= ~KeyModifier::RSHIFT; break;
		case NKCODE_ALT_LEFT: g_modifiersPressed &= ~KeyModifier::LALT; break;
		case NKCODE_ALT_RIGHT: g_modifiersPressed &= ~KeyModifier::RALT; break;
		case NKCODE_META_LEFT: g_modifiersPressed &= ~KeyModifier::LMETA; break;
		case NKCODE_META_RIGHT: g_modifiersPressed &= ~KeyModifier::RMETA; break;
		default:
			break;
		}
	}

	KeyInputFlags modifierFlags{};

	if (g_modifiersPressed & (KeyModifier::LCTRL | KeyModifier::RCTRL)) {
		modifierFlags |= KeyInputFlags::ModCtrl;
	}
	if (g_modifiersPressed & (KeyModifier::LSHIFT | KeyModifier::RSHIFT)) {
		modifierFlags |= KeyInputFlags::ModShift;
	}
	if (g_modifiersPressed & (KeyModifier::LALT | KeyModifier::RALT)) {
		modifierFlags |= KeyInputFlags::ModAlt;
	}
	if (g_modifiersPressed & (KeyModifier::LMETA | KeyModifier::RMETA)) {
		modifierFlags |= KeyInputFlags::ModMeta;
	}

	// Everything below here gets the key with the modifiers attached, since that's what the
	// keyboard shortcuts in the screens are matched against.
	const KeyInput modKey{ key.deviceId, key.keyCode, key.flags | modifierFlags };

	bool retval = false;

	UI::KeyEventResult kev = UI::KeyEventToFocusMoves(modKey);
	if (!(key.flags & KeyInputFlags::IS_REPEAT)) {
		// If a repeat, we follow what KeyEventToFocusMoves set it to.
		// Otherwise we signal that we used the key, always.
		kev = UI::KeyEventResult::ACCEPT;
	}

	switch (kev) {
	case UI::KeyEventResult::ACCEPT:
		retval = true;
		break;
	case UI::KeyEventResult::PASS_THROUGH:
		retval = false;
		break;
	case UI::KeyEventResult::IGNORE_KEY:
		return consumeVolumeKey;
	}

	// Queue up the key event for synchronous processing in the UI.
	QueuedEvent ev{};
	ev.type = QueuedEventType::KEY;
	ev.key = modKey;
	{
		std::lock_guard<std::mutex> guard(g_inputEventQueueLock);
		g_inputEventQueue.push_back(ev);
	}

	// The Mode key can have weird consequences on some devices, see #17245.
	if (key.keyCode == NKCODE_BUTTON_MODE) {
		// Tell the caller that we handled the key.
		retval = true;
	}
	if (volumeKey) {
		retval = consumeVolumeKey;
	}

	return retval;
}

void NativeAxis(const AxisInput *axes, size_t count) {
	// VR actions
	if (IsVREnabled() && !UpdateVRAxis(axes, count)) {
		return;
	}

	System_Notify(SystemNotification::ACTIVITY);

	if (!g_screenManager) {
		// Too early.
		return;
	}

	if (g_screenManager->PassInputToMapper() & (InputMode::Other | InputMode::ImDebuggerToggle)) {
		g_controlMapper.Axis(axes, count);
	}

	QueuedEvent ev{};
	ev.type = QueuedEventType::AXIS;
	{
		std::lock_guard<std::mutex> guard(g_inputEventQueueLock);
		for (size_t i = 0; i < count; i++) {
			ev.axis = axes[i];
			g_inputEventQueue.push_back(ev);
		}
	}

	for (size_t i = 0; i < count; i++) {
		const AxisInput &axis = axes[i];
		// axisId comes straight from the device, and can exceed the axes we know about.
		if ((size_t)axis.axisId < JOYSTICK_AXIS_MAX) {
			HLEPlugins::PluginDataAxis[axis.axisId] = axis.value;
		}
	}
}

// Called from NativeFrame and from NativeMouseDelta.
static void SendMouseDeltaAxis() {
	float mx, my;
	MouseEventProcessor::MouseDeltaToAxes(time_now_d(), &mx, &my);

	AxisInput axis[2];
	axis[0].axisId = JOYSTICK_AXIS_MOUSE_REL_X;
	axis[0].deviceId = DEVICE_ID_MOUSE;
	axis[0].value = mx;
	axis[1].axisId = JOYSTICK_AXIS_MOUSE_REL_Y;
	axis[1].deviceId = DEVICE_ID_MOUSE;
	axis[1].value = my;

	HLEPlugins::PluginDataAxis[JOYSTICK_AXIS_MOUSE_REL_X] = mx;
	HLEPlugins::PluginDataAxis[JOYSTICK_AXIS_MOUSE_REL_Y] = my;

	//NOTICE_LOG(Log::System, "delta: %0.2f %0.2f    mx/my: %0.2f %0.2f   dpi: %f  sens: %f ",
	//	g_mouseDeltaX, g_mouseDeltaY, mx, my, g_display.dpi_scale_x, g_Config.fMouseSensitivity);

	if (GetUIState() == UISTATE_INGAME || g_IsMappingMouseInput) {
		NativeAxis(axis, 2);
	}
}

void NativeMouseDelta(float dx, float dy) {
	if (!g_Config.bMouseControl)
		return;

	// Remap, shared code. Then send it as a regular axis event.
	MouseEventProcessor::ProcessDelta(time_now_d(), dx, dy);

	SendMouseDeltaAxis();
}

static void ProcessTiltVector(float tiltX, float tiltY, float tiltZ) {
	// create the base coordinate tilt system from the calibration data.
	float tiltBaseAngleY = g_Config.fTiltBaseAngleY;

	// Figure out the sensitivity of the tilt. (sensitivity is originally 0 - 100)
	// We divide by 50, so that the rest of the 50 units can be used to overshoot the
	// target. If you want precise control, you'd keep the sensitivity ~50.
	// For games that don't need much control but need fast reactions,
	// then a value of 70-80 is the way to go.
	float xSensitivity = g_Config.iTiltSensitivityX / 50.0;
	float ySensitivity = g_Config.iTiltSensitivityY / 50.0;

	// x and y are flipped if we are in landscape orientation. The events are
	// sent with respect to the portrait coordinate system, while we
	// take all events in landscape.
	// see [http://developer.android.com/guide/topics/sensors/sensors_overview.html] for details
	bool landscape = g_display.dp_yres < g_display.dp_xres;
	// now transform out current tilt to the calibrated coordinate system
	TiltEventProcessor::ProcessTilt(landscape, tiltBaseAngleY, tiltX, tiltY, tiltZ,
		g_Config.bInvertTiltX, g_Config.bInvertTiltY,
		xSensitivity, ySensitivity);
}

// TODO: Should include a device ID here, since accelerometers can be on pads for example (DualSense).
void NativeAccelerometer(float tiltX, float tiltY, float tiltZ) {
	if (g_Config.iTiltInputType == TILT_NULL) {
		// if tilt events are disabled, don't do anything special.
		return;
	}

	TiltEventProcessor::ProcessAccelerometerForFusion(tiltX, tiltY, tiltZ);
	// When there's a gyro, its events drive tilt instead.
	if (!g_Config.bTiltUseGyro || !TiltEventProcessor::GyroActive()) {
		ProcessTiltVector(tiltX, tiltY, tiltZ);
	}

	HLEPlugins::PluginDataAxis[JOYSTICK_AXIS_ACCELEROMETER_X] = tiltX;
	HLEPlugins::PluginDataAxis[JOYSTICK_AXIS_ACCELEROMETER_Y] = tiltY;
	HLEPlugins::PluginDataAxis[JOYSTICK_AXIS_ACCELEROMETER_Z] = tiltZ;
}

void NativeGyroscope(float x, float y, float z, double timestamp) {
	if (g_Config.iTiltInputType == TILT_NULL) {
		return;
	}

	Lin::Vec3 gravity;
	if (TiltEventProcessor::ProcessGyro(x, y, z, timestamp, &gravity) && g_Config.bTiltUseGyro) {
		ProcessTiltVector(gravity.x, gravity.y, gravity.z);
	}
}

void System_PostUIMessage(UIMessage message, std::string_view param) {
	std::lock_guard<std::mutex> lock(g_pendingMutex);
	PendingMessage pendingMessage;
	pendingMessage.message = message;
	pendingMessage.value = param;
	pendingMessages.push_back(pendingMessage);
}

void System_RunOnMainThread(std::function<void()> func) {
	std::lock_guard<std::mutex> lock(g_pendingMutex);
	g_pendingClosures.push_back(std::move(func));
}

void NativeResized() {
	// NativeResized can come from any thread so we just set a flag, then process it later.
	VERBOSE_LOG(Log::G3D, "NativeResized - setting flag");
	resized = true;
}

void NativeShutdown() {
	INFO_LOG(Log::System, "NativeShutdown begin");
	ClearAchievementsHostOverride();
	g_nativeMainThreadReady = false;

	g_controlMapper.RemoveListener(&g_globalListener);

	Achievements::Shutdown(false);  // CancelAll below drops the pending requests.

	// A half-written image would be left behind otherwise.
	GamePacker::Shutdown();

	// Saving before the load is done would drop what it hasn't read yet.
	if (g_iconCacheLoad) {
		g_iconCacheLoad->BlockUntilReady();
		delete g_iconCacheLoad;
		g_iconCacheLoad = nullptr;
	}

	if (g_Config.bAchievementsEnable) {
		FILE *iconCacheFile = File::OpenCFile(GetSysDirectory(DIRECTORY_CACHE) / "icon.cache", "wb");
		if (iconCacheFile) {
			g_iconCache.SaveToFile(iconCacheFile);
			fclose(iconCacheFile);
		}
	}

	if (g_screenManager) {
		g_screenManager->shutdown();
		delete g_screenManager;
		g_screenManager = nullptr;
	}

	if (imguiInited_) {
		ImGui_ImplPlatform_SaveIni(true);
		// The device objects went with NativeShutdownGraphics.
		ImGui_ImplThin3d_Shutdown();
		// Destroy the debugger here, while the things it refers to are still alive. If left to
		// static destruction, ~ImDisasmView runs after Core's globals are gone and its
		// g_disassemblyManager.clear() walks a destroyed map (and locks a destroyed mutex).
		imDebugger_.reset();
		ImGui::DestroyContext(ctx_);
		ctx_ = nullptr;
		imguiInited_ = false;
	}

	System_Notify(SystemNotification::BEFORE_CONFIG_SAVE_ON_EXIT);

	g_Config.Save("NativeShutdown");

	g_i18nrepo.LogMissingKeys();

	// Each of these waits for a thread. Log them, so a hang on exit shows which one it was.
	INFO_LOG(Log::System, "Shutting down the web server");
	ShutdownWebServer();

	INFO_LOG(Log::System, "Shutting down UPnP");
	__UPnPShutdown();

	// A request finishing while globals are destroyed at exit touches g_OSD, which may be gone by then.
	INFO_LOG(Log::System, "Cancelling downloads");
	g_DownloadManager.CancelAll();

	net::Shutdown();

	g_Discord.Shutdown();

	ShaderTranslationShutdown();

	INFO_LOG(Log::System, "Stopping the thread pool");
	// Avoid shutting this down when restarting core.
	g_logManager.Shutdown();
	g_threadManager.Teardown();

#if !PPSSPP_PLATFORM(IOS)
	System_ExitApp();
#endif

	// Previously we did exit() here on Android but that makes it hard to do things like restart on backend change.
	// I think we handle most globals correctly or correct-enough now.
	INFO_LOG(Log::System, "NativeShutdown end");
}

// In the future, we might make this more sophisticated, such as storing in the app private directory on Android.
// Right now we just store secrets in separate files next to ppsspp.ini. The important thing is keeping them out of it
// since we often ask people to post or send the ini for debugging.
static Path GetSecretPath(std::string_view nameOfSecret) {
	return GetSysDirectory(DIRECTORY_SYSTEM) / ("ppsspp_" + std::string(nameOfSecret) + ".dat");
}

// name should be simple alphanumerics to avoid problems on Windows.
bool NativeSaveSecret(std::string_view nameOfSecret, std::string_view data) {
	Path path = GetSecretPath(nameOfSecret);
	if (data.empty() && File::Exists(path)) {
		return File::Delete(path);
	} else if (!File::WriteDataToFile(false, data.data(), data.size(), path)) {
		WARN_LOG(Log::System, "Failed to write secret '%.*s' to path '%s'", (int)nameOfSecret.size(), nameOfSecret.data(), path.c_str());
		return false;
	}
	return true;
}

// On failure, returns an empty string. Good enough since any real secret is non-empty.
std::string NativeLoadSecret(std::string_view nameOfSecret) {
	Path path = GetSecretPath(nameOfSecret);
	std::string data;
	if (!File::ReadBinaryFileToString(path, &data)) {
		data.clear();  // just to be sure.
	}
	return data;
}

void Native_NotifyWindowHidden(bool hidden) {
	g_windowHidden = hidden;
	// TODO: Wait until we can react?
}

bool Native_IsWindowHidden() {
	return g_windowHidden;
}

static bool IsWindowSmall(int pixelWidth, int pixelHeight) {
	if (!g_Config.bShrinkIfWindowSmall) {
		return false;
	}

	// Can't take this from config as it will not be set if windows is maximized.
	int w = (int)(pixelWidth * g_display.dpi_scale_real_x);
	int h = (int)(pixelHeight * g_display.dpi_scale_real_y);
	DisplayLayoutConfig &config = g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation());
	return config.InternalRotationIsPortrait() ? (h < 480 + 80) : (w < 480 + 80);
}

int Native_AddOutput(OutputRole role, const Draw::SwapchainDesc &desc) {
	OutputRequest request{};
	request.type = OutputRequest::Type::ADD;
	request.id = g_nextOutputId++;
	request.role = role;
	request.desc = desc;
	std::lock_guard<std::mutex> guard(g_outputRequestLock);
	g_outputRequests.push_back(request);
	g_outputRequestsQueued++;
	return request.id;
}

void Native_ResizeOutput(int id, int width, int height) {
	OutputRequest request{};
	request.type = OutputRequest::Type::RESIZE;
	request.id = id;
	request.width = width;
	request.height = height;
	std::lock_guard<std::mutex> guard(g_outputRequestLock);
	g_outputRequests.push_back(request);
	g_outputRequestsQueued++;
}

void Native_RemoveOutput(int id) {
	OutputRequest request{};
	request.type = OutputRequest::Type::REMOVE;
	request.id = id;
	std::lock_guard<std::mutex> guard(g_outputRequestLock);
	// If the output hasn't been added yet (the graphics were down since), drop its requests instead. The caller
	// releases the window once this returns, so a queued ADD would create a swapchain on a released window.
	const bool addPending = std::any_of(g_outputRequests.begin(), g_outputRequests.end(), [id](const OutputRequest &r) {
		return r.id == id && r.type == OutputRequest::Type::ADD;
	});
	if (addPending) {
		g_outputRequests.erase(std::remove_if(g_outputRequests.begin(), g_outputRequests.end(), [id](const OutputRequest &r) {
			return r.id == id;
		}), g_outputRequests.end());
		return;
	}
	g_outputRequests.push_back(request);
	g_outputRequestsQueued++;
}

bool Native_RemoveOutputAndWait(int id) {
	Native_RemoveOutput(id);
	std::unique_lock<std::mutex> lock(g_outputRequestLock);
	_dbg_assert_msg_(std::this_thread::get_id() != g_outputRequestThread, "Waiting for output requests on the thread that handles them");
	const uint64_t queued = g_outputRequestsQueued;
	// Without a device, the outputs have no swapchains to let go of.
	const bool done = g_outputRequestsDoneCond.wait_for(lock, std::chrono::seconds(3), [=] {
		return !g_outputsLive || g_outputRequestsDone >= queued;
	});
	if (!done) {
		ERROR_LOG(Log::G3D, "Timed out waiting for output %d to be removed", id);
	}
	return done;
}

bool Native_UpdateScreenScale(int pixel_width, int pixel_height, float customScale) {
	INFO_LOG(Log::System, "Native_UpdateScreenScale: %dx%d, customScale=%f", pixel_width, pixel_height, customScale);

	_dbg_assert_(customScale > 0.1f);
	float g_logical_dpi = System_GetPropertyFloat(SYSPROP_DISPLAY_LOGICAL_DPI);
	float dpi = System_GetPropertyFloat(SYSPROP_DISPLAY_DPI);

	if (dpi < 0.0f) {
		dpi = 96.0f;
	}
	if (g_logical_dpi < 0.0f) {
		g_logical_dpi = 96.0f;
	}

	bool smallWindow = IsWindowSmall(pixel_width, pixel_height);
	if (smallWindow) {
		customScale *= 0.5f;
	} else {
		customScale = UIScaleFactorToMultiplier(g_Config.iUIScaleFactor);
	}

	if (g_display.Recalculate(pixel_width, pixel_height, g_logical_dpi / dpi, g_logical_dpi / dpi, customScale)) {
		NativeResized();
		return true;
	} else {
		return false;
	}
}
