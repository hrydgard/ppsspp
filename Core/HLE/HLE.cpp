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

#include <cstdarg>
#include <map>
#include <vector>
#include <string>

#include "Common/Math/CrossSIMD.h"

#include "Common/File/FileUtil.h"
#include "Common/Data/Text/I18n.h"
#include "Common/System/OSD.h"
#include "Common/Profiler/Profiler.h"

#include "Common/Log.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/StringUtils.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/MemMapHelpers.h"
#include "Core/Reporting.h"
#include "Core/System.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/Util/PSARUnpack.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/MIPSCodeUtils.h"
#include "Core/HLE/HLETables.h"
#include "Core/HLE/ErrorCodes.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceKernelInterrupt.h"
#include "Core/HLE/sceKernelModule.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HLE/sceFont.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/HDRemaster.h"
#include "Core/HLE/HLE.h"

#if PPSSPP_PLATFORM(SWITCH)
// Defined in Misc.cpp
extern size_t strnlen(const char *s, size_t maxlen);
#endif // PPSSPP_PLATFORM(SWITCH)

enum
{
	// Do nothing after the syscall.
	HLE_AFTER_NOTHING           = 0x00,
	// Reschedule immediately after the syscall.
	HLE_AFTER_RESCHED           = 0x01,
	// Call current thread's callbacks after the syscall.
	HLE_AFTER_CURRENT_CALLBACKS = 0x02,
	// Reschedule and process current thread's callbacks after the syscall.
	HLE_AFTER_RESCHED_CALLBACKS = 0x08,
	// Run interrupts (and probably reschedule) after the syscall.
	HLE_AFTER_RUN_INTERRUPTS    = 0x10,
	// Switch to CORE_STEPPING after the syscall (for debugging.)
	HLE_AFTER_DEBUG_BREAK       = 0x20,
	// Don't fill temp regs with 0xDEADBEEF.
	HLE_AFTER_SKIP_DEADBEEF     = 0x40,
	// Execute pending mips calls.
	HLE_AFTER_QUEUED_CALLS      = 0x80,
	// Call CoreTiming::ForceCheck
	HLE_AFTER_CORETIMING_FORCE_CHECK = 0x100,
	// Split syscall over GE execution
	HLE_SPLIT_SYSCALL_OVER_GE = 0x200,
	HLE_SPLIT_SYSCALL_PART2 = 0x400,
	// A hook asked for a vblank wait, see hleWaitVblanksAfterNextSyscall().
	HLE_AFTER_PENDING_VBLANK_WAIT = 0x800,
};

static std::vector<HLEModule> moduleDB;
static int delayedResultEvent = -1;
static int hleAfterSyscall = HLE_AFTER_NOTHING;
static const char *hleAfterSyscallReschedReason;
static SceUID pendingVblankWaitThread = 0;
static int pendingVblankWaits = 0;

#define MAX_SYSCALL_RECURSION 16

// Keep track of syscalls in flight. Note that they can call each other! But they'll have to use hleCall<>.
static const HLEFunction *g_stack[MAX_SYSCALL_RECURSION];
u32 g_syscallPC;
int g_stackSize;

static int g_idleOp;

// Split syscall support. NOTE: This needs to be saved in DoState somehow!
static int splitSyscallEatCycles = 0;

// Stats
static double hleSteppingTime = 0.0;
static double hleFlipTime = 0.0;

struct HLEMipsCallInfo {
	u32 func;
	PSPAction *action;
	std::vector<u32> args;
};

struct HLEMipsCallStack {
	u32_le nextOff;
	union {
		struct {
			u32_le func;
			u32_le actionIndex;
			u32_le argc;
		};
		struct {
			u32_le ra;
			u32_le v0;
			u32_le v1;
		};
	};
};

// No need to save state, always flushed at a syscall end.
static std::vector<HLEMipsCallInfo> enqueuedMipsCalls;
// Does need to be saved, referenced by the stack and owned.
static std::vector<PSPAction *> mipsCallActions;

// Modules that games try to load from disk, that we should not load normally. Instead we just HLE hook them.
// TODO: Merge with moduleDB?
static const HLEModuleMeta g_moduleMeta[] = {
	{"sceATRAC3plus_Library", "sceAtrac3plus", DisableHLEFlags::sceAtrac},
	{"sceFont_Library", "sceLibFont", DisableHLEFlags::sceFont},
	{"SceFont_Library", "sceLibFont", DisableHLEFlags::sceFont},
	{"SceFont_Library", "sceLibFttt", DisableHLEFlags::sceFont},
	{"SceHttp_Library", "sceHttp"},
	{"sceMpeg_library", "sceMpeg", DisableHLEFlags::sceMpeg},
	{"sceMp3_Library", "sceMp3", DisableHLEFlags::sceMp3},
	{"sceAac_Library", "sceAac", DisableHLEFlags::sceAac},
	{"sceNetAdhocctl_Library"},
	{"sceNetAdhocDownload_Library"},
	{"sceNetAdhocDiscover_Library", "sceNetAdhocDiscover", DisableHLEFlags::sceNetAdhocDiscover},
	{"sceNetAdhocMatching_Library"},
	{"sceNetApDialogDummy_Library"},
	{"sceNetAdhoc_Library"},
	{"sceNetApctl_Library"},
	{"sceNetInet_Library"},
	{"sceNetResolver_Library"},
	{"sceNet_Library"},
	{"sceNetAdhoc_Library"},
	{"sceNetAdhocAuth_Service"},
	{"sceNetAdhocctl_Library"},
	{"sceNetIfhandle_Service"},
	{"sceSsl_Module"},
	{"sceMemab"},  // Underlying AdHoc crypto library
	{"sceAvcodec_driver"},
	{"sceAudiocodec_Driver"},
	{"sceAudiocodec"},
	{"sceVideocodec_Driver"},
	{"sceVideocodec"},
	{"sceMpegbase_Driver"},
	{"sceMpegbase"},
	{"scePsmf_library", "scePsmf", DisableHLEFlags::scePsmf},
	{"scePsmfP_library", "scePsmfPlayer", DisableHLEFlags::scePsmfPlayer},
	{"scePsmfPlayer", "scePsmfPlayer", DisableHLEFlags::scePsmfPlayer},
	{"sceSAScore", "sceSasCore"},
	{"sceCcc_Library", "sceCcc", DisableHLEFlags::sceCcc},
	// libmp4.prx needs 41 functions from mp4msv.prx, so the two only make sense swapped together.
	{"sceMp4_library", "sceMp4", DisableHLEFlags::sceMp4},
	{"mp4msv_module", "mp4msv", DisableHLEFlags::sceMp4},
	{"SceParseHTTPheader_Library", "sceParseHttp", DisableHLEFlags::sceParseHttp},
	{"SceParseURI_Library", "sceParseUri", DisableHLEFlags::sceParseUri},
	// Dependency-free libraries games carry on the disc (never loaded from firmware).
	{"sceDEFLATE_Library", "sceDeflt", DisableHLEFlags::sceDeflt},
	{"sceADLER32_Library", "sceAdler", DisableHLEFlags::sceAdler},
	{"sceMD5_Library", "sceMd5", DisableHLEFlags::sceMd5},
	{"sceSHA256_Library", "sceSha256", DisableHLEFlags::sceSha256},
	{"sceMT19937_Library", "sceMt19937", DisableHLEFlags::sceMt19937},
	{"sceSfmt19937_Library", "sceSfmt19937", DisableHLEFlags::sceSfmt19937},
	// sceHeap imports only Kernel_Library and ThreadManForUser.
	{"sceHeap_Library", "sceHeap", DisableHLEFlags::sceHeap},
	// Guessing these names
	{"sceJpeg", "sceJpeg"},
	{"sceJpeg_library", "sceJpeg"},
	{"sceJpeg_Library", "sceJpeg"},
};

const HLEModuleMeta *GetHLEModuleMeta(std::string_view modname) {
	for (size_t i = 0; i < ARRAY_SIZE(g_moduleMeta); i++) {
		if (equalsNoCase(modname, g_moduleMeta[i].modname)) {
			return &g_moduleMeta[i];
		}
	}
	return nullptr;
}

const HLEModuleMeta *GetHLEModuleMetaByFlag(DisableHLEFlags flag) {
	for (size_t i = 0; i < ARRAY_SIZE(g_moduleMeta); i++) {
		if (g_moduleMeta[i].disableFlag == flag) {
			return &g_moduleMeta[i];
		}
	}
	return nullptr;
}

const HLEModuleMeta *GetHLEModuleMetaByImport(std::string_view importModuleName) {
	for (size_t i = 0; i < ARRAY_SIZE(g_moduleMeta); i++) {
		if (g_moduleMeta[i].importName && equalsNoCase(importModuleName, g_moduleMeta[i].importName)) {
			return &g_moduleMeta[i];
		}
	}
	return nullptr;
}

