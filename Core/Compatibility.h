// Copyright (c) 2015- PPSSPP Project.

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

#include <string>
#include <vector>
#include <cstdint>
#include <set>

// compat.ini's ID for every PS1 game: they're all run by the firmware's same PS1 emulator. In the
// usual letters-and-digits form, so it parses like any other ID.
constexpr const char *POPS_COMPAT_ID = "POPS00000";

// Compatibility flags are controlled by assets/compat.ini.
// Alternatively, if PSP/System/compat.ini exists, it is merged on top, to enable editing
// the file on Android for tests.
//
// This file is not meant to be user-editable, although is kept as a separate ini
// file instead of compiled into the code for debugging purposes.
//
// The uses cases are strict:
//   * Enable fixes for things we can't reasonably emulate without completely ruining
//     performance for other games, such as the screen copies in Dangan Ronpa
//   * Disabling accuracy features like 16-bit depth rounding, when we can't seem to
//     implement them at all in a 100% compatible way
//   * Emergency game-specific compatibility fixes before releases, such as the GTA
//     music problem where every attempted fix has reduced compatibility with other games
//   * Enable "unsafe" performance optimizations that some games can tolerate and
//     others cannot. We do not currently have any of those.
//
// This functionality should NOT be used for any of the following:
//   * Cheats
//   * Fun hacks, like enlarged heads or whatever
//   * Fixing general compatibility issues. First try to find a general solution. Try hard.
//
// We already have the Action Replay-based cheat system for such use cases.

// TODO: Turn into bitfield for smaller mem footprint.
// A framebuffer at a fixed address and size, from compat.ini as "address,width,height" (address in hex).
struct CompatFramebuffer {
	uint32_t address;
	int width;
	int height;
};

struct CompatFlags {
	bool VertexDepthRounding;
	bool PixelDepthRounding;
	bool ClearToRAM;
	bool Force04154000Download;
	bool DrawSyncEatCycles;
	bool DrawSyncInstant;
	bool FakeMipmapChange;
	bool RequireBufferedRendering;
	bool RequireBlockTransfer;
	bool RequireDefaultCPUClock;
	bool MGS2AcidHack;
	bool SonicRivalsHack;
	bool TiledDepalHack;
	bool BlockTransferAllowCreateFB;
	bool IntraVRAMBlockTransferAllowCreateFB;
	bool YugiohSaveFix;
	bool ForceUMDDelay;
	bool ForceMax60FPS;
	bool GoWFramerateHack60;
	bool FramerateHack30;
	bool LimitFrameRateTo30;
	bool LimitFrameRateTo30InAdhoc;
	bool HideISOFiles;
	bool ForceSoftwareRenderer;
	bool DarkStalkersPresentHack;
	bool ReportSmallMemstick;
	bool MemstickFixedFree;
	bool DateLimited;
	bool DisableFirstFrameReadback;
	bool MpegAvcWarmUp;
	bool BlueToAlpha;
	bool NoBlueToAlphaWithFetch;
	bool CenteredLines;
	bool ZZT3SelectHack;
	bool AllowLargeFBTextureOffsets;
	bool AtracLoopHack;
	bool DeswizzleDepth;
	bool SplitFramebufferMargin;
	bool ForceLowerResolutionForEffectsOn;
	bool ForceLowerResolutionForEffectsOff;
	bool AllowDownloadCLUT;
	bool NearestFilteringOnFramebufferCreate;
	bool EnglishOrJapaneseOnly;
	bool OldAdrenoPixelDepthRoundingGL;
	bool ForceCircleButtonConfirm;
	bool DisallowFramebufferAtOffset;
	bool RockmanDash2SoundFix;
	bool ReadbackDepth;
	bool BlockTransferDepth;
	bool DaxterRotatedAnalogStick;
	bool ForceMaxDepthResolution;
	bool LoadCLUTFromCurrentFrameOnly;
	bool ForceUMDReadSpeed;
	bool KernelGetSystemTimeLowEatMoreCycles;
	bool TacticsOgreEliminateDebugReadback;
	bool FramebufferAllowLargeVerticalOffset;
	bool DisableMemcpySlicing;
	bool ForceEnableGPUReadback;
	bool UseFFMPEGFindStreamInfo;
	bool SoftwareRasterDepth;
	bool DepthRasterNoCallbackWait;
	bool DisableHLESceFont;
	bool ForceHLEPsmf;
	bool SaveStatesNotRecommended;
	bool MsgDialogAutoStatus;
	bool NullPageValid;
	bool DetectDestBlendSquared;
	bool BoostExactFramebufferMatch;
	bool PersistentFramebuffers;
	bool FileCreatedTimeHack;
	bool FastEmulatedGPU;
	bool CorrectCullAfterClip;
	bool ScreenLinearColors;
	bool HideOtherGamesSaveData;
	float SpriteBorderFix;
	bool TextureCLUTInShader;
	bool DisableRangeCulling;
	bool BlockTransferReadbackSmall;
	bool SelfTextureCopyTracksDraws;
	bool SelfTextureShareCopy;
	bool SnapVertexXY;
	bool TruncateBilinear;
	bool DepthCLUTIntoHalves;
	bool AccurateSplines;
	bool ReadbackShadow;
	bool ColorPickingDrawSyncReadback;
	bool SeparateLogicOpDraws;
	bool SnapHalfPixelSprites;
	bool MatchingCancelUnknownTargetSucceeds;
	bool MatchingStartUnknownIdSucceeds;
	CompatFramebuffer FixedFramebuffer;
	uint32_t NativeResolutionFramebuffer;
	bool RtcActualSystemClock; // software that can handle RTC rewinds and is cosmetically affected by a based clock
	bool NoForcedNearestOnFramebuffers;
};

struct VRCompat {
	bool ForceFlatScreen;
	bool IdentityViewHack;
	int MirroringVariant;
	bool ProjectionHack;
	bool Skyplane;
	float UnitsPerMeter;
};

class IniFile;

class Compatibility {
public:
	Compatibility() {
		Clear();
	}

	// Flags enforced read-only through const. Only way to change them is to load assets/compat.ini.
	const CompatFlags &flags() const { return flags_; }

	const VRCompat &vrCompat() const { return vrCompat_; }

	void Load(const std::string &gameID);
	// compatvr.ini, for the game Load() was given. Load() does it on VR; the 3D camera hacks call this
	// when they're turned on. Does nothing after the first time.
	void LoadVR();
	// No flags at all.
	void Clear();

	const std::string &GetActiveFlagsString() const {
		return activeList_;
	}
	const std::vector<std::string> &filesLoaded() const { return filesLoaded_; }


private:
	void CheckSettings(IniFile &iniFile, const std::string &gameID);
	void CheckVRSettings(IniFile &iniFile, const std::string &gameID);
	void CheckSetting(IniFile &iniFile, const std::string &gameID, const char *option, bool *flag);
	void CheckSetting(IniFile &iniFile, const std::string &gameID, const char *option, float *value);
	void CheckSetting(IniFile &iniFile, const std::string &gameID, const char *option, int *value);
	void CheckSetting(IniFile &iniFile, const std::string &gameID, const char *option, CompatFramebuffer *value);
	// A VRAM address, in hex.
	void CheckSetting(IniFile &iniFile, const std::string &gameID, const char *option, uint32_t *address);

	CompatFlags flags_{};
	VRCompat vrCompat_{};
	std::string gameID_;
	bool vrLoaded_ = false;
	std::set<std::string> ignored_;
	std::string activeList_;
	std::vector<std::string> filesLoaded_;
};
