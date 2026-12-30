// Copyright (c) 2012- PPSSPP Project.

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

#if defined(ANDROID) && !defined(__LIBRETRO__)
#include "android/jni/DisplayXR.h"
#include "android/jni/DisplayXRSettings.h"
#endif

#include <algorithm>
#include <string>

#include "ppsspp_config.h"

#include "Common/BitSet.h"
#include "Common/Data/Text/I18n.h"
#include "Common/StringUtils.h"
#include "Common/GPU/thin3d.h"
#include "Common/System/Display.h"
#include "Common/System/NativeApp.h"
#include "Common/System/System.h"
#include "Common/UI/PopupScreens.h"
#include "Common/UI/ScreenManager.h"
#include "Common/UI/View.h"
#include "Core/Config.h"
#include "Core/ConfigSettings.h"
#include "Core/ConfigValues.h"
#include "Core/Instance.h"
#include "Core/KeyMap.h"
#include "Core/System.h"
#include "GPU/Common/PostShader.h"
#include "GPU/Common/PresentationCommon.h"
#include "UI/DevScreens.h"
#include "UI/DisplayLayoutScreen.h"
#include "UI/MiscScreens.h"
#include "UI/SettingsPage.h"
#include "UI/StereoscopyOverlay.h"
#include "UI/Settings/MainSettingsPages.h"

static bool UsingHardwareTextureScaling() {
	return g_Config.bTexHardwareScaling && (GetGPUBackend() == GPUBackend::VULKAN || GetGPUBackend() == GPUBackend::METAL) && !g_Config.bSoftwareRendering;
}

static std::string TextureTranslateName(std::string_view value) {
	const TextureShaderInfo *info = GetTextureShaderInfo(value);
	if (info) {
		auto ts = GetI18NCategory(I18NCat::TEXTURESHADERS);
		return std::string(ts->T(value, info->name.c_str()));
	} else {
		return std::string(value);
	}
}

static std::string *GPUDeviceNameSetting() {
	if (g_Config.iGPUBackend == (int)GPUBackend::VULKAN) {
		return &g_Config.sVulkanDevice;
	}
#ifdef _WIN32
	if (g_Config.iGPUBackend == (int)GPUBackend::DIRECT3D11) {
		return &g_Config.sD3D11Device;
	}
#endif
	return nullptr;
}

// TODO: Make this generic
extern int DefaultDepthRaster();

static void OnRenderingBackend(SettingsPageHost *host) {
	// It only makes sense to show the restart prompt if the backend was actually changed.
	if (g_Config.iGPUBackend != (int)GetGPUBackend()) {
		host->RestartOrDo([]() {
			g_Config.iGPUBackend = (int)GetGPUBackend();
		});
	}
}

static void OnRenderingDevice(SettingsPageHost *host) {
	// It only makes sense to show the restart prompt if the device was actually changed.
	std::string *deviceNameSetting = GPUDeviceNameSetting();
	if (deviceNameSetting && *deviceNameSetting != GetGPUBackendDevice()) {
		host->RestartOrDo([host]() {
			std::string *deviceNameSetting = GPUDeviceNameSetting();
			if (deviceNameSetting)
				*deviceNameSetting = GetGPUBackendDevice();
			// Needed to redraw the setting.
			host->RecreatePageViews();
		});
	}
}