DisableHLEFlags AlwaysDisableHLEFlags() {
	// Once a module seems stable to load properly, we'll graduate it here.
	// This will hide the checkbox in Developer Settings, too.
	//
	// PSMF testing issue: #20200
	// sceCcc is simply a character conversion library, zero deps. If available we just load it.
	// sceDeflt is zip format decompression.
	// sceSmft19937 and sceMt19937 are random number generation.
	// sceAdler, sceSha256, sceMd5 are hashes.
	// sceHeap is a memory allocator wrapper.
	//
	// All these are found in game discs, and are basically dependency-less libraries that we
	// can just run as-is, no need for HLE. Games always ship these if they use them.
	//
	// sceFont is on the disc like the others, but stays HLE by default. The real one allocates different
	// amounts from the game than our HLE, which moves the game's later allocations and breaks cheats and
	// RetroAchievements made with the HLE (Gran Turismo, #23320). Games that need the real one are listed
	// under DisableHLESceFont in compat.ini.
	//
	// sceParseUri and sceParseHttp are not here - those two are also in the firmware, and
	// sceUtility can load them (modules 0x103 and 0x104), so unlike the rest a game may import them
	// without carrying a copy.
	//
	// sceMpeg and sceMp4 are video, and unlike the rest above they need a module we may not have -
	// sceMp4's two are firmware-only. HLECheckModuleAvailability takes the flag back off when the
	// module isn't there, as it does for sceFont's fonts.
	return DisableHLEFlags::scePsmf | DisableHLEFlags::scePsmfPlayer | DisableHLEFlags::sceCcc |
		DisableHLEFlags::sceDeflt | DisableHLEFlags::sceAdler | DisableHLEFlags::sceMd5 |
		DisableHLEFlags::sceSha256 | DisableHLEFlags::sceMt19937 | DisableHLEFlags::sceSfmt19937 |
		DisableHLEFlags::sceHeap | DisableHLEFlags::sceMpeg | DisableHLEFlags::sceMp4;
}

// Which modules we're HLE-ing is part of the machine's state, not a live setting: it's decided
// when each module is loaded, and the syscall stubs written into memory then are what a savestate
// captures. So latch it on the first use after boot, save it in the state, and restore it on load
// - otherwise a state made on one side of the boundary gets its imports re-resolved against the
// other, and every call into the module lands on an unresolved stub. Changing the setting takes
// effect on the next boot, which is the only point it could have taken effect anyway.
static DisableHLEFlags g_effectiveDisableHLE;
static bool g_disableHLELatched;

// Flags the user asked for that we can't honour this boot, because the firmware modules they
// need aren't in the NAND directory. Subtracted in ComputeDisableHLEFlags so that a missing dump
// leaves the HLE in place rather than handing the game unresolved imports, which is much worse
// than our stubs. Recomputed per boot, since the dump can appear between runs.
static DisableHLEFlags g_unavailableDisableFlags = (DisableHLEFlags)0;

// Process compat flags.
static DisableHLEFlags ComputeDisableHLEFlags(DisableHLEFlags alwaysDisabled = AlwaysDisableHLEFlags()) {
	DisableHLEFlags flags = (DisableHLEFlags)g_Config.iDisableHLE | alwaysDisabled;
	if (PSP_CoreParameter().compat.flags().DisableHLESceFont) {
		flags |= DisableHLEFlags::sceFont;
	}
	flags &= ~(DisableHLEFlags)g_Config.iForceEnableHLE;
	// Anything whose firmware module isn't actually present stays HLE'd.
	flags &= ~g_unavailableDisableFlags;

	// Our psmf and psmfPlayer HLE plays video by calling our sceMpeg HLE, so it has nothing to talk
	// to when the real mpeg.prx is running: the player sits in "not yet playing" forever and no
	// frame ever comes out. The two have to be on the same side, and since sceMpeg is the one we
	// now run for real by default, this compat flag gives way to it.
	//
	// Last, so it sees what sceMpeg actually ended up as rather than what was asked for - without a
	// module to run, sceMpeg is back on HLE and the flag means what it always did.
	if (PSP_CoreParameter().compat.flags().ForceHLEPsmf && !(flags & DisableHLEFlags::sceMpeg)) {
		flags &= ~(DisableHLEFlags::scePsmf | DisableHLEFlags::scePsmfPlayer);
	}
	return flags;
}

static DisableHLEFlags GetDisableHLEFlags() {
	if (!g_disableHLELatched) {
		g_effectiveDisableHLE = ComputeDisableHLEFlags();
		g_disableHLELatched = true;
	}
	return g_effectiveDisableHLE;
}

DisableHLEFlags GetEffectiveDisableHLEFlags() {
	return GetDisableHLEFlags();
}

bool HLEFallBackToHLE(DisableHLEFlags flag) {
	if (!(GetDisableHLEFlags() & flag)) {
		return false;
	}
	// The latched flags are what a savestate records, so a state made after this restores the HLE too.
	g_effectiveDisableHLE &= ~flag;
	for (size_t i = 0; i < ARRAY_SIZE(g_moduleMeta); i++) {
		if (g_moduleMeta[i].disableFlag == flag && g_moduleMeta[i].importName) {
			KernelReimportLibrary(g_moduleMeta[i].importName);
		}
	}
	return true;
}

// Note: name is the modname from prx, not the export module name!
// See SetForceRealModuleLoads.
static bool g_forceRealModuleLoads = false;

void SetForceRealModuleLoads(bool force) {
	g_forceRealModuleLoads = force;
}

bool ShouldHLEModule(std::string_view modname, bool *wasDisabledManually) {
	if (g_forceRealModuleLoads) {
		if (wasDisabledManually) {
			*wasDisabledManually = false;
		}
		return false;
	}
	if (wasDisabledManually) {
		*wasDisabledManually = false;
	}
	const HLEModuleMeta *meta = GetHLEModuleMeta(modname);
	if (!meta) {
		return false;
	}

	bool disabled = meta->disableFlag & GetDisableHLEFlags();
	if (disabled) {
		if (wasDisabledManually) {
			// We don't show notifications if a flag has "graduated", or was set by compat.ini.
			if (((DisableHLEFlags)g_Config.iDisableHLE & meta->disableFlag) && !(meta->disableFlag & AlwaysDisableHLEFlags())) {
				*wasDisabledManually = true;
			}
		}
		return false;
	}
	return true;
}

bool ShouldHLEModuleByImportName(std::string_view name) {
	// Check our special metadata lookup. Should probably be merged with the main one.
	const HLEModuleMeta *meta = GetHLEModuleMetaByImport(name);
	if (meta) {
		bool disabled = meta->disableFlag & GetDisableHLEFlags();
		return !disabled;
	}

	// Otherwise, just fall back to the regular db. If it's in there, we should HLE it.
	return GetHLEModuleByName(name) != nullptr;
}

static void hleDelayResultFinish(u64 userdata, int cycleslate) {
	u32 error;
	SceUID threadID = (SceUID) userdata;
	SceUID verify = __KernelGetWaitID(threadID, WAITTYPE_HLEDELAY, error);
	// The top 32 bits of userdata are the top 32 bits of the 64 bit result.
	// We can't just put it all in userdata because we need to know the threadID...
	u64 result = (userdata & 0xFFFFFFFF00000000ULL) | __KernelGetWaitValue(threadID, error);

	if (error == 0 && verify == 1) {
		__KernelResumeThreadFromWait(threadID, result);
		__KernelReSchedule("woke from hle delay");
	}
	else
		WARN_LOG(Log::HLE, "Someone else woke up HLE-blocked thread %d?", threadID);
}

// Which files need to be present for a disable-hle-flag to be honoured.
//
// Two shapes end up here. sceMp4 because libmp4.prx and mp4msv.prx are firmware libraries no game
// ships, so without firmware there is nothing to run at all. sceFont because the module is on the
// disc like any other but reads its fonts from flash0:/font with nothing to fall back on. Either
// way the HLE is the only thing that can serve, so the flag comes off.
//
// sceMpeg can come from either place: some discs carry their own mpeg.prx (Death Jr. loads
// PSP_GAME/USRDIR/MODULES/MPEG.PRX) and don't need the firmware at all. The choice has to be made
// here, before the game's imports are resolved, and getting it wrong leaves the game importing from
// a module that never loads - so when the firmware hasn't got one, look on the disc for one too.
//
// sceMp3 and sceAtrac aren't here because they're not on by default - the user asked for those
// specifically, and they warn at the point they would have loaded a module.

