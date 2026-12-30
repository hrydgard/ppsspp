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

#pragma once

#include <cstdint>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#ifndef _MSC_VER
#include <strings.h>
#endif
#include "Common/Common.h"
#include "Common/CommonFuncs.h"

struct ConfigBlock {
	virtual ~ConfigBlock() = default;
	virtual bool CanResetToDefault() const { return false; }
	// If a block returns false here (like Config itself does), resetting to default will happen by the old per-setting mechanism.
	virtual bool ResetToDefault(std::string_view blockName) { return false; }
	// For blocks that can reset themselves: a new block with the defaults of the named one, to read defaults from.
	virtual std::unique_ptr<ConfigBlock> NewDefault(std::string_view blockName) const { return nullptr; }
	virtual size_t Size() const { return sizeof(ConfigBlock); }  // For sanity checks
};

constexpr int PSP_MODEL_FAT = 0;
constexpr int PSP_MODEL_SLIM = 1;
constexpr int PSP_DEFAULT_FIRMWARE = 660;
// Where the UI's sounds come from. The firmware ones need an installed firmware dump; without one,
// PPSSPP's are used.
// (Not "PPSSPP": libretro builds define that as a macro.)
enum class UISoundStyle {
	BUILTIN = 0,   // PPSSPP's own.
	FIRMWARE = 1,  // The XMB's, in our menus and in the system dialogs in games, as on a PSP.
};

// How the HOME button's quit screen looks. The firmware look needs an installed firmware dump.
enum class HomeScreenStyle {
	BUILTIN = 0,  // PPSSPP's own.
	FIRMWARE = 1,
};

constexpr int VOLUME_OFF = 0;
constexpr int VOLUME_FULL = 10;
constexpr int VOLUMEHI_FULL = 100;  // for newer volume params. will convert them all later
constexpr int AUDIOSAMPLES_MIN = 0;
constexpr int AUDIOSAMPLES_MAX = 2048;
constexpr float NO_DEFAULT_FLOAT = -1000000.0f;
constexpr int NO_DEFAULT_INT = -1000000;

// This matches exactly the old shift-based curve.
float Volume10ToMultiplier(int volume);

// NOTE: This is used for new volume parameters.
// It uses a more intuitive-feeling curve.
float Volume100ToMultiplier(int volume);

// Used for migration from the old settings.
int MultiplierToVolume100(float multiplier);

float UIScaleFactorToMultiplier(int factor);

struct ConfigTouchPos {
	float x = -1.0f;
	float y = -1.0f;
	float scale = 1.0f;
	// Note: Show is not used for all settings.
	bool show = true;
};

struct ConfigCustomButton {
	uint64_t key;
	int image;
	int shape;
	bool toggle;
	bool repeat;
};

enum class CPUCore {
	INTERPRETER = 0,
	JIT = 1,
	IR_INTERPRETER = 2,
	JIT_IR = 3,
};

enum class AdhocServerRelayMode {
	Auto = 0,
	AlwaysOn = 1,
	AlwaysOff = 2,
};

enum {
	ROTATION_AUTO = 0,
	ROTATION_LOCKED_HORIZONTAL = 1,
	ROTATION_LOCKED_VERTICAL = 2,
	ROTATION_LOCKED_HORIZONTAL180 = 3,
	ROTATION_LOCKED_VERTICAL180 = 4,  // Deprecated
	ROTATION_AUTO_HORIZONTAL = 5,     // Un-deprecated again
};

enum TextureFiltering {
	TEX_FILTER_AUTO = 1,
	TEX_FILTER_FORCE_NEAREST = 2,
	TEX_FILTER_FORCE_LINEAR = 3,
	TEX_FILTER_AUTO_MAX_QUALITY = 4,
};

// Can't be named WindowState due to collision with SDL.
enum class WindowSizeState {
	Normal = 0,
	Minimized = 1,
	Maximized = 2,
};

enum ReplacementTextureLoadSpeed {
	SLOW = 0,
	MEDIUM = 1,
	FAST = 2,
	INSTANT = 3,
};

