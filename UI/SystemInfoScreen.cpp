#include <algorithm>

#include "ppsspp_config.h"

#include "Common/StringUtils.h"
#include "Common/GPU/OpenGL/GLFeatures.h"
#include "Common/System/Display.h"
#include "Common/System/NativeApp.h"
#include "Common/System/System.h"
#include "Common/System/OSD.h"
#include "Common/CPUDetect.h"
#include "Common/MemoryUtil.h"
#include "Common/File/AndroidStorage.h"
#include "Common/Audio/AudioBackend.h"
#include "Common/Data/Text/I18n.h"
#include "Common/Data/Text/StringWriter.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/Render/Text/draw_text.h"
#include "Common/System/Request.h"
#include "Common/UI/Context.h"
#include "Common/UI/Notice.h"
#include "Common/UI/ScreenManager.h"
#include "Core/System.h"
#include "Core/Config.h"
#include "GPU/GPUState.h"  // ugh
#include "UI/SystemInfoScreen.h"
#include "UI/IconCache.h"
#include "UI/BaseScreens.h"
#include "UI/MiscViews.h"
#include "UI/OnScreenDisplay.h"
#include "android/jni/app-android.h"

#if PPSSPP_PLATFORM(ANDROID)
#include "android/jni/AndroidAudio.h"

extern AndroidAudioState *g_audioState;
#endif

void SystemInfoScreen::update() {
	UITabbedBaseDialogScreen::update();
	g_OSD.NudgeIngameNotifications();
}

// TODO: How can we de-duplicate this and SystemInfoScreen::CreateTabs?
static void CopySummaryToClipboard(Draw::DrawContext *draw) {
	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto si = GetI18NCategory(I18NCat::SYSINFO);

	char *summary = new char[100000];
	StringWriter w(summary, 100000);

	std::string_view build = "Release";
#ifdef _DEBUG
	build = "Debug";
#endif
	w.W(PPSSPP_GIT_VERSION).C(" ").W(build).endl();
	w.C("CPU: ").W(cpu_info.cpu_string).endl();
	w.C("ABI: ").W(GetCompilerABI()).endl();
	w.C("OS: ").W(System_GetProperty(SYSPROP_NAME)).C(" ").W(System_GetProperty(SYSPROP_SYSTEMBUILD)).endl();
	w.C("Page Size: ").W(ApplySafeSubstitutions(si->T("%1 bytes"), GetMemoryProtectPageSize())).endl();
	w.C("RW/RX exclusive: ").W(PlatformIsWXExclusive() ? "Yes" : "No").endl();

	std::string board = System_GetProperty(SYSPROP_BOARDNAME);
	if (!board.empty())
		w.C("Board: ").W(board).endl();
	w.C("3D API: ").W(draw->GetInfoString(Draw::InfoField::APINAME)).endl();
	w.C("API version: ").W(draw->GetInfoString(Draw::InfoField::APIVERSION)).endl();
	w.C("Device API version: ").W(draw->GetInfoString(Draw::InfoField::DEVICE_API_VERSION)).endl();
	w.C("Vendor: ").W(draw->GetInfoString(Draw::InfoField::VENDOR)).endl();
	w.C("VendorString: ").W(draw->GetInfoString(Draw::InfoField::VENDORSTRING)).endl();
	w.C("Driver: ").W(draw->GetInfoString(Draw::InfoField::DRIVER)).endl();
	w.C("Depth buffer format: ").W(DataFormatToString(draw->GetDeviceCaps().preferredDepthBufferFormat)).endl();
	w.C("Refresh rate: ").W(ApplySafeSubstitutions(si->T("%1 Hz"), StringFromFormat("%0.2f", System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE)))).endl();
	for (const std::string &display : System_GetPropertyStringVec(SYSPROP_DISPLAY_LIST)) {
		w.C("Display ").W(display).endl();
	}

	System_CopyStringToClipboard(summary);
	delete[] summary;

	g_OSD.Show(OSDType::MESSAGE_INFO, ApplySafeSubstitutions(di->T("Copied to clipboard: %1"), si->T("System Information")), 0.0f, "copyToClip");
}