// Whether the disc carries its own copy of a module, for when the firmware doesn't have it. Only a
// filename match: reading each PRX to see what it exports would be the sure way, but the name is
// remarkably consistent, and guessing wrong here only costs us the real module.
//
// About a quarter of discs ship one, and in every case seen it is called mpeg.prx - but where it
// sits varies a great deal. PSP_GAME/USRDIR/MODULE and .../MODULES are the common ones, with
// KMODULE, PRX, AMODULE, DATA/MODULE, LAUNCHER/MODULE, PSP152 and plain USRDIR also turning up -
// and EACN/PRX/MODULE, which is five deep. Hence the generous depth.
static bool DiscHasModule(std::string_view filename) {
	struct Walker {
		std::string_view wanted;
		// Bounded so a disc laid out in some way nobody expected can't turn this into a long walk
		// during boot. Listing a directory is cheap - it reads the ISO's own records, not files -
		// so this is a lot of headroom over the handful of module directories a game really has.
		int budget = 10000;

		bool Search(const std::string &dir, int depth) {
			if (depth > 8 || budget <= 0) {
				return false;
			}
			std::vector<PSPFileInfo> entries = pspFileSystem.GetDirListing(dir);
			budget -= (int)entries.size();
			for (const PSPFileInfo &entry : entries) {
				if (entry.name == "." || entry.name == "..") {
					continue;
				}
				if (entry.type == FILETYPE_DIRECTORY) {
					if (Search(dir + entry.name + "/", depth + 1)) {
						return true;
					}
				} else if (equalsNoCase(entry.name, wanted)) {
					return true;
				}
			}
			return false;
		}
	};
	Walker walker{ filename };
	return walker.Search("disc0:/", 0);
}
// A game asks for a minimum firmware (PSP_SYSTEM_VER), and on a PSP running an older one it doesn't
// boot. Here it does, but the older firmware's modules can lack exports it imports: Monster Hunter
// Portable 3rd HD wants 6.36, and 5.55's mpeg.prx has no sceMpegAvcConvertToYuv420, so the intro
// is all green. Returns false only if an installed firmware says it's older than that.
static bool InstalledFirmwareNewEnough() {
	const int required = g_paramSFO.GetSystemVersion();
	if (required == 0) {
		return true;
	}
	InstalledFirmwareInfo installed;
	ReadInstalledFirmwareInfo(g_Config.nandRootDirectory, &installed, false);
	const int installedVersion = ParamSFOData::VersionToInt(installed.version);
	if (installedVersion == 0 || installedVersion >= required) {
		return true;
	}
	INFO_LOG(Log::HLE, "The game wants firmware %s, but %s is installed - its modules aren't used.",
		g_paramSFO.GetValueString("PSP_SYSTEM_VER").c_str(), installed.version.c_str());
	return false;
}

void HLECheckModuleAvailability() {
	g_unavailableDisableFlags = (DisableHLEFlags)0;

	const bool firmwareNewEnough = InstalledFirmwareNewEnough();

	// libfont.prx/sceFont is shipped on game discs but reads its fonts from flash0:/font and has
	// nothing to fall back on, so the fonts are required. Checked for every game, since the per-game
	// config that can ask for the real module isn't loaded yet.
	if (g_RemasterHLEFonts) {
		// Overrides the setting and the compat flag too.
		g_unavailableDisableFlags |= DisableHLEFlags::sceFont;
		INFO_LOG(Log::HLE, "This HD remaster needs the HLE sceFont and our fonts.");
	} else if (!NandFontsComplete()) {
		g_unavailableDisableFlags |= DisableHLEFlags::sceFont;
		INFO_LOG(Log::HLE, "flash0:/font doesn't have this firmware's fonts - the disc's sceFont can't be used.");
	}

	// Ask AlwaysDisableHLEFlags rather than the setting: these two are on by default now, so the
	// setting's bit is clear for almost everyone.
	//
	// No game ships the MP4 libraries and they only appear in firmware 6.00 and later, so an older
	// dump legitimately hasn't got them. Dropping the flag here doesn't rescue anything - our
	// sceMp4 HLE is very nearly all stubs - so without those files MP4 playback is simply not
	// available. Nothing is said about it here because almost nothing uses sceMp4, and a warning
	// every boot would be noise; NotifyLoadStatusMp4 says it instead, when something actually asks.
	if (AlwaysDisableHLEFlags() & DisableHLEFlags::sceMp4) {
		const Path kd = g_Config.nandRootDirectory / "flash0" / "kd";
		if (!firmwareNewEnough || !pspFileSystem.GetFileInfo("flash0:/kd/libmp4.prx").exists ||
			!pspFileSystem.GetFileInfo("flash0:/kd/mp4msv.prx").exists) {
			g_unavailableDisableFlags |= DisableHLEFlags::sceMp4;
			INFO_LOG(Log::HLE, "%s doesn't have libmp4.prx and mp4msv.prx - using the HLE sceMp4.",
				kd.c_str());
		}
	}

	// Nothing on screen for this one: the sceMpeg HLE is good enough that landing on it is not
	// something to interrupt the player over. Worth a line in the log, since it explains why a
	// video looks different from how it looks with the real module.
	if (AlwaysDisableHLEFlags() & DisableHLEFlags::sceMpeg) {
		// A copy on the disc is the one the game was made for, whatever the firmware.
		if ((!firmwareNewEnough || !pspFileSystem.GetFileInfo("flash0:/kd/mpeg.prx").exists) && !DiscHasModule("mpeg.prx")) {
			g_unavailableDisableFlags |= DisableHLEFlags::sceMpeg;
			WARN_LOG(Log::HLE, "No usable mpeg.prx in flash0:/kd or on the disc - using the HLE sceMpeg.");
		}
	}
}

DisableHLEFlags HLEGetUnavailableDisableFlags() {
	return g_unavailableDisableFlags;
}

void HLEInit() {
	RegisterAllModules();
	// Latched lazily rather than here: the compat flags this depends on aren't loaded yet.
	g_disableHLELatched = false;
	g_stackSize = 0;
	delayedResultEvent = CoreTiming::RegisterEvent("HLEDelayedResult", hleDelayResultFinish);
	g_idleOp = GetSyscallOp("FakeSysCalls", NID_IDLE);
}

void HLEDoState(PointerWrap &p) {
	auto s = p.Section("HLE", 1, 3);
	if (!s)
		return;

	if (s >= 3) {
		int disableHLE = (int)GetDisableHLEFlags();
		Do(p, disableHLE);
		if (p.mode == p.MODE_READ) {
			// Whatever the config says now, this state's modules were loaded under these flags.
			g_effectiveDisableHLE = (DisableHLEFlags)disableHLE;
			g_disableHLELatched = true;
		}
	} else if (p.mode == p.MODE_READ) {
		// Older states didn't save the flags. They were all made before any module graduated past
		// these, so resolving their imports against today's defaults would leave the ones since
		// (sceMpeg, sceFont, the leaf libraries...) as unresolved stubs.
		g_effectiveDisableHLE = ComputeDisableHLEFlags(DisableHLEFlags::scePsmf | DisableHLEFlags::scePsmfPlayer | DisableHLEFlags::sceCcc);
		g_disableHLELatched = true;
	}

	// Can't be inside a syscall when saving state, reset this so errors aren't misleading.
	if (g_stackSize) {
		ERROR_LOG(Log::HLE, "Can't save state while in a HLE syscall");
	}

	g_stackSize = 0;
	// Not saved: at worst a frame goes without a hook's wait.
	if (p.mode == p.MODE_READ) {
		hleAfterSyscall &= ~HLE_AFTER_PENDING_VBLANK_WAIT;
		pendingVblankWaitThread = 0;
		pendingVblankWaits = 0;
	}
	Do(p, delayedResultEvent);
	CoreTiming::RestoreRegisterEvent(delayedResultEvent, "HLEDelayedResult", hleDelayResultFinish);

	if (s >= 2) {
		int actions = (int)mipsCallActions.size();
		Do(p, actions);
		if (p.mode == p.MODE_READ) {
			for (PSPAction *action : mipsCallActions) {
				delete action;
			}
			mipsCallActions.clear();
			// Each action takes at least its type id.
			if (actions < 0 || (size_t)actions > p.Remaining() / sizeof(int)) {
				p.SetError(p.ERROR_FAILURE);
				return;
			}
			mipsCallActions.resize(actions, nullptr);
		}

		for (auto &action : mipsCallActions) {
			int actionTypeID = action != nullptr ? action->actionTypeID : -1;
			Do(p, actionTypeID);
			if (actionTypeID != -1) {
				if (p.mode == p.MODE_READ) {
					// The modules only restore their saved type IDs later, so the IDs here are looked up in this
					// session's boot numbering. Up to 1.20 that had no exit callback type, which moved sceMpeg's,
					// sceFont's and sceNet's up by one, and a state saved after loading such a state keeps its
					// numbering. So the type is picked by the section name its state starts with.
					if (!p.CheckRead(16)) {
						return;
					}
					action = __KernelCreateActionForState(actionTypeID, *p.GetPPtr());
					if (!action) {
						ERROR_LOG(Log::SaveState, "Unable to load state: unknown action type %d", actionTypeID);
						p.SetError(p.ERROR_FAILURE);
						return;
					}
				}
				action->DoState(p);
			}
		}
	}
}

void HLEShutdown() {
	hleAfterSyscall = HLE_AFTER_NOTHING;
	pendingVblankWaitThread = 0;
	pendingVblankWaits = 0;
	moduleDB.clear();
	for (auto &call : enqueuedMipsCalls) {
		delete call.action;
	}
	enqueuedMipsCalls.clear();
	for (auto p : mipsCallActions) {
		delete p;
	}
	mipsCallActions.clear();
}