static void BuildSpeedHacksPage(SettingsPage *page) {
	using namespace UI;

	page->Description({I18NCat::GRAPHICS, "SpeedHacksDescription", "These settings can improve performance on some devices, but they can also cause graphical issues or make rendering stop working entirely."});

	page->RestoreDefaults();

	page->Header();

	page->Setting(&g_Config.iFrameSkip).EnabledFunc([] {
		return !g_Config.bAutoFrameSkip;
	}).Setup([](View *view) {
		PopupMultiChoice *choice = static_cast<PopupMultiChoice *>(view);
		choice->SetChoicesUntranslated(1, choice->NumChoices() - 1);
	});

	page->Setting(&g_Config.bAutoFrameSkip);

	page->Header();

	page->Setting(&g_Config.bSkipBufferEffects).Disabled(&g_Config.bSoftwareRendering).Hint({I18NCat::GRAPHICS, "RenderingMode NonBuffered Tip", "Faster, but graphics may be missing in some games"});

	page->Setting(&g_Config.iSkipGPUReadbackMode).Disabled(&g_Config.bSoftwareRendering).Setup([](View *view) {
		static_cast<PopupMultiChoice *>(view)->SetDefault(0);
	});

	page->Setting(&g_Config.iDepthRasterMode).Disabled(&g_Config.bSoftwareRendering).Setup([](View *view) {
		PopupMultiChoice *depthRasterMode = static_cast<PopupMultiChoice *>(view);
		depthRasterMode->SetChoiceIcon(3, ImageID("I_WARNING"));  // It's a performance trap.
		depthRasterMode->SetDefault(DefaultDepthRaster());
		if (g_Config.iDepthRasterMode != 3)
			depthRasterMode->HideChoice(3);
	});
}