void SystemInfoScreen::CreateTabs() {
	using namespace Draw;
	using namespace UI;

	auto si = GetI18NCategory(I18NCat::SYSINFO);
	auto ms = GetI18NCategory(I18NCat::MAINSETTINGS);

	AddTab("Device Info", si->T("Device Info"), [this](UI::LinearLayout *parent) {
		CreateDeviceInfoTab(parent);
	});
	AddTab("Audio", ms->T("Audio"), [this](UI::LinearLayout *parent) {
		CreateAudioInfoTab(parent);
	});
	AddTab("Storage", si->T("Storage"), [this](UI::LinearLayout *parent) {
		CreateStorageTab(parent);
	});
	AddTab("DevSystemInfoBuildConfig", si->T("Build Config"), [this](UI::LinearLayout *parent) {
		CreateBuildConfigTab(parent);
	});
	AddTab("DevSystemInfoCPUExt", si->T("CPU Extensions"), [this](UI::LinearLayout *parent) {
		CreateCPUExtensionsTab(parent);
	});
	if (GetGPUBackend() == GPUBackend::OPENGL) {
		AddTab("DevSystemInfoOGLExt", si->T("OGL Extensions"), [this](UI::LinearLayout *parent) {
			CreateOpenGLExtsTab(parent);
		});
	} else if (GetGPUBackend() == GPUBackend::VULKAN) {
		AddTab("DevSystemInfoVulkanExt", si->T("Vulkan Extensions"), [this](UI::LinearLayout *parent) {
			CreateVulkanExtsTab(parent);
		});
	}
	AddTab("DevSystemInfoDriverBugs", si->T("Driver bugs"), [this](UI::LinearLayout *parent) {
		CreateDriverBugsTab(parent);
	});
}