int GetNumRegisteredHLEModules() {
	return (int)moduleDB.size();
}

void RegisterHLEModule(std::string_view name, int numFunctions, const HLEFunction *funcTable) {
	HLEModule module = {name, numFunctions, funcTable};
	moduleDB.push_back(module);
}

const HLEModule *GetHLEModuleByIndex(int index) {
	return &moduleDB[index];
}

const HLEModule *GetHLEModuleByName(std::string_view name) {
	for (auto &module : moduleDB) {
		if (name == module.name) {
			return &module;
		}
	}
	return nullptr;
}

const HLEFunction *GetHLEFuncByName(const HLEModule *module, std::string_view name) {
	for (int i = 0; i < module->numFunctions; i++) {
		auto &func = module->funcTable[i];
		if (func.name == name) {
			return &func;
		}
	}
	return nullptr;
}

int GetHLEModuleIndex(std::string_view moduleName) {
	for (size_t i = 0; i < moduleDB.size(); i++)
		if (moduleDB[i].name == moduleName)
			return (int)i;
	return -1;
}

int GetHLEFuncIndexByNib(int moduleIndex, u32 nib) {
	const HLEModule &module = moduleDB[moduleIndex];
	for (int i = 0; i < module.numFunctions; i++) {
		if (module.funcTable[i].ID == nib)
			return i;
	}
	const u32 alias = GetHLENidAlias(module.name, nib);
	if (alias != 0) {
		for (int i = 0; i < module.numFunctions; i++) {
			if (module.funcTable[i].ID == alias)
				return i;
		}
	}
	return -1;
}

u32 GetNibByName(std::string_view moduleName, std::string_view function) {
	int moduleIndex = GetHLEModuleIndex(moduleName);
	if (moduleIndex == -1)
		return -1;

	const HLEModule &module = moduleDB[moduleIndex];
	for (int i = 0; i < module.numFunctions; i++) {
		if (function == module.funcTable[i].name)
			return module.funcTable[i].ID;
	}
	return -1;
}

const HLEFunction *GetHLEFunc(std::string_view moduleName, u32 nib) {
	int moduleIndex = GetHLEModuleIndex(moduleName);
	if (moduleIndex != -1) {
		int idx = GetHLEFuncIndexByNib(moduleIndex, nib);
		if (idx != -1)
			return &(moduleDB[moduleIndex].funcTable[idx]);
	}
	return 0;
}

const char *GetHLEFuncName(std::string_view moduleName, u32 nib) {
	_dbg_assert_msg_(!moduleName.empty(), "Invalid module name.");

	const HLEFunction *func = GetHLEFunc(moduleName, nib);
	return func ? func->name : nullptr;
}

const char *GetHLEFuncName(int moduleIndex, int func) {
	if (moduleIndex >= 0 && moduleIndex < (int)moduleDB.size()) {
		const HLEModule &module = moduleDB[moduleIndex];
		if (func >= 0 && func < module.numFunctions) {
			return module.funcTable[func].name;
		}
	}
	return "[unknown]";
}

u32 GetSyscallOp(std::string_view moduleName, u32 nib) {
	// Special case to hook up bad imports.
	if (moduleName.empty()) {
		return 0x03FFFFCC;  // invalid syscall
	}

	int modindex = GetHLEModuleIndex(moduleName);
	if (modindex != -1) {
		int funcindex = GetHLEFuncIndexByNib(modindex, nib);
		if (funcindex != -1) {
			return (0x0000000c | (modindex<<18) | (funcindex<<6));
		} else {
			INFO_LOG(Log::HLE, "Syscall (%.*s, %08x) unknown", (int)moduleName.size(), moduleName.data(), nib);
			return (0x0003FFCC | (modindex<<18));  // invalid syscall
		}
	} else {
		ERROR_LOG(Log::HLE, "Unknown module %.*s!", (int)moduleName.size(), moduleName.data());
		return 0x03FFFFCC;	// invalid syscall (invalid mod index and func index..)
	}
}

// It's assumed that stubAddr and symAddr are valid.
void WriteFuncStub(u32 stubAddr, u32 symAddr) {
	_dbg_assert_(Memory::IsValid4AlignedAddress(stubAddr));
	_dbg_assert_(Memory::IsValid4AlignedAddress(symAddr));

	// Note that this should be J not JAL, as otherwise control will return to the stub..
	Memory::WriteUnchecked_U32(MIPS_MAKE_J(symAddr), stubAddr);
	// Note: doing that, we can't trace external module calls, so maybe something else should be done to debug more efficiently
	// Perhaps a syscall here (and verify support in jit), marking the module by uid (debugIdentifier)?
	Memory::WriteUnchecked_U32(MIPS_MAKE_NOP(), stubAddr + 4);
}

// It's assumed that stubAddr is valid.
void WriteFuncMissingStub(u32 stubAddr, u32 nid) {
	_dbg_assert_(Memory::IsValid4AlignedAddress(stubAddr));
	// Write a trap so we notice this func if it's called before resolving.
	Memory::WriteUnchecked_U32(MIPS_MAKE_JR_RA(), stubAddr); // jr ra
	Memory::WriteUnchecked_U32(GetSyscallOp("", nid), stubAddr + 4);
}

// It's assumed that address is valid.
bool WriteHLESyscall(std::string_view moduleName, u32 nib, u32 address) {
	_dbg_assert_(Memory::IsValid4AlignedAddress(address));
	if (nib == 0)
	{
		WARN_LOG(Log::HLE, "Wrote patched out nid=0 syscall (%.*s)", (int)moduleName.size(), moduleName.data());
		Memory::WriteUnchecked_U32(MIPS_MAKE_JR_RA(), address); //patched out?
		Memory::WriteUnchecked_U32(MIPS_MAKE_NOP(), address+4); //patched out?
		return true;
	}
	int modindex = GetHLEModuleIndex(moduleName);
	if (modindex != -1)
	{
		Memory::WriteUnchecked_U32(MIPS_MAKE_JR_RA(), address); // jr ra
		Memory::WriteUnchecked_U32(GetSyscallOp(moduleName, nib), address + 4);
		return true;
	}
	else
	{
		ERROR_LOG(Log::HLE, "Unable to write unknown syscall: %.*s/%08x", (int)moduleName.size(), moduleName.data(), nib);
		return false;
	}
}

void hleCheckCurrentCallbacks()
{
	hleAfterSyscall |= HLE_AFTER_CURRENT_CALLBACKS;
}

void hleReSchedule(const char *reason)
{
#ifdef _DEBUG
	_dbg_assert_msg_(reason != nullptr && strlen(reason) < 256, "hleReSchedule: Invalid or too long reason.");
#endif

	hleAfterSyscall |= HLE_AFTER_RESCHED;

	if (!reason)
		hleAfterSyscallReschedReason = "Invalid reason";
	else
		hleAfterSyscallReschedReason = reason;
}

void hleReSchedule(bool callbacks, const char *reason)
{
	hleReSchedule(reason);
	if (callbacks)
		hleAfterSyscall |= HLE_AFTER_RESCHED_CALLBACKS;
}

void hleRunInterrupts()
{
	hleAfterSyscall |= HLE_AFTER_RUN_INTERRUPTS;
}

void hleDebugBreak()
{
	hleAfterSyscall |= HLE_AFTER_DEBUG_BREAK;
}

void hleSkipDeadbeef()
{
	hleAfterSyscall |= HLE_AFTER_SKIP_DEADBEEF;
}

void hleCoreTimingForceCheck() {
	hleAfterSyscall |= HLE_AFTER_CORETIMING_FORCE_CHECK;
}

// Pauses execution after an HLE call.
static bool hleExecuteDebugBreak(const HLEFunction *func) {
	if (!func || coreState == CORE_RUNNING_GE) {
		// Let's break on the next one.
		return false;
	}

	const u32 NID_SUSPEND_INTR = 0x092968F4, NID_RESUME_INTR = 0x5F10D406;

	// Never break on these, they're noise.
	u32 blacklistedNIDs[] = {NID_SUSPEND_INTR, NID_RESUME_INTR, NID_IDLE};
	for (size_t i = 0; i < ARRAY_SIZE(blacklistedNIDs); ++i)
	{
		if (func->ID == blacklistedNIDs[i])
			return false;
	}

	INFO_LOG(Log::CPU, "Broke after syscall: %s", func->name);
	Core_Break(BreakReason::HLEDebugBreak, g_syscallPC);
	return true;
}