enum BufferFilter {
	SCALE_LINEAR = 1,
	SCALE_NEAREST = 2,
};

enum class ScreenshotMode {
	FinalOutput = 0,
	GameImage = 1,
};

// Software is not among these because it will have one of these perform the blit to display.
enum class GPUBackend {
	OPENGL = 0,
	DIRECT3D11 = 2,
	VULKAN = 3,
	METAL = 4,
};

// What an external display (a TV) shows, where the platform lets us choose. See docs/multi-swapchain.md.
enum class ExternalDisplayMode {
	SHOW_GAME = 0,  // The game, with the controls and the menus on the device. Needs Metal or Vulkan.
	MIRROR = 1,  // We leave the display alone, so it shows whatever the system puts there (the phone's screen, mostly).
};

enum class DepthRasterMode {
	DEFAULT = 0,
	LOW_QUALITY = 1,
	OFF = 2,
	FORCE_ON = 3,
};

enum class AudioSyncMode {
	GRANULAR = 0,
	CLASSIC_PITCH = 1,
};

enum class AndroidAudioApi {
	AAUDIO = 0,
	OPENSLES = 1,
};

// TODO: We can make this more fine-grained.
enum class RestoreSettingsBits : int {
	SETTINGS = 1,
	CONTROLS = 2,
	RECENT = 4,
};
ENUM_CLASS_BITOPS(RestoreSettingsBits);

// Modules that are candidates for disabling HLE of, and just running the modules directly.
enum class DisableHLEFlags : int {
	sceFont = (1 << 0),
	sceAtrac = (1 << 1),
	scePsmf = (1 << 2),
	scePsmfPlayer = (1 << 3),
	sceMpeg = (1 << 4),
	sceMp3 = (1 << 5),
	sceParseHttp = (1 << 6),
	sceCcc = (1 << 7),  // character conversion library.
	// Swaps in flash0:/kd/libmp4.prx and mp4msv.prx, which then decode through our sceAudiocodec.
	sceMp4 = (1 << 8),
	// Small leaf libraries games carry on the disc themselves - see AlwaysDisableHLEFlags. None of
	// them is provided in any firmware version.
	sceDeflt = (1 << 9),
	sceAdler = (1 << 10),
	sceMd5 = (1 << 11),
	sceSha256 = (1 << 12),
	sceMt19937 = (1 << 13),
	sceSfmt19937 = (1 << 14),
	sceHeap = (1 << 15),
	sceParseUri = (1 << 16),
	// Runs flash0:/kd/pspnet_adhoc_discover.prx on top of our adhocctl. For checking our HLE against.
	sceNetAdhocDiscover = (1 << 17),
	// libaac.prx, which decodes through our sceAudiocodec like libmp3.prx.
	sceAac = (1 << 18),
	Count = 19,
	// TODO: Some of the networking libraries may be interesting candidates, like HTTP.
};
ENUM_CLASS_BITOPS(DisableHLEFlags);

std::string GPUBackendToString(GPUBackend backend);
GPUBackend GPUBackendFromString(std::string_view backend);

// For iIOTimingMethod.
enum IOTimingMethods {
	IOTIMING_FAST = 0,
	IOTIMING_HOST = 1,
	IOTIMING_REALISTIC = 2,
	IOTIMING_UMDSLOWREALISTIC = 3,
};

enum class ExceptionAction {
	Default = 0,  // Obey the value of "Ignore bad memory accesses" (that corresponds to Ignore vs Crash)
	Ignore = 1,
	Log = 2,  // Ignore, but log details
	Break = 3, // Break execution in the PPSSPP debuggers
};

enum class AutoLoadSaveState {
	OFF = 0,
	OLDEST = 1,
	NEWEST = 2,
};

enum class FastForwardMode {
	CONTINUOUS = 0,
	SKIP_FLIP = 2,
};

enum class BackgroundAnimation {
	OFF = 0,
	FLOATING_SYMBOLS = 1,
	RECENT_GAMES = 2,
	WAVE = 3,
	MOVING_BACKGROUND = 4,
	BOUNCING_ICON = 5,
	FLOATING_SYMBOLS_COLORED = 6,
};