void SystemInfoScreen::CreateDeviceInfoTab(UI::LinearLayout *deviceSpecs) {
	using namespace Draw;
	using namespace UI;

	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto si = GetI18NCategory(I18NCat::SYSINFO);
	auto gr = GetI18NCategory(I18NCat::GRAPHICS);

	// bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;
	// deviceSpecs->Add(new TopBar(*screenManager()->getUIContext(), portrait ? TopBarFlags::Portrait : TopBarFlags::Default, si->T("Device Info")));

	ChoiceGroupList *groups = deviceSpecs->Add(new ChoiceGroupList());

	Choice *copy = groups->Add(new ChoiceGroup())->Add(new Choice(si->T("Copy summary to clipboard"), ImageID("I_FILE_COPY")));
	copy->OnClick.Add([this](UI::EventParams &e) { CopySummaryToClipboard(screenManager()->getDrawContext()); });

	ChoiceGroup *systemInfo = groups->Add(new ChoiceGroup(si->T("System Information")));

	Draw::DrawContext *draw = screenManager()->getDrawContext();

	systemInfo->Add(new InfoItem(si->T("System Name"), System_GetProperty(SYSPROP_NAME)));
#if PPSSPP_PLATFORM(ANDROID)
	systemInfo->Add(new InfoItem(si->T("System Version"), StringFromInt(System_GetPropertyInt(SYSPROP_SYSTEMVERSION))));
#elif PPSSPP_PLATFORM(WINDOWS)
	std::string sysVersion = System_GetProperty(SYSPROP_SYSTEMBUILD);
	if (!sysVersion.empty()) {
		systemInfo->Add(new InfoItem(si->T("OS Build"), sysVersion));
	}
#endif
	systemInfo->Add(new InfoItem(si->T("Lang/Region"), System_GetProperty(SYSPROP_LANGREGION)));
	std::string board = System_GetProperty(SYSPROP_BOARDNAME);
	if (!board.empty())
		systemInfo->Add(new InfoItem(si->T("Board"), board));
	systemInfo->Add(new InfoItem(si->T("ABI"), GetCompilerABI()));
	if (System_GetPropertyBool(SYSPROP_DEBUGGER_PRESENT)) {
		systemInfo->Add(new InfoItem(si->T("Debugger Present"), di->T("Yes")));
	}

	ChoiceGroup *cpuInfo = groups->Add(new ChoiceGroup(si->T("CPU Information")));

	// Don't bother showing the CPU name if we don't have one.
	if (!equals(cpu_info.brand_string, "Unknown")) {
		cpuInfo->Add(new InfoItem(si->T("CPU Name"), cpu_info.brand_string));
	}

	int totalThreads = cpu_info.num_cores * cpu_info.logical_cpu_count;
	std::string cores = ApplySafeSubstitutions(si->T("%1 (%2 per core, %3 cores)"), totalThreads, cpu_info.logical_cpu_count, cpu_info.num_cores);
	cpuInfo->Add(new InfoItem(si->T("Threads"), cores));
#if PPSSPP_PLATFORM(IOS)
	cpuInfo->Add(new InfoItem(si->T("JIT available"), System_GetPropertyBool(SYSPROP_CAN_JIT) ? di->T("Yes") : di->T("No")));
#endif

	ChoiceGroup *gpuInfo = groups->Add(new ChoiceGroup(si->T("GPU Information")));

	const std::string apiNameKey = draw->GetInfoString(InfoField::APINAME);
	std::string_view apiName = gr->T(apiNameKey);
	gpuInfo->Add(new InfoItem(si->T("3D API"), apiName));

	// TODO: Not really vendor, on most APIs it's a device name (GL calls it vendor though).
	std::string vendorString;
	if (draw->GetDeviceCaps().deviceID != 0) {
		vendorString = StringFromFormat("%s (%08x)", draw->GetInfoString(InfoField::VENDORSTRING).c_str(), draw->GetDeviceCaps().deviceID);
	} else {
		vendorString = draw->GetInfoString(InfoField::VENDORSTRING);
	}
	gpuInfo->Add(new InfoItem(si->T("Vendor"), vendorString));
	std::string vendor = draw->GetInfoString(InfoField::VENDOR);
	if (vendor.size())
		gpuInfo->Add(new InfoItem(si->T("Vendor (detected)"), vendor));
	gpuInfo->Add(new InfoItem(si->T("Driver Version"), draw->GetInfoString(InfoField::DRIVER)));
#ifdef _WIN32
	if (GetGPUBackend() != GPUBackend::VULKAN) {
		gpuInfo->Add(new InfoItem(si->T("Driver Version"), System_GetProperty(SYSPROP_GPUDRIVER_VERSION)));
	}
#endif
	if (GetGPUBackend() == GPUBackend::OPENGL) {
		gpuInfo->Add(new InfoItem(si->T("Core Context"), gl_extensions.IsCoreContext ? di->T("Active") : di->T("Inactive")));
		const int highp_int_min = gl_extensions.range[1][5][0];
		const int highp_int_max = gl_extensions.range[1][5][1];
		const int highp_float_min = gl_extensions.range[1][2][0];
		const int highp_float_max = gl_extensions.range[1][2][1];
		const int highp_int_precision = gl_extensions.precision[1][5];
		const int highp_float_precision = gl_extensions.precision[1][2];
		if (highp_int_max != 0) {
			char temp[128];
			snprintf(temp, sizeof(temp), "%d-%d", highp_int_min, highp_int_max);
			gpuInfo->Add(new InfoItem(si->T("High precision int range"), temp));
		}
		if (highp_float_max != 0) {
			char temp[128];
			// if highp_float_precision is 23, full floats are available which is good.
			snprintf(temp, sizeof(temp), "%d-%d (%d bits)", highp_float_min, highp_float_max, highp_float_precision);
			gpuInfo->Add(new InfoItem(si->T("High precision float range"), temp));
		}
	}
	gpuInfo->Add(new InfoItem(si->T("Depth buffer format"), DataFormatToString(draw->GetDeviceCaps().preferredDepthBufferFormat)));
	gpuInfo->Add(new InfoItem(si->T("Clip/cull distances (depth clamp)"), StringFromFormat("%d/%d (%s)", draw->GetDeviceCaps().maxClipDistances, draw->GetDeviceCaps().maxCullDistances, draw->GetDeviceCaps().depthClampSupported ? "true" : "false")));

	std::string texCompressionFormats;
	// Simple non-detailed summary of supported tex compression formats.
	if (draw->GetDataFormatSupport(Draw::DataFormat::ETC2_R8G8B8_UNORM_BLOCK)) texCompressionFormats += "ETC2 ";
	if (draw->GetDataFormatSupport(Draw::DataFormat::ASTC_4x4_UNORM_BLOCK)) texCompressionFormats += "ASTC ";
	if (draw->GetDataFormatSupport(Draw::DataFormat::BC1_RGBA_UNORM_BLOCK)) texCompressionFormats += "BC1-3 ";
	if (draw->GetDataFormatSupport(Draw::DataFormat::BC4_UNORM_BLOCK)) texCompressionFormats += "BC4-5 ";
	if (draw->GetDataFormatSupport(Draw::DataFormat::BC7_UNORM_BLOCK)) texCompressionFormats += "BC7 ";
	gpuInfo->Add(new InfoItem(si->T("Compressed texture formats"), texCompressionFormats));

	ChoiceGroup *osInformation = groups->Add(new ChoiceGroup(si->T("OS Information")));
	osInformation->Add(new InfoItem(si->T("Memory Page Size"), ApplySafeSubstitutions(si->T("%1 bytes"), GetMemoryProtectPageSize())));
	osInformation->Add(new InfoItem(si->T("RW/RX exclusive"), PlatformIsWXExclusive() ? di->T("Active") : di->T("Inactive")));
#if PPSSPP_PLATFORM(ANDROID)
	osInformation->Add(new InfoItem(si->T("Sustained perf mode"), System_GetPropertyBool(SYSPROP_SUPPORTS_SUSTAINED_PERF_MODE) ? di->T("Supported") : di->T("Unsupported")));
#endif

	std::string_view build = si->T("Release");
#ifdef _DEBUG
	build = si->T("Debug");
#endif
	osInformation->Add(new InfoItem(si->T("PPSSPP build"), build));
	osInformation->Add(new InfoItem(si->T("HTTPS supported"), System_GetPropertyBool(SYSPROP_SUPPORTS_HTTPS) ? di->T("Yes") : di->T("No")));
	const bool hasFileDialogs = System_GetPropertyBool(SYSPROP_HAS_FILE_BROWSER);
	osInformation->Add(new InfoItem(si->T("File dialogs"), hasFileDialogs ? di->T("Yes") : di->T("No")));
#if PPSSPP_PLATFORM(LINUX) && !PPSSPP_PLATFORM(ANDROID) && defined(SDL)
	// portable-file-dialogs runs an external program. Without one, the buttons that need it are hidden.
	if (!hasFileDialogs) {
		osInformation->Add(new SettingHint(si->T("FileDialogsNeedZenity", "Install zenity or kdialog to enable file dialogs, like Load... on the main screen"), nullptr));
	}
#endif

	ChoiceGroup *displayInfo = groups->Add(new ChoiceGroup(si->T("Display Information")));
#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(UWP)
	displayInfo->Add(new InfoItem(si->T("Native resolution"), StringFromFormat("%dx%d",
		System_GetPropertyInt(SYSPROP_DISPLAY_XRES),
		System_GetPropertyInt(SYSPROP_DISPLAY_YRES))));
#endif

	char uiResStr[64];
	const int sysDPI = System_GetPropertyInt(SYSPROP_DISPLAY_DPI);
	if (sysDPI > 0) {
		snprintf(uiResStr, sizeof(uiResStr), "%dx%d (%s: %d)",
			g_display.dp_xres,
			g_display.dp_yres,
			si->T_cstr("DPI"),
			sysDPI);
	} else {
		snprintf(uiResStr, sizeof(uiResStr), "%dx%d",
			g_display.dp_xres,
			g_display.dp_yres);
	}
	displayInfo->Add(new InfoItem(si->T("UI resolution"), uiResStr));
	displayInfo->Add(new InfoItem(si->T("Pixel resolution"), StringFromFormat("%dx%d",
		g_display.pixel_xres,
		g_display.pixel_yres)));

	const float insets[4] = {
		System_GetPropertyFloat(SYSPROP_DISPLAY_SAFE_INSET_LEFT),
		System_GetPropertyFloat(SYSPROP_DISPLAY_SAFE_INSET_TOP),
		System_GetPropertyFloat(SYSPROP_DISPLAY_SAFE_INSET_RIGHT),
		System_GetPropertyFloat(SYSPROP_DISPLAY_SAFE_INSET_BOTTOM),
	};
	bool hasCameraCutout = System_GetPropertyBool(SYSPROP_DISPLAY_HAS_CAMERA_CUTOUT);
	if (insets[0] != 0.0f || insets[1] != 0.0f || insets[2] != 0.0f || insets[3] != 0.0f) {
		displayInfo->Add(new InfoItem(si->T("Screen notch insets"), StringFromFormat("%0.1f %0.1f %0.1f %0.1f : cutout=%d", insets[0], insets[1], insets[2], insets[3], hasCameraCutout)));
	}

	// Don't show on Windows, since it's always treated as 60 there.

	const double displayHz = System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE);
	displayInfo->Add(new InfoItem(si->T("Refresh rate"), ApplySafeSubstitutions(si->T("%1 Hz"), StringFromFormat("%0.2f", displayHz))));

	if (displayHz < 55.0f) {
		groups->Add(new NoticeView(NoticeLevel::WARN, ApplySafeSubstitutions(gr->T("Your display is set to a low refresh rate: %1 Hz. 60 Hz or higher is recommended."), (int)displayHz), ""));
	}

	std::string presentModes;
	if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::FIFO) presentModes += "FIFO, ";
	if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::IMMEDIATE) presentModes += "IMMEDIATE, ";
	if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::MAILBOX) presentModes += "MAILBOX, ";
	if (presentModes.size() > 2) {
		presentModes.pop_back();
		presentModes.pop_back();
	}
	displayInfo->Add(new InfoItem(si->T("Present modes"), presentModes));

	// Each line is "#id "name" details", shown as the label and the value.
	for (const std::string &display : System_GetPropertyStringVec(SYSPROP_DISPLAY_LIST)) {
		size_t split = display.find('"', display.find('"') + 1);
		if (split == std::string::npos) {
			split = display.size() - 1;
		}
		displayInfo->Add(new InfoItem(display.substr(0, split + 1), display.substr(split + 1)));
	}

	ChoiceGroup *versionInfo = groups->Add(new ChoiceGroup(si->T("Version Information")));
	std::string apiVersion;
	if (GetGPUBackend() == GPUBackend::OPENGL) {
		if (gl_extensions.IsGLES) {
			apiVersion = StringFromFormat("v%d.%d.%d ES", gl_extensions.ver[0], gl_extensions.ver[1], gl_extensions.ver[2]);
		} else {
			apiVersion = StringFromFormat("v%d.%d.%d", gl_extensions.ver[0], gl_extensions.ver[1], gl_extensions.ver[2]);
		}
		versionInfo->Add(new InfoItem(si->T("API Version"), apiVersion));
	} else {
		apiVersion = draw->GetInfoString(InfoField::APIVERSION);
		if (apiVersion.size() > 30)
			apiVersion.resize(30);
		versionInfo->Add(new InfoItem(si->T("API Version"), apiVersion));

		if (GetGPUBackend() == GPUBackend::VULKAN) {
			std::string deviceApiVersion = draw->GetInfoString(InfoField::DEVICE_API_VERSION);
			versionInfo->Add(new InfoItem(si->T("Device API version"), deviceApiVersion));
		}
	}
	versionInfo->Add(new InfoItem(si->T("Shading Language"), draw->GetInfoString(InfoField::SHADELANGVERSION)));

	if (gstate_c.GetUseFlags()) {
		// We're in-game, and can determine these.
		// TODO: Call a static version of GPUCommon::CheckGPUFeatures() and derive them here directly.

		ChoiceGroup *gpuFlags = groups->Add(new ChoiceGroup(si->T("GPU Flags")));

		for (int i = 0; i < 32; i++) {
			if (gstate_c.Use((1 << i))) {
				gpuFlags->Add(new InfoItem(GpuUseFlagToString(i), ""));
			}
		}
	}
}