// Should be used *outside* hleLogError for example. Not the other way around.
u32 hleDelayResult(u32 result, const char *reason, int usec) {
	// _dbg_assert_(g_stackSize == 0);

	if (!__KernelIsDispatchEnabled()) {
		WARN_LOG(Log::HLE, "%s: Dispatch disabled, not delaying HLE result (right thing to do?)", g_stackSize ? g_stack[0]->name : "?");
	} else if (__IsInInterrupt()) {
		// Nothing can wait in an interrupt handler. The wait would go to the idle thread it runs on.
		WARN_LOG(Log::HLE, "%s: In interrupt, not delaying HLE result", g_stackSize ? g_stack[0]->name : "?");
	} else {
		SceUID thread = __KernelGetCurThread();
		if (KernelIsThreadWaiting(thread))
			ERROR_LOG(Log::HLE, "%s: Delaying a thread that's already waiting", g_stackSize ? g_stack[0]->name : "?");
		CoreTiming::ScheduleEvent(usToCycles(usec), delayedResultEvent, thread);
		__KernelWaitCurThread(WAITTYPE_HLEDELAY, 1, result, 0, false, reason);
	}
	return result;
}

u64 hleDelayResult(u64 result, const char *reason, int usec) {
	// Note: hleDelayResult is called at the outer level, *outside* logging.
	// So, we read from the entry that was just popped. This is OK.
	// _dbg_assert_(g_stackSize == 0);
	if (!__KernelIsDispatchEnabled()) {
		WARN_LOG(Log::HLE, "%s: Dispatch disabled, not delaying HLE result (right thing to do?)", g_stack[0]->name ? g_stack[0]->name : "N/A");
	} else if (__IsInInterrupt()) {
		WARN_LOG(Log::HLE, "%s: In interrupt, not delaying HLE result", g_stack[0]->name ? g_stack[0]->name : "N/A");
	} else {
		// TODO: Defer this, so you can call this multiple times, in case of syscalls calling syscalls? Although, return values are tricky.
		SceUID thread = __KernelGetCurThread();
		if (KernelIsThreadWaiting(thread))
			ERROR_LOG(Log::HLE, "%s: Delaying a thread that's already waiting", g_stack[0]->name ? g_stack[0]->name : "N/A");
		u64 param = (result & 0xFFFFFFFF00000000) | thread;
		CoreTiming::ScheduleEvent(usToCycles(usec), delayedResultEvent, param);
		__KernelWaitCurThread(WAITTYPE_HLEDELAY, 1, (u32)result, 0, false, reason);
	}
	return result;
}

// Ends a thread's 32-bit hleDelayResult() early. Returns whether it was in one.
bool hleWakeDelayedThread(int threadID) {
	u32 error;
	if (__KernelGetWaitID(threadID, WAITTYPE_HLEDELAY, error) != 1 || error != 0) {
		return false;
	}
	CoreTiming::UnscheduleEvent(delayedResultEvent, (u64)(u32)threadID);
	__KernelResumeThreadFromWait(threadID, __KernelGetWaitValue(threadID, error));
	return true;
}

void hleEatCycles(int cycles) {
	if (hleAfterSyscall & HLE_SPLIT_SYSCALL_OVER_GE) {
		splitSyscallEatCycles = cycles;
	} else {
		// Maybe this should Idle, at least for larger delays?  Could that cause issues?
		currentMIPS->downcount -= cycles;
	}
}

void hleSplitSyscallOverGe() {
	hleAfterSyscall |= HLE_SPLIT_SYSCALL_OVER_GE;
}

// A hook isn't a syscall: the CPU carries on with the hooked instruction in whatever thread is current,
// so it can't switch threads, and a wait it starts only takes effect at the next syscall, which then
// returns the wait's 0 instead of its own result. So the wait starts once that syscall is done, and
// ends with its result.
void hleWaitVblanksAfterNextSyscall(int vblanks) {
	pendingVblankWaitThread = __KernelGetCurThread();
	pendingVblankWaits = vblanks;
	hleAfterSyscall |= HLE_AFTER_PENDING_VBLANK_WAIT;
}

void hleEatMicro(int usec) {
	hleEatCycles((int) usToCycles(usec));
}

bool hleIsKernelMode() {
	return g_stackSize && (g_stack[0]->flags & HLE_KERNEL_SYSCALL) != 0;
}

void hleEnqueueCall(u32 func, int argc, const u32 *argv, PSPAction *afterAction) {
	std::vector<u32> args;
	args.resize(argc);
	memcpy(args.data(), argv, argc * sizeof(u32));

	enqueuedMipsCalls.push_back({ func, afterAction, args });

	hleAfterSyscall |= HLE_AFTER_QUEUED_CALLS;
}

static void hleFlushCalls(MIPSState *mips) {
	u32 &sp = mips->r[MIPS_REG_SP];
	PSPPointer<HLEMipsCallStack> stackData;
	_dbg_assert_(g_stackSize == 0);
	VERBOSE_LOG(Log::HLE, "Flushing %d HLE mips calls from %s, sp=%08x", (int)enqueuedMipsCalls.size(), g_stackSize ? g_stack[0]->name : "?", sp);

	// First, we'll add a marker for the final return.
	sp -= sizeof(HLEMipsCallStack);
	stackData.ptr = sp;
	stackData->nextOff = 0xFFFFFFFF;
	stackData->ra = mips->pc;
	stackData->v0 = mips->r[MIPS_REG_V0];
	stackData->v1 = mips->r[MIPS_REG_V1];

	// Now we'll set up the first in the chain.
	mips->pc = enqueuedMipsCalls[0].func;
	mips->r[MIPS_REG_RA] = HLEMipsCallReturnAddress();
	for (int i = 0; i < (int)enqueuedMipsCalls[0].args.size(); i++) {
		mips->r[MIPS_REG_A0 + i] = enqueuedMipsCalls[0].args[i];
	}

	// For stack info, process the first enqueued call last, so we run it first.
	// We don't actually need to store 0's args, but keep it consistent.
	for (int i = (int)enqueuedMipsCalls.size() - 1; i >= 0; --i) {
		auto &info = enqueuedMipsCalls[i];
		u32 stackRequired = (int)info.args.size() * sizeof(u32) + sizeof(HLEMipsCallStack);
		u32 stackAligned = (stackRequired + 0xF) & ~0xF;

		sp -= stackAligned;
		stackData.ptr = sp;
		stackData->nextOff = stackAligned;
		stackData->func = info.func;
		if (info.action) {
			stackData->actionIndex = (int)mipsCallActions.size();
			mipsCallActions.push_back(info.action);
		} else {
			stackData->actionIndex = 0xFFFFFFFF;
		}
		stackData->argc = (int)info.args.size();
		for (int j = 0; j < (int)info.args.size(); ++j) {
			Memory::WriteUnchecked_U32(info.args[j], sp + sizeof(HLEMipsCallStack) + j * sizeof(u32));
		}
	}
	enqueuedMipsCalls.clear();

	DEBUG_LOG(Log::HLE, "Executing HLE mips call at %08x, sp=%08x", mips->pc, sp);
}

// This is a HLE function.
void HLEReturnFromMipsCall(MIPSState *mips) {
	u32 &sp = mips->r[MIPS_REG_SP];
	PSPPointer<HLEMipsCallStack> stackData;

	// At this point, we may have another mips call to run, or be at the end...
	stackData.ptr = sp;

	if ((stackData->nextOff & 0x0000000F) != 0 || !Memory::IsValidAddress(sp + stackData->nextOff)) {
		Core_HLEError(StringFromFormat("Corrupt stack on HLE mips call return: %08x", stackData->nextOff));
		hleNoLogVoid();
		return;
	}

	if (stackData->actionIndex != 0xFFFFFFFF && stackData->actionIndex < (u32)mipsCallActions.size() && mipsCallActions[stackData->actionIndex] != nullptr) {
		PSPAction *&action = mipsCallActions[stackData->actionIndex];
		VERBOSE_LOG(Log::HLE, "Executing action for HLE mips call at %08x, sp=%08x", stackData->func, sp);

		// Search for the saved v0/v1 values, to preserve the PSPAction API...
		PSPPointer<HLEMipsCallStack> finalMarker = stackData;
		while ((finalMarker->nextOff & 0x0000000F) == 0 && Memory::IsValidAddress(finalMarker.ptr + finalMarker->nextOff)) {
			finalMarker.ptr += finalMarker->nextOff;
		}

		if (finalMarker->nextOff != 0xFFFFFFFF) {
			Core_HLEError(StringFromFormat("Corrupt stack on HLE mips call return action: %08x", finalMarker->nextOff));
			hleNoLogVoid();
			return;
		}

		MipsCall mc;
		mc.savedV0 = finalMarker->v0;
		mc.savedV1 = finalMarker->v1;
		action->run(mc);
		finalMarker->v0 = mc.savedV0;
		finalMarker->v1 = mc.savedV1;

		delete action;
		action = nullptr;

		// Note: the action could actually enqueue more, adding another layer on stack after this.
	}

	sp += stackData->nextOff;
	stackData.ptr = sp;

	if (stackData->nextOff == 0xFFFFFFFF) {
		// We're done.  Grab the HLE result's v0/v1 and return from the syscall.
		mips->pc = stackData->ra;
		mips->r[MIPS_REG_V0] = stackData->v0;
		mips->r[MIPS_REG_V1] = stackData->v1;

		sp += sizeof(HLEMipsCallStack);

		bool canClear = true;
		for (auto p : mipsCallActions) {
			canClear = canClear && p == nullptr;
		}
		if (canClear) {
			mipsCallActions.clear();
		}

		VERBOSE_LOG(Log::HLE, "Finished HLE mips calls, v0=%08x, sp=%08x", mips->r[MIPS_REG_V0], sp);
		hleNoLogVoid();
		return;
	}

	// Alright, we have another to call.
	hleSkipDeadbeef();
	mips->pc = stackData->func;
	mips->r[MIPS_REG_RA] = HLEMipsCallReturnAddress();
	for (int i = 0; i < (int)stackData->argc; i++) {
		// The check at the start of the function should be enough to use an unchecked read (well, kinda..)
		mips->r[MIPS_REG_A0 + i] = Memory::ReadUnchecked_U32(sp + sizeof(HLEMipsCallStack) + i * sizeof(u32));
	}
	DEBUG_LOG(Log::HLE, "Executing next HLE mips call at %08x, sp=%08x", mips->pc, sp);
	hleNoLogVoid();
}