// Only linked to when multiview is supported.
static void BuildStereoPage(SettingsPage *page) {
	using namespace UI;
	SettingsPageHost *host = page->Host();

	auto enableAnaglyph = []() -> bool {
		return g_Config.bStereoRendering && g_Config.iStereoscopyMode == (int)StereoscopyMode::ANAGLYPH;
	};

	page->Header();
	page->Setting(&g_Config.bStereoRendering);
	// Software rendering and skip buffer effects can change while the page is up. The draw context is looked up
	// each time, as Android replaces it when it loses the surface.
	auto stereoscopyOn = [host]() { return StereoscopyOn(host->PageScreenManager()->getDrawContext()); };
	auto uiDetectionOn = [host]() { return StereoscopyUIDetectionOn(host->PageScreenManager()->getDrawContext()); };
#if defined(ANDROID) && !defined(__LIBRETRO__)
	page->Custom({I18NCat::GRAPHICS, "Stereoscopic 3D Mode"}, [manager = page->Host()->PageScreenManager()](ViewGroup *parent) -> View * {
		return parent->Add(new DisplayXRModeChoice(manager));
	}).EnabledFunc(stereoscopyOn);
	if (DisplayXR_GetStatus() != DisplayXRStatus::UNSUPPORTED) {
		page->Custom({I18NCat::GRAPHICS, "DisplayXR setup", "DisplayXR installation and setup"}, [](ViewGroup *parent) -> View * {
			Choice *link = parent->Add(new Choice("DisplayXR installation and setup"));
			link->OnClick.Add([](UI::EventParams &) {
				System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://github.com/DisplayXR/displayxr-installer/blob/main/android-installer/README.md");
			});
			return link;
		});
		page->Custom("DisplayXR status", [](ViewGroup *parent) -> View * {
			return parent->Add(new DisplayXRStatusView());
		});
	}
#else
	page->Custom({I18NCat::GRAPHICS, "Stereoscopic 3D Mode"}, [manager = page->Host()->PageScreenManager()](ViewGroup *parent) -> View * {
		const auto &info = Config::FindSetting(&g_Config.iStereoscopyMode)->setting->Info();
		auto *choice = parent->Add(new PopupMultiChoice(&g_Config.iStereoscopyMode, GetI18NCategory(I18NCat::GRAPHICS)->T("Stereoscopic 3D Mode"), const_cast<const char **>(info.choices), info.choiceMin, info.choiceCount, I18NCat::GRAPHICS, manager));
		choice->HideChoice(5);  // Reserved for Android DisplayXR.
		choice->OnChoice.Add([](UI::EventParams &) {
			System_PostUIMessage(UIMessage::GPU_CONFIG_CHANGED);
		});
		return choice;
	}).EnabledFunc(stereoscopyOn);
#endif
	page->Setting(&g_Config.bSwapStereoEyes).EnabledFunc([] { return g_Config.bStereoRendering; });
	page->Setting(&g_Config.iStereoscopyDominantEye).EnabledFunc(stereoscopyOn);
	page->Setting(&g_Config.fStereoscopySeparation).Format("%.2f").EnabledFunc(stereoscopyOn)
		.Hint({I18NCat::GRAPHICS, "StereoscopySeparation Tip", "Controls the depth of the scene. Higher values increase the perceived distance between near and far objects."});
	page->Setting(&g_Config.fStereoscopyConvergence).Format("%.2f").EnabledFunc(stereoscopyOn)
		.Hint({I18NCat::GRAPHICS, "StereoscopyConvergence Tip", "Controls how much objects pop out of the screen. Higher values bring them closer to you."});
	page->Setting(&g_Config.iStereoscopyUIDetectionMode).EnabledFunc(stereoscopyOn)
		.Hint({I18NCat::GRAPHICS, "StereoscopyUIDetection Tip", "Safe detects 2D elements like menus and health bars. Try Advanced if some HUD elements still appear at the wrong depth."});
	page->Setting(&g_Config.iStereoscopyUIDepth).EnabledFunc(uiDetectionOn).LiveUpdate()
		.Hint({I18NCat::GRAPHICS, "StereoscopyUIDepth Tip", "Sets the depth of detected UI. Negative values bring it closer, 0 keeps it on the screen, and positive values push it farther away."});
	page->Setting(&g_Config.iStereoscopyCrosshairDepth).EnabledFunc(uiDetectionOn).LiveUpdate()
		.Hint({I18NCat::GRAPHICS, "StereoscopyCrosshairDepth Tip", "Moves the crosshair relative to the UI. Use 0 to keep them together or a positive value to move the crosshair farther away."});
	page->Setting(&g_Config.iStereoscopySecondLayerParallax).EnabledFunc(uiDetectionOn).LiveUpdate()
		.Hint({I18NCat::GRAPHICS, "StereoscopySecondLayerParallax Tip", "Sets a separate depth for full-screen layers like menu backgrounds. Positive values push them behind the screen."});
	page->Setting(&g_Config.iStereoscopyUIDetectionThreshold).EnabledFunc([host]() {
		return StereoscopyUIThresholdOn(host->PageScreenManager()->getDrawContext());
	}).LiveUpdate()
		.Hint({I18NCat::GRAPHICS, "StereoscopyUIDetectionThreshold Tip", "Advanced treats objects closer than this distance as UI. Lower it if nearby scenery looks flat. Uses game units."});

	const ShaderInfo *shaderInfo = GetPostShaderInfo("RedBlue");
	if (shaderInfo) {
		for (size_t i = 0; i < ARRAY_SIZE(shaderInfo->settings); ++i) {
			auto &setting = shaderInfo->settings[i];
			if (setting.name.empty()) {
				continue;
			}
			// The value is looked up (and added if missing) when the slider is created, not when the page is built.
			auto &slider = page->Custom({ I18NCat::POSTSHADERS, setting.name.c_str() }, [host, shaderInfo, i](UI::ViewGroup *parent) -> UI::View * {
				auto &setting = shaderInfo->settings[i];
				std::string key = StringFromFormat("%sSettingCurrentValue%d", shaderInfo->section.c_str(), i + 1);
				bool keyExisted = g_Config.mPostShaderSetting.find(key) != g_Config.mPostShaderSetting.end();
				auto &value = g_Config.mPostShaderSetting[key];
				if (!keyExisted)
					value = setting.value;
				return parent->Add(new PopupSliderChoiceFloat(&value, setting.minValue, setting.maxValue, setting.value, T(I18NCat::POSTSHADERS, setting.name), setting.step, host->PageScreenManager()));
			}).EnabledFunc([=] {
				return !g_Config.bSkipBufferEffects && enableAnaglyph();
			});
			if (setting.name == "ColorPreservation") {
				slider.Hint({I18NCat::GRAPHICS, "AnaglyphColorPreservation Tip", "Controls how much of the original color is visible through anaglyph glasses. Lower it if colored objects are hard to see."});
			} else if (setting.name == "GreenLevel") {
				slider.Hint({I18NCat::GRAPHICS, "AnaglyphGreenLevel Tip", "Adds green to the blue eye image. Use 0 for red/blue glasses or 1 for red/cyan glasses."});
			}
		}
	}
}