// From MediaEngine.cpp.
std::string GetFFMPEGVersion();

void SystemInfoScreen::CreateStorageTab(UI::LinearLayout *storage) {
	using namespace UI;

	auto si = GetI18NCategory(I18NCat::SYSINFO);

	ChoiceGroup *directories = storage->Add(new ChoiceGroupList())->Add(new ChoiceGroup(si->T("Directories")));
	// Intentionally non-translated
	directories->Add(new InfoItem("MemStickDirectory", g_Config.memStickDirectory.ToVisualString()));
	directories->Add(new InfoItem("InternalDataDirectory", g_Config.internalDataDirectory.ToVisualString()));
	directories->Add(new InfoItem("AppCacheDir", g_Config.appCacheDirectory.ToVisualString()));
	directories->Add(new InfoItem("DefaultCurrentDir", g_Config.defaultCurrentDirectory.ToVisualString()));

#if PPSSPP_PLATFORM(ANDROID)
	auto di = GetI18NCategory(I18NCat::DIALOG);
	directories->Add(new InfoItem("ExtFilesDir", g_extFilesDir));
	bool scoped = System_GetPropertyBool(SYSPROP_ANDROID_SCOPED_STORAGE);
	directories->Add(new InfoItem("Scoped Storage", scoped ? di->T("Yes") : di->T("No")));
	if (System_GetPropertyInt(SYSPROP_SYSTEMVERSION) >= 30) {
		// This flag is only relevant on Android API 30+.
		directories->Add(new InfoItem("IsStoragePreservedLegacy", Android_IsExternalStoragePreservedLegacy() ? di->T("Yes") : di->T("No")));
	}
#endif
}