const static u32 deadbeefRegs[12] = {0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF};
inline static void SetDeadbeefRegs(MIPSState *mips)
{
	// Not exactly the same, but any time a syscall happens, it should clear ll.
	mips->llBit = 0;

	if (g_Config.bSkipDeadbeefFilling)
		return;

	mips->r[MIPS_REG_COMPILER_SCRATCH] = 0xDEADBEEF;
	// Set all the arguments and temp regs. TODO: Use SIMD to just do three writes.
	memcpy(&mips->r[MIPS_REG_A0], deadbeefRegs, sizeof(deadbeefRegs));
	mips->r[MIPS_REG_T8] = 0xDEADBEEF;
	mips->r[MIPS_REG_T9] = 0xDEADBEEF;

	mips->lo = 0xDEADBEEF;
	mips->hi = 0xDEADBEEF;
}

static void hleFinishSyscall(MIPSState *mips, const HLEFunction *info) {
	if (hleAfterSyscall & HLE_SPLIT_SYSCALL_OVER_GE) {
		hleAfterSyscall &= ~HLE_SPLIT_SYSCALL_OVER_GE;
		hleAfterSyscall |= HLE_SPLIT_SYSCALL_PART2;
		// Switch to GE execution immediately.
		// coreState is checked after the syscall, always.
		Core_SwitchToGe();
		return;
	}

	if (hleAfterSyscall & HLE_SPLIT_SYSCALL_PART2) {
		// Eat the extra cycle we added above.
		mips->downcount -= splitSyscallEatCycles + 1;
		// Make sure to zero it so it's not accidentally re-used.
		splitSyscallEatCycles = 0;
	}

	// Left for a later syscall if this one is from an interrupt handler or another thread, or already
	// waits or yields.
	int keepAfterSyscall = HLE_AFTER_NOTHING;
	if (hleAfterSyscall & HLE_AFTER_PENDING_VBLANK_WAIT) {
		if (__KernelGetCurThread() == pendingVblankWaitThread && !__IsInInterrupt() && (hleAfterSyscall & (HLE_AFTER_RESCHED | HLE_AFTER_RESCHED_CALLBACKS)) == 0) {
			__DisplayWaitForVblanks("vblank waited after hook", pendingVblankWaits, false, mips->r[MIPS_REG_V0]);
		} else {
			keepAfterSyscall = HLE_AFTER_PENDING_VBLANK_WAIT;
		}
	}

	if (hleAfterSyscall & HLE_AFTER_CORETIMING_FORCE_CHECK) {
		CoreTiming::ForceCheck(mips);
	}

	if ((hleAfterSyscall & HLE_AFTER_SKIP_DEADBEEF) == 0)
		SetDeadbeefRegs(mips);

	if ((hleAfterSyscall & HLE_AFTER_QUEUED_CALLS) != 0)
		hleFlushCalls(mips);
	if ((hleAfterSyscall & HLE_AFTER_CURRENT_CALLBACKS) != 0 && (hleAfterSyscall & HLE_AFTER_RESCHED_CALLBACKS) == 0)
		__KernelForceCallbacks();

	if ((hleAfterSyscall & HLE_AFTER_RUN_INTERRUPTS) != 0)
		__RunOnePendingInterrupt();

	if ((hleAfterSyscall & HLE_AFTER_RESCHED_CALLBACKS) != 0)
		__KernelReSchedule(true, hleAfterSyscallReschedReason);
	else if ((hleAfterSyscall & HLE_AFTER_RESCHED) != 0)
		__KernelReSchedule(hleAfterSyscallReschedReason);

	if ((hleAfterSyscall & HLE_AFTER_DEBUG_BREAK) != 0) {
		if (!hleExecuteDebugBreak(info)) {
			// We'll do it next syscall.
			hleAfterSyscall = HLE_AFTER_DEBUG_BREAK | keepAfterSyscall;
			hleAfterSyscallReschedReason = 0;
			return;
		}
	}

	hleAfterSyscall = keepAfterSyscall;
	hleAfterSyscallReschedReason = 0;
}

void hleFinishSyscallAfterGe(MIPSState *mips) {
	hleFinishSyscall(mips, nullptr);
}

static void UpdateSyscallStats(int modulenum, int funcnum, double total) {
	const char *name = moduleDB[modulenum].funcTable[funcnum].name;
	// Ignore this one, especially for msInSyscalls (although that ignores CoreTiming events.)
	if (equals(name, "_sceKernelIdle"))
		return;

	if (total > kernelStats.slowestSyscallTime) {
		kernelStats.slowestSyscallTime = total;
		kernelStats.slowestSyscallName = name;
	}
	kernelStats.msInSyscalls += total;

	KernelStatsSyscall statCall(modulenum, funcnum);
	auto summedStat = kernelStats.summedMsInSyscalls.find(statCall);
	if (summedStat == kernelStats.summedMsInSyscalls.end()) {
		kernelStats.summedMsInSyscalls[statCall] = total;
		if (total > kernelStats.summedSlowestSyscallTime) {
			kernelStats.summedSlowestSyscallTime = total;
			kernelStats.summedSlowestSyscallName = name;
		}
	} else {
		const double newTotal = kernelStats.summedMsInSyscalls[statCall] += total;
		if (newTotal > kernelStats.summedSlowestSyscallTime) {
			kernelStats.summedSlowestSyscallTime = newTotal;
			kernelStats.summedSlowestSyscallName = name;
		}
	}
}

static void CallSyscallWithFlags(MIPSState *mips, const HLEFunction *info) {
	// _dbg_assert_(g_stackSize == 0);
	g_stackSize = 0;

	const int stackSize = g_stackSize;
	if (stackSize == 0) {
		g_stack[0] = info;
		g_stackSize = 1;
	}
	g_syscallPC = mips->pc;

	const u32 flags = info->flags;

	if (flags & HLE_CLEAR_STACK_BYTES) {
		u32 stackStart = __KernelGetCurThreadStackStart();
		if (mips->r[MIPS_REG_SP] - info->stackBytesToClear >= stackStart) {
			Memory::Memset(mips->r[MIPS_REG_SP] - info->stackBytesToClear, 0, info->stackBytesToClear, "HLEStackClear");
		}
	}

	if ((flags & HLE_NOT_DISPATCH_SUSPENDED) && !__KernelIsDispatchEnabled()) {
		RETURN(hleLogDebug(Log::HLE, SCE_KERNEL_ERROR_CAN_NOT_WAIT, "dispatch suspended"));
	} else if ((flags & HLE_NOT_IN_INTERRUPT) && __IsInInterrupt()) {
		RETURN(hleLogDebug(Log::HLE, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "in interrupt"));
	} else {
		info->func(mips);
	}

	// Now, g_stackSize should be back to 0. Enable this for "pedantic mode", will find a lot of problems.
	// Check g_stack[0] in the debugger.
	// _dbg_assert_(g_stackSize == 0);

	if (hleAfterSyscall != HLE_AFTER_NOTHING)
		hleFinishSyscall(mips, info);
	else
		SetDeadbeefRegs(mips);

	g_stackSize = 0;
}

static void CallSyscallWithoutFlags(MIPSState *mips, const HLEFunction *info) {
	// _dbg_assert_(g_stackSize == 0);
	g_stackSize = 0;

	const int stackSize = g_stackSize;
	if (stackSize == 0) {
		g_stack[0] = info;
		g_stackSize = 1;
	}
	g_syscallPC = mips->pc;

	info->func(mips);

	// Now, g_stackSize should be back to 0. Enable this for "pedantic mode", will find a lot of problems.
	// Check g_stack[0] in the debugger.
	// _dbg_assert_(g_stackSize == 0);

	if (hleAfterSyscall != HLE_AFTER_NOTHING)
		hleFinishSyscall(mips, info);
	else
		SetDeadbeefRegs(mips);

	g_stackSize = 0;
}