// iOS only
enum class AppSwitchMode {
	SINGLE_SWIPE_NO_INDICATOR = 0,
	DOUBLE_SWIPE_INDICATOR = 1,
};

// for Config.iShowStatusFlags
enum class ShowStatusFlags {
	FPS_COUNTER = 1 << 1,
	SPEED_COUNTER = 1 << 2,
	BATTERY_PERCENT = 1 << 3,
	TIME = 1 << 4,
};

enum class DumpFileType {
	EBOOT = (1 << 0),
	PRX = (1 << 1),
	Atrac3 = (1 << 2),
	PBP_ISO = (1 << 3),
};
ENUM_CLASS_BITOPS(DumpFileType);

// for iTiltInputType
enum TiltTypes {
	TILT_NULL = 0,
	TILT_ANALOG,
	TILT_DPAD,
	TILT_ACTION_BUTTON,
	TILT_TRIGGER_BUTTONS,
	TILT_ANALOG_RIGHT,
};

inline bool TiltTypeIsAnalog(int type) {
	return type == TILT_ANALOG || type == TILT_ANALOG_RIGHT;
}

enum class ScreenEdgePosition {
	BOTTOM_LEFT = 0,
	BOTTOM_CENTER = 1,
	BOTTOM_RIGHT = 2,
	TOP_LEFT = 3,
	TOP_CENTER = 4,
	TOP_RIGHT = 5,
	CENTER_LEFT = 6,
	CENTER_RIGHT = 7,
	CENTER = 8,  // Used for REALLY important messages! Not RetroAchievements notifications.
	VALUE_COUNT,
};

enum class DebugOverlay : int {
	OFF,
	DEBUG_STATS,
	FRAME_GRAPH,
	FRAME_TIMING,
	FRAME_PROFILE,  // Draws nothing in builds without USE_PROFILER.
	CONTROL,
	Audio,
	GPU_PROFILE,
	GPU_ALLOCATOR,
	FRAMEBUFFER_LIST,
	JIT_STATS,
};

enum class FrameRateLimit30 : int {
	AUTO = 0,  // Games with the LimitFrameRateTo30 compat flag.
	ALWAYS = 1,
	OFF = 2,
};

// Android-only for now
enum class DisplayFramerateMode : int {
	DEFAULT,
	REQUEST_60HZ,
	FORCE_60HZ_METHOD1,
	FORCE_60HZ_METHOD2,
};

enum class SkipGPUReadbackMode : int {
	NO_SKIP,
	SKIP,
	COPY_TO_TEXTURE,
};

enum class StereoscopyMode : int {
	ANAGLYPH,
	HALF_SBS,
	FULL_SBS,
	HALF_TAB,
	FULL_TAB,
	DISPLAY_XR = 5,  // Android output; also used by the shared presentation layout.
	ROW_INTERLEAVED = 6,
	COLUMN_INTERLEAVED = 7,
};

enum class StereoscopyDominantEye : int {
	NONE,
	LEFT,
	RIGHT,
};

enum class StereoscopyUIDetection : int {
	OFF,
	SAFE,
	ADVANCED,
};

// Where the in-game stereoscopy overlay goes, in each eye.
enum class StereoscopyOverlayPosition : int {
	LEFT,
	RIGHT,
	TOP,
	BOTTOM,
};

enum class RemoteISOShareType : int {
	RECENT,
	LOCAL_FOLDER,
};

// Where the disc images in the XMB's game list come from.
enum class XmbDiscImageSource : int {
	OFF = 0,
	CURRENT_FOLDER = 1,  // Config::currentDirectory
	MEMSTICK_ISO = 2,  // ms0:/ISO, like custom firmware
};

enum class GameBrowserViewMode : int {
	GRID = 0,
	LIST = 1,  // XMB-style, with full size icons and the ICON1.PMF video. Old configs may have 2 (the large list) here.
};

// Which stick a gesture zone's analog stick gesture drives.
enum class AnalogGestureStick : int {
	OFF = 0,
	LEFT = 1,
	RIGHT = 2,
};