void SystemInfoScreen::CreateBuildConfigTab(UI::LinearLayout *buildConfig) {
	using namespace UI;

	auto si = GetI18NCategory(I18NCat::SYSINFO);

	ChoiceGroupList *groups = buildConfig->Add(new ChoiceGroupList());
	std::string installerName = System_GetProperty(SYSPROP_INSTALLER_NAME);
	if (installerName.empty()) {
		installerName = "N/A";
	}
	std::vector<std::pair<std::string, std::string>> buildConfigItems = {
		{"GIT_VERSION", PPSSPP_GIT_VERSION},
#ifdef ANDROID_LEGACY
		{"ANDROID_LEGACY", ""},
#endif
#ifdef _DEBUG
		{"_DEBUG", ""},
#else
		{"NDEBUG", ""},
#endif
#ifdef USE_ASAN
		{"USE_ASAN", ""},
#endif
#ifdef USING_GLES2
		{"USING_GLES2", ""},
#endif
#ifdef MOBILE_DEVICE
		{"MOBILE_DEVICE", ""},
#endif
#if PPSSPP_ARCH(ARMV7S)
		{"ARMV7S", ""},
#endif
		{std::string(si->T("ABI")), GetCompilerABI()},
#if PPSSPP_ARCH(ARM_NEON)
		{"ARM_NEON", ""},
#endif
#ifdef _M_SSE
		{"_M_SSE", StringFromFormat("0x%x", _M_SSE)},
#endif
		{"FFMPEG", GetFFMPEGVersion()},
		{std::string(si->T("Installer")), installerName},
	};

	groups->Add(new ChoiceGroup())->Add(new Choice(si->T("Copy summary to clipboard"), ImageID("I_FILE_COPY")))->OnClick.Add([buildConfigItems](UI::EventParams &e) {
		std::string buildConfigStr;
		for (auto &item : buildConfigItems) {
			buildConfigStr += item.first + ": " + item.second + "\n";
		}
		System_CopyStringToClipboard(buildConfigStr.c_str());
		auto di = GetI18NCategory(I18NCat::DIALOG);
		auto si = GetI18NCategory(I18NCat::SYSINFO);
		g_OSD.Show(OSDType::MESSAGE_INFO, ApplySafeSubstitutions(di->T("Copied to clipboard: %1"), si->T("Build Configuration")), 0.0f, "copyToClip");
	});

	ChoiceGroup *configGroup = groups->Add(new ChoiceGroup(si->T("Build Configuration")));
	for (auto &item : buildConfigItems) {
		configGroup->Add(new InfoItem(item.first, item.second));
	}
}