void LogBadSyscallAtPC(u32 pc, bool compilePhase) {
	const LogLevel level = compilePhase ? LogLevel::LWARNING : LogLevel::LERROR;
	const char *phase = compilePhase ? "compile" : "run";
	std::string importModuleName, importingModuleName;
	u32 nid = 0;
	if (pc && KernelFindImportByStubAddr(pc, &importModuleName, &nid, &importingModuleName)) {
		const char *funcName = GetHLEFuncName(importModuleName, nid);
		GENERIC_LOG(Log::HLE, level, "Unknown syscall (%s) at %08x: unresolved import %s/%08x (%s), called from '%s'", phase, pc, importModuleName.c_str(), nid, funcName ? funcName : "unknown", importingModuleName.c_str());
	} else {
		char buffer[256];
		DescribeAddress(currentDebugMIPS, pc, buffer, sizeof(buffer));
		GENERIC_LOG(Log::HLE, level, "Unknown syscall (%s) at %08x (%s): was unable to determine more information", phase, pc, buffer);
	}
}

const HLEFunction *GetSyscallFunctionData(MIPSOpcode op, u32 pcForDiagnostics) {
	u32 callno = (op >> 6) & 0xFFFFF; //20 bits
	int funcnum = callno & 0xFFF;
	int modulenum = (callno & 0xFF000) >> 12;
	if (funcnum == 0xfff) {
		// This is what a still-unresolved import looks like once written as a syscall opcode -
		// the original module name/NID aren't recoverable from the opcode itself (see
		// WriteFuncMissingStub), but the calling address is a stub we may still be tracking.
		std::string importModuleName, importingModuleName;
		u32 nid = 0;
		LogBadSyscallAtPC(pcForDiagnostics, PSP_CoreParameter().cpuCore != CPUCore::INTERPRETER);
		return nullptr;
	}
	if (modulenum >= (int)moduleDB.size()) {
		ERROR_LOG(Log::HLE, "Syscall had bad module number %d - probably executing garbage", modulenum);
		return nullptr;
	}
	if (funcnum >= moduleDB[modulenum].numFunctions) {
		ERROR_LOG(Log::HLE, "Syscall had bad function number %d in module %d - probably executing garbage", funcnum, modulenum);
		return nullptr;
	}
	return &moduleDB[modulenum].funcTable[funcnum];
}

void *GetQuickSyscallFunc(const HLEFunction *info, MIPSOpcode op) {
	if (g_coreCollectDebugStats)
		return nullptr;
#ifdef USE_PROFILER
	// CallSyscall has the profiler scope. Blocks compiled before the profiler was turned on skip it.
	if (Profiler_IsEnabled())
		return nullptr;
#endif
	if (!info || !info->func)
		return nullptr;

	VERBOSE_LOG(Log::HLE, "Compiling syscall to '%s'", info->name);

	// TODO: Do this with a flag?
	if (op == g_idleOp) {
		return (void *)info->func;
	} else if (info->flags != 0) {
		return (void *)&CallSyscallWithFlags;
	} else {
		return (void *)&CallSyscallWithoutFlags;
	}
}

void hleSetFlipTime(double t) {
	hleFlipTime = t;
}

void CallSyscallWithPC(MIPSState *mips, MIPSOpcode op, u32 pc) {
	PROFILE_THIS_SCOPE("syscall");
	const bool collectStats = g_coreCollectDebugStats;
	double start = 0.0;
	if (collectStats) {
		start = time_now_d();
	}

	const HLEFunction *info = GetSyscallFunctionData(op, pc);
	if (!info) {
		// We haven't incremented the stack yet.
		RETURN(SCE_KERNEL_ERROR_LIBRARY_NOT_YET_LINKED);
		return;
	}
	PROFILE_LABEL(info->name);

	if (info->func) {
		if (op == g_idleOp)
			info->func(mips);
		else if (info->flags != 0)
			CallSyscallWithFlags(mips, info);
		else
			CallSyscallWithoutFlags(mips, info);
	} else {
		// We haven't incremented the stack yet.
		RETURN(SCE_KERNEL_ERROR_LIBRARY_NOT_YET_LINKED);
		ERROR_LOG(Log::HLE, "Unimplemented HLE function %s", info->name ? info->name : "(\?\?\?)");
	}

	if (collectStats) {
		const u32 callno = (op >> 6) & 0xFFFFF;  // 20 bits
		const int funcnum = callno & 0xFFF;      // 12 bits
		const int modulenum = (callno & 0xFF000) >> 12;
		double total = time_now_d() - start;
		if (total >= hleFlipTime)
			total -= hleFlipTime;
		_dbg_assert_msg_(total >= 0.0, "Time spent in syscall became negative");
		hleFlipTime = 0.0;
		UpdateSyscallStats(modulenum, funcnum, total);
	}
}

void CallSyscall(MIPSState *mips, MIPSOpcode op) {
	CallSyscallWithPC(mips, op, 0);
}

void CallSyscallUnresolvedAtPC(MIPSState *mips, u32 pc) {
	LogBadSyscallAtPC(pc, false);
	// Same as the !info path in CallSyscallWithPC - the call has to leave an error in v0,
	// otherwise the caller sees a stale value and thinks the unresolved import succeeded.
	RETURN(SCE_KERNEL_ERROR_LIBRARY_NOT_YET_LINKED);
}

void hlePushFuncDesc(std::string_view module, std::string_view funcName) {
	const HLEModule *mod = GetHLEModuleByName(module);
	_dbg_assert_(mod != nullptr);
	if (!mod) {
		return;
	}
	const HLEFunction *func = GetHLEFuncByName(mod, funcName);
	_dbg_assert_(func != nullptr);
	// Push to the stack. Be careful (due to the nasty adhoc thread..)
	int stackSize = g_stackSize;
	if (stackSize >= 0 && stackSize < ARRAY_SIZE(g_stack)) {
		g_stack[stackSize] = func;
		g_stackSize = stackSize + 1;
	}
}

// Fetches one word of a variadic argument list. Note that this is not the o32 layout - psp-gcc
// builds for the MIPS EABI, where the first eight arguments go in a0-a3 and t0-t3, and the rest
// on the stack starting at sp+0 (o32 would pass four in registers and start the stack at sp+16).
static bool ReadVarArgWord(const MIPSState *mips, int index, u32 *value) {
	if (index < 4) {
		*value = mips->r[MIPS_REG_A0 + index];
		return true;
	}
	if (index < 8) {
		*value = mips->r[MIPS_REG_T0 + index - 4];
		return true;
	}
	const u32 addr = mips->r[MIPS_REG_SP] + (index - 8) * 4;
	if (!Memory::IsValid4AlignedAddress(addr)) {
		ERROR_LOG(Log::HLE, "printf: bad stack pointer %08x", addr);
		return false;
	}
	*value = Memory::ReadUnchecked_U32(addr);
	return true;
}

bool HLEFormatPrintf(const MIPSState *mips, u32 fmtAddr, int firstVarArg, std::string *result) {
	if (!Memory::IsValidNullTerminatedString(fmtAddr)) {
		ERROR_LOG(Log::HLE, "printf: bad format string at %08x", fmtAddr);
		return false;
	}

	VERBOSE_LOG(Log::HLE, "printf fmt: %s", Memory::GetCharPointerUnchecked(fmtAddr));
	VERBOSE_LOG(Log::HLE, "printf a0-a3, t0-t3: %08x %08x %08x %08x %08x %08x %08x %08x",
		mips->r[MIPS_REG_A0], mips->r[MIPS_REG_A1],
		mips->r[MIPS_REG_A2], mips->r[MIPS_REG_A3],
		mips->r[MIPS_REG_T0], mips->r[MIPS_REG_T1],
		mips->r[MIPS_REG_T2], mips->r[MIPS_REG_T3]);

	bool processingSpecifier = false;
	std::string specifier;
	int bytesToRead = 0;
	int argIndex = firstVarArg;
	result->clear();
	for (const char *c = Memory::GetCharPointerUnchecked(fmtAddr); *c != '\0'; c++) {
		if (!processingSpecifier) {
			if (*c == '%') {
				specifier = "%";
				processingSpecifier = true;
				bytesToRead = 0;
			} else {
				result->append(1, *c);
			}
			continue;
		}

		specifier.append(1, *c);

		// Going by https://cplusplus.com/reference/cstdio/printf/#compatibility - no idea what the
		// kernel module really supports.
		switch (*c) {
		case '%':
			result->append(specifier);
			processingSpecifier = false;
			break;

		case 's':
		{
			u32 val = 0;
			if (!ReadVarArgWord(mips, argIndex++, &val)) {
				return false;
			}
			if (!Memory::IsValidNullTerminatedString(val)) {
				ERROR_LOG(Log::HLE, "printf: bad string reference at %08x", val);
				return false;
			}
			result->append(Memory::GetCharPointerUnchecked(val));
			processingSpecifier = false;
			break;
		}

		case 'd':
		case 'i':
		case 'u':
		case 'o':
		case 'x':
		case 'X':
		case 'f':
		case 'e':
		case 'E':
		case 'g':
		case 'G':
		case 'c':
		case 'p':
		case 'n':
		{
			u64 val = 0;
			if (bytesToRead == 0) {
				bytesToRead = 4;
			}
			int readCount = 0;
			while (bytesToRead != 0) {
				u32 word = 0;
				if (!ReadVarArgWord(mips, argIndex++, &word)) {
					return false;
				}
				val = val | ((u64)word << (readCount * 32));
				bytesToRead -= 4;
				readCount++;
			}
			char buf[128]{};
			snprintf(buf, sizeof(buf), specifier.c_str(), val);
			buf[sizeof(buf) - 1] = '\0';
			result->append(buf);
			processingSpecifier = false;
			break;
		}

		case 'h':
			// The allegrex calling convention is 4 byte aligned.
			bytesToRead = 4;
			break;

		case 'l':
			bytesToRead = bytesToRead + 4;
			break;
		}
	}

	return true;
}