static void BuildCardboardVRPage(SettingsPage *page) {
	page->Header();

	DisplayLayoutConfig &config = g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation());

	page->Setting(&config.bEnableCardboardVR);
	page->Setting(&config.iCardboardScreenSize).Enabled(&config.bEnableCardboardVR);
	page->Setting(&config.iCardboardXShift).Enabled(&config.bEnableCardboardVR);
	page->Setting(&config.iCardboardYShift).Enabled(&config.bEnableCardboardVR);
}

// Asking about Vulkan can load its driver, so that's done last, and only when it decides the answer.
static bool HasBackendChoice() {
	int count = 0;
	for (GPUBackend backend : { GPUBackend::OPENGL, GPUBackend::DIRECT3D11, GPUBackend::METAL }) {
		if (g_Config.IsBackendEnabled(backend)) {
			count++;
		}
	}
	return count >= 2 || (count == 1 && g_Config.IsBackendEnabled(GPUBackend::VULKAN));
}

void BuildGraphicsSettings(SettingsPage *page) {
	using namespace UI;
	SettingsPageHost *host = page->Host();

	Draw::DrawContext *draw = host->PageScreenManager()->getDrawContext();
	int deviceType = System_GetPropertyInt(SYSPROP_DEVICE_TYPE);

	page->Header("Rendering");

#if !PPSSPP_PLATFORM(UWP)
	page->Setting(&g_Config.iGPUBackend).EnabledFunc([] {return HasBackendChoice(); }).Setup([host](View *view) {
		PopupMultiChoice *renderingBackendChoice = static_cast<PopupMultiChoice *>(view);
		renderingBackendChoice->SetPreOpenCallback([host](UI::PopupMultiChoice *choice) {
			// Don't filter until the last possible moment, since it involves trying to initialize Vulkan, if we were
			// started in OpenGL mode on Android.
			choice->HideChoice(1);
			choice->OnChoice.Add([host](UI::EventParams &) {
				OnRenderingBackend(host);
			});

			if (!g_Config.IsBackendEnabled(GPUBackend::OPENGL))
				choice->HideChoice((int)GPUBackend::OPENGL);
			if (!g_Config.IsBackendEnabled(GPUBackend::DIRECT3D11))
				choice->HideChoice((int)GPUBackend::DIRECT3D11);
			if (!g_Config.IsBackendEnabled(GPUBackend::VULKAN))
				choice->HideChoice((int)GPUBackend::VULKAN);
			if (!g_Config.IsBackendEnabled(GPUBackend::METAL))
				choice->HideChoice((int)GPUBackend::METAL);
		});

		if (!IsFirstInstance()) {
			// If we're not the first instance, can't save the setting, and it requires a restart, so...
			renderingBackendChoice->SetEnabled(false);
		}
	});
#endif

#if (PPSSPP_PLATFORM(IOS) && !PPSSPP_PLATFORM(TVOS)) || PPSSPP_PLATFORM(ANDROID)
	// Showing the game there needs a second swapchain. Otherwise the system mirrors the screen.
	// Looked up each time: the draw context is replaced when Android loses the surface, and this page isn't rebuilt.
	page->Setting(&g_Config.iExternalDisplay).Visible(!System_GetPropertyBool(SYSPROP_EXTERNAL_DISPLAY_BLOCKED)).EnabledFunc([host] {
		Draw::DrawContext *draw = host->PageScreenManager()->getDrawContext();
		return draw && draw->GetDeviceCaps().multipleSwapchains;
	}).OnChange([previous = g_Config.iExternalDisplay](UI::EventParams &e) mutable {
		// Picking the current value again would rebuild the TV's output for nothing (iOS starts over on a change).
		if (g_Config.iExternalDisplay == previous) {
			return;
		}
		previous = g_Config.iExternalDisplay;
		System_Notify(SystemNotification::EXTERNAL_DISPLAY_CHANGED);
	});
#endif

	// Backends that don't allow a device choice will only expose one device.
	if (draw->GetDeviceList().size() > 1) {
		std::string *deviceNameSetting = GPUDeviceNameSetting();
		if (deviceNameSetting) {
			page->Setting(deviceNameSetting, draw->GetDeviceList()).OnChange([host](UI::EventParams &e) {
				OnRenderingDevice(host);
			});
		}
	}

	page->Setting(&g_Config.iInternalResolution).EnabledFunc([] {
		return !g_Config.bSoftwareRendering && !g_Config.bSkipBufferEffects;
	});

	if (deviceType != DEVICE_TYPE_VR) {
		page->Setting(&g_Config.bSoftwareRendering).EnabledFunc([] {
			return !PSP_IsInited();
		});
	}

	if (draw->GetDeviceCaps().multiSampleLevelsMask != 1) {
		page->Setting(&g_Config.iMultiSampleLevel).EnabledFunc([] {
			return !g_Config.bSoftwareRendering && !g_Config.bSkipBufferEffects;
		}).Setup([draw](View *view) {
			PopupMultiChoice *msaaChoice = static_cast<PopupMultiChoice *>(view);
			if (g_Config.iMultiSampleLevel > 1 && draw->GetDeviceCaps().isTilingGPU) {
				msaaChoice->SetIconRight(ImageID("I_WARNING"), 0.7f);
			}
			// Hide unsupported levels.
			for (int i = 1; i < msaaChoice->NumChoices(); i++) {
				if ((draw->GetDeviceCaps().multiSampleLevelsMask & (1 << i)) == 0) {
					msaaChoice->HideChoice(i);
				} else if (i > 0 && draw->GetDeviceCaps().isTilingGPU) {
					msaaChoice->SetChoiceIcon(i, ImageID("I_WARNING"));
				}
			}
		});
	}

#if PPSSPP_PLATFORM(ANDROID)
	if ((deviceType != DEVICE_TYPE_TV) && (deviceType != DEVICE_TYPE_VR)) {
		int max_res = std::max(System_GetPropertyInt(SYSPROP_DISPLAY_XRES), System_GetPropertyInt(SYSPROP_DISPLAY_YRES)) / 480 + 2;
		if (max_res == 3)
			max_res = 4;  // At least allow 2x
		page->Setting(&g_Config.iAndroidHwScale).Setup([max_res](View *view) {
			// Hide the scales the display is too small for.
			PopupMultiChoice *choice = static_cast<PopupMultiChoice *>(view);
			for (int i = max_res; i < choice->NumChoices(); i++) {
				choice->HideChoice(i);
			}
		});
	}
#endif

	page->Setting(&g_Config.bReplaceTextures);

	DisplayLayoutConfig &config = g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation());

	page->Header("Display");

	// Display Layout Editor: To avoid overlapping touch controls on large tablets, meet geeky demands for integer zoom/unstretched image etc.
	page->Choice("Display layout & effects").OpensScreen().OnClick([host](UI::EventParams &) {
		host->PageScreenManager()->push(new DisplayLayoutScreen(host->PageGamePath()));
	});

	// Fullscreen mode
	if (deviceType != DEVICE_TYPE_VR) {
#if !defined(MOBILE_DEVICE)
		page->Setting(&g_Config.bFullScreen);
		if (draw->GetDeviceCaps().fullScreenExclusiveSupported) {
			page->Setting(&g_Config.bAllowFullScreenExclusive).Disabled(&g_Config.bFullScreenMulti).OnChange([host](UI::EventParams &e) {
				host->RestartOrDo([host]() {
					g_Config.bAllowFullScreenExclusive = !g_Config.bAllowFullScreenExclusive;
					host->RecreatePageViews();
				});
			});
		}
		if (System_GetPropertyInt(SYSPROP_DISPLAY_COUNT) > 1) {
			page->Setting(&g_Config.bFullScreenMulti);
		}
#endif
	}

	// VSync, low latency display
	// If only one mode is supported (like FIFO on iOS), no need to show the options.
	if (CountSetBits((u32)draw->GetDeviceCaps().presentModesSupported) > 1) {
		// Immediate means non-synchronized, tearing.
		if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::IMMEDIATE) {
			page->Setting(&g_Config.bVSync).OnChange([](UI::EventParams &e) {
				NativeResized();  // TODO: Remove
			});
		}
		if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::MAILBOX) {
			SettingItem &lowLatency = page->Setting(&g_Config.bLowLatencyPresent).OnChange([](UI::EventParams &e) {
				NativeResized();  // TODO: Remove
			});

			// If the immediate mode is supported, we can tie low latency present to VSync.
			if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::IMMEDIATE) {
				lowLatency.Enabled(&g_Config.bVSync);
			}
		}
	}
	page->Setting(&g_Config.bRenderDuplicateFrames).EnabledFunc([] {
		return !g_Config.bSkipBufferEffects && g_Config.iFrameSkip == 0;
	}).Hint({I18NCat::GRAPHICS, "RenderDuplicateFrames Tip", "Can make framerate smoother in games that run at lower framerates"});

	page->Header("Frame Rate Control");

	page->Setting(&g_Config.iAltSpeedPercent1);
	page->Setting(&g_Config.iAltSpeedPercent2);
	if (KeyMap::InputMappingsFromPspButton(VIRTKEY_SPEED_ANALOG, nullptr, true)) {
		page->Setting(&g_Config.iAnalogAltSpeedPercent);
	}
	page->Setting(&g_Config.iLimitFrameRateTo30).Hint({I18NCat::GRAPHICS, "LimitFrameRateTo30 Tip", "Some games run better if limited to 30 fps. Auto is recommended, Always can cause problems in some games."});

	page->Header();
	page->Link({I18NCat::GRAPHICS, "Speed Hacks"}, I18NCat::GRAPHICS, &BuildSpeedHacksPage).Hint({I18NCat::GRAPHICS, "SpeedHacksHint", "These settings can cause rendering errors"});

	page->Header();
	page->Setting(&g_Config.iBloomHack).Disabled(&g_Config.bSoftwareRendering).Hint({I18NCat::GRAPHICS, "ReducesBloomArtifactsHint", "Reduces artifacts in visual effects like blooms at higher resolutions."});

	page->Header("Latency");

	if (draw->GetDeviceCaps().setMaxFrameLatencySupported) {
		// Changing it needs a restart, so the value in use is the one the page was built with.
		page->Setting(&g_Config.iInflightFrames).OnChange([host, previous = g_Config.iInflightFrames](UI::EventParams &e) {
			if (g_Config.iInflightFrames != previous) {
				host->RestartOrDo([previous]() {
					g_Config.iInflightFrames = previous;
				});
			}
		}).Hint("Faster, input lag");  // TODO: This hint could use improvement.
	}

	page->Header("Texture upscaling");

	if (GetGPUBackend() == GPUBackend::VULKAN || GetGPUBackend() == GPUBackend::METAL) {
		page->Custom("GPU texture upscaler (fast)", [host](UI::ViewGroup *parent) -> UI::View * {
			auto gr = GetI18NCategory(I18NCat::GRAPHICS);
			ChoiceWithValueDisplay *textureShaderChoice = parent->Add(new ChoiceWithValueDisplay(&g_Config.sTextureShaderName, gr->T("GPU texture upscaler (fast)"), &TextureTranslateName));
			textureShaderChoice->OnClick.Add([host](UI::EventParams &e) {
				auto gr = GetI18NCategory(I18NCat::GRAPHICS);
				auto shaderScreen = new TextureShaderScreen(gr->T("GPU texture upscaler (fast)"));
				shaderScreen->OnChoice.Add([host](UI::EventParams &e) {
					System_PostUIMessage(UIMessage::GPU_CONFIG_CHANGED);
					host->RecreatePageViews(); // Update setting name
					g_Config.bTexHardwareScaling = g_Config.sTextureShaderName != "Off";
				});
				if (e.v)
					shaderScreen->SetPopupOrigin(e.v);
				host->PageScreenManager()->push(shaderScreen);
			});
			return textureShaderChoice;
		}).Disabled(&g_Config.bSoftwareRendering);
	}

	page->Setting(&g_Config.iTexScalingType).EnabledFunc([]() {
		return !UsingHardwareTextureScaling();
	});
	page->Setting(&g_Config.iTexScalingLevel).EnabledFunc([]() {
		return !UsingHardwareTextureScaling();
	}).Hint({ I18NCat::GRAPHICS, "UpscaleLevel Tip", "CPU heavy - some scaling may be delayed to avoid stutter" });

	page->Setting(&g_Config.bTexDeposterize).EnabledFunc([]() {
		return !UsingHardwareTextureScaling();
	}).Hint({ I18NCat::GRAPHICS, "Deposterize Tip", "Fixes visual banding glitches in upscaled textures" });

	page->Header("Texture Filtering");

	page->Setting(&g_Config.iAnisotropyLevel).Disabled(&g_Config.bSoftwareRendering);
	page->Setting(&g_Config.iTexFiltering).Disabled(&g_Config.bSoftwareRendering);
	page->Setting(&g_Config.bSmart2DTexFiltering).Disabled(&g_Config.bSoftwareRendering);