// For lists of names, like extensions.
static void AddNames(UI::ViewGroup *group, const std::vector<std::string> &names) {
	for (const std::string &name : names) {
		group->Add(new UI::InfoItem(name, ""));
	}
}

void SystemInfoScreen::CreateCPUExtensionsTab(UI::LinearLayout *cpuExtensions) {
	using namespace UI;

	auto si = GetI18NCategory(I18NCat::SYSINFO);

	ChoiceGroup *group = cpuExtensions->Add(new ChoiceGroupList())->Add(new ChoiceGroup(si->T("CPU Extensions")));
	AddNames(group, cpu_info.Features());
}

void SystemInfoScreen::CreateAudioInfoTab(UI::LinearLayout *audio) {
	using namespace UI;

	auto si = GetI18NCategory(I18NCat::SYSINFO);
	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto a = GetI18NCategory(I18NCat::AUDIO);

	ChoiceGroup *audioInformation = audio->Add(new ChoiceGroupList())->Add(new ChoiceGroup(si->T("Audio Information")));
	extern AudioBackend *g_audioBackend;

	if (g_audioBackend) {
		audioInformation->Add(new InfoItem(a->T("Device"), g_audioBackend->GetCurrentDeviceName()));
		char fmtStr[256];
		g_audioBackend->DescribeOutputFormat(fmtStr, sizeof(fmtStr));
		audioInformation->Add(new InfoItem(si->T("Stream format"), fmtStr));
		std::string error = g_audioBackend->GetErrorString();
		audioInformation->Add(new InfoItem(a->T("Audio Error"), error.empty() ? di->T("None") : error));
	} else {
		audioInformation->Add(new InfoItem(si->T("Sample rate"), ApplySafeSubstitutions(si->T("%1 Hz"), System_GetPropertyInt(SYSPROP_AUDIO_SAMPLE_RATE))));
#if PPSSPP_PLATFORM(ANDROID)
		// What actually got opened: the API, whether it's MMAP, the device's rate and buffers.
		const std::string streamInfo = AndroidAudio_GetInfoString(g_audioState);
		audioInformation->Add(new InfoItem(si->T("Stream format"), streamInfo.empty() ? di->T("None") : streamInfo));
		const std::string error = AndroidAudio_GetErrorString(g_audioState);
		audioInformation->Add(new InfoItem(a->T("Audio Error"), error.empty() ? di->T("None") : error));
#endif
	}
	int framesPerBuffer = System_GetPropertyInt(SYSPROP_AUDIO_FRAMES_PER_BUFFER);
	if (framesPerBuffer > 0) {
		audioInformation->Add(new InfoItem(si->T("Frames per buffer"), StringFromFormat("%d", framesPerBuffer)));
	}
	if (System_GetPropertyInt(SYSPROP_AUDIO_OPTIMAL_SAMPLE_RATE) > 0) {
		audioInformation->Add(new InfoItem(si->T("Optimal sample rate"), ApplySafeSubstitutions(si->T("%1 Hz"), System_GetPropertyInt(SYSPROP_AUDIO_OPTIMAL_SAMPLE_RATE))));
		audioInformation->Add(new InfoItem(si->T("Optimal frames per buffer"), StringFromFormat("%d", System_GetPropertyInt(SYSPROP_AUDIO_OPTIMAL_FRAMES_PER_BUFFER))));
	}
}