// TODO: Also add support for argument names.
size_t HLEFormatLogArgs(const MIPSState *mips, char *message, size_t sz, const char *argmask) {
	char *p = message;
	size_t used = 0;

#define APPEND_FMT(...) do { \
	if (used < sz) { \
		size_t c = snprintf(p, sz - used, __VA_ARGS__); \
		used += c; \
		p += c; \
	} \
} while (false)

	int reg = 0;
	int regf = 0;
	for (size_t i = 0, n = strlen(argmask); i < n; ++i, ++reg) {
		u32 regval;
		if (reg < 8) {
			regval = PARAM(reg);
		} else {
			u32 sp = mips->r[MIPS_REG_SP];
			// Goes upward on stack.
			// NOTE: Currently we only support > 8 for 32-bit integer args.
			if (Memory::IsValid4AlignedAddress(sp)) {
				regval = Memory::ReadUnchecked_U32(sp + (reg - 8) * 4);
			} else {
				// This should basically never happen.
				ERROR_LOG(Log::HLE, "Couldn't read sp=%08x for arg %zu", sp, i);
			}
		}

		switch (argmask[i]) {
		case 'p':
			if (Memory::IsValidRange(regval, 4)) {
				APPEND_FMT("%08x[%08x]", regval, Memory::ReadUnchecked_U32(regval));
			} else {
				APPEND_FMT("%08x[invalid]", regval);
			}
			break;

		case 'P':
			if (Memory::IsValidRange(regval, 8)) {
				APPEND_FMT("%08x[%016llx]", regval, Memory::ReadUnchecked_U64(regval));
			} else {
				APPEND_FMT("%08x[invalid]", regval);
			}
			break;

		case 's':
			if (Memory::IsValidAddress(regval)) {
				const char *s = Memory::GetCharPointer(regval);
				const int safeLen = Memory::ClampValidSizeAt(regval, 128);
				if (strnlen(s, safeLen) >= safeLen) {
					APPEND_FMT("%.*s...", safeLen, Memory::GetCharPointer(regval));
				} else {
					APPEND_FMT("%.*s", safeLen, Memory::GetCharPointer(regval));
				}
			} else {
				APPEND_FMT("(invalid)");
			}
			break;

		case 'x':
			APPEND_FMT("%08x", regval);
			break;

		case 'i':
			APPEND_FMT("%d", regval);
			break;

		case 'X':
		case 'I':
			// 64-bit regs are always aligned.
			if ((reg & 1))
				++reg;
			APPEND_FMT("%016llx", PARAM64(reg));
			++reg;
			break;

		case 'f':
			APPEND_FMT("%f", PARAMF(regf++));
			// This doesn't consume a gp reg.
			--reg;
			break;


		// TODO: Double?  Does it ever happen?

		default:
			_dbg_assert_msg_(false, "Invalid argmask character: %c", argmask[i]);
			APPEND_FMT(" -- invalid arg format: %c -- %08x", argmask[i], regval);
			break;
		}
		if (i + 1 < n) {
			APPEND_FMT(", ");
		}
	}

	if (used > sz) {
		message[sz - 1] = '\0';
	} else {
		message[used] = '\0';
	}

#undef APPEND_FMT
	return used;
}

void hleLeave() {
	int stackSize = g_stackSize;
	//_dbg_assert_(stackSize > 0);
	if (stackSize > 0) {
		g_stackSize = stackSize - 1;
	}  // else warn?
}

const HLEFunction *HLEGetFunctionBeingCalled() {
	int stackSize = g_stackSize;
	if (stackSize > 0) {
		return g_stack[stackSize - 1];
	}
	return nullptr;
}

void hleDoLogInternal(Log t, LogLevel level, u64 res, const char *file, int line, const char *reportTag, const char *reason, const char *formatted_reason) {
	char formatted_args[2048];
	const char *funcName = "?";
	u32 funcFlags = 0;

	const int stackSize = g_stackSize;
	if (stackSize <= 0) {
		ERROR_LOG(Log::HLE, "HLE function stack mismatch (%s:%d)! stackSize = %d", file, line, stackSize);
		return;
	}

	const HLEFunction *hleFunc = g_stack[g_stackSize - 1];

	char retmask = hleFunc->retmask;
	if (stackSize) {
		_dbg_assert_(hleFunc->argmask != nullptr);

		// NOTE: For second stack level, we can't get arguments (unless we somehow get them from the host stack!)
		// Need to do something smart in hleCall. But it's better than printing function name and args from the wrong function.
		
		if (stackSize == 1) {
			HLEFormatLogArgs(currentMIPS, formatted_args, sizeof(formatted_args), hleFunc->argmask);
		} else {
			truncate_cpy(formatted_args, "...N/A...");
		}

		funcName = hleFunc->name;
		funcFlags = hleFunc->flags;
	} else {
		formatted_args[0] = '?';
		formatted_args[1] = '\0';
	}

	const char *fmt;
	const char *errStr = nullptr;
	switch (retmask) {
	case 'x':
	case 'X':
		if (retmask == 'x') {
			// Truncate the high bits of the result (from any sign extension.)
			res = (u32)res;
		}
		if (retmask == 'x' && (int)res < 0 && (errStr = KernelErrorToString((u32)res))) {
			// It's a known syscall error code, let's display it as string.
			fmt = "%sSCE_KERNEL_ERROR_%s=%s(%s)%s";
		} else {
			fmt = "%s%08llx=%s(%s)%s";
			errStr = nullptr;  // We check errstr later to determine which format to use.
		}
		break;
	case 'i':
	case 'I':
		if (retmask == 'i' && (int)res < 0 && (errStr = KernelErrorToString((u32)res))) {
			// It's a known syscall error code, let's display it as string.
			fmt = "%s%s=%s(%s)%s";
		} else {
			fmt = "%s%lld=%s(%s)%s";
			errStr = nullptr;  // We check errstr later to determine which format to use.
		}
		break;
	case 'f':
		// TODO: For now, floats are just shown as bits.
		fmt = "%s%08llx=%s(%s)%s";
		break;
	case 'v':
		// Void. Return value should not be shown. (the first %s is the "K " string, see below).
		fmt = "%s%s(%s)%s";
		break;
	case '?':
		// Unknown return format. Should we log extra?
		fmt = "%s%s(%s)%s";
		break;
	default:
		_dbg_assert_msg_(false, "Invalid return format: %c", retmask);
		fmt = "%s%08llx=%s(%s)%s";
		break;
	}

	const char *kernelFlag = (funcFlags & HLE_KERNEL_SYSCALL) ? "K " : "";
	if (retmask != 'v' && retmask != '?') {
		if (errStr) {
			GenericLog(t, level, file, line, fmt, kernelFlag, errStr, funcName, formatted_args, formatted_reason);
		} else {
			GenericLog(t, level, file, line, fmt, kernelFlag, res, funcName, formatted_args, formatted_reason);
		}
	} else {
		// Skipping the res argument for this format string.
		GenericLog(t, level, file, line, fmt, kernelFlag, funcName, formatted_args, formatted_reason);
	}

	if (reportTag) {
		// A blank string means always log, not just once.
		if (reportTag[0] == '\0' || Reporting::ShouldLogNTimes(reportTag, 1)) {
			// Here we want the original key, so that different args, etc. group together.
			std::string key = std::string(kernelFlag) + std::string("%08x=") + funcName + "(%s)";
			if (reason != nullptr) {
				key += ": ";
				key += reason;
			}

			char formatted_message[8192];
			if (retmask != 'v') {
				if (errStr) {
					snprintf(formatted_message, sizeof(formatted_message), fmt, kernelFlag, errStr, funcName, formatted_args, formatted_reason);
				} else {
					snprintf(formatted_message, sizeof(formatted_message), fmt, kernelFlag, res, funcName, formatted_args, formatted_reason);
				}
			} else {
				snprintf(formatted_message, sizeof(formatted_message), fmt, kernelFlag, funcName, formatted_args, formatted_reason);
			}
			Reporting::ReportMessageFormatted(key.c_str(), formatted_message);
		}
	}
}