#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(IOS)
	bool showCardboardSettings = deviceType != DEVICE_TYPE_VR;
#else
	// If you enabled it through the ini, you can see this. Useful for testing.
	bool showCardboardSettings = config.bEnableCardboardVR;
#endif
	// showCardboardSettings = true;  // for testing ONLY
	if (showCardboardSettings) {
		page->Header();
		page->Link({I18NCat::GRAPHICS, "Cardboard VR Settings"}, I18NCat::GRAPHICS, &BuildCardboardVRPage);
	}

	// On VR, the VR tab has the camera settings.
	if (deviceType != DEVICE_TYPE_VR) {
		page->Header("3D camera hacks");
		page->Setting(&g_Config.b3DCameraHacks);
		page->Setting(&g_Config.fFieldOfViewPercentage).LiveUpdate().Enabled(&g_Config.b3DCameraHacks).Hint({I18NCat::GRAPHICS, "FieldOfViewScaleHint", "Widens or narrows the 3D view. Objects near the edges may pop in, since games skip drawing what they think is off screen."});
		page->Setting(&g_Config.fProjectionAspectRatio).LiveUpdate().Enabled(&g_Config.b3DCameraHacks);
		page->Setting(&g_Config.fCameraDistance).LiveUpdate().Enabled(&g_Config.b3DCameraHacks);
		page->Setting(&g_Config.fCameraHeight).LiveUpdate().Enabled(&g_Config.b3DCameraHacks);
		page->Setting(&g_Config.fCameraSide).LiveUpdate().Enabled(&g_Config.b3DCameraHacks);
		page->Setting(&g_Config.fCameraPitch).LiveUpdate().Enabled(&g_Config.b3DCameraHacks);

		// Stereo rendering (multiview) is on Vulkan and Metal.
		if (draw->GetDeviceCaps().multiViewSupported) {
			page->Header();
			page->Link({I18NCat::GRAPHICS, "Stereo rendering"}, I18NCat::GRAPHICS, &BuildStereoPage).Image(ImageID("I_STEREO"));
		}
	}

	page->Header("Overlay Information");
	auto addStatusFlag = [page](ShowStatusFlags flag, const char *text) {
		page->Custom(text, [flag, text](UI::ViewGroup *parent) -> UI::View * {
			return parent->Add(new BitCheckBox(&g_Config.iShowStatusFlags, (int)flag, T(I18NCat::GRAPHICS, text)));
		});
	};
	addStatusFlag(ShowStatusFlags::FPS_COUNTER, "FPS Counter");
	addStatusFlag(ShowStatusFlags::SPEED_COUNTER, "Speed");
	if (System_GetPropertyBool(SYSPROP_CAN_READ_BATTERY_PERCENTAGE)) {
		addStatusFlag(ShowStatusFlags::BATTERY_PERCENT, "Battery %");
	}
	addStatusFlag(ShowStatusFlags::TIME, "Time");

	page->Header();
	page->Custom({ I18NCat::DEVELOPER, "Debug overlay" }, [host](UI::ViewGroup *parent) -> UI::View * {
		AddOverlayList(parent, host->PageScreenManager());
		return parent->GetViewByIndex(parent->GetNumSubviews() - 1);
	});
}