void SystemInfoScreen::CreateDriverBugsTab(UI::LinearLayout *driverBugs) {
	using namespace UI;
	using namespace Draw;

	auto si = GetI18NCategory(I18NCat::SYSINFO);

	ChoiceGroup *group = driverBugs->Add(new ChoiceGroupList())->Add(new ChoiceGroup(si->T("Driver bugs")));

	bool anyDriverBugs = false;
	Draw::DrawContext *draw = screenManager()->getDrawContext();
	for (int i = 0; i < (int)draw->GetBugs().MaxBugIndex(); i++) {
		if (draw->GetBugs().Has(i)) {
			anyDriverBugs = true;
			group->Add(new InfoItem(draw->GetBugs().GetBugName(i), ""));
		}
	}

	if (!anyDriverBugs) {
		group->Add(new InfoItem(si->T("No GPU driver bugs detected"), ""));
	}
}

void SystemInfoScreen::CreateOpenGLExtsTab(UI::LinearLayout *gpuExtensions) {
	using namespace UI;

	auto si = GetI18NCategory(I18NCat::SYSINFO);
	Draw::DrawContext *draw = screenManager()->getDrawContext();

	ChoiceGroupList *groups = gpuExtensions->Add(new ChoiceGroupList());

	std::string_view title;
	if (!gl_extensions.IsGLES) {
		title = si->T("OpenGL Extensions");
	} else if (gl_extensions.GLES3) {
		title = si->T("OpenGL ES 3.0 Extensions");
	} else {
		title = si->T("OpenGL ES 2.0 Extensions");
	}

	std::vector<std::string> exts;
	SplitString(g_all_gl_extensions, ' ', exts);
	std::sort(exts.begin(), exts.end());
	AddNames(groups->Add(new ChoiceGroup(title)), exts);

	exts.clear();
	SplitString(g_all_egl_extensions, ' ', exts);
	std::sort(exts.begin(), exts.end());

	// If there aren't any EGL extensions, no need to show the tab.
	AddNames(groups->Add(new ChoiceGroup(si->T("EGL Extensions"))), exts);
}

void SystemInfoScreen::CreateVulkanExtsTab(UI::LinearLayout *gpuExtensions) {
	using namespace UI;

	auto si = GetI18NCategory(I18NCat::SYSINFO);
	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto gr = GetI18NCategory(I18NCat::GRAPHICS);

	Draw::DrawContext *draw = screenManager()->getDrawContext();

	ChoiceGroupList *groups = gpuExtensions->Add(new ChoiceGroupList());
	ChoiceGroup *vulkanFeatures = groups->Add(new ChoiceGroup(si->T("Vulkan Features")));

	// TODO: This one belongs under its own header. And this is Vulkan "pre-rotation" really.
	vulkanFeatures->Add(new InfoItem(gr->T("Display rotation"), StringFromFormat("%d°", (int)g_display.rotation * 90)));
	AddNames(vulkanFeatures, draw->GetFeatureList());

	AddNames(groups->Add(new ChoiceGroup(si->T("Present modes"))), draw->GetPresentModeList(di->T("Current")));
	AddNames(groups->Add(new ChoiceGroup(si->T("Display Color Formats"))), draw->GetSurfaceFormatList());
	ChoiceGroup *vulkanLayers = groups->Add(new ChoiceGroup(si->T("Vulkan Layers")));
	vulkanLayers->Add(new ItemHeader(di->T("Active")));
	AddNames(vulkanLayers, draw->GetLayerList(true));
	vulkanLayers->Add(new ItemHeader(di->T("Inactive")));
	AddNames(vulkanLayers, draw->GetLayerList(false));

	ChoiceGroup *enabledExtensions = groups->Add(new ChoiceGroup(std::string(si->T("Vulkan Extensions")) + " (" + std::string(di->T("Enabled")) + ")"));
	std::vector<std::string> extensions = draw->GetExtensionList(true, true);
	std::sort(extensions.begin(), extensions.end());
	AddNames(enabledExtensions, extensions);
	// Also get instance extensions
	enabledExtensions->Add(new ItemHeader(si->T("Instance")));
	extensions = draw->GetExtensionList(false, true);
	std::sort(extensions.begin(), extensions.end());
	AddNames(enabledExtensions, extensions);

	ChoiceGroup *vulkanExtensions = groups->Add(new ChoiceGroup(si->T("Vulkan Extensions")));
	extensions = draw->GetExtensionList(true, false);
	std::sort(extensions.begin(), extensions.end());
	AddNames(vulkanExtensions, extensions);

	vulkanExtensions->Add(new ItemHeader(si->T("Instance")));
	// Also get instance extensions
	extensions = draw->GetExtensionList(false, false);
	std::sort(extensions.begin(), extensions.end());
	AddNames(vulkanExtensions, extensions);
}
