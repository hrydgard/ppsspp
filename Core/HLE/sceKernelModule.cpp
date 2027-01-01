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

#include <algorithm>
#include <map>
#include <set>

#include "zlib.h"

#include "Common/Data/Convert/SmallDataConvert.h"
#include "Common/Profiler/Profiler.h"
#include "Common/Serialize/Serializer.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/Serialize/SerializeMap.h"
#include "Common/Serialize/SerializeSet.h"
#include "Common/File/FileUtil.h"
#include "Common/StringUtils.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Common/System/OSD.h"
#include "Common/Data/Text/I18n.h"
#include "Common/Data/Text/StringWriter.h"

#include "Core/Config.h"
#include "Core/Core.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/FunctionWrappers.h"
#include "Core/HLE/HLETables.h"
#include "Core/HLE/Plugins.h"
#include "Core/HLE/ReplaceTables.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/Reporting.h"
#include "Core/Loaders.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/MIPSAnalyst.h"
#include "Core/MIPS/MIPSCodeUtils.h"
#include "Core/ELF/ElfReader.h"
#include "Core/ELF/PBPReader.h"
#include "Core/ELF/PrxDecrypter.h"
#include "Core/HLE/scePspNpDrm_user.h"
#include "Core/Util/KL4E.h"
#include "Core/Util/PSARUnpack.h"
#include "Core/FileSystems/FileSystem.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/Util/BlockAllocator.h"
#include "Core/CoreTiming.h"
#include "Core/ConfigValues.h"
#include "Core/PSPLoaders.h"
#include "Core/System.h"
#include "Core/MemMapHelpers.h"
#include "Core/Debugger/LineInfo.h"
#include "Core/Debugger/SymbolMap.h"
#include "Core/HLE/sceKernel.h"
#include "Core/HLE/sceKernelModule.h"
#include "Core/HLE/SystemCtrl.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceKernelInterrupt.h"
#include "Core/HLE/PopsBoot.h"
#include "Core/HLE/sceKernelMemory.h"
#include "Core/HLE/sceMpeg.h"
#include "Core/HLE/scePsmf.h"
#include "Core/HLE/sceAtrac.h"
#include "Core/HLE/sceIo.h"
#include "Core/HLE/sceUmd.h"
#include "Core/HLE/KernelWaitHelpers.h"
#include "Core/ELF/ParamSFO.h"

#include "GPU/Debugger/Playback.h"
#include "GPU/GPU.h"
#include "GPU/GPUCommon.h"
#include "GPU/GPUState.h"

enum : u32 {
	// Function exports.
	NID_MODULE_START = 0xD632ACDB,
	NID_MODULE_STOP = 0xCEE8593C,
	NID_MODULE_REBOOT_BEFORE = 0x2F064FA6,
	NID_MODULE_REBOOT_PHASE = 0xADF12745,
	NID_MODULE_BOOTSTART = 0xD3744BE0,

	// Variable exports.
	NID_MODULE_INFO = 0xF01D73A7,
	NID_MODULE_START_THREAD_PARAMETER = 0x0F7C276C,
	NID_MODULE_STOP_THREAD_PARAMETER = 0xCF0CC697,
	NID_MODULE_REBOOT_BEFORE_THREAD_PARAMETER = 0xF4F4299D,
	NID_MODULE_SDK_VERSION = 0x11B97506,
};

struct LieModuleEntry {
	const char *path;
	const char *name;
};

// This is a workaround for misbehaving homebrew (like TBL's Suicide Barbie (Final)) and games (like Drive 76).
// In the case of Driver 76, it uses sceKernelGetModuleIdList and sceKernelQueryModuleInfo to check if adhoc modules are loaded
static const struct LieModuleEntry lieAboutSuccessModules[] = {
	{ "flash0:/kd/audiocodec.prx", "sceAudiocodec_Driver" },
	{ "flash0:/kd/audiocodec_260.prx", "sceAudiocodec_Driver" },
	{ "flash0:/kd/libatrac3plus.prx", "sceATRAC3plus_Library" },
	{ "disc0:/PSP_GAME/SYSDIR/UPDATE/EBOOT.BIN", "" },
	{ "flash0:/kd/ifhandle.prx", "sceNet_Service" },
	{ "flash0:/kd/pspnet.prx", "sceNet_Library" },
	{ "flash0:/kd/pspnet_inet.prx", "sceNetInet_Library" },
	{ "flash0:/kd/pspnet_apctl.prx", "sceNetApctl_Library" },
	{ "flash0:/kd/pspnet_resolver.prx", "sceNetResolver_Library" },
	{ "flash0:/kd/pspnet_adhoc.prx", "sceNetAdhoc_Library" },
	{ "flash0:/kd/pspnet_adhocctl.prx", "sceNetAdhocctl_Library" },
	{ "flash0:/kd/pspnet_adhoc_matching.prx", "sceNetAdhocMatching_Library" },
	{ "flash0:/kd/pspnet_adhoc_download.prx", "sceNetAdhocDownload_Library" },
	{ "flash0:/kd/pspnet_adhoc_discover.prx", "sceNetAdhocDiscover_Library" },
};

static const bool liedAboutThisModule(PSPModule *mod) {
	for (int i = 0 ; i < ARRAY_SIZE(lieAboutSuccessModules) ; i++) {
		if (strcmp(lieAboutSuccessModules[i].name, mod->GetName()) == 0){
			return true;
		}
	}
	return false;
}

const char *NativeModuleStatusToString(NativeModuleStatus status) {
	switch (status) {
	case MODULE_STATUS_STARTING: return "STARTING";
	case MODULE_STATUS_STARTED: return "STARTED";
	case MODULE_STATUS_STOPPING: return "STOPPING";
	case MODULE_STATUS_STOPPED: return "STOPPED";
	case MODULE_STATUS_UNLOADING: return "UNLOADING";
	default: return "(err)";
	}
}

static void ImportVarSymbol(WriteVarSymbolState &state, const VarSymbolImport &var);
static void ExportVarSymbol(const VarSymbolExport &var);
static void UnexportVarSymbol(const VarSymbolExport &var);

static void ImportFuncSymbol(const FuncSymbolImport &func, bool reimporting, const char *importingModule);
static void ExportFuncSymbol(const FuncSymbolExport &func);
static void UnexportFuncSymbol(const FuncSymbolExport &func);

// Custom-firmware "SystemControl" (SystemCtrlForKernel) start-module handler, registered by
// Chinese-patch loaders (see sctrlHENSetStartModuleHandler below).
static u32 g_startModuleHandler = 0;

// LoadCore's control block, for sceKernelQueryLoadCoreCB. Made on first use.
static u32 g_loadCoreCB = 0;

// Import hooking done by custom firmware modules (ARK-4's vshctrl) through SystemCtrlForKernel.
// Import stubs a CFW rewrote with sctrlHookImportByNID, and the first word it wrote: relinking
// imports (another module loading, a savestate) must leave those alone, but not a new module that
// has since been loaded over the same memory.
static std::map<u32, u32> g_hookedImportStubs;
// sctrlHENPatchSyscall's redirects of a function's user-mode imports, as stubAddr = the new target.
static std::vector<FuncSymbolImport> g_syscallRedirects;
// Callable stubs handed out by sctrlHENFindFunction for HLE functions, which have no address of
// their own. stubAddr is the stub.
static std::vector<FuncSymbolImport> g_hleFunctionStubs;
// HLE functions a CFW hijacked (sctrlHENHijackFunction on one of those stubs), which on the PSP
// patches the function itself: every import of it, kernel or user, goes to stubAddr.
static std::vector<FuncSymbolImport> g_hijackRedirects;
// The main module's thread, until a start-module handler is registered (or the next LoadExec).
static SceUID g_mainModuleThread;
static SceUID g_mainModuleThreadModule;
// Where it starts, before a trampoline for a start-module handler went in front.
static u32 g_mainModuleEntry;
// ARK's FLASH0.ARK (see FindArkFlash0Entry), read once per boot rather than reopened for every module load.
static std::vector<u8> g_arkFlash0;
static bool g_arkFlash0Read = false;

static bool KernelImportModuleFuncs(PSPModule *module, u32 *firstImportStubAddr, bool reimporting = false);

// by QueryModuleInfo
struct ModuleInfo {
	SceSize_le size;
	u32_le nsegment;
	u32_le segmentaddr[4];
	u32_le segmentsize[4];
	u32_le entry_addr;
	u32_le gp_value;
	u32_le text_addr;
	u32_le text_size;
	u32_le data_size;
	u32_le bss_size;
	u16_le attribute;
	u8 version[2];
	char name[28];
};

struct PspLibStubEntry {
	u32_le name;
	u16_le version;
	u16_le flags;
	u8 size;
	u8 numVars;
	u16_le numFuncs;
	// each symbol has an associated nid; nidData is a pointer
	// (in .rodata.sceNid section) to an array of longs, one
	// for each function, which identifies the function whose
	// address is to be inserted.
	//
	// The hash is the first 4 bytes of a SHA-1 hash of the function
	// name.	(Represented as a little-endian long, so the order
	// of the bytes is reversed.)
	u32_le nidData;
	// the address of the function stubs where the function address jumps
	// should be filled in
	u32_le firstSymAddr;
	// Optional, this is where var relocations are.
	// They use the format: u32 addr, u32 nid, ...
	// WARNING: May have garbage if size < 6.
	u32_le varData;
	// Not sure what this is yet, assume garbage for now.
	// TODO: Tales of the World: Radiant Mythology 2 has something here?
	u32_le extra;
};

PSPModule::~PSPModule() {
	if (memoryBlockAddr) {
		if (g_Config.bAutoSaveLoadSymbols) {
			// Must happen before UnloadModule() below, while this module's symbols are still
			// active (SaveModuleSymbols itself doesn't care, but GetModuleIndexByName's
			// active-module lookup does).
			char moduleName[29] = { 0 };
			truncate_cpy(moduleName, nm.name);
			int idx = g_symbolMap->GetModuleIndexByName(moduleName);
			if (idx > 0) {
				Path path = SymbolMap::GetModuleSymbolsPath(moduleName, g_symbolMap->GetModuleCrc(idx));
				g_symbolMap->SaveModuleSymbols(idx, path, g_paramSFO.GetDiscID(), g_paramSFO.GetValueString("TITLE"));
			}
		}

		// If it's either below user memory, or using a high kernel bit, it's in kernel.
		if (BlockAllocator *alloc = BlockAllocatorFromAddr(memoryBlockAddr); alloc == &volatileMemory) {
			volatileMemory.Free(memoryBlockAddr);
		} else if (memoryBlockAddr < PSP_GetUserMemoryBase() || memoryBlockAddr > PSP_GetUserMemoryEnd()) {
			kernelMemory.Free(memoryBlockAddr);
		} else {
			userMemory.Free(memoryBlockAddr);
		}
		g_symbolMap->UnloadModule(memoryBlockAddr, memoryBlockSize);
		// Deliberately *not* dropping this module's line info here. Loading a savestate deletes
		// every kernel object and rebuilds it (KernelObjectPool::Clear), so removing on destruction
		// threw the line table away every time a state was loaded - and for an ELF launched
		// directly there's no file left to read it back from. Same as SymbolMap: keep what you have,
		// and let the module that next claims the address range replace it.
	}

	if (modulePtr.ptr) {
		//Only alloc at kernel memory.
		kernelMemory.Free(modulePtr.ptr);
	}
}

u32 PSPModule::GetMissingErrorCode() {
	return SCE_KERNEL_ERROR_UNKNOWN_MODULE;
}

void PSPModule::DoState(PointerWrap &p) {
	auto s = p.Section("Module", 1, 7);
	if (!s)
		return;

	if (s >= 5) {
		Do(p, nm);
	} else {
		char temp[192];
		NativeModule *pnm = &nm;
		char *ptemp = temp;
		DoArray(p, ptemp, 0xC0);
		memcpy(pnm, ptemp, 0x2C);
		pnm->modid = GetUID();
		memcpy(((uint8_t *)pnm) + 0x30, ((uint8_t *)ptemp) + 0x2C, 0xC0 - 0x2C);
	}

	TerminateLoadedCString(p, nm.name);

	if (s >= 6)
		Do(p, crc);

	Do(p, memoryBlockAddr);
	Do(p, memoryBlockSize);
	Do(p, isFake);

	if (s < 2) {
		bool isStarted = false;
		Do(p, isStarted);
		if (isStarted)
			nm.status = MODULE_STATUS_STARTED;
		else
			nm.status = MODULE_STATUS_STOPPED;
	}

	if (s >= 3) {
		Do(p, textStart);
		Do(p, textEnd);
	}
	if (s >= 4) {
		Do(p, libstub);
		Do(p, libstubend);
	}

	if (s >= 5) {
		Do(p, modulePtr.ptr);
	}
	if (s >= 7) {
		// LoadExec's thread waits for plugins (and VSH modules) to start, with no timeout.
		Do(p, pluginWaitingThread);
		Do(p, startingPlugins);
	} else if (p.mode == p.MODE_READ) {
		pluginWaitingThread = 0;
		startingPlugins.clear();
	}

	ModuleWaitingThread mwt = { 0 };
	Do(p, waitingThreads, mwt);
	FuncSymbolExport fsx = { {0} };
	Do(p, exportedFuncs, fsx);
	FuncSymbolImport fsi = { {0} };
	Do(p, importedFuncs, fsi);
	VarSymbolExport vsx = { {0} };
	Do(p, exportedVars, vsx);
	VarSymbolImport vsi = { {0} };
	Do(p, importedVars, vsi);
	for (auto &sym : exportedFuncs) {
		TerminateLoadedCString(p, sym.moduleName);
	}
	for (auto &sym : importedFuncs) {
		TerminateLoadedCString(p, sym.moduleName);
	}
	for (auto &sym : exportedVars) {
		TerminateLoadedCString(p, sym.moduleName);
	}
	for (auto &sym : importedVars) {
		TerminateLoadedCString(p, sym.moduleName);
	}

	if (p.mode == p.MODE_READ) {
		// On load state, we re-examine in case our syscall ids changed.
		if (libstub != 0) {
			importedFuncs.clear();
			// Imports reloaded in KernelModuleDoState.
		} else {
			// Older save state.  Let's still reload, but this may not pick up new flags, etc.
			bool foundBroken = false;
			auto importedFuncsState = importedFuncs;
			importedFuncs.clear();
			for (const auto &func : importedFuncsState) {
				if (func.moduleName[KERNELOBJECT_MAX_NAME_LENGTH] != '\0' || !Memory::IsValidAddress(func.stubAddr)) {
					foundBroken = true;
				} else {
					ImportFunc(func, true);
				}
			}

			if (foundBroken) {
				ERROR_LOG(Log::Loader, "Broken stub import data while loading state");
			}
		}

		char moduleName[29] = { 0 };
		truncate_cpy(moduleName, nm.name);
		if (memoryBlockAddr != 0) {
			// Re-registering is enough to bring both back: SymbolMap keeps every symbol it has ever
			// seen and just rebuilds its active view from the loaded modules, and line info is no
			// longer dropped when a module is destroyed (see ~PSPModule). So there's nothing to
			// re-read here, and a state load doesn't pay for re-parsing the companion ELF.
			g_symbolMap->AddModule(moduleName, memoryBlockAddr, memoryBlockSize, crc);
			if (g_Config.bAutoSaveLoadSymbols) {
				int idx = g_symbolMap->GetModuleIndexByName(moduleName);
				if (idx > 0) {
					g_symbolMap->LoadModuleSymbols(idx, SymbolMap::GetModuleSymbolsPath(moduleName, crc));
				}
			}
		}
	}

	HLEPlugins::DoState(p);

	RebuildImpExpModuleNames();
}

void PSPModule::ImportFunc(const FuncSymbolImport &func, bool reimporting) {
	if (!Memory::IsValidAddress(func.stubAddr)) {
		WARN_LOG_REPORT(Log::Loader, "Invalid address for syscall stub %s %08x", func.moduleName, func.nid);
		return;
	}

	const char *funcName = GetHLEFuncName(func.moduleName, func.nid);
	char temp[256];
	if (funcName) {
		snprintf(temp, sizeof(temp), "zz_%s", funcName);
	} else {
		snprintf(temp, sizeof(temp), "zz_%s_%08x", func.moduleName, func.nid);
	}

	DEBUG_LOG(Log::Loader, "Importing %s : %08x", temp, func.stubAddr);

	// Add the symbol to the symbol map for debugging.
	g_symbolMap->AddFunction(temp, func.stubAddr, 8);

	// Keep track and actually hook it up if possible.
	importedFuncs.push_back(func);
	impModuleNames.insert(func.moduleName);
	ImportFuncSymbol(func, reimporting, GetName());
}

void PSPModule::ImportVar(WriteVarSymbolState &state, const VarSymbolImport &var) {
	// Keep track and actually hook it up if possible.
	importedVars.push_back(var);
	impModuleNames.insert(var.moduleName);
	ImportVarSymbol(state, var);
}

void PSPModule::ExportFunc(const FuncSymbolExport &func) {
	if (isFake) {
		return;
	}
	exportedFuncs.push_back(func);
	expModuleNames.insert(func.moduleName);
	ExportFuncSymbol(func);
}

void PSPModule::ExportVar(const VarSymbolExport &var) {
	if (isFake) {
		return;
	}
	exportedVars.push_back(var);
	expModuleNames.insert(var.moduleName);
	ExportVarSymbol(var);
}

void PSPModule::GetQuickInfo(char *ptr, int size) {
	snprintf(ptr, size, "%d.%d %sname=%s gp=%08x entry=%08x",
		nm.version[1], nm.version[0],
		isFake ? "(faked) " : "",
		nm.name,
		nm.gp_value,
		nm.entry_addr);
}

void PSPModule::GetLongInfo(char *ptr, int bufSize) const {
	StringWriter w(ptr, bufSize);
	w.F("%s: Version %d.%d. %d segments", nm.name, nm.version[1], nm.version[0], nm.nsegment).endl();
	w.F("Memory block: %08x (%08x/%d bytes)", memoryBlockAddr, memoryBlockSize, memoryBlockSize).endl();
	// nm.nsegment is attacker-controlled (up to u32 max) but segmentaddr/
	// segmentsize are fixed 4-entry arrays; clamp like the other consumers.
	for (int i = 0; i < (int)nm.nsegment && i < 4; i++) {
		w.F("  %08x (%08x bytes)\n", nm.segmentaddr[i], nm.segmentsize[i]);
	}
	w.F("Text: %08x (%08x bytes)\n", nm.text_addr, nm.text_size);
	w.F("Data: %08x (%08x bytes)\n", GetDataAddr(), nm.data_size);
	w.F("BSS: %08x (%08x bytes)\n", GetBSSAddr(), nm.bss_size);
	w.F("Entry: %08x GP: %08x\n", nm.entry_addr, nm.gp_value);
	w.F("Status: %08x\n", nm.status);
}

KernelObject *__KernelModuleObject()
{
	return new PSPModule;
}

class AfterModuleEntryCall : public PSPAction {
public:
	AfterModuleEntryCall() {}
	SceUID moduleID_;
	u32 retValAddr;
	void run(MipsCall &call) override;
	void DoState(PointerWrap &p) override {
		auto s = p.Section("AfterModuleEntryCall", 1);
		if (!s)
			return;

		Do(p, moduleID_);
		Do(p, retValAddr);
	}
	static PSPAction *Create() {
		return new AfterModuleEntryCall;
	}
};

void AfterModuleEntryCall::run(MipsCall &call) {
	Memory::WriteOrException_U32(retValAddr, currentMIPS->r[MIPS_REG_V0]);
}

//////////////////////////////////////////////////////////////////////////
// MODULES
//////////////////////////////////////////////////////////////////////////
struct StartModuleInfo
{
	u32_le size;
	u32_le mpidtext;
	u32_le mpiddata;
	u32_le threadpriority;
	u32_le threadattributes;
};

struct SceKernelLMOption {
	SceSize_le size;
	SceUID_le mpidtext;
	SceUID_le mpiddata;
	u32_le flags;
	char position;
	char access;
	char creserved[2];
};

static u32 KernelLoadModuleFromData(const char *name, std::vector<uint8_t> &fileData, u32 flags, const SceKernelLMOption *lmoption, bool *tryLoadExec, const u8 *secureId = nullptr, const u32 *fuseId = nullptr);
static void InstallHLEFunctionBody(const char *userLibrary, const char *kernelLibrary, u32 nid);

struct SceKernelSMOption {
	SceSize_le size;
	SceUID_le mpidstack;
	SceSize_le stacksize;
	s32_le priority;
	u32_le attribute;
};

//////////////////////////////////////////////////////////////////////////
// STATE BEGIN
static int actionAfterModule;

static std::set<SceUID> loadedModules;

u32 KernelFindModuleExport(const char *libraryName, u32 nid) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module) {
			continue;
		}
		for (const FuncSymbolExport &func : module->exportedFuncs) {
			if (func.nid == nid && !strncmp(func.moduleName, libraryName, KERNELOBJECT_MAX_NAME_LENGTH)) {
				return func.symAddr;
			}
		}
	}
	return 0;
}

u32 KernelFindModuleImport(const char *moduleName, const char *libraryName, u32 nid) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || strcmp(module->GetName(), moduleName) != 0) {
			continue;
		}
		for (const FuncSymbolImport &func : module->importedFuncs) {
			if (func.nid == nid && !strncmp(func.moduleName, libraryName, KERNELOBJECT_MAX_NAME_LENGTH)) {
				return func.stubAddr;
			}
		}
	}
	return 0;
}

// Set once we've seen a PSP_MODULE_VSH_MODE module load (i.e. we're booting the VSH rather
// than a game), and reset on the next __KernelLoadExec. See ShouldHLEModuleForLoad below.
static bool g_runningVSH = false;
// The NAND firmware's sceKernelDevkitVersion, while the XMB runs. 0 until asked for.
static u32 g_vshDevkitVersion = 0;
// What the XMB passed as vshmain args when it launched the running game, to hand back on exit.
// Survives the kernel reset that LoadExec does, so it isn't cleared with the rest of this file's state.
static std::vector<u8> g_vshmainArgs;

u32 __KernelVSHDevkitVersion() {
	if (!g_runningVSH) {
		return 0;
	}
	if (g_vshDevkitVersion == 0) {
		// version.txt's "system:57716@release_660,0x06060010:" line has it as the firmware reports it,
		// "release:6.61:" in the usual form. 1 if neither, so we don't read it again.
		g_vshDevkitVersion = 1;
		std::vector<u8> data;
		if (pspFileSystem.ReadEntireFile("flash0:/vsh/etc/version.txt", data, true) >= 0) {
			const std::string text(data.begin(), data.end());
			std::vector<std::string_view> lines;
			SplitString(text, '\n', lines);
			for (std::string_view line : lines) {
				line = StripSpaces(line);
				if (startsWith(line, "system:")) {
					const size_t hex = line.find(",0x");
					if (hex != std::string_view::npos) {
						const u32 value = (u32)strtoul(std::string(line.substr(hex + 3, 8)).c_str(), nullptr, 16);
						if (value > 0x01000000) {
							g_vshDevkitVersion = value;
							break;
						}
					}
				} else if (startsWith(line, "release:") && line.size() >= strlen("release:") + 4) {
					const std::string_view v = line.substr(strlen("release:"));
					if (v[1] == '.' && isdigit(v[0]) && isdigit(v[2]) && isdigit(v[3])) {
						g_vshDevkitVersion = ((v[0] - '0') << 24) | ((v[2] - '0') << 16) | ((v[3] - '0') << 8) | 0x10;
					}
				}
			}
		}
	}
	return g_vshDevkitVersion > 1 ? g_vshDevkitVersion : 0;
}

bool __KernelIsRunningVSH() {
	return g_runningVSH;
}

// A sceKernelLoadModule whose caller is waiting for the file to be read. The module is only put
// in memory when the wait ends - see sceKernelLoadModule.
struct PendingModuleLoad {
	std::string name;
	u32 flags = 0;
	bool hasOption = false;
	SceKernelLMOption option{};

	void DoState(PointerWrap &p) {
		auto s = p.Section("PendingModuleLoad", 1);
		if (!s)
			return;
		Do(p, name);
		Do(p, flags);
		Do(p, hasOption);
		p.DoVoid(&option, sizeof(option));
	}
};
// By waiting thread.
static std::map<SceUID, PendingModuleLoad> g_pendingModuleLoads;
static int eventModuleLoadDone = -1;
// The wait ID of a thread in sceKernelLoadModule, so hleDelayResult's event can't end that wait.
static const SceUID LOAD_MODULE_WAIT_ID = 0x4C4D;
// STATE END
//////////////////////////////////////////////////////////////////////////

// The VSH's kernel modules that are loaded but not started yet, in boot order. Like the plugin
// wait it piggybacks on, this only lives through the first moments of a boot and isn't saved.
static std::vector<SceUID> g_vshModulesToStart;
static SceUID g_vshModuleStarting = 0;

static void __KernelLoadModuleDone(u64 userdata, int cyclesLate);

static void __KernelModuleInit() {
	actionAfterModule = __KernelRegisterActionType(AfterModuleEntryCall::Create);
	eventModuleLoadDone = CoreTiming::RegisterEvent("LoadModuleDone", &__KernelLoadModuleDone);
}

// Set for the next load by the savestate code: code the load left as it was.
static std::vector<std::pair<u32, u32>> g_unchangedCodeOnLoad;

void __KernelModuleSetUnchangedCodeOnLoad(std::vector<std::pair<u32, u32>> unchanged) {
	g_unchangedCodeOnLoad = std::move(unchanged);
}

std::vector<std::pair<u32, u32>> __KernelModuleCodeRanges() {
	std::vector<std::pair<u32, u32>> ranges;
	u32 error;
	for (SceUID moduleId : loadedModules) {
		const PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		// textEnd is the last instruction.
		if (module && !module->isFake && module->textStart != 0 && module->textEnd >= module->textStart) {
			ranges.emplace_back(module->textStart, module->textEnd + 4 - module->textStart);
		}
	}
	return ranges;
}

std::vector<LoadedModuleCode> __KernelLoadedModuleCode() {
	std::vector<LoadedModuleCode> modules;
	u32 error;
	for (SceUID moduleId : loadedModules) {
		const PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || module->isFake || module->textStart == 0 || module->textEnd < module->textStart) {
			continue;
		}
		// textEnd is the last instruction.
		modules.push_back({ std::string(module->nm.name, strnlen(module->nm.name, sizeof(module->nm.name))), module->textStart, module->textEnd + 4 - module->textStart });
	}
	std::sort(modules.begin(), modules.end(), [](const LoadedModuleCode &a, const LoadedModuleCode &b) {
		return a.address < b.address;
	});
	return modules;
}

void __KernelModuleDoState(PointerWrap &p) {
	auto s = p.Section("sceKernelModule", 1, 8);
	if (!s)
		return;

	Do(p, actionAfterModule);

	// TODO: Only needed during read, right?
	__KernelRestoreActionType(actionAfterModule, AfterModuleEntryCall::Create);

	if (s >= 2) {
		Do(p, loadedModules);
	}
	if (s >= 3) {
		Do(p, g_runningVSH);
	} else if (p.mode == p.MODE_READ) {
		// Derive it the way the loader sets it.
		g_runningVSH = false;
		for (SceUID moduleId : loadedModules) {
			u32 error;
			PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
			if (module && ((module->nm.attribute & PSP_MODULE_VSH_MODE) != 0 || equals(module->nm.name, "vsh_module"))) {
				g_runningVSH = true;
			}
		}
	}

	if (s >= 4) {
		Do(p, g_startModuleHandler);
	} else if (p.mode == p.MODE_READ) {
		g_startModuleHandler = 0;
	}

	if (s >= 5) {
		Do(p, g_pendingModuleLoads);
		Do(p, eventModuleLoadDone);
	} else if (p.mode == p.MODE_READ) {
		g_pendingModuleLoads.clear();
		eventModuleLoadDone = -1;
	}
	CoreTiming::RestoreRegisterEvent(eventModuleLoadDone, "LoadModuleDone", &__KernelLoadModuleDone);

	if (s >= 6) {
		Do(p, g_vshModulesToStart);
		Do(p, g_vshModuleStarting);
	} else if (p.mode == p.MODE_READ) {
		g_vshModulesToStart.clear();
		g_vshModuleStarting = 0;
	}

	if (s >= 7) {
		Do(p, g_loadCoreCB);
	} else if (p.mode == p.MODE_READ) {
		g_loadCoreCB = 0;
	}

	// Before the imports get relinked below, which needs to know about these.
	if (s >= 8) {
		Do(p, g_hookedImportStubs);
		FuncSymbolImport fsi = { {0} };
		Do(p, g_syscallRedirects, fsi);
		Do(p, g_hleFunctionStubs, fsi);
		for (auto &sym : g_syscallRedirects) {
			TerminateLoadedCString(p, sym.moduleName);
		}
		for (auto &sym : g_hleFunctionStubs) {
			TerminateLoadedCString(p, sym.moduleName);
		}
		Do(p, g_mainModuleThread);
		Do(p, g_mainModuleThreadModule);
		Do(p, g_hijackRedirects, fsi);
		for (auto &sym : g_hijackRedirects) {
			TerminateLoadedCString(p, sym.moduleName);
		}
		Do(p, g_mainModuleEntry);
	} else if (p.mode == p.MODE_READ) {
		g_hijackRedirects.clear();
		g_hookedImportStubs.clear();
		g_syscallRedirects.clear();
		g_hleFunctionStubs.clear();
		g_mainModuleThread = 0;
		g_mainModuleThreadModule = 0;
		g_mainModuleEntry = 0;
	}

	if (p.mode == p.MODE_READ) {
		u32 error;
		// We process these late, since they depend on loadedModules for interlinking.
		for (SceUID moduleId : loadedModules) {
			PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
			if (module && module->libstub != 0) {
				if (!KernelImportModuleFuncs(module, nullptr, true)) {
					ERROR_LOG(Log::Loader, "Something went wrong loading imports on load state");
				}
			}
		}
		// A module that was only loaded in the state was never scanned, so nothing in it could be
		// replaced or hooked (or show up as functions in the debugger.)
		for (SceUID moduleId : loadedModules) {
			PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
			if (!module || module->isFake || module->textEnd <= module->textStart) {
				continue;
			}
			// textEnd is inclusive.
			if (Memory::IsValid4AlignedRange(module->textStart, module->textEnd + 4 - module->textStart) &&
				!MIPSAnalyst::HasFunctionsInRange(module->textStart, module->textEnd + 4)) {
				MIPSAnalyst::ScanForFunctions(module->textStart, module->textEnd, true);
			}
		}
		// The functions were found in memory from before the load, where other code may have been
		// (an overlay module, say.) Hash them from what's there now, so a hook only goes where it matches.
		// Only what the load may have changed: hashing it all again takes milliseconds.
		MIPSAnalyst::RehashFunctions(g_unchangedCodeOnLoad);
		g_unchangedCodeOnLoad.clear();
		if (g_Config.bFuncReplacements) {
			MIPSAnalyst::ReplaceFunctions();
		}
	}
}

void __KernelModuleShutdown() {
	loadedModules.clear();
	g_pendingModuleLoads.clear();
	g_vshModulesToStart.clear();
	g_vshModuleStarting = 0;
	g_loadCoreCB = 0;
	g_startModuleHandler = 0;
	g_vshDevkitVersion = 0;
	g_arkFlash0.clear();
	g_arkFlash0Read = false;
	g_hookedImportStubs.clear();
	g_syscallRedirects.clear();
	g_hleFunctionStubs.clear();
	g_hijackRedirects.clear();
	g_mainModuleThread = 0;
	g_mainModuleThreadModule = 0;
	g_mainModuleEntry = 0;
	MIPSAnalyst::Reset();
	HLEPlugins::Unload();
}

// Sometimes there are multiple LO16's or HI16's per pair, even though the ABI says nothing of this.
// For multiple LO16's, we need the original (unrelocated) instruction data of the HI16.
// For multiple HI16's, we just need to set each one.
struct HI16RelocInfo {
	u32 addr;
	u32 data;
};
// We have to post-process the HI16 part, since it might be +1 or not depending on the LO16 value.
// For that purpose, we use this state to track HI16s to adjust.
struct WriteVarSymbolState {
	u32 lastHI16ExportAddress = 0;
	std::vector<HI16RelocInfo> lastHI16Relocs;
	bool lastHI16Processed = true;
};

static void WriteVarSymbol(WriteVarSymbolState &state, u32 exportAddress, u32 relocAddress, u8 type, bool reverse = false) {
	u32 relocData = Memory::Read_Instruction(relocAddress).encoding;

	switch (type) {
	case R_MIPS_NONE:
		WARN_LOG_REPORT(Log::Loader, "Var relocation type NONE - %08x => %08x", exportAddress, relocAddress);
		break;

	case R_MIPS_32:
		if (!reverse) {
			relocData += exportAddress;
		} else {
			relocData -= exportAddress;
		}
		break;

	// Not really tested, but should work...
	/*
	case R_MIPS_26:
		if (exportAddress % 4 || (exportAddress >> 28) != ((relocAddress + 4) >> 28)) {
			WARN_LOG_REPORT(Log::Loader, "Bad var relocation addresses for type 26 - %08x => %08x", exportAddress, relocAddress)
		} else {
			if (!reverse) {
				relocData = (relocData & ~0x03ffffff) | ((relocData + (exportAddress >> 2)) & 0x03ffffff);
			} else {
				relocData = (relocData & ~0x03ffffff) | ((relocData - (exportAddress >> 2)) & 0x03ffffff);
			}
		}
		break;
	*/

	case R_MIPS_HI16:
		if (state.lastHI16ExportAddress != exportAddress) {
			if (!state.lastHI16Processed && !state.lastHI16Relocs.empty()) {
				WARN_LOG_REPORT(Log::Loader, "Unsafe unpaired HI16 variable relocation @ %08x / %08x", state.lastHI16Relocs[state.lastHI16Relocs.size() - 1].addr, relocAddress);
			}

			state.lastHI16ExportAddress = exportAddress;
			state.lastHI16Relocs.clear();
		}

		// After this will be an R_MIPS_LO16.  If that addition overflows, we need to account for it in HI16.
		// The R_MIPS_LO16 and R_MIPS_HI16 will often be *different* relocAddress values.
		HI16RelocInfo reloc;
		reloc.addr = relocAddress;
		reloc.data = Memory::Read_Instruction(relocAddress).encoding;
		state.lastHI16Relocs.push_back(reloc);
		state.lastHI16Processed = false;
		break;

	case R_MIPS_LO16:
		{
			// Sign extend the existing low value (e.g. from addiu.)
			const u32 offsetLo = SignExtend16ToU32(relocData);
			u32 full = exportAddress;
			// This is only used in the error case (no hi/wrong hi.)
			if (!reverse) {
				full = offsetLo + exportAddress;
			} else {
				full = offsetLo - exportAddress;
			}

			// The ABI requires that these come in pairs, at least.
			if (state.lastHI16Relocs.empty()) {
				ERROR_LOG_REPORT(Log::Loader, "LO16 without any HI16 variable import at %08x for %08x", relocAddress, exportAddress);
			// Try to process at least the low relocation...
			} else if (state.lastHI16ExportAddress != exportAddress) {
				ERROR_LOG_REPORT(Log::Loader, "HI16 and LO16 imports do not match at %08x for %08x (should be %08x)", relocAddress, state.lastHI16ExportAddress, exportAddress);
			} else {
				// Process each of the HI16.  Usually there's only one.
				for (const auto &reloc : state.lastHI16Relocs) {
					if (!reverse) {
						full = (reloc.data << 16) + offsetLo + exportAddress;
					} else {
						full = (reloc.data << 16) + offsetLo - exportAddress;
					}
					// The low instruction will be a signed add, which means (full & 0x8000) will subtract.
					// We add 1 in that case so that it ends up the right value.
					u16 high = (full >> 16) + ((full & 0x8000) ? 1 : 0);
					Memory::WriteUnchecked_U32((reloc.data & ~0xFFFF) | high, reloc.addr);
					currentMIPS->InvalidateICacheRangeDeferred(reloc.addr, 4);
				}
				state.lastHI16Processed = true;
			}

			// With full set above (hopefully), now we just need to correct the low instruction.
			relocData = (relocData & ~0xFFFF) | (full & 0xFFFF);
		}
		break;

	default:
		WARN_LOG_REPORT(Log::Loader, "Unsupported var relocation type %d - %08x => %08x", type, exportAddress, relocAddress);
	}

	Memory::WriteUnchecked_U32(relocData, relocAddress);
	currentMIPS->InvalidateICacheRangeDeferred(relocAddress, 4);
}

void ImportVarSymbol(WriteVarSymbolState &state, const VarSymbolImport &var) {
	if (var.nid == 0) {
		// TODO: What's the right thing for this?
		ERROR_LOG_REPORT(Log::Loader, "Var import with nid = 0, type = %d", var.type);
		return;
	}

	if (!Memory::IsValidAddress(var.stubAddr)) {
		ERROR_LOG_REPORT(Log::Loader, "Invalid address for var import nid = %08x, type = %d, addr = %08x", var.nid, var.type, var.stubAddr);
		return;
	}

	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || !module->ImportsOrExportsModuleName(var.moduleName)) {
			continue;
		}

		// Look for exports currently loaded modules already have.  Maybe it's available?
		for (const auto &exported : module->exportedVars) {
			if (exported.Matches(var)) {
				WriteVarSymbol(state, exported.symAddr, var.stubAddr, var.type);
				return;
			}
		}
	}

	// It hasn't been exported yet, but hopefully it will later.
	DEBUG_LOG(Log::Loader, "Variable (%s,%08x) unresolved, storing for later resolving", var.moduleName, var.nid);
}

void ExportVarSymbol(const VarSymbolExport &var) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || !module->ImportsOrExportsModuleName(var.moduleName)) {
			continue;
		}

		// Look for imports currently loaded modules already have, hook it up right away.
		WriteVarSymbolState state;
		for (auto &imported : module->importedVars) {
			if (var.Matches(imported)) {
				INFO_LOG(Log::Loader, "Resolving var %s/%08x", var.moduleName, var.nid);
				WriteVarSymbol(state, var.symAddr, imported.stubAddr, imported.type);
			}
		}
	}
}

void UnexportVarSymbol(const VarSymbolExport &var) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || !module->ImportsOrExportsModuleName(var.moduleName)) {
			continue;
		}

		// Look for imports modules that are *still* loaded have, and reverse them.
		WriteVarSymbolState state;
		for (auto &imported : module->importedVars) {
			if (var.Matches(imported)) {
				INFO_LOG(Log::Loader, "Unresolving var %s/%08x", var.moduleName, var.nid);
				WriteVarSymbol(state, var.symAddr, imported.stubAddr, imported.type, true);
			}
		}
	}
}

// EXPERIMENT: functions sent to the firmware's utility.prx instead of our HLE.
bool LLEUtilityEnabled() {
	return g_Config.bLLEUtilityDialogs;
}

static bool FuncIsLLEOverride(std::string_view module, u32 nid) {
	if (!LLEUtilityEnabled() || module != "sceUtility") {
		return false;
	}
	switch (nid) {
	case 0x67AF3428: case 0x2AD8E239: case 0x95FC253B: case 0x9A1C91D7: case 0x4928BD96:  // MsgDialog
	case 0x3DFAEBA9: case 0xF6269B82: case 0x4B85C861: case 0xF3F76017:  // Osk
		return true;
	default:
		return false;
	}
}

static bool FuncImportIsHLE(std::string_view module, u32 nid) {
	if (FuncIsLLEOverride(module, nid)) {
		return false;
	}
	// TODO: Take into account whether HLE is enabled for the module.
	// Also, this needs to be more efficient.
	if (!ShouldHLEModuleByImportName(module)) {
		return false;
	}

	return GetHLEFunc(module, nid) != nullptr;
}

// On the PSP, user modules call other modules through the syscall table, which a CFW can patch
// (sctrlHENPatchSyscall) to send every user-mode caller of a function somewhere else. Kernel
// modules link directly and are unaffected.
static bool IsUserModeStub(u32 stubAddr) {
	const u32 addr = stubAddr & 0x3FFFFFFF;
	return addr >= PSP_GetUserMemoryBase() && addr < PSP_GetUserMemoryEnd();
}

static const FuncSymbolImport *FindRedirect(const std::vector<FuncSymbolImport> &redirects, const char *moduleName, u32 nid) {
	for (const FuncSymbolImport &redirect : redirects) {
		if (redirect.nid == nid && !strncmp(redirect.moduleName, moduleName, KERNELOBJECT_MAX_NAME_LENGTH)) {
			return &redirect;
		}
	}
	return nullptr;
}

void ImportFuncSymbol(const FuncSymbolImport &func, bool reimporting, const char *importingModule) {
	// A CFW hooked this import - keep it, unless another module has been loaded over it since.
	auto hooked = g_hookedImportStubs.find(func.stubAddr);
	if (hooked != g_hookedImportStubs.end()) {
		if (Memory::IsValidRange(func.stubAddr, 8) && Memory::ReadUnchecked_U32(func.stubAddr) == hooked->second) {
			return;
		}
		g_hookedImportStubs.erase(hooked);
	}
	// A user syscall hook overrides the direct function target, including for modules loaded later.
	if (IsUserModeStub(func.stubAddr)) {
		if (const FuncSymbolImport *redirect = FindRedirect(g_syscallRedirects, func.moduleName, func.nid)) {
			INFO_LOG(Log::sceModule, "%s's import of %s/%08x goes to %08x (sctrlHENPatchSyscall)", importingModule, func.moduleName, func.nid, redirect->stubAddr);
			WriteFuncStub(func.stubAddr, redirect->stubAddr);
			currentMIPS->InvalidateICacheRangeDeferred(func.stubAddr, 8);
			return;
		}
	}
	if (const FuncSymbolImport *redirect = FindRedirect(g_hijackRedirects, func.moduleName, func.nid)) {
		INFO_LOG(Log::sceModule, "%s's import of %s/%08x goes to %08x (sctrlHENHijackFunction)", importingModule, func.moduleName, func.nid, redirect->stubAddr);
		WriteFuncStub(func.stubAddr, redirect->stubAddr);
		currentMIPS->InvalidateICacheRangeDeferred(func.stubAddr, 8);
		return;
	}

	bool shouldHLE = ShouldHLEModuleByImportName(func.moduleName) && !FuncIsLLEOverride(func.moduleName, func.nid);

	// Prioritize HLE implementations, if we should HLE this.
	if (shouldHLE && GetHLEFunc(func.moduleName, func.nid)) {
		if (reimporting && Memory::Read_Instruction(func.stubAddr + 4) != GetSyscallOp(func.moduleName, func.nid)) {
			const char *name = GetHLEFuncName(func.moduleName, func.nid);
			if (name) {
				WARN_LOG(Log::Loader, "Reimporting updated syscall from %s: %s", func.moduleName, name);
			} else {
				WARN_LOG(Log::Loader, "Reimporting updated syscall from %s: zz_%08x", func.moduleName, func.nid);
			}
		}
		// TODO: There's some double lookup going on here (we already did the lookup in GetHLEFunc above).
		WriteHLESyscall(func.moduleName, func.nid, func.stubAddr);
		currentMIPS->InvalidateICacheRangeDeferred(func.stubAddr, 8);
		return;
	}

	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || !module->ImportsOrExportsModuleName(func.moduleName)) {
			continue;
		}

		// Look for exports currently loaded modules already have.  Maybe it's available?
		for (auto it = module->exportedFuncs.begin(), end = module->exportedFuncs.end(); it != end; ++it) {
			if (it->Matches(func)) {
				if (reimporting && Memory::Read_Instruction(func.stubAddr) != MIPS_MAKE_J(it->symAddr)) {
					WARN_LOG(Log::Loader, "Reimporting: func import %s/%08x changed", func.moduleName, func.nid);
				}
				WriteFuncStub(func.stubAddr, it->symAddr);
				currentMIPS->InvalidateICacheRangeDeferred(func.stubAddr, 8);
				return;
			}
		}
	}

	// It hasn't been exported yet, but hopefully it will later. Check if we know about it through HLE.
	if (shouldHLE) {
		// We used to report this, but I don't think it's very interesting anymore.
		WARN_LOG(Log::Loader, "Unknown syscall from known HLE module '%s': 0x%08x (import for '%s')", func.moduleName, func.nid, importingModule);
	} else {
		DEBUG_LOG(Log::Loader, "Function (%s,%08x) unresolved in '%s', storing for later resolving", func.moduleName, func.nid, importingModule);
	}

	if (shouldHLE || !reimporting) {
		WriteFuncMissingStub(func.stubAddr, func.nid);
		currentMIPS->InvalidateICacheRangeDeferred(func.stubAddr, 8);
	}
}

// The VSH launches games through the VSH variants of LoadExecForKernel, whose NIDs most firmware
// versions changed. Where we don't know the NID, the firmware's own loadexec.prx would run, and that
// doesn't get anywhere. But each variant is the same small wrapper,
// loadExecVSH(apiType, file, opt, 0x10000), so spot the ones we implement by the API type they pass
// (li a0, apiType, in the delay slot of the call), and send them to HLE.
static void RedirectLoadExecVSHExport(const FuncSymbolExport &func) {
	static const struct {
		u16 apiType;
		u32 nid;
	} redirects[] = {
		{ 0x120, 0xD8320A28 },  // sceKernelLoadExecVSHDisc
		{ 0x123, 0xF9CFCF2F },  // PSN games on the memory stick
		{ 0x141, 0xD940C83C },  // sceKernelLoadExecVSHMs2
		{ 0x143, 0x00745486 },  // sceKernelLoadExecVSHMs4 (PS1 games before 6.00)
		{ 0x144, 0x7CABED9B },  // sceKernelLoadExecVSHMs5 (PS1 games from 6.00)
	};
	const u32 addr = func.symAddr;
	if (!Memory::IsValidRange(addr, 10 * 4)) {
		return;
	}
	bool hasFlags = false;
	for (int i = 0; i < 10; i++) {
		const u32 op = Memory::ReadUnchecked_U32(addr + i * 4);
		if (op == 0x3C070001) {  // lui a3, 1
			hasFlags = true;
		} else if ((op >> 16) == 0x2404 && hasFlags) {  // li a0, imm
			for (const auto &redirect : redirects) {
				if ((op & 0xFFFF) == redirect.apiType) {
					INFO_LOG(Log::Loader, "LoadExecForKernel/%08x passes API type %03x, sending it to HLE as %08x", func.nid, redirect.apiType, redirect.nid);
					WriteHLESyscall("LoadExecForKernel", redirect.nid, addr);
					currentMIPS->InvalidateICacheRangeDeferred(addr, 8);
					return;
				}
			}
			return;
		} else if (op == MIPS_MAKE_JR_RA()) {
			return;
		}
	}
}

void ExportFuncSymbol(const FuncSymbolExport &func) {
	if (FuncImportIsHLE(func.moduleName, func.nid)) {
		// HLE covers this already - let's ignore the function.
		// This means that we loaded a module that we are HLE:ing, which is kinda unnecessary, but not harmful. And might even be good.
		WARN_LOG(Log::Loader, "Ignoring func export %s/%08x, already implemented in HLE.", func.moduleName, func.nid);
		return;
	}

	if (equals(func.moduleName, "LoadExecForKernel")) {
		RedirectLoadExecVSHExport(func);
	}

	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || !module->ImportsOrExportsModuleName(func.moduleName)) {
			continue; 
		}

		// Look for imports currently loaded modules already have, hook it up right away.
		for (auto it = module->importedFuncs.begin(), end = module->importedFuncs.end(); it != end; ++it) {
			if (func.Matches(*it)) {
				INFO_LOG(Log::Loader, "Resolving function %s/%08x", func.moduleName, func.nid);
				WriteFuncStub(it->stubAddr, func.symAddr);
				currentMIPS->InvalidateICacheRangeDeferred(it->stubAddr, 8);
			}
		}
	}
}

void UnexportFuncSymbol(const FuncSymbolExport &func) {
	if (FuncImportIsHLE(func.moduleName, func.nid)) {
		// Oops, HLE covers this.
		return;
	}

	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || !module->ImportsOrExportsModuleName(func.moduleName)) {
			continue;
		}

		// Look for imports modules that are *still* loaded have, and write back stubs.
		for (auto it = module->importedFuncs.begin(), end = module->importedFuncs.end(); it != end; ++it) {
			if (func.Matches(*it)) {
				INFO_LOG(Log::Loader, "Unresolving function %s/%08x", func.moduleName, func.nid);
				WriteFuncMissingStub(it->stubAddr, it->nid);
				currentMIPS->InvalidateICacheRangeDeferred(it->stubAddr, 8);
			}
		}
	}
}

// Used to add detail to the "Unknown syscall" log in HLE.cpp's GetSyscallFunctionData - a call
// through a still-unresolved import ends up as a generic "invalid syscall" opcode that no
// longer carries the original module name/NID, but the (fixed, unique) address of the syscall
// instruction itself does - it's exactly the stubAddr every pending FuncSymbolImport recorded
// when it was written by WriteFuncMissingStub.
bool KernelFindImportByStubAddr(u32 stubAddr, std::string *importModuleName, u32 *nid, std::string *importingModuleName) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module) {
			continue;
		}
		for (const auto &func : module->importedFuncs) {
			if (Memory::AddressesEqualAfterMask(func.stubAddr, stubAddr)) {
				*importModuleName = func.moduleName;
				*nid = func.nid;
				*importingModuleName = module->GetName();
				return true;
			}
		}
	}
	return false;
}

void PSPModule::Cleanup() {
	MIPSAnalyst::ForgetFunctions(textStart, textEnd);

	loadedModules.erase(GetUID());

	for (auto it = exportedVars.begin(), end = exportedVars.end(); it != end; ++it) {
		UnexportVarSymbol(*it);
	}
	for (auto it = exportedFuncs.begin(), end = exportedFuncs.end(); it != end; ++it) {
		UnexportFuncSymbol(*it);
	}

	if (memoryBlockAddr != 0 && nm.text_addr != 0 && memoryBlockSize >= nm.data_size + nm.bss_size + nm.text_size) {
		DEBUG_LOG(Log::Loader, "Zeroing out module %s memory: %08x - %08x", nm.name, memoryBlockAddr, memoryBlockAddr + memoryBlockSize);
		u32 clearSize = Memory::ClampValidSizeAt(nm.text_addr, (u32)nm.text_size + 3);
		for (u32 i = 0; i < clearSize; i += 4) {
			Memory::WriteUnchecked_U32(MIPS_MAKE_BREAK(1), nm.text_addr + i);
		}
		NotifyMemInfo(MemBlockFlags::WRITE, nm.text_addr, clearSize, "ModuleClear");
		Memory::Memset(nm.text_addr + nm.text_size, -1, nm.data_size + nm.bss_size, "ModuleClear");

		// Let's also invalidate, just to make sure it's cleared out for any future data.
		currentMIPS->InvalidateICacheRangeDeferred(memoryBlockAddr, memoryBlockSize);
	}
}

static bool KernelImportModuleFuncs(PSPModule *module, u32 *firstImportStubAddr, bool reimporting) {
	// Can't run - we didn't keep track of the libstub entry.
	if (module->libstub == 0) {
		return false;
	}
	if (!Memory::IsValidRange(module->libstub, module->libstubend - module->libstub)) {
		// If we end up here, something has gone very badly.
		ERROR_LOG_REPORT(Log::Loader, "%s: Garbage libstub address %08x or end %08x", module->nm.name, module->libstub, module->libstubend);
		return false;
	}

	const u32_le *entryStart = (const u32_le *)Memory::GetPointerUnchecked(module->libstub);
	const u32_le *entryPos = entryStart;
	const u32_le *entryEnd = (const u32_le *)Memory::GetPointerUnchecked(module->libstubend);

	bool needReport = false;
	while (entryPos < entryEnd) {
		// The range check above only covers up to libstubend, but a final entry starting just
		// short of it extends past. Make sure the whole struct is in mapped memory before reading.
		const u32 entryAddr = module->libstub + (u32)(entryPos - entryStart) * sizeof(u32);
		if (!Memory::IsValidRange(entryAddr, sizeof(PspLibStubEntry))) {
			ERROR_LOG_REPORT(Log::Loader, "Module stub entry at %08x runs off the end of memory", entryAddr);
			needReport = true;
			break;
		}

		const PspLibStubEntry *entry = (const PspLibStubEntry *)entryPos;
		entryPos += entry->size;

		const char *modulename;
		if (Memory::IsValidNullTerminatedString(entry->name)) {
			modulename = Memory::GetCharPointerUnchecked(entry->name);
		} else {
			modulename = "(invalidname)";
			needReport = true;
		}

		DEBUG_LOG(Log::Loader, "Importing Module %s, stubs at %08x", modulename, entry->firstSymAddr);
		if (entry->size != 5 && entry->size != 6) {
			if (entry->size != 7) {
				WARN_LOG_REPORT(Log::Loader, "Unexpected module entry size %d", entry->size);
				needReport = true;
			} else if (entry->extra != 0) {
				WARN_LOG_REPORT(Log::Loader, "Unexpected module entry with non-zero 7th value %08x", entry->extra);
				needReport = true;
			}
		}

		// Prevent infinite spin on bad data.
		if (entry->size == 0)
			break;

		// If nidData is 0, only variables are being imported.
		if (entry->numFuncs > 0 && entry->nidData != 0) {
			// Note: the whole array has to be valid, not just the first word - numFuncs comes from the module.
			if (!Memory::IsValidRange(entry->nidData, entry->numFuncs * sizeof(u32))) {
				ERROR_LOG_REPORT(Log::Loader, "Crazy nidData address %08x (%d funcs), skipping entire module", entry->nidData, entry->numFuncs);
				needReport = true;
				continue;
			}
			// The stubs get written to, 8 bytes per function.
			if ((entry->firstSymAddr & 3) != 0 || !Memory::IsValidRange(entry->firstSymAddr, entry->numFuncs * 8)) {
				ERROR_LOG_REPORT(Log::Loader, "Crazy stub address %08x (%d funcs), skipping entire module", entry->firstSymAddr, entry->numFuncs);
				needReport = true;
				continue;
			}

			FuncSymbolImport func;
			strncpy(func.moduleName, modulename, KERNELOBJECT_MAX_NAME_LENGTH);
			func.moduleName[KERNELOBJECT_MAX_NAME_LENGTH] = '\0';

			u32_le *nidDataPtr = (u32_le *)Memory::GetPointerUnchecked(entry->nidData);
			for (int i = 0; i < entry->numFuncs; ++i) {
				// This is the id of the import.
				func.nid = nidDataPtr[i];
				// This is the address to write the j and delay slot to.
				func.stubAddr = entry->firstSymAddr + i * 8;
				module->ImportFunc(func, reimporting);
			}

			if (firstImportStubAddr && (!*firstImportStubAddr || *firstImportStubAddr > (u32)entry->firstSymAddr))
				*firstImportStubAddr = entry->firstSymAddr;
		} else if (entry->numFuncs > 0) {
			WARN_LOG_REPORT(Log::Loader, "Module entry with %d imports but no valid address", entry->numFuncs);
			needReport = true;
		}

		// We skip vars when reimporting, since we might double-offset.
		// We only reimport funcs, which can't be double-offset.
		if (entry->numVars > 0 && entry->varData != 0 && !reimporting) {
			// Note: the whole array has to be valid, not just the first word - numVars comes from the module.
			if (!Memory::IsValidRange(entry->varData, entry->numVars * 8)) {
				ERROR_LOG(Log::Loader, "Crazy varData address %08x (%d vars), skipping rest of module", entry->varData, entry->numVars);
				needReport = true;
				continue;
			}

			VarSymbolImport var;
			strncpy(var.moduleName, modulename, KERNELOBJECT_MAX_NAME_LENGTH);
			var.moduleName[KERNELOBJECT_MAX_NAME_LENGTH] = '\0';

			for (int i = 0; i < entry->numVars; ++i) {
				u32 varRefsPtr = Memory::ReadUnchecked_U32(entry->varData + i * 8);
				u32 nid = Memory::ReadUnchecked_U32(entry->varData + i * 8 + 4);
				if (!Memory::IsValidAddress(varRefsPtr)) {
					WARN_LOG_REPORT(Log::Loader, "Bad relocation list address for nid %08x in %s", nid, modulename);
					continue;
				}

				WriteVarSymbolState state;
				// The relocation list is zero terminated, but the terminator comes from the module,
				// so bound the scan by what's actually mapped from varRefsPtr on.
				const u32 maxRefs = Memory::ClampValidSizeAt(varRefsPtr, 0x01000000) / sizeof(u32);
				const u32_le *varRef = (const u32_le *)Memory::GetPointerUnchecked(varRefsPtr);
				const u32_le *varRefEnd = varRef + maxRefs;
				for (; varRef < varRefEnd && *varRef != 0; ++varRef) {
					var.nid = nid;
					var.stubAddr = (*varRef & 0x03FFFFFF) << 2;
					var.type = *varRef >> 26;
					module->ImportVar(state, var);
				}
				if (varRef == varRefEnd) {
					WARN_LOG_REPORT(Log::Loader, "Unterminated relocation list for nid %08x in %s", nid, modulename);
					needReport = true;
				}
			}
		} else if (entry->numVars > 0 && !reimporting) {
			WARN_LOG_REPORT(Log::Loader, "Module entry with %d var imports but no valid address", entry->numVars);
			needReport = true;
		}

		DEBUG_LOG(Log::Loader, "-------------------------------------------------------------");
	}

	if (needReport) {
		std::string debugInfo;
		entryPos = (const u32_le *)Memory::GetPointerOrException(module->libstub);
		while (entryPos < entryEnd) {
			// Same partial-entry check as the loop above.
			const u32 entryAddr = module->libstub + (u32)(entryPos - entryStart) * sizeof(u32);
			if (!Memory::IsValidRange(entryAddr, sizeof(PspLibStubEntry)))
				break;

			const PspLibStubEntry *entry = (const PspLibStubEntry *)entryPos;
			entryPos += entry->size;

			char temp[512];
			const char *modulename;
			// Check for NUL termination within the mapped region so %s below
			// can't read past guest RAM on a crafted, unterminated name.
			if (Memory::IsValidNullTerminatedString(entry->name)) {
				modulename = Memory::GetCharPointerUnchecked(entry->name);
			} else {
				modulename = "(invalidname)";
			}

			snprintf(temp, sizeof(temp), "%s ver=%04x, flags=%04x, size=%d, numVars=%d, numFuncs=%d, nidData=%08x, firstSym=%08x, varData=%08x, extra=%08x\n",
				modulename, entry->version, entry->flags, entry->size, entry->numVars, entry->numFuncs, entry->nidData, entry->firstSymAddr, entry->size >= 6 ? (u32)entry->varData : 0, entry->size >= 7 ? (u32)entry->extra : 0);
			debugInfo += temp;
			// The loop above stops here too. Without this, the same entry is appended until memory runs out.
			if (entry->size == 0) {
				break;
			}
		}

		Reporting::ReportMessage("Module linking debug info:\n%s", debugInfo.c_str());
	}

	return true;
}

static int gzipDecompress(u8 *OutBuffer, int OutBufferLength, const u8 *InBuffer, int InBufferLength) {
	int err;
	z_stream stream;
	u8 *outBufferPtr;

	outBufferPtr = OutBuffer;
	stream.next_in = (Bytef *)InBuffer;
	stream.avail_in = (uInt)InBufferLength;
	stream.next_out = outBufferPtr;
	stream.avail_out = (uInt)OutBufferLength;
	stream.zalloc = (alloc_func)0;
	stream.zfree = (free_func)0;
	err = inflateInit2(&stream, 16+MAX_WBITS);
	if (err != Z_OK) {
		return -1;
	}
	err = inflate(&stream, Z_FINISH);
	if (err != Z_STREAM_END) {
		ERROR_LOG(Log::Loader, "gzipDecompress: Didn't reach the end of the input, output buffer too small?");
		inflateEnd(&stream);
		return -2;
	}
	inflateEnd(&stream);
	return stream.total_out;
}

static void parsePrxLibInfo(const u8* ptr, u32 headerSize) {
	// 0x0 - ~SCE
	// 0x4 - the header's size
	// At some offset (starting from 0x8) - the lib info
	const u8 start = 0x8;
	const u8 lib_info_size = 8 + 12 + 4; // The prefix, libname and version

	if (headerSize - start < lib_info_size) {
		// That's very wrong!
		WARN_LOG(Log::sceModule, "~SCE module, header too small (0x%x bytes) to fit a lib info", headerSize);
		return;
	}

	auto end = ptr + headerSize;
	ptr += start;
	while (*ptr == 0x0 && ptr < end) {
		++ptr;
	}

	// Now that we have found the start, let's do one more check
	if (end - ptr < lib_info_size) {
		// That's very wrong!
		WARN_LOG(Log::sceModule, "~SCE module, unexpected header (not an error)");
		return;
	}

	// The lib info prefix looks like {'\', 'y', 'r', '=', '`', 'c', '`', '0'} (Big Endian)
	const u64_le lib_info_prefix = 0x306063603D72795C;

	// 'ptr' can potentially be misaligned here so let's use a memcmp instead of dereferencing 8 bytes at 'ptr'
	if (memcmp(ptr, &lib_info_prefix, 8) != 0) {
		// That's very wrong!
		WARN_LOG(Log::sceModule, "~SCE module, unexpected header (not an error)");
		return;
	}
	ptr += sizeof(lib_info_prefix);

	// Decipher the Caesar cipher with sanity checks (isprint)

	u8 nameBuffer[12 + 1];
	for (int i = 0; i < 12; ++i, ++ptr) {
		u8 symbol = *ptr - 0x12u;
		nameBuffer[i] = isprint(symbol) ? symbol : '?';
	}
	nameBuffer[12] = '\0';

	u8 versionBuffer[7 + 1] = "?.?.?.?";
	for (int i = 0; i < 4; ++i, ++ptr) {
		u8 symbol = *ptr - 0x14u;
		if (isprint(symbol)) {
			versionBuffer[2 * i] = symbol;
		}
	}
	// The null byte is already in its place, no need to assign it manually
	
	INFO_LOG(Log::sceModule, "~SCE module: Lib-PSP %s (SDK %s)", nameBuffer, versionBuffer);
}

inline u32 Read32(const u8 *ptr) {
	u32 value;
	memcpy(&value, ptr, 4);
	return value;
}

enum : u32 {
	SCE_MAGIC = 0x4543537e,
	PSP_MAGIC = 0x5053507e,
	ELF_MAGIC = 0x464c457f,
};

// A few flash0 modules (VSH's own bridge/UI/utility libraries) should only ever be genuinely
// loaded - rather than faked via any HLE implementation we may have for them - once we know
// we're actually running the VSH. A regular game never legitimately loads these, so this only
// matters for VSH boots; mirrors JPCSP's moduleFileNamesVshOnly.
static bool IsVshOnlyModuleName(std::string_view modname) {
	static const char *const vshOnlyModules[] = {
		"sceVshBridge_Driver",
		"scePaf_Module",
		"sceVshCommonGui_Module",
		"sceVshCommonUtil_Module",
	};
	for (const char *name : vshOnlyModules) {
		if (equalsNoCase(modname, name))
			return true;
	}
	return false;
}

static bool ShouldHLEModuleForLoad(std::string_view modname, bool *wasDisabledManually = nullptr) {
	if (g_runningVSH && IsVshOnlyModuleName(modname)) {
		if (wasDisabledManually)
			*wasDisabledManually = false;
		return false;
	}
	return ShouldHLEModule(modname, wasDisabledManually);
}

// vsh_module (vshmain.prx) doesn't import sceKernelLoadModule at all - only StartModule/
// StopModule/UnloadModule - so unlike a game's auxiliary PRXes, it never loads paf.prx/
// common_gui.prx/common_util.prx/vshbridge.prx itself. On real hardware these are loaded and
// started as part of the kernel's own boot sequence, before any user module runs (matches
// JPCSP's moduleFileNamesToBeLoaded/moduleFileNamesVshOnly). We don't emulate that sequence,
// so approximate it here: load and start them ourselves right before starting the VSH itself.
//
// The first 11 paths mirror JPCSP's own HLEModuleManager module list for a --vsh boot (see
// docs/VSHBootInvestigation.md, Attempt 17) - confirmed via JPCSP's own log that it *actually
// loads and interprets these as real PRX code* (not a Java-side HLE shortcut): it uses the
// exact same generic hleKernelLoadAndStartModule() path used for any real module, and loading
// lowio.prx/wlan.prx/memlmd_01g.prx specifically flips JPCSP into full LLE CPU emulation
// (RuntimeContextLLE) for the rest of the boot. PPSSPP has no equivalent LLE-mode switch -
// these just load and run through the normal interpreter/JIT like any other PRX, same as the
// existing 4 VSH-specific modules below. Order matches JPCSP's load order exactly, in case
// later modules depend on earlier ones having already initialized.
//
// The kernel starts them one at a time: each module_start returns before the next module starts,
// and the VSH itself starts after the last. The drivers can't be waited for here (syscon's start
// blocks on a semaphore its hardware interrupt would signal), so they start side by side as
// threads. The shell's own modules (inOrder) are started one by one by StartNextVshKernelModule,
// with the VSH waiting for the last. Run side by side instead, vsh_module's start allocates its
// 12MB of paf memory for game_plugin's icon surfaces before paf's start has set up the heap that
// could hold it, and every game icon from 3.80 on comes out blank.
static void LoadVshKernelModule(const char *path, bool inOrder) {
	std::string error_string;
	SceUID moduleId = KernelLoadModule(path, &error_string);
	if (moduleId < 0) {
		WARN_LOG(Log::sceModule, "LoadVshKernelModules: failed to load %s: %s", path, error_string.c_str());
		return;
	}
	if (inOrder) {
		g_vshModulesToStart.push_back(moduleId);
	} else if (__KernelStartModule(moduleId, 0, 0, 0, nullptr, nullptr) < 0) {
		WARN_LOG(Log::sceModule, "LoadVshKernelModules: failed to start %s (uid=%d)", path, moduleId);
	}
}

// Starts the next of the VSH's kernel modules, and has waitingThread (of waitingModule) wait for
// it with the plugins. Returns false when there was none left that needed waiting for.
static bool StartNextVshKernelModule(PSPModule *waitingModule, SceUID waitingThread) {
	g_vshModuleStarting = 0;
	while (!g_vshModulesToStart.empty()) {
		SceUID moduleId = g_vshModulesToStart.front();
		g_vshModulesToStart.erase(g_vshModulesToStart.begin());
		bool needsWait = false;
		int result = __KernelStartModule(moduleId, 0, 0, 0, nullptr, &needsWait);
		if (result < 0) {
			WARN_LOG(Log::sceModule, "StartNextVshKernelModule: failed to start module %d", moduleId);
			continue;
		}
		u32 error;
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (needsWait && module) {
			g_vshModuleStarting = moduleId;
			waitingModule->startingPlugins.push_back(moduleId);
			module->pluginWaitingThread = waitingThread;
			return true;
		}
	}
	return false;
}

// Some of the kernel's drivers have a per-model build (memlmd, loadexec, wlanfirm, ...), and a
// firmware installed for one model ships only that model's - so asking for "_01g" unconditionally
// fails on, say, an 02g install, which is what PPSSPP's own updater unpack produces by default.
// The naming also changed over time: firmwares older than about 3.50 predate the PSP-2000 and have
// no split at all (plain memlmd.prx, loadexec.prx), and their wlan firmware is named after the
// chip revision instead (wlanfirm_magpie.prx is the one that became wlanfirm_01g.prx). Try the
// emulated model, then the model in the path, then those older spellings, and take whichever is
// actually there.
static std::string ResolveVshModelModule(const char *path) {
	std::string_view name(path);
	const size_t model = name.find("_01g.prx");
	if (model == std::string_view::npos) {
		return std::string(path);
	}
	const std::string_view stem = name.substr(0, model);

	std::vector<std::string> candidates;
	const int generation = (int)EmulatedModelGeneration();
	if (generation != 1) {
		candidates.push_back(StringFromFormat("%.*s_%02dg.prx", (int)stem.size(), stem.data(), generation));
	}
	candidates.push_back(std::string(path));
	if (endsWith(stem, "wlanfirm")) {
		candidates.push_back(std::string(stem) + "_magpie.prx");
	}
	candidates.push_back(std::string(stem) + ".prx");

	for (const std::string &candidate : candidates) {
		if (pspFileSystem.GetFileInfo(candidate).exists) {
			return candidate;
		}
	}
	// Nothing matched - hand back the original so the loader reports it by the name we asked for.
	return std::string(path);
}

// ARK-4 keeps its modules in FLASH0.ARK, a list of (u32 size, u8 name length, name, data) after
// a u32 count, which its boot code mounts over flash0 - so they win over a copy in flash0 itself,
// which a NAND that ARK was once flashed to fully may still have. name is the path in flash0.
// Where name's data is in g_arkFlash0, or false if it isn't there.
static bool FindArkFlash0Entry(std::string_view name, size_t *offset, u32 *size) {
	if (!g_arkFlash0Read) {
		g_arkFlash0Read = true;
		if (pspFileSystem.ReadEntireFile("ms0:/PSP/SAVEDATA/ARK_01234/FLASH0.ARK", g_arkFlash0, true) < 0) {
			g_arkFlash0.clear();
		}
	}
	const std::vector<u8> &ark = g_arkFlash0;
	size_t pos = 4;
	while (pos + 5 <= ark.size()) {
		const u32 entrySize = ark[pos] | (ark[pos + 1] << 8) | (ark[pos + 2] << 16) | ((u32)ark[pos + 3] << 24);
		const u8 nameLen = ark[pos + 4];
		pos += 5;
		if (pos + nameLen + (size_t)entrySize > ark.size()) {
			break;
		}
		const std::string_view entry((const char *)&ark[pos], nameLen);
		pos += nameLen;
		if (equalsNoCase(entry, name)) {
			*offset = pos;
			*size = entrySize;
			return true;
		}
		pos += entrySize;
	}
	return false;
}

static bool ReadArkFlash0Archive(std::string_view name, std::vector<u8> &data) {
	size_t offset;
	u32 size;
	if (!FindArkFlash0Entry(name, &offset, &size)) {
		return false;
	}
	data.assign(g_arkFlash0.begin() + offset, g_arkFlash0.begin() + offset + size);
	INFO_LOG(Log::sceModule, "Using %.*s from FLASH0.ARK", STR_VIEW(name));
	return true;
}

// A module load from flash0 that ARK's FLASH0.ARK has a file for (vshctrl loads XMB Control so).
// Only in the XMB: games run on our HLE, not on ARK's modules.
static bool IsArkFlash0Override(std::string_view path, u32 *size) {
	size_t offset;
	return g_runningVSH && startsWith(path, "flash0:") && FindArkFlash0Entry(path.substr(strlen("flash0:")), &offset, size);
}

static bool ReadArkFlash0Override(std::string_view path, std::vector<u8> &data) {
	u32 size;
	return IsArkFlash0Override(path, &size) && ReadArkFlash0Archive(path.substr(strlen("flash0:")), data);
}

static bool ReadArkFlash0File(const char *name, std::vector<u8> &data) {
	if (ReadArkFlash0Archive(name, data)) {
		return true;
	}
	if (pspFileSystem.ReadEntireFile(std::string("flash0:") + name, data, true) >= 0) {
		INFO_LOG(Log::sceModule, "Using %s from flash0", name);
		return true;
	}
	return false;
}

// On a PSP running ARK-4, its systemctrl comes up at boot and loads vshctrl ahead of the shell,
// which then patches the shell's modules as they start (the System Information line, ISOs in the
// game list, ...). We don't run the boot chain, so SystemCtrlForKernel is HLE (SystemCtrl.cpp)
// and only vshctrl itself is loaded, where ARK's patched pspbtcnf has it: right before vshbridge.
static void LoadArkVshCtrl() {
	std::vector<u8> data;
	if (!ReadArkFlash0File("/kd/ark_vshctrl.prx", data)) {
		return;
	}
	// sceIoOpen
	InstallHLEFunctionBody("IoFileMgrForUser", "IoFileMgrForKernel", 0x109F50BC);
	bool tryLoadExec = false;
	const u32 moduleId = KernelLoadModuleFromData("flash0:/kd/ark_vshctrl.prx", data, 0, nullptr, &tryLoadExec);
	if ((int)moduleId <= 0) {
		WARN_LOG(Log::sceModule, "ARK-4's vshctrl is there but didn't load: %08x", moduleId);
		return;
	}
	INFO_LOG(Log::sceModule, "Loaded ARK-4's vshctrl");
	g_vshModulesToStart.push_back(moduleId);

	// What version to say we are: whatever this ARK's own systemctrl would.
	std::vector<u8> systemctrl;
	if (ReadArkFlash0File("/kd/ark_systemctrl.prx", systemctrl)) {
		__SystemCtrlReadArkVersion(systemctrl);
	}
}

// ARK-5 (PSP-Arkfive) adds XMB Control, which its VSH menu needs. Its vshctrl loads it when
// vsh_module starts, through a StartModule hook (sctrlSetStartModuleExtra) we don't run; its Vita
// boot configuration has it last, before vshmain, as here.
static void LoadArkXmbCtrl() {
	std::vector<u8> data;
	if (!ReadArkFlash0File("/kd/ark_xmbctrl.prx", data)) {
		return;
	}
	bool tryLoadExec = false;
	const u32 moduleId = KernelLoadModuleFromData("flash0:/kd/ark_xmbctrl.prx", data, 0, nullptr, &tryLoadExec);
	if ((int)moduleId <= 0) {
		WARN_LOG(Log::sceModule, "ARK's XMB Control is there but didn't load: %08x", moduleId);
		return;
	}
	INFO_LOG(Log::sceModule, "Loaded ARK's XMB Control");
	g_vshModulesToStart.push_back(moduleId);
}

static void LoadVshKernelModules() {
	// These 11 are small, simple kernel drivers (a few KB to ~100KB of code each) that don't
	// declare their own module_start_thread_stacksize, so each start thread gets the kernel
	// module default of 0x1000.
	static const char *const vshSmallKernelModulePaths[] = {
		"flash0:/kd/dmacman.prx",
		"flash0:/kd/systimer.prx",
		"flash0:/kd/memlmd_01g.prx",
		"flash0:/kd/loadexec_01g.prx",
		"flash0:/kd/lowio.prx",
		"flash0:/kd/idstorage.prx",
		"flash0:/kd/syscon.prx",
		"flash0:/kd/rtc.prx",
		"flash0:/kd/wlan.prx",
		"flash0:/kd/wlanfirm_01g.prx",
		"flash0:/kd/utility.prx",
	};
	for (const char *path : vshSmallKernelModulePaths) {
		const std::string resolved = ResolveVshModelModule(path);
		if (!pspFileSystem.GetFileInfo(resolved).exists) {
			// Older firmwares don't have all of these - lowio.prx only appears around 3.52 - and a
			// driver that isn't in the dump isn't a failure to report.
			INFO_LOG(Log::sceModule, "LoadVshKernelModules: %s isn't in this firmware, skipping", resolved.c_str());
			continue;
		}
		LoadVshKernelModule(resolved.c_str(), false);
	}

	// Firmwares up to about 4.05 keep scePaf's heap allocator in a module of its own, which paf
	// imports as scePafHeaparea and can't allocate a single byte without. 5.01 and later compiled
	// it into paf.prx and dropped the module, so this is absent (and unwanted) on those - hence
	// the existence check rather than a warning from the loader. heaparea1 and heaparea2 are the
	// same code with different compiled-in pool sizes; the first is the one the shell asks for.
	if (pspFileSystem.GetFileInfo("flash0:/vsh/module/heaparea1.prx").exists) {
		LoadVshKernelModule("flash0:/vsh/module/heaparea1.prx", true);
	}

	LoadArkVshCtrl();

	static const char *const vshUiKernelModulePaths[] = {
		"flash0:/kd/vshbridge.prx",
		"flash0:/vsh/module/paf.prx",
		"flash0:/vsh/module/common_gui.prx",
		"flash0:/vsh/module/common_util.prx",
	};
	for (const char *path : vshUiKernelModulePaths) {
		LoadVshKernelModule(path, true);
	}

	LoadArkXmbCtrl();
}

// filename is only used for dumping/metadata.
// prxSeed is the extra key a module that came out of an NPDRM container needs to decrypt - see
// NpDrmDeriveModuleKey(). Null for everything else, which is the overwhelming majority.
// Finds the one place in [start, end) where the words match pattern (under mask), or 0 if there are
// none or several.
static u32 FindUniqueCode(u32 start, u32 end, const u32 *pattern, const u32 *mask, int count) {
	u32 found = 0;
	for (u32 addr = start; addr + count * 4 <= end; addr += 4) {
		bool match = true;
		for (int i = 0; i < count && match; i++) {
			match = (Memory::ReadUnchecked_U32(addr + i * 4) & mask[i]) == pattern[i];
		}
		if (match) {
			if (found) {
				return 0;
			}
			found = addr;
		}
	}
	return found;
}

// Lets the XMB launch unsigned homebrew, which it otherwise refuses with "The game cannot be
// started. The data is corrupted." before ever calling LoadExec. These are the checks ProCFW's
// vshctrl patches (JPCSP applies the same three patches, at 6.61's offsets). They're found by pattern
// rather than offset, checked against every vshmain.prx from 1.50 to 6.61:
// - The DISC_ID check, from 2.00 on.
// - The check of DATA.PSP's header (it wants ~PSP, homebrew is a plain ELF), from 5.00 on. 5.xx
//   compares the bytes itself, 6.30 on look at a type a helper worked out, and 6.00 to 6.20 do both.
// 1.50 and 1.52 have neither.
static void ApplyVshHomebrewPatches(u32 start, u32 end) {
	// After reading DISC_ID from PARAM.SFO into a 13 byte buffer, it gives up if that failed, or if it
	// didn't fit (the 13th byte isn't 0). Homebrew often has none.
	//   li a3, 13 / bne v0, zero, fail / lb v0, x(sp) / bne v0, zero, fail
	static const u32 discIdPattern[] = { 0x2407000D, 0x14400000, 0x83A20000, 0x14400000 };
	static const u32 discIdMask[] = { 0xFFFFFFFF, 0xFFFF0000, 0xFFFF0000, 0xFFFF0000 };
	// The header type the helper worked out: 0 is a plain ELF.
	//   beq(l) v1, zero, fail / (delay slot) / li v0, 3 / beq v1, v0, x
	static const u32 headerTypePattern[] = { 0x10600000, 0x00000000, 0x24020003, 0x10620000 };
	static const u32 headerTypeMask[] = { 0xBFFF0000, 0x00000000, 0xFFFFFFFF, 0xFFFF0000 };
	// Checking the header bytes for ~PSP or ~SCE. If the first isn't '~', it's an error:
	//   andi v1, a1, 0xFF / li v0, '~' / bne v1, v0, fail / lbu v1, x(sp) / li v0, 'S'
	static const u32 headerBytesPattern[] = { 0x30A300FF, 0x2402007E, 0x14620000, 0x93A30000, 0x24020053 };
	static const u32 headerBytesMask[] = { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFF0000, 0xFFFF0000, 0xFFFFFFFF };

	const u32 discId = FindUniqueCode(start, end, discIdPattern, discIdMask, 4);
	if (discId) {
		Memory::WriteUnchecked_U32(0, discId + 4);
		Memory::WriteUnchecked_U32(0, discId + 12);
	}
	const u32 headerType = FindUniqueCode(start, end, headerTypePattern, headerTypeMask, 4);
	if (headerType) {
		Memory::WriteUnchecked_U32(0, headerType);
	}
	// Point the not-'~' branch where a good ~SCE header ends up instead: after its last check,
	//   li v0, 'E' / bne v1, v0, fail / nop
	// which has to branch to the same error path.
	u32 headerBytesRetargeted = 0;
	const u32 headerBytes = FindUniqueCode(start, end, headerBytesPattern, headerBytesMask, 5);
	if (headerBytes) {
		const u32 branch = headerBytes + 8;
		const u32 fail = branch + 4 + (s16)(Memory::ReadUnchecked_U32(branch) & 0xFFFF) * 4;
		for (u32 addr = headerBytes; addr < headerBytes + 40 * 4 && addr + 12 <= end; addr += 4) {
			const u32 lastBranch = Memory::ReadUnchecked_U32(addr + 4);
			if (Memory::ReadUnchecked_U32(addr) == 0x24020045 && (lastBranch >> 16) == 0x1462 && Memory::ReadUnchecked_U32(addr + 8) == 0 &&
				addr + 8 + (s16)(lastBranch & 0xFFFF) * 4 == fail) {
				const u32 success = addr + 12;
				Memory::WriteUnchecked_U32(0x14620000 | (((success - (branch + 4)) / 4) & 0xFFFF), branch);
				headerBytesRetargeted = branch;
				break;
			}
		}
	}
	INFO_LOG(Log::sceModule, "vsh_module homebrew patches: DISC_ID check %s, header type check %s, header bytes check %s",
		discId ? "patched" : "not found", headerType ? "patched" : "not found", headerBytesRetargeted ? "patched" : "not found");
}

// Lets the XMB launch PS1 EBOOTs made by converters like popstation, which it otherwise refuses with
// "The copyright protection information is invalid (8010850E)". game_plugin reads a 48-byte content ID
// at DATA.PSP + 0x560 and a DRM type after it, and unless the type has 0x01000000 (free) set, it wants
// a licence file. Converted EBOOTs have a plain ELF as DATA.PSP, with code at that offset.
//
// This sets the free bit if the ID doesn't start with a letter. PSN titles always have an ID there
// ("UP9000-..."), so they still need their licence.
//
// The function is the same in every game_plugin.prx from 4.00 to 6.61 up to the end of the pattern.
// Before 4.00 there's no DRM type.
static void ApplyVshConvertedPS1Patch(u32 start, u32 end) {
	static const u32 pattern[] = {
		0x24C60560,  // addiu a2, a2, 0x560
		0x0C000000,  // jal sceIoLseek
		0x00000000,  // li a3, 0
		0x04600000,  // bltz v1, fail
		0x00000000,  // (start of loading an error code)
		0x02602821,  // move a1, s3
		0x02402021,  // move a0, s2
		0x0C000000,  // jal sceIoRead
		0x24060030,  // li a2, 0x30
		0x04400000,  // bltz v0, fail
		0x02802821,  // move a1, s4
		0x02402021,  // move a0, s2
		0x0C000000,  // jal sceIoRead
		0x24060004,  // li a2, 4
	};
	static const u32 mask[] = {
		0xFFFFFFFF, 0xFC000000, 0x00000000, 0xFFFF0000, 0x00000000, 0xFFFFFFFF, 0xFFFFFFFF,
		0xFC000000, 0xFFFFFFFF, 0xFFFF0000, 0xFFFFFFFF, 0xFFFFFFFF, 0xFC000000, 0xFFFFFFFF,
	};
	const int count = ARRAY_SIZE(pattern);

	// What follows turns the read's result into the return value in s0, and jumps to the cleanup.
	const u32 func = FindUniqueCode(start, end, pattern, mask, count);
	u32 jump = 0;
	for (u32 addr = func + (count + 2) * 4; func && addr <= func + (count + 4) * 4 && addr + 8 <= end; addr += 4) {
		if ((Memory::ReadUnchecked_U32(addr) >> 26) == 2) {
			jump = addr;
			break;
		}
	}
	if (!jump) {
		INFO_LOG(Log::sceModule, "game_plugin converted PS1 EBOOT patch: not found");
		return;
	}

	// Dropping the check that the seek worked makes room between the reads. The callers only check
	// the return value for errors (negative), so s0 can be the 0 or 1 from the comparison.
	const u32 readIDCall = Memory::ReadUnchecked_U32(func + 7 * 4);
	const u32 failBranch = Memory::ReadUnchecked_U32(func + 9 * 4);
	Memory::WriteUnchecked_U32(0x02602821, func + 3 * 4);  // move a1, s3
	Memory::WriteUnchecked_U32(0x02402021, func + 4 * 4);  // move a0, s2
	Memory::WriteUnchecked_U32(readIDCall, func + 5 * 4);  // jal sceIoRead
	Memory::WriteUnchecked_U32(0x24060030, func + 6 * 4);  // li a2, 0x30
	Memory::WriteUnchecked_U32(0x04400000 | ((failBranch + 2) & 0xFFFF), func + 7 * 4);  // bltz v0, fail (moved up by two)
	Memory::WriteUnchecked_U32(0x92700000, func + 8 * 4);  // lbu s0, 0(s3)
	Memory::WriteUnchecked_U32(0x2E100041, func + 9 * 4);  // sltiu s0, s0, 'A'
	Memory::WriteUnchecked_U32(0x92830000, func + count * 4);  // lbu v1, 0(s4)
	Memory::WriteUnchecked_U32(0x00701825, func + (count + 1) * 4);  // or v1, v1, s0
	for (u32 addr = func + (count + 2) * 4; addr < jump; addr += 4) {
		Memory::WriteUnchecked_U32(0, addr);
	}
	Memory::WriteUnchecked_U32(0xA2830000, jump + 4);  // sb v1, 0(s4)
	INFO_LOG(Log::sceModule, "game_plugin converted PS1 EBOOT patch: patched at %08x", func);
}

static PSPModule *__KernelLoadELFFromPtr(const u8 *ptr, size_t elfSize, u32 loadAddress, bool fromTop, std::string *error_string, u32 *magic, std::string_view filename, u32 &error, const u8 *prxSeed = nullptr, const u32 *fuseId = nullptr) {
	// The magic reads below need four bytes, and the ~SCE branch another four after that. Everything
	// downstream checks its own sizes; this is just so we can look at the magic at all. The PBP path
	// in __KernelLoadModule computes elfSize from two offsets in the file and doesn't floor it.
	if (elfSize < 2 * sizeof(u32)) {
		*error_string = "ELF file truncated - can't load";
		error = SCE_KERNEL_ERROR_FILEERR;
		return nullptr;
	}

	PSPModule *module = new PSPModule();
	kernelObjects.Create(module);
	loadedModules.insert(module->GetUID());
	memset(&module->nm, 0, sizeof(module->nm));

	module->crc = crc32(0, ptr, (uInt)elfSize);
	module->nm.modid = module->GetUID();

	bool reportedModule = false;
	bool fakeLoadedModule = false;
	u32 devkitVersion = 0;
	u8 *newptr = 0;
	const PSP_Header *head = nullptr;

	if (Read32(ptr) == SCE_MAGIC) { // "~SCE"
		const u32 headerSize = *(const u32_le*)(ptr + 4);
		// Leave at least the magic read below.
		if (headerSize < elfSize && elfSize - headerSize >= 4) {
			// Parse and print the lib info
			parsePrxLibInfo(ptr, headerSize);

			// Advance the pointer to the relevant data
			ptr += headerSize;
			elfSize -= headerSize;
		}
		else {
			ERROR_LOG(Log::sceModule, "~SCE module: bad data");
		}
	}
	*magic = Read32(ptr);
	if (*magic == PSP_MAGIC && elfSize > sizeof(PSP_Header)) { // "~PSP"
		DEBUG_LOG(Log::sceModule, "Decrypting ~PSP file");
		head = (const PSP_Header *)ptr;
		devkitVersion = head->devkitversion;
		// Not necessarily terminated.
		const std::string headModName(head->modname, strnlen(head->modname, sizeof(head->modname)));

		bool wasDisabled;
		if (ShouldHLEModuleForLoad(headModName, &wasDisabled)) {
			int ver = (head->module_ver_hi << 8) | head->module_ver_lo;
			INFO_LOG(Log::sceModule, "Loading module %s with version %04x, devkit %08x, crc %x", headModName.c_str(), ver, head->devkitversion, module->crc);

			// TODO: Don't conflate these!
			reportedModule = true;
			fakeLoadedModule = true;
		}

		if (wasDisabled) {
			g_OSD.Show(OSDType::MESSAGE_WARNING, StringFromFormat("HLE for '%s' has been manually disabled", headModName.c_str()));
		}
		const u8 *in = ptr;
		const bool isCompressed = (head->comp_attribute & 1) != 0;
		// Kind of odd.
		u32 size = head->psp_size;
		if (size > elfSize) {
			*error_string = StringFromFormat("ELF/PRX truncated: %d > %d", (int)size, (int)elfSize);
			module->Cleanup();
			kernelObjects.Destroy<PSPModule>(module->GetUID());
			// TODO: Might be the wrong error code.
			error = SCE_KERNEL_ERROR_FILEERR;
			return nullptr;
		}
		const auto maxElfSize = std::max(head->elf_size, head->psp_size);
		// elf_size isn't bounded by anything else. Nothing this big fits in PSP RAM.
		if (maxElfSize > 64 * 1024 * 1024) {
			*error_string = StringFromFormat("ELF/PRX corrupt, unreasonable size: %u", (u32)maxElfSize);
			module->Cleanup();
			kernelObjects.Destroy<PSPModule>(module->GetUID());
			error = SCE_KERNEL_ERROR_FILEERR;
			return nullptr;
		}
		// Zeroed, since decryption and decompression can fill less than all of it and the ELF
		// reader is handed the whole buffer.
		newptr = new u8[maxElfSize]();
		elfSize = maxElfSize;
		ptr = newptr;
		// Modules from a NAND dumped off a real PSP are signchecked to that console (see
		// pspLooksSignChecked), so they need its Fuse ID even when the caller has none for us.
		u32 configFuseId[2];
		if (!fuseId && pspParseFuseId(g_Config.sFuseID, configFuseId)) {
			fuseId = configFuseId;
		}
		int decryptedSize = pspDecryptPRX(in, (u8*)ptr, head->psp_size, prxSeed, fuseId);
		// If decryption got us nowhere, the PRX may simply not be encrypted - in which case the ELF
		// starts right after the header. Check the source buffer, not the destination: on the paths
		// where decryption bails early nothing has been written to newptr yet, so this used to read
		// uninitialized heap to decide. psp_size is known to be <= the data we actually have.
		if (decryptedSize <= 0 && head->psp_size >= 0x150 + sizeof(u32) && Read32(in + 0x150) == ELF_MAGIC) {
			decryptedSize = head->psp_size - 0x150;
			memcpy(newptr, in + 0x150, decryptedSize);
			// In this case it's definitely not compressed. Added assert below.
		} else if (decryptedSize <= 0 && isCompressed && head->psp_size >= 0x150 + 2 && in[0x150] == 0x1F && in[0x151] == 0x8B) {
			// Not encrypted, just gzipped. Custom firmware (PRO, ARK-4) ships its own modules like
			// this, under a tag of its own its loader knows not to decrypt.
			decryptedSize = head->psp_size - 0x150;
			memcpy(newptr, in + 0x150, decryptedSize);
		}

		// Don't accept ELFs over 24MB, ones bigger than the buffer we allocated for them - nor ones
		// with negative size, of course.
		if (decryptedSize < 0 || decryptedSize > 24 * 1024 * 1024 || decryptedSize > (int)maxElfSize) {
			if (decryptedSize < 0 && pspLooksSignChecked(in)) {
				// Not corrupt - flashed on a real PSP (CFW installers do this too), and keyed to it.
				*error_string = fuseId
					? "PRX is signchecked to a different PSP than the Fuse ID set (FuseID in ppsspp.ini)"
					: "PRX is signchecked to the PSP it was flashed on - set that PSP's Fuse ID (FuseID in ppsspp.ini, 12 hex digits)";
			} else {
				*error_string = StringFromFormat("ELF/PRX corrupt, unreasonable decrypted size: %d", (u32)decryptedSize);
			}
			delete [] newptr;
			module->Cleanup();
			kernelObjects.Destroy<PSPModule>(module->GetUID());
			// TODO: Might be the wrong error code.
			error = SCE_KERNEL_ERROR_FILEERR;
			return nullptr;
		}

		// decompress if required. comp_attribute bit 0 says "compressed"; which scheme is then
		// decided by the payload's own magic - gzip, or Sony's KL4E/KL3E. (JPCSP instead reads
		// bits 8-11 of comp_attribute, but the magic is right there and can't disagree.)
		if (isCompressed) {
			// Can't decompress in place so we need a temporary buffer.
			u8 *temp = (u8 *)malloc(decryptedSize);
			_assert_msg_(temp != nullptr, "Failed to allocate decompression buffer (decryptedSize: %d)", decryptedSize);
			memcpy(temp, ptr, decryptedSize);

			bool isKL3E = false;
			int outBytes;
			const char *scheme;
			if (IsKL4EMagic(temp, decryptedSize, &isKL3E)) {
				scheme = isKL3E ? "KL3E" : "KL4E";
				// The decompressor is handed the stream header, i.e. past the four-byte magic.
				outBytes = DecompressKL4E((u8 *)ptr, maxElfSize, temp + 4, (size_t)decryptedSize - 4, nullptr, isKL3E);
				if (outBytes < 0) {
					// A PSP error code, not a byte count.
					outBytes = -1;
				}
			} else {
				scheme = "gzip";
				_dbg_assert_(Read32(ptr + 0x150) != ELF_MAGIC);
				outBytes = gzipDecompress((u8 *)ptr, maxElfSize, temp, decryptedSize);
			}
			free(temp);
			if (outBytes < 0) {
				// Bail out cleanly rather than falling through to parse whatever's left in the
				// buffer (still compressed, not a valid ELF) as if it were real code.
				*error_string = StringFromFormat("Module '%s' %s decompression failed", headModName.c_str(), scheme);
				delete [] newptr;
				module->Cleanup();
				kernelObjects.Destroy<PSPModule>(module->GetUID());
				// TODO: Might be the wrong error code.
				error = SCE_KERNEL_ERROR_FILEERR;
				return nullptr;
			}
			INFO_LOG(Log::sceModule, "'%s' is %s-compressed, decompressing (%d -> %d bytes, bufmax=%d).", headModName.c_str(), scheme, decryptedSize, outBytes, maxElfSize);
		}

		if (fakeLoadedModule) {
			// Opportunity to dump the decrypted elf, even if we choose to fake it.
			// NOTE: filename is not necessarily a good choice!
			std::string elfFilename(KeepAfterLast(filename, '/'));
			if (elfFilename.empty() || startsWith(elfFilename, "sce_lbn")) {
				// Use the name from the header.
				elfFilename = headModName;
			}
			DumpFileIfEnabled(ptr, (u32)elfSize, elfFilename.c_str(), DumpFileType::PRX);

			// This should happen for all "kernel" modules.
			*error_string = "Missing key";
			delete [] newptr;
			// ptr still points into this buffer, but nothing below reads it - and the exits further
			// down all free newptr, so it has to be null by the time they're reached.
			newptr = nullptr;
			ptr = nullptr;
			module->isFake = true;
			strncpy(module->nm.name, head->modname, ARRAY_SIZE(module->nm.name));
			module->nm.name[ARRAY_SIZE(module->nm.name) - 1] = '\0';
			module->nm.entry_addr = -1;
			module->nm.gp_value = -1;

			// Let's still try to allocate it properly. It may use user memory.
			// Also, this memory can be used by the fake implementation, like sceAtrac does for contexts.
			u32 totalSize = 0;
			for (int i = 0; i < 4; ++i) {
				if (head->seg_size[i]) {
					module->nm.segmentsize[i] = head->seg_size[i];
					const u32 align = head->seg_align[i] - 1;
					totalSize = ((totalSize + align) & ~align) + head->seg_size[i];
				}
			}
			bool kernelModule = (head->attribute & 0x1000) != 0;
			BlockAllocator &memblock = kernelModule ? kernelMemory : userMemory;
			size_t n = strnlen(head->modname, 28);
			const std::string modName = "ELF/" + std::string(head->modname, n);
			u32 addr = memblock.Alloc(totalSize, fromTop, modName.c_str());
			if (addr == (u32)-1) {
				error = SCE_KERNEL_ERROR_MEMBLOCK_ALLOC_FAILED;
				module->Cleanup();
				kernelObjects.Destroy<PSPModule>(module->GetUID());
				return nullptr;
			}

			error = 0;
			module->memoryBlockAddr = addr;
			module->memoryBlockSize = totalSize;
			module->nm.text_addr = addr;
			module->nm.bss_size = head->bss_size;
			module->nm.nsegment = head->nsegments;
			module->nm.version[0] = head->module_ver_hi;
			module->nm.version[1] = head->module_ver_lo;

			u32 seg_addr = addr;
			for (int i = 0; i < 4; ++i) {
				if (module->nm.segmentsize[i]) {
					module->nm.segmentaddr[i] = seg_addr;
					seg_addr += module->nm.segmentsize[i];
				}
			}

			// TODO: Now that we can decrypt, we could/should actually let the ELF loader run!
			// But at least here we have a usable address.

			int ver = (head->module_ver_hi << 8) | head->module_ver_lo;
			if (!strcmp(head->modname, "sceMpeg_library")) {
				__MpegLoadModule(ver, module->crc);
			}
			if (!strcmp(head->modname, "scePsmfP_library") || !strcmp(head->modname, "scePsmfPlayer") || !strcmp(head->modname, "libpsmfplayer") || !strcmp(head->modname, "psmf_jk") || !strcmp(head->modname, "jkPsmfP_library")) {
				__PsmfPlayerLoadModule(devkitVersion, module->crc);
			}
			if (!strcmp(head->modname, "sceATRAC3plus_Library")) {
				__AtracNotifyLoadModule(ver, module->crc, module->GetBSSAddr(), head->bss_size);
			}

			return module;
		} else if (decryptedSize <= 0) {
			ERROR_LOG(Log::sceModule, "Failed decrypting PRX! That's not normal! ret = %i\n", decryptedSize);
			Reporting::ReportMessage("Failed decrypting the PRX (ret = %i, size = %i, psp_size = %i)!", decryptedSize, head->elf_size, head->psp_size);
			// Fall through to safe exit in the next check.
		} else {
			// TODO: Is this right?
			module->nm.bss_size = head->bss_size;

			// If we've made it this far, it should be safe to dump.
			// Copy the name to ensure it's null terminated.
			// TODO: How do we determine if it's the eboot?
			if (endsWith(filename, "BOOT.BIN")) {
				DumpFileIfEnabled(ptr, (u32)elfSize, "EBOOT.BIN", DumpFileType::EBOOT);
			} else {
				char name[32]{};
				strncpy(name, head->modname, ARRAY_SIZE(head->modname));

				DumpFileIfEnabled(ptr, (u32)elfSize, name, DumpFileType::PRX);
			}
		}
	}

	// We keep reading from 'ptr' here, even though it might now point to a decompressed / decrypted buffer.

	// DO NOT change to else if, see above.
	if (Read32(ptr) != ELF_MAGIC) {
		ERROR_LOG(Log::sceModule, "Wrong magic number %08x", Read32(ptr));
		*error_string = "File corrupt";
		delete [] newptr;
		module->Cleanup();
		kernelObjects.Destroy<PSPModule>(module->GetUID());
		error = SCE_KERNEL_ERROR_UNSUPPORTED_PRX_TYPE;
		return nullptr;
	}

	// Open ELF reader
	ElfReader reader((const void *)ptr, elfSize);

	int result = reader.LoadInto(loadAddress, fromTop);
	if (result != SCE_KERNEL_ERROR_OK) {
		// Carry the reader's reason up, so what the user is shown says more than an error code.
		if (!reader.LoadError().empty()) {
			*error_string = reader.LoadError();
		} else {
			*error_string = StringFromFormat("ELF load failed (%08x)", result);
		}
		ERROR_LOG(Log::sceModule, "LoadInto failed with error %08x: %s", result, error_string->c_str());
		delete [] newptr;
		module->Cleanup();
		kernelObjects.Destroy<PSPModule>(module->GetUID());
		error = result;
		return nullptr;
	}
	module->memoryBlockAddr = reader.GetVaddr();
	module->memoryBlockSize = reader.GetTotalSize();

	currentMIPS->InvalidateICacheRangeDeferred(module->memoryBlockAddr, module->memoryBlockSize);

	SectionID sceModuleInfoSection = reader.GetSectionByName(".rodata.sceModuleInfo");
	const PspModuleInfo *modinfo;

	u32 modinfoaddr;

	if (sceModuleInfoSection != -1)
		modinfoaddr = reader.GetSectionAddr(sceModuleInfoSection);
	else
		modinfoaddr = reader.GetSegmentVaddr(0) + (reader.GetSegmentPaddr(0) & 0x7FFFFFFF) - reader.GetSegmentOffset(0);

	if (!Memory::IsValidRange(modinfoaddr, sizeof(PspModuleInfo))) {
		*error_string = StringFromFormat("Bad module info address %08x", modinfoaddr);
		ERROR_LOG(Log::sceModule, "Bad module info address %08x", modinfoaddr);
		delete[] newptr;
		module->Cleanup();
		kernelObjects.Destroy<PSPModule>(module->GetUID());
		error = SCE_KERNEL_ERROR_BAD_FILE;  // Probably not the right error code.
		return nullptr;
	}

	modinfo = (const PspModuleInfo *)Memory::GetPointerUnchecked(modinfoaddr);
	// Not necessarily terminated.
	const std::string modInfoName(modinfo->name, strnlen(modinfo->name, sizeof(modinfo->name)));

	module->nm.nsegment = reader.GetNumSegments();
	module->nm.attribute = modinfo->moduleAttrs;
	// Used by the PSP's Visual Shell (VSH/XMB) and modules it loads, such as vshmain.prx. The
	// name check is for firmware 1.50, whose vshmain.prx declares no attributes at all - Sony
	// only started setting PSP_MODULE_VSH_MODE in 1.52. Without it the whole VSH bootstrap
	// below was skipped and the shell ran with none of its support modules loaded.
	if ((module->nm.attribute & PSP_MODULE_VSH_MODE) != 0 || modInfoName == "vsh_module") {
		g_runningVSH = true;
		INFO_LOG(Log::sceModule, "VSH mode module detected: %s", modInfoName.c_str());
		// The shell booted without a game: its drive starts out empty, for a disc to go in later.
		if (!pspFileSystem.GetSystem("disc0:")) {
			__UmdEject();
		}
	}

	// OK, even if it's an ELF module, it might be one we shouldn't fully load and execute!
	// This is seen with mpeg.prx in Tony Hawk's Underground 2, see #20568.
	if (ShouldHLEModuleForLoad(modInfoName)) {
		// We load it, but at least we don't run any part of it.
		module->isFake = true;
	}

	module->nm.version[0] = modinfo->moduleVersion & 0xFF;
	module->nm.version[1] = modinfo->moduleVersion >> 8;
	module->nm.data_size = 0;
	// TODO: Is summing them up correct?  Must not be since the numbers aren't exactly right.
	for (int i = 0; i < reader.GetNumSegments(); ++i) {
		if (i < (int)ARRAY_SIZE(module->nm.segmentaddr)) {
			module->nm.segmentsize[i] = reader.GetSegmentMemSize(i);
			if (module->nm.segmentsize[i] != 0) {
				module->nm.segmentaddr[i] = reader.GetSegmentVaddr(i);
			} else {
				module->nm.segmentaddr[i] = 0;
			}
		}
		module->nm.data_size += reader.GetSegmentDataSize(i);
	}
	module->nm.gp_value = modinfo->gp;
	strncpy(module->nm.name, modinfo->name, ARRAY_SIZE(module->nm.name));
	module->nm.name[ARRAY_SIZE(module->nm.name) - 1] = '\0';

	if (equals(module->nm.name, "vsh_module")) {
		ApplyVshHomebrewPatches(module->memoryBlockAddr, module->memoryBlockAddr + module->memoryBlockSize);
	} else if (equals(module->nm.name, "game_plugin_module")) {
		ApplyVshConvertedPS1Patch(module->memoryBlockAddr, module->memoryBlockAddr + module->memoryBlockSize);
	}

	// Let's also get a truncated version.
	char moduleName[29] = {0};
	strncpy(moduleName, modinfo->name, ARRAY_SIZE(module->nm.name));

	if (module->memoryBlockAddr != 0) {
		g_symbolMap->AddModule(moduleName, module->memoryBlockAddr, module->memoryBlockSize, module->crc);

		// Line info out of the module we just loaded, where the debug sections are right here in the file.
		// A PRX or EBOOT.PBP has none (prxgen strips .debug sections), so this doesn't do anything - instead,
		// see LoadCompanionElfDebugInfo.
		// A relocated module's ELF addresses are relative to where it ended up; one loaded at the
		// addresses it asked for already has final ones.
		const u32 lineDelta = reader.DidRelocate() ? reader.GetVaddr() : 0;
		g_lineInfo.AddModule(std::string_view((const char *)ptr, elfSize), module->memoryBlockAddr, module->memoryBlockSize, lineDelta);

		// When developing with the homebrew PSPSDK you usually end up with the unstripped ELF next to the EBOOT;
		// so without this every function in it is just z_un_<address>.
		LoadCompanionElfDebugInfo(PSP_CoreParameter().fileToStart, module->memoryBlockAddr, module->memoryBlockSize);

		// Load any .ppsym files where the user has renamed functions.
		if (g_Config.bAutoSaveLoadSymbols) {
			int idx = g_symbolMap->GetModuleIndexByName(moduleName);
			if (idx > 0) {
				g_symbolMap->LoadModuleSymbols(idx, SymbolMap::GetModuleSymbolsPath(moduleName, module->crc));
			}
		}
	}

	SectionID textSection = reader.GetSectionByName(".text");

	if (textSection != -1) {
		module->textStart = reader.GetSectionAddr(textSection);
		u32 textSize = reader.GetSectionSize(textSection);
		module->textEnd = module->textStart + textSize - 4;

		module->nm.text_addr = module->textStart;
		module->nm.text_size = reader.GetTotalTextSize();
	} else {
		module->nm.text_addr = 0;
		module->nm.text_size = 0;
	}

	module->nm.bss_size = reader.GetTotalSectionSizeByPrefix(".bss");
	module->nm.data_size = reader.GetTotalDataSize() - module->nm.bss_size;
	module->libstub = modinfo->libstub;
	module->libstubend = modinfo->libstubend;

	INFO_LOG(Log::Loader, "Module %s: %08x %08x %08x", modInfoName.c_str(), modinfo->gp, modinfo->libent, modinfo->libstub);
	DEBUG_LOG(Log::Loader,"===================================================");

	u32 firstImportStubAddr = 0;
	KernelImportModuleFuncs(module, &firstImportStubAddr);

	if (textSection == -1) {
		module->textStart = reader.GetVaddr();
		module->textEnd = firstImportStubAddr == 0 ? reader.GetVaddr() : firstImportStubAddr - 4;
		// Reference Jpcsp.
		if (reader.GetFirstSegmentAlign() > 0)
			module->textStart &= ~(reader.GetFirstSegmentAlign() - 1);
		// PSP set these values even if no section.
		module->nm.text_addr = module->textStart;
		module->nm.text_size = reader.GetTotalTextSizeFromSeg();
	}

	if (!module->isFake) {
		bool scan = true;
		// If the ELF has debug symbols, don't add entries to the symbol table.
		bool insertSymbols = scan && !reader.LoadSymbols();
		std::vector<SectionID> codeSections = reader.GetCodeSections();
		for (SectionID id : codeSections) {
			const u32 start = reader.GetSectionAddr(id);
			// The size comes from the module and isn't always a multiple of 4, which ScanForFunctions asserts on.
			const u32 len = reader.GetSectionSize(id) & ~3;
			if (len == 0) {
				// Seen in WWE: Smackdown vs Raw 2009. See #17435.
				continue;
			}
			// Note: scan end is inclusive.
			const u32 end = start + len - 4;
			if (!Memory::IsValid4AlignedRange(start, len)) {
				ERROR_LOG(Log::Loader, "Bad section %08x (len %08x) of section %d", start, len, id);
				continue;
			}

			if (start < module->textStart)
				module->textStart = start;
			if (end > module->textEnd)
				module->textEnd = end;

			if (scan) {
				insertSymbols = MIPSAnalyst::ScanForFunctions(start, end, insertSymbols);
			}
		}

		// Some games don't have any sections at all.
		if (scan && codeSections.empty()) {
			u32 scanStart = module->textStart;
			u32 scanEnd = module->textEnd;

			if (Memory::IsValid4AlignedRange(scanStart, scanEnd - scanStart)) {
				// libent/libstub come from the module's own header, and nothing has checked that
				// they land inside the range validated just above. flash0:/kd/sysmem.prx and
				// loadcore.prx from a real firmware dump put them tens of megabytes past the end
				// of the text. So let's clamp.
				const u32 textStart = scanStart;
				auto clampToText = [textStart, scanEnd](u32 addr) {
					return std::min(std::max(addr, textStart), scanEnd);
				};
				auto scanRange = [&insertSymbols](u32 from, u32 to) {
					if (from < to) {
						insertSymbols = MIPSAnalyst::ScanForFunctions(from, to, insertSymbols);
					}
				};
				// Skip the exports and imports sections, they're not code.
				if (scanEnd >= std::min(modinfo->libent, modinfo->libstub)) {
					scanRange(scanStart, clampToText(std::min(modinfo->libent, modinfo->libstub)));
					scanStart = clampToText(std::min(modinfo->libentend, modinfo->libstubend));
				}
				if (scanEnd >= std::max(modinfo->libent, modinfo->libstub)) {
					scanRange(scanStart, clampToText(std::max(modinfo->libent, modinfo->libstub)));
					scanStart = clampToText(std::max(modinfo->libentend, modinfo->libstubend));
				}
				scanRange(scanStart, scanEnd);
			} else {
				ERROR_LOG(Log::Loader, "Bad text scan range %08x-%08x", scanStart, scanEnd);
			}
		}

		if (scan) {
			MIPSAnalyst::FinalizeScan(insertSymbols, module->textStart, module->textEnd);
		}
	}

	// Look at the exports, too.
	// TODO: Add them to the symbol map!

	struct PspLibEntEntry {
		u32_le name; /* ent's name (module name) address */
		u16_le version;
		u16_le flags;
		u8 size;
		u8 vcount;
		u16_le fcount;
		u32_le resident;
		u16_le vcountNew;
		u8 unknown1;
		u8 unknown2;
	};

	module->nm.ent_top = modinfo->libent;
	module->nm.ent_size = modinfo->libentend - modinfo->libent;
	module->nm.stub_top = modinfo->libstub;
	module->nm.stub_size = modinfo->libstubend - modinfo->libstub;

	const u32_le *entPos = nullptr;
	const u32_le *entEnd = nullptr;
	const u32_le *entBegin = nullptr;
	// A module that wasn't relocated (cut off before its relocations, see LoadInto) still has
	// link-time addresses here.
	if (Memory::IsValidRange(modinfo->libent, modinfo->libentend - modinfo->libent)) {
		entPos = (const u32_le *)Memory::GetPointerUnchecked(modinfo->libent);
		entEnd = (const u32_le *)Memory::GetPointerUnchecked(modinfo->libentend);
		entBegin = entPos;
	} else {
		WARN_LOG(Log::Loader, "Garbage libent address %08x or end %08x, no exports", modinfo->libent, modinfo->libentend);
	}

	for (int m = 0; entPos < entEnd; ++m) {
		const u32 entAddr = modinfo->libent + (u32)((const u8 *)entPos - (const u8 *)entBegin);
		// Read as a whole struct below, even when the entry is shorter.
		if (!Memory::IsValidRange(entAddr, sizeof(PspLibEntEntry))) {
			WARN_LOG_REPORT(Log::Loader, "Export entry at %08x runs off the end of memory", entAddr);
			break;
		}
		const PspLibEntEntry *ent = (const PspLibEntEntry *)entPos;
		entPos += ent->size;
		if (ent->size == 0) {
			WARN_LOG_REPORT(Log::Loader, "Invalid export entry size %d", ent->size);
			entPos += 4;
			continue;
		}

		const u32 variableCount = ent->size <= 4 ? ent->vcount : std::max((u32)ent->vcount , (u32)ent->vcountNew);
		const char *name;
		if (ent->name != 0 && Memory::IsValidNullTerminatedString(ent->name)) {
			name = Memory::GetCharPointer(ent->name);
		} else if (ent->name == 0) {
			name = module->nm.name;
		} else {
			name = "invalid?";
		}

		INFO_LOG(Log::Loader, "Exporting ent %d named %s, %d funcs, %d vars, resident %08x", m, name, ent->fcount, ent->vcount, ent->resident);

		// The NIDs, then the addresses, one word each per function and variable.
		const u32 residentBytes = ((u32)ent->fcount + variableCount) * 8;
		if (!Memory::IsValidAddress(ent->resident) || !Memory::IsValidRange(ent->resident, residentBytes)) {
			if (ent->fcount + variableCount > 0) {
				WARN_LOG_REPORT(Log::Loader, "Invalid export resident address %08x (%d funcs, %d vars)", ent->resident, ent->fcount, variableCount);
			}
			continue;
		}

		const u32_le *residentPtr = (const u32_le *)Memory::GetPointerUnchecked(ent->resident);
		const u32_le *exportPtr = residentPtr + ent->fcount + variableCount;

		if (ent->size != 4 && ent->unknown1 != 0 && ent->unknown2 != 0) {
			WARN_LOG_REPORT(Log::Loader, "Unexpected export module entry size %d, vcountNew=%08x, unknown1=%08x, unknown2=%08x", ent->size, ent->vcountNew, ent->unknown1, ent->unknown2);
		}

		FuncSymbolExport func;
		strncpy(func.moduleName, name, KERNELOBJECT_MAX_NAME_LENGTH);
		func.moduleName[KERNELOBJECT_MAX_NAME_LENGTH] = '\0';

		for (u32 j = 0; j < ent->fcount; j++) {
			const u32 nid = residentPtr[j];
			const u32 exportAddr = exportPtr[j];

			if (exportAddr & 3) {
				ERROR_LOG(Log::Loader, "Bad fn export address %08x", exportAddr);
				// We should probably reject it, but risky.
			}

			switch (nid) {
			case NID_MODULE_START:
				module->nm.module_start_func = exportAddr;
				break;
			case NID_MODULE_STOP:
				module->nm.module_stop_func = exportAddr;
				break;
			case NID_MODULE_REBOOT_BEFORE:
				module->nm.module_reboot_before_func = exportAddr;
				break;
			case NID_MODULE_REBOOT_PHASE:
				module->nm.module_reboot_phase_func = exportAddr;
				break;
			case NID_MODULE_BOOTSTART:
				module->nm.module_bootstart_func = exportAddr;
				break;
			default:
				func.nid = nid;
				func.symAddr = exportAddr;
				if (ent->name == 0) {
					WARN_LOG(Log::HLE, "Exporting func from syslib export: %08x", nid);
				}
				module->ExportFunc(func);
			}
		}

		VarSymbolExport var;
		strncpy(var.moduleName, name, KERNELOBJECT_MAX_NAME_LENGTH);
		var.moduleName[KERNELOBJECT_MAX_NAME_LENGTH] = '\0';

		for (u32 j = 0; j < variableCount; j++) {
			const u32 nid = residentPtr[ent->fcount + j];
			const u32 exportAddr = exportPtr[ent->fcount + j];  // These can be unaligned (small varables or char arrays).

			if (!Memory::IsValidAddress(exportAddr)) {
				WARN_LOG(Log::Loader, "Invalid var %d, nid %08x, export address %08x", j, nid, exportAddr);
				continue;
			}
			// The thread parameter variables below are four words.
			const bool isThreadParam = nid == NID_MODULE_START_THREAD_PARAMETER || nid == NID_MODULE_STOP_THREAD_PARAMETER || nid == NID_MODULE_REBOOT_BEFORE_THREAD_PARAMETER;
			if ((isThreadParam && !Memory::IsValidRange(exportAddr, 16)) || (nid == NID_MODULE_SDK_VERSION && !Memory::IsValidRange(exportAddr, 4))) {
				WARN_LOG(Log::Loader, "Var %d, nid %08x, export address %08x runs off the end of memory", j, nid, exportAddr);
				continue;
			}

			int size;
			switch (nid) {
			case NID_MODULE_INFO:
				// Points to a PspModuleInfo, often the exact one .rodata.sceModuleInfo points to.
				break;
			case NID_MODULE_START_THREAD_PARAMETER:
				size = Memory::ReadUnchecked_U32(exportAddr);
				if (size == 0)
					break;
				else if (size != 3)
					WARN_LOG_REPORT(Log::Loader, "Strange value at module_start_thread_parameter export: %08x", Memory::ReadUnchecked_U32(exportAddr));
				module->nm.module_start_thread_priority = Memory::ReadUnchecked_U32(exportAddr + 4);
				module->nm.module_start_thread_stacksize = Memory::ReadUnchecked_U32(exportAddr + 8);
				module->nm.module_start_thread_attr = Memory::ReadUnchecked_U32(exportAddr + 12);
				break;
			case NID_MODULE_STOP_THREAD_PARAMETER:
				size = Memory::ReadUnchecked_U32(exportAddr);
				if (size == 0)
					break;
				else if (size != 3)
					WARN_LOG_REPORT(Log::Loader, "Strange value at module_stop_thread_parameter export: %08x", Memory::ReadUnchecked_U32(exportAddr));
				module->nm.module_stop_thread_priority = Memory::ReadUnchecked_U32(exportAddr + 4);
				module->nm.module_stop_thread_stacksize = Memory::ReadUnchecked_U32(exportAddr + 8);
				module->nm.module_stop_thread_attr = Memory::ReadUnchecked_U32(exportAddr + 12);
				break;
			case NID_MODULE_REBOOT_BEFORE_THREAD_PARAMETER:
				size = Memory::ReadUnchecked_U32(exportAddr);
				if (size == 0)
					break;
				else if (size != 3)
					WARN_LOG_REPORT(Log::Loader, "Strange value at module_reboot_before_thread_parameter export: %08x", Memory::ReadUnchecked_U32(exportAddr));
				module->nm.module_reboot_before_thread_priority = Memory::ReadUnchecked_U32(exportAddr + 4);
				module->nm.module_reboot_before_thread_stacksize = Memory::ReadUnchecked_U32(exportAddr + 8);
				module->nm.module_reboot_before_thread_attr = Memory::ReadUnchecked_U32(exportAddr + 12);
				break;
			case NID_MODULE_SDK_VERSION:
				devkitVersion = Memory::ReadUnchecked_U32(exportAddr);
				DEBUG_LOG(Log::Loader, "Module SDK: %08x", devkitVersion);
				break;
			default:
				var.nid = nid;
				var.symAddr = exportAddr;
				if (ent->name == 0) {
					WARN_LOG_REPORT(Log::HLE, "Exporting var from syslib export: %08x", nid);
				}
				module->ExportVar(var);
				break;
			}
		}
	}

	if (head) {
		// Here we have the opportunity to check if the information in the header and the information
		// in the module actually corresponds.
		if (devkitVersion != head->devkitversion) {
			WARN_LOG(Log::sceModule, "Devkitversion in module %08x doesn't match header %08x", devkitVersion, head->devkitversion);
		}
	}

	if (!module->isFake) {
		module->nm.entry_addr = reader.GetEntryPoint();
	
		// use module_start_func instead of entry_addr if entry_addr is 0
		if (module->nm.entry_addr == 0)
			module->nm.entry_addr = module->nm.module_start_func;
	} else {
		module->nm.entry_addr = -1;
	}

	delete [] newptr;

	if (!reportedModule && ShouldHLEModuleForLoad(modInfoName)) {
		INFO_LOG(Log::sceModule, "Loading module %s with version %04x, devkit %08x", modInfoName.c_str(), modinfo->moduleVersion, devkitVersion);

		if (!strcmp(modinfo->name, "sceMpeg_library")) {
			__MpegLoadModule(modinfo->moduleVersion, module->crc);
		}
		if (!strcmp(modinfo->name, "scePsmfP_library") || !strcmp(modinfo->name, "scePsmfPlayer") || !strcmp(modinfo->name, "libpsmfplayer") || !strcmp(modinfo->name, "psmf_jk") || !strcmp(modinfo->name, "jkPsmfP_library")){
			__PsmfPlayerLoadModule(devkitVersion, module->crc);
		}
		if (!strcmp(modinfo->name, "sceATRAC3plus_Library")) {
			__AtracNotifyLoadModule(modinfo->moduleVersion, module->crc, module->GetBSSAddr(), module->nm.bss_size);
		}
	}

	if (PopsBootActive() && !strcmp(modinfo->name, "pops")) {
		u32 decodeStub = 0;
		for (const FuncSymbolImport &func : module->importedFuncs) {
			if (func.nid == 0x0090B2C8 && !strncmp(func.moduleName, "scePopsMan", KERNELOBJECT_MAX_NAME_LENGTH)) {
				decodeStub = func.stubAddr;
			}
		}
		__PopsBootPatchEmulator(module->nm.text_addr, module->nm.text_size, decodeStub);
	}

	System_Notify(SystemNotification::SYMBOL_MAP_UPDATED);

	u32 moduleSize = sizeof(module->nm);
	char tag[32];
	snprintf(tag, sizeof(tag), "SceModule-%d", module->nm.modid);
	module->modulePtr.ptr = kernelMemory.Alloc(moduleSize, true, tag);

	// Fill the struct.
	if (module->modulePtr.IsValid()) {
		*module->modulePtr = module->nm;
		module->modulePtr.NotifyWrite("KernelModule");
	}

	error = 0;
	return module;
}

bool KernelUnloadModuleByID(SceUID moduleId) {
	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
	if (!module) {
		return false;
	}
	module->Cleanup();
	kernelObjects.Destroy<PSPModule>(moduleId);
	return true;
}

void KernelReimportLibrary(std::string_view importName) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module) {
			continue;
		}
		for (const FuncSymbolImport &func : module->importedFuncs) {
			if (equals(importName, func.moduleName)) {
				ImportFuncSymbol(func, true, module->nm.name);
			}
		}
	}
}

bool KernelModuleIsLoaded(std::string_view name) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		// A fake module is our own HLE stand-in, which isn't the real library being asked about.
		if (!module || module->isFake) {
			continue;
		}
		if (equals(name, module->nm.name)) {
			return true;
		}
	}
	return false;
}

SceUID KernelLoadModule(const std::string &filename, std::string *error_string, bool fromTop, u32 loadAddress) {
	std::vector<uint8_t> buffer;
	if (pspFileSystem.ReadEntireFile(filename, buffer) < 0)
		return SCE_KERNEL_ERROR_NOFILE;

	u32 error = SCE_KERNEL_ERROR_ILLEGAL_OBJECT;
	u32 magic;
	PSPModule *module = __KernelLoadELFFromPtr(buffer.data(), buffer.size(), loadAddress, fromTop, error_string, &magic, filename, error);

	if (module == nullptr)
		return error;
	return module->GetUID();
}

// filename is only used for dumping etc.
static PSPModule *__KernelLoadModule(u8 *fileptr, size_t fileSize, SceKernelLMOption *options, std::string_view filename, std::string *error_string) {
	PROFILE_THIS_SCOPE("module_load");
	PROFILE_LABEL_COPY(std::string(filename).c_str());
	PSPModule *module = nullptr;
	// Check for PBP
	if (fileSize >= sizeof(PSP_Header) && memcmp(fileptr, "\0PBP", 4) == 0) {
		// PBP!
		u32_le version;
		memcpy(&version, fileptr + 4, 4);
		u32_le offset0, offsets[16]{};

		memcpy(&offset0, fileptr + 8, 4);
		int numfiles = (offset0 - 8) / 4;
		// offsets[5] and [6] are used below.
		if (numfiles < 7 || numfiles > 16) {
			*error_string = "Invalid PBP header - can't load";
			return nullptr;
		}
		offsets[0] = offset0;
		if (12 + 4 * numfiles > fileSize) {
			*error_string = "ELF file truncated - can't load";
			return nullptr;
		}
		for (int i = 1; i < numfiles; i++) {
			memcpy(&offsets[i], fileptr + 12 + 4 * i, 4);
		}

		if (offsets[6] > fileSize || offsets[5] > offsets[6]) {
			// File is too small to fully contain the ELF! Must have been truncated.
			*error_string = "ELF file truncated - can't load";
			return nullptr;
		}

		u32 magic = 0;
		u8 *temp = nullptr;
		size_t elfSize = offsets[6] - offsets[5];
		if (offsets[5] & 3) {
			// Our loader does NOT like to load from an unaligned address on ARM! Copy to a new block.
			// TODO: Actually, this is not really a concern on modern ARM CPUs, but let's keep it for now.
			temp = new u8[elfSize];

			memcpy(temp, fileptr + offsets[5], elfSize);
			INFO_LOG(Log::Loader, "PBP: ELF unaligned (%d: %d), aligning!", offsets[5], offsets[5] & 3);
		}

		u32 error;
		module = __KernelLoadELFFromPtr(temp ? temp : fileptr + offsets[5], elfSize, PSP_GetDefaultLoadAddress(), false, error_string, &magic, filename, error);

		delete [] temp;
	} else if (fileSize > sizeof(PSP_Header)) {
		u32 error;
		u32 magic = 0;
		module = __KernelLoadELFFromPtr(fileptr, fileSize, PSP_GetDefaultLoadAddress(), false, error_string, &magic, filename, error);
	} else {
		*error_string = "ELF file truncated - can't load";
		return nullptr;
	}

	return module;
}

static void __KernelStartModule(PSPModule *m, int args, const char *argp, SceKernelSMOption *options) {
	m->nm.status = MODULE_STATUS_STARTED;
	if (m->nm.module_start_func != 0 && m->nm.module_start_func != (u32)-1)
	{
		if (m->nm.module_start_func != m->nm.entry_addr) {
			// This is mostly seen in game modifications.
			// Only module_start_func runs.
			INFO_LOG(Log::Loader, "Main module has start func (%08x) different from entry (%08x)?", m->nm.module_start_func, m->nm.entry_addr);
		}
		currentMIPS->pc = m->nm.module_start_func;
	}

	SceUID threadID = __KernelSetupRootThread(m->GetUID(), args, argp, options->priority, options->stacksize, options->attribute);
	__KernelSetThreadRA(threadID, NID_MODULERETURN);
	g_mainModuleThread = threadID;
	g_mainModuleThreadModule = m->GetUID();
	g_mainModuleEntry = 0;
}

u32 __KernelGetModuleGP(SceUID uid) {
	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(uid, error);
	if (module) {
		return module->nm.gp_value;
	} else {
		return 0;
	}
}

bool KernelModuleIsKernelMode(SceUID uid) {
	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(uid, error);
	if (module) {
		return (module->nm.attribute & 0x1000) != 0;
	} else {
		return false;
	}
}

void __KernelLoadReset() {
	// Wipe kernel here, loadexec should reset the entire system
	g_runningVSH = false;
	if (__KernelIsRunning()) {
		u32 error;
		while (!loadedModules.empty()) {
			SceUID moduleID = *loadedModules.begin();
			PSPModule *module = kernelObjects.Get<PSPModule>(moduleID, error);
			if (module) {
				module->Cleanup();
			} else {
				// An invalid module.  We need to remove it or we'll loop forever.
				WARN_LOG(Log::Loader, "Invalid module still marked as loaded on loadexec");
				loadedModules.erase(moduleID);
			}
		}

		Replacement_Shutdown();
		__KernelShutdown();
		// HLE needs to be reset here
		HLEShutdown();
		Replacement_Init();
		HLEInit();
		// LoadExec keeps the PSP filesystems mounted, so refresh the filesystem-dependent HLE
		// availability state after rebuilding the basic HLE state.
		HLECheckModuleAvailability();
	}

	__KernelModuleInit();
	__KernelInit();
}

// Shared by __KernelLoadExec (loading from a file) and __KernelLoadExecFromBuffer (loading
// from a buffer already in RAM, as used by the VSH's USB/WLAN game-push feature) - everything
// past the point where we have the executable's bytes in hand.
static bool __KernelLoadExecFromPtr(MIPSState * mips, const u8 *data, size_t size, const char *filename, u32 paramPtr, std::string *error_string, const std::vector<u8> *hostArgs = nullptr) {
	SceKernelLoadExecParam param{};

	auto paramData = PSPPointer<SceKernelLoadExecParam>::Create(paramPtr);
	if (paramData.IsValid()) {
		param = *paramData;
		paramData.NotifyRead("KernelLoadExec");
	}

	u8 *param_argp = nullptr;
	u8 *param_key = nullptr;
	if (hostArgs) {
		param.args = (u32)hostArgs->size();
		param_argp = new u8[param.args];
		memcpy(param_argp, hostArgs->data(), param.args);
	} else if (param.args > 0) {
		u32 argpAddr = param.argp;
		if (Memory::IsValidRange(argpAddr, param.args)) {
			param_argp = new u8[param.args];
			Memory::Memcpy(param_argp, argpAddr, param.args, "KernelLoadParam");
		} else {
			ERROR_LOG(Log::Loader, "LoadExec: Bad args %08x, size %08x", argpAddr, (u32)param.args);
			param.args = 0;
		}
	}
	if (param.keyp != 0 && Memory::IsValidNullTerminatedString(param.keyp)) {
		u32 keyAddr = param.keyp;
		size_t keylen = strlen(Memory::GetCharPointer(keyAddr)) + 1;
		param_key = new u8[keylen];
		Memory::Memcpy(param_key, keyAddr, (u32)keylen, "KernelLoadParam");
	}

	__KernelLoadReset();

	PSPModule *module = __KernelLoadModule((u8 *)data, size, 0, filename, error_string);

	if (!module || module->isFake) {
		if (module) {
			module->Cleanup();
			kernelObjects.Destroy<PSPModule>(module->GetUID());
		}
		ERROR_LOG(Log::Loader, "Failed to load module %s (%d bytes): %s", filename, (int)size,
			error_string->empty() ? "no reason given" : error_string->c_str());
		*error_string = "Failed to load executable: " + *error_string;
		delete[] param_argp;
		delete[] param_key;
		return false;
	}

	char moduleName[29] = { 0 };
	int moduleVersion = module->nm.version[0] | (module->nm.version[1] << 8);
	truncate_cpy(moduleName, module->nm.name);
	Reporting::NotifyExecModule(moduleName, moduleVersion, module->crc);

	currentMIPS->pc = module->nm.entry_addr;

	INFO_LOG(Log::Loader, "Module entry: %08x (%s %04x)", currentMIPS->pc, moduleName, moduleVersion);

	SceKernelSMOption option;
	option.size = sizeof(SceKernelSMOption);
	option.attribute = PSP_THREAD_ATTR_USER;
	option.mpidstack = 2;
	option.priority = 0x20;
	option.stacksize = 0x40000;	// crazy? but seems to be the truth

	// Replace start options with module-specified values if they exist.
	if (module->nm.module_start_thread_attr != 0)
		option.attribute = module->nm.module_start_thread_attr;
	if (module->nm.module_start_thread_priority != 0) {
		if (module->nm.module_start_thread_priority <= 0x7E) {
			option.priority = module->nm.module_start_thread_priority;
		} else {
			ERROR_LOG_REPORT(Log::sceModule, "Ignoring root thread priority %08x, out of range", module->nm.module_start_thread_priority);
		}
	}
	if (module->nm.module_start_thread_stacksize != 0) {
		// The root thread is set up without the checks sceKernelCreateThread does, and a broken or modified
		// EBOOT can declare a stack too small to allocate.
		if (module->nm.module_start_thread_stacksize >= 0x200) {
			option.stacksize = module->nm.module_start_thread_stacksize;
		} else {
			ERROR_LOG_REPORT(Log::sceModule, "Ignoring root thread stack size %08x, too small", module->nm.module_start_thread_stacksize);
		}
	}

	if (!g_runningVSH && LLEUtilityEnabled()) {
		std::string err;
		SceUID utilId = KernelLoadModule("flash0:/kd/utility.prx", &err);
		INFO_LOG(Log::sceModule, "LLE utility: load utility.prx = %08x %s", utilId, err.c_str());
		if (utilId >= 0) {
			int res = __KernelStartModule(utilId, 0, 0, 0, nullptr, nullptr);
			INFO_LOG(Log::sceModule, "LLE utility: start = %08x", res);
		}
	}

	if (g_runningVSH) {
		// NOTE: JPCSP's --vsh handler additionally forces the root thread into kernel mode
		// with the lowest priority (0x7E) after loading, to mirror real hardware. Tried here
		// and reverted (see docs/VSHBootInvestigation.md, Attempt 17) - it changes thread
		// scheduling order enough that sceVshBridge_Driver's thread runs before some
		// precondition it needs is ready, regressing all the way back to the very first
		// crash this investigation fixed (an immediate `break` in sceVshBridge_Driver). Left
		// as the default module-declared attr/priority instead.
		LoadVshKernelModules();
	}

	INFO_LOG(Log::System, "Starting modules...");
	if (paramPtr || hostArgs)
		__KernelStartModule(module, param.args, (const char*)param_argp, &option);
	else
		__KernelStartModule(module, (u32)strlen(filename) + 1, filename, &option);

	__KernelStartIdleThreads(module->GetUID());

	// Wait until plugins are loaded, and on the VSH, its kernel modules started.
	module->startingPlugins.clear();
	bool waitForStarts = g_runningVSH && StartNextVshKernelModule(module, __KernelGetCurThread());
	if (HLEPlugins::Load(module, __KernelGetCurThread())) {
		waitForStarts = true;
	}
	if (waitForStarts) {
		__KernelWaitCurThread(WAITTYPE_PLUGIN, module->GetUID(), 1, 0, false, "started plugins");
		__KernelReSchedule("Started plugins");
	}

	delete[] param_argp;
	delete[] param_key;

	hleSkipDeadbeef();
	return true;
}

bool __KernelLoadExec(MIPSState *mips, const char *filename, u32 paramPtr, std::string *error_string, const std::vector<u8> *hostArgs) {
	std::vector<uint8_t> fileData;
	if (pspFileSystem.ReadEntireFile(filename, fileData) < 0) {
		ERROR_LOG(Log::Loader, "Failed to load executable %s - file doesn't exist", filename);
		*error_string = StringFromFormat("Could not find executable %s", filename);
		__KernelShutdown();
		return false;
	}

	return __KernelLoadExecFromPtr(mips, fileData.data(), fileData.size(), filename, paramPtr, error_string, hostArgs);
}

bool __KernelLoadExecFromBuffer(MIPSState *mips, const u8 *data, size_t size, u32 paramPtr, std::string *error_string) {
	return __KernelLoadExecFromPtr(mips, data, size, "vshbuffer", paramPtr, error_string);
}

bool __KernelLoadGEDump(MIPSState *mips, std::string_view base_filename, std::string *error_string) {
	__KernelLoadReset();

	constexpr u32 codeStartAddr = PSP_GetUserMemoryBase();
	mips->pc = codeStartAddr;

	GPURecord::WriteRunDumpCode(codeStartAddr);

	PSPModule *module = new PSPModule();
	kernelObjects.Create(module);
	loadedModules.insert(module->GetUID());
	memset(&module->nm, 0, sizeof(module->nm));
	module->isFake = true;
	module->nm.entry_addr = codeStartAddr;
	module->nm.gp_value = -1;

	SceUID threadID = __KernelSetupRootThread(module->GetUID(), (int)base_filename.size(), base_filename.data(), 0x20, 0x1000, 0);
	__KernelSetThreadRA(threadID, NID_MODULERETURN);

	__KernelStartIdleThreads(module->GetUID());
	return true;
}

void __KernelLoadStateBootStub(MIPSState *mips) {
	__KernelLoadReset();

	constexpr u32 codeStartAddr = PSP_GetUserMemoryBase();
	mips->pc = codeStartAddr;
	// b . (to itself), and the delay slot.
	Memory::WriteUnchecked_U32(MIPS_MAKE_B(-1), codeStartAddr);
	Memory::WriteUnchecked_U32(MIPS_MAKE_NOP(), codeStartAddr + 4);

	PSPModule *module = new PSPModule();
	kernelObjects.Create(module);
	loadedModules.insert(module->GetUID());
	memset(&module->nm, 0, sizeof(module->nm));
	module->isFake = true;
	module->nm.entry_addr = codeStartAddr;
	module->nm.gp_value = -1;

	SceUID threadID = __KernelSetupRootThread(module->GetUID(), 0, nullptr, 0x20, 0x1000, 0);
	__KernelSetThreadRA(threadID, NID_MODULERETURN);

	__KernelStartIdleThreads(module->GetUID());
}

int __KernelGPUReplay(MIPSState *mips) {
	// Special ABI: s0 and s1 are the "args".  Not null terminated.
	const char *filenamep = Memory::GetCharPointer(mips->r[MIPS_REG_S1]);
	if (!filenamep) {
		ERROR_LOG(Log::G3D, "__KernelGPUReplay: Failed to load dump filename");
		Core_Stop();
		return 0;
	}

	std::string filename(filenamep, mips->r[MIPS_REG_S0]);
	GPURecord::ReplayResult result = GPURecord::RunMountedReplay(filename);

	if (result == GPURecord::ReplayResult::Error) {
		ERROR_LOG(Log::G3D, "__KernelGPUReplay: Failed running replay.");
		Core_Stop();
	}

	if (result == GPURecord::ReplayResult::Done && PSP_CoreParameter().headLess && !PSP_CoreParameter().startBreak) {
		DebugScreenshotDesc desc;
		PSPPointer<u8> topaddr;
		__DisplayGetFramebuf(&topaddr, &desc.stride, &desc.format, 0);
		desc.data = &topaddr[0];
		desc.height = 272;
		Core_SendDebugScreenshot(desc);
		Core_Stop();
	}

	// Return 0 for normal looping, 1 for break.
	return hleNoLog(result == GPURecord::ReplayResult::Break ? 1 : 0);
}

// The XMB starting a disc game or something on the memory stick. Rather than swapping it in under
// the XMB's session, the frontend boots it like it boots anything, so it gets its PARAM.SFO, compat
// flags, game config, window title and so on. False for anything else, which loads in place.
static bool RebootFromVSHInto(const std::string &filename) {
	// Some discs (the EUR Video Demo Disc) list a game whose executables are all zeroes. Loaded in
	// place, that fails back to the XMB.
	const auto isExecutable = [](const char *path) {
		u8 head[4]{};
		const int fd = pspFileSystem.OpenFile(path, FILEACCESS_READ);
		if (fd < 0) {
			return false;
		}
		const size_t read = pspFileSystem.ReadFile(fd, head, sizeof(head));
		pspFileSystem.CloseFile(fd);
		return read == sizeof(head) && (memcmp(head, "~PSP", 4) == 0 || memcmp(head, "\x7F" "ELF", 4) == 0);
	};

	const Path disc = __UmdGetPath();
	// These run from their own image, not from the disc in the drive.
	const auto bootMemstickImage = [&disc](const Path &image) {
		BootRequest request;
		request.fileToStart = image;
		request.launchedFromVSH = VSHLaunch{ PSP_CoreParameter().fileToStart, g_vshmainArgs, disc };
		PSP_RequestBoot(request);
	};

	const Path listedImage = pspFileSystem.GetDiscImage(filename);
	Path hostPath;
	if (!listedImage.empty()) {
		// A disc image that we put in the game list, see DiscImageMemstickFileSystem.
		bootMemstickImage(listedImage);
		return true;
	} else if (filename == "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN" || filename == "disc0:/PSP_GAME/SYSDIR/BOOT.BIN") {
		if (isExecutable("disc0:/PSP_GAME/SYSDIR/EBOOT.BIN") || isExecutable("disc0:/PSP_GAME/SYSDIR/BOOT.BIN")) {
			hostPath = disc;
		}
	} else if (startsWith(filename, "ms0:/") && (endsWithNoCase(filename, ".iso") || endsWithNoCase(filename, ".cso") ||
		endsWithNoCase(filename, ".zso") || endsWithNoCase(filename, ".chd"))) {
		// A disc image, which CFW (ARK-4's vshctrl) lists in the game menu and launches like this.
		hostPath = GetSysDirectory(DIRECTORY_MEMSTICK_ROOT) / filename.substr(strlen("ms0:/"));
		if (!File::Exists(hostPath)) {
			return false;
		}
		bootMemstickImage(hostPath);
		return true;
	} else if (startsWith(filename, "ms0:/PSP/GAME") && endsWithNoCase(filename, "/EBOOT.PBP")) {
		hostPath = GetSysDirectory(DIRECTORY_MEMSTICK_ROOT) / filename.substr(strlen("ms0:/"));
		if (!File::Exists(hostPath)) {
			WARN_LOG(Log::sceModule, "No %s for %s, starting it in place", hostPath.c_str(), filename.c_str());
			return false;
		}
		std::unique_ptr<FileLoader> loader(ConstructFileLoader(hostPath));
		std::string errorString;
		const bool isPSNGame = Identify_File(loader.get(), &errorString) == IdentifiedFileType::PSP_ISO_NP;
		// Boot the game's folder, like the game browser does, so Recents gets the folder.
		hostPath = hostPath.NavigateUp();
		if (isPSNGame) {
			bootMemstickImage(hostPath);
			return true;
		}
	}
	if (hostPath.empty()) {
		return false;
	}

	BootRequest request;
	request.fileToStart = hostPath;
	// Homebrew keeps the disc that's in the drive.
	if (hostPath != disc) {
		request.mountIso = disc;
	}
	request.launchedFromVSH = VSHLaunch{ PSP_CoreParameter().fileToStart, g_vshmainArgs };
	PSP_RequestBoot(request);
	return true;
}

int sceKernelLoadExec(MIPSState *mips, const char *filename, u32 paramPtr) {
	if (!filename) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "null filename");
	}
	std::string exec_filename = filename;
	PSPFileInfo info = pspFileSystem.GetFileInfo(exec_filename);

	// If there's an EBOOT.BIN, redirect to that instead.
	if (info.exists && endsWith(exec_filename, "/BOOT.BIN")) {
		std::string eboot_filename = exec_filename.substr(0, exec_filename.length() - strlen("BOOT.BIN")) + "EBOOT.BIN";

		PSPFileInfo eboot_info = pspFileSystem.GetFileInfo(eboot_filename);
		if (eboot_info.exists) {
			exec_filename = eboot_filename;
			info = eboot_info;
		}
	}

	if (!info.exists) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_NOFILE, "File does not exist");
	}

	s64 size = (s64)info.size;
	if (!size) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_OBJECT, "File is size 0");
	}

	DEBUG_LOG(Log::sceModule, "sceKernelLoadExec(name=%s,...): loading %s", filename, exec_filename.c_str());
	if (g_runningVSH) {
		// The XMB launching something: keep its vshmain args for when it comes back.
		g_vshmainArgs.clear();
		auto vshParam = PSPPointer<SceKernelLoadExecVSHParam>::Create(paramPtr);
		if (vshParam.IsValid() && vshParam->size >= offsetof(SceKernelLoadExecVSHParam, vshmainArgs) + 4 &&
			vshParam->vshmainArgsSize != 0 && Memory::IsValidRange(vshParam->vshmainArgs, vshParam->vshmainArgsSize)) {
			const u8 *args = Memory::GetPointerUnchecked(vshParam->vshmainArgs);
			g_vshmainArgs.assign(args, args + vshParam->vshmainArgsSize);
		}
		INFO_LOG(Log::sceModule, "Keeping %d bytes of vshmain args", (int)g_vshmainArgs.size());
		if (RebootFromVSHInto(exec_filename)) {
			__KernelSwitchOffThread("XMB started a game");
			return hleLogInfo(Log::sceModule, 0, "rebooting into it");
		}
	}
	std::string error_string;
	if (!__KernelLoadExec(mips, exec_filename.c_str(), paramPtr, &error_string)) {
		// The old program is gone by now. A game the XMB couldn't start goes back to the XMB.
		if (__KernelExitToVSH(mips)) {
			return hleLogError(Log::sceModule, 0, "failed: %s, back to the VSH", error_string.c_str());
		}
		Core_HLEError("sceKernelLoadExec failed: " + error_string);
		return hleLogError(Log::sceModule, -1, "failed: %s", error_string.c_str());;
	}
	if (gpu) {
		gpu->Reinitialize();
	}
	return hleLogDebug(Log::sceModule, 0);
}

// The XMB's args from when it launched a game tell it that it's coming back (and not to auto-start
// the disc in the drive, say). vshmain's module_start only takes them (copying them into its state)
// when they're 0x20 or 0x400 bytes and start with that size and then 0x20, which it doesn't write
// itself.
static std::vector<u8> VshmainReturnArgs(const std::vector<u8> &launchArgs) {
	std::vector<u8> args = launchArgs;
	if (args.size() >= 8) {
		u32 header[2] = { (u32)args.size(), 0x20 };
		memcpy(args.data(), header, sizeof(header));
	}
	return args;
}

// What goes in the drive when the XMB comes back.
static Path DiscForReturnToVSH() {
	const std::optional<VSHLaunch> &launchedFromVSH = PSP_CoreParameter().launchedFromVSH;
	if (launchedFromVSH && launchedFromVSH->previousDisc) {
		return *launchedFromVSH->previousDisc;
	}
	return __UmdGetPath();
}

// For a game the XMB booted, or loaded in place under its own session: the boot that takes it back
// to the XMB. False otherwise (or for the XMB itself, or the PS1 emulator, which has its own HOME menu
// with its own way out).
static bool GetExitToVSHRequest(BootRequest *request) {
	if (g_runningVSH || PopsBootActive()) {
		return false;
	}
	const std::optional<VSHLaunch> &launchedFromVSH = PSP_CoreParameter().launchedFromVSH;
	if (launchedFromVSH) {
		request->fileToStart = launchedFromVSH->vshmain;
		request->vshmainArgs = VshmainReturnArgs(launchedFromVSH->vshmainArgs);
	} else if (PSP_CoreParameter().fileToStart.GetFilename() == "vshmain.prx") {
		// Loaded in place: the XMB's own boot file is what we started from.
		request->fileToStart = PSP_CoreParameter().fileToStart;
		request->vshmainArgs = VshmainReturnArgs(g_vshmainArgs);
	} else {
		return false;
	}
	request->mountIso = DiscForReturnToVSH();
	return true;
}

bool __KernelCanExitToVSH() {
	BootRequest request;
	return GetExitToVSHRequest(&request);
}

bool __KernelRequestExitToVSH() {
	BootRequest request;
	if (!GetExitToVSHRequest(&request)) {
		return false;
	}
	INFO_LOG(Log::sceModule, "Quitting the game: back to the XMB");
	// Stops the core; the frontend then boots the XMB like anything else.
	PSP_RequestBoot(request);
	return true;
}

bool __KernelExitToVSH(MIPSState *mips) {
	// Normally the XMB launched this game by booting it, so it boots the XMB again.
	const std::optional<VSHLaunch> &launchedFromVSH = PSP_CoreParameter().launchedFromVSH;
	if (launchedFromVSH) {
		BootRequest request;
		request.fileToStart = launchedFromVSH->vshmain;
		request.mountIso = DiscForReturnToVSH();
		request.vshmainArgs = VshmainReturnArgs(launchedFromVSH->vshmainArgs);
		PSP_RequestBoot(request);
		__KernelSwitchOffThread("back to the XMB");
		return true;
	}

	// Otherwise it's something the XMB loaded in place, under its own session. The XMB itself
	// exiting (power off) still ends the session.
	if (PSP_CoreParameter().fileToStart.GetFilename() != "vshmain.prx" || g_runningVSH) {
		return false;
	}
	std::string error_string;
	const char *vshmain = "flash0:/vsh/module/vshmain.prx";
	std::vector<uint8_t> fileData;
	if (pspFileSystem.ReadEntireFile(vshmain, fileData) < 0) {
		ERROR_LOG(Log::sceModule, "Couldn't return to the VSH: no %s", vshmain);
		return false;
	}
	std::vector<u8> args = VshmainReturnArgs(g_vshmainArgs);
	INFO_LOG(Log::sceModule, "Back to the VSH with %d bytes of vshmain args", (int)args.size());
	if (!__KernelLoadExecFromPtr(mips, fileData.data(), fileData.size(), vshmain, 0, &error_string, args.empty() ? nullptr : &args)) {
		ERROR_LOG(Log::sceModule, "Couldn't return to the VSH: %s", error_string.c_str());
		return false;
	}
	if (gpu) {
		gpu->Reinitialize();
	}
	return true;
}


// What sceKernelLoadModule does once the file has been read: decrypt the module, place it in memory
// and link it. Returns the module's UID or an error. Logs directly rather than through hleLog*,
// since it also runs from the LoadModuleDone event. Sets *tryLoadExec for a BOOT.BIN we can't load
// as a module.
static u32 KernelLoadModuleFromFile(const char *name, u32 flags, const SceKernelLMOption *lmoption, bool *tryLoadExec) {
	std::vector<uint8_t> fileData;
	if (!ReadArkFlash0Override(name, fileData) && pspFileSystem.ReadEntireFile(name, fileData) < 0) {
		ERROR_LOG(Log::Loader, "sceKernelLoadModule(%s): file does not exist", name);
		return SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND;
	}
	if (fileData.empty()) {
		ERROR_LOG(Log::Loader, "sceKernelLoadModule(%s): module file size is 0", name);
		return SCE_KERNEL_ERROR_FILEERR;
	}
	return KernelLoadModuleFromData(name, fileData, flags, lmoption, tryLoadExec);
}

static u32 KernelLoadModuleFromData(const char *name, std::vector<uint8_t> &fileData, u32 flags, const SceKernelLMOption *lmoption, bool *tryLoadExec, const u8 *secureId, const u32 *fuseId) {
	// A .sprx installed by a PKG game update comes wrapped in an NPDRM "\0PSPEDAT" container: a
	// 0x90-byte header naming the content ID, then the payload at the offset in its u16 at 0x0C.
	// The payload is an ordinary ~PSP PRX, so stepping over the header is enough to get it to the
	// decrypter - otherwise the ELF check sees the EDAT magic and the load fails with
	// SCE_KERNEL_ERROR_UNSUPPORTED_PRX_TYPE. It doesn't decrypt with the tag's key alone though;
	// the header also yields the seed it's really encrypted against.
	//
	// Data EDATs put a PGD at the payload offset instead (0x0003 rather than 0x0101 at 0x0E), and
	// those aren't loaded as modules - they go through sceNpDrmEdataSetupKey and the io layer.
	//
	// Hardware only unwraps this for sceKernelLoadModuleNpDrm, but keying off the file's own magic
	// costs nothing: an unwrapped module never has it. See docs/pkg_notes.md.
	u8 prxSeed[16];
	bool havePrxSeed = false;
	if (fileData.size() > 0x90 && !memcmp(fileData.data(), "\0PSPEDAT", 8)) {
		const size_t payloadOffset = fileData[0x0C] | (fileData[0x0D] << 8);
		if (payloadOffset >= 0x90 && payloadOffset < fileData.size()) {
			havePrxSeed = NpDrmDeriveModuleKey(fileData.data(), prxSeed);
			if (!havePrxSeed) {
				// Not fatal on its own - a module that needs no seed decrypts without one, and one
				// that does will fail below with the same error as any other undecryptable module.
				WARN_LOG(Log::Loader, "Couldn't derive the NPDRM key for '%s'", name);
			}
			DEBUG_LOG(Log::Loader, "Unwrapping NPDRM module '%s' (%d bytes of EDAT header)", name, (int)payloadOffset);
			fileData.erase(fileData.begin(), fileData.begin() + payloadOffset);
		} else {
			// Fall through - the magic check further down reports it like any other bad module.
			WARN_LOG(Log::Loader, "'%s' has an EDAT header with a bad payload offset %d", name, (int)payloadOffset);
		}
	}

	// We log before hand because ELF loading logs a bunch.
	DEBUG_LOG(Log::Loader, "sceKernelLoadModule(%s, %08x)", name, flags);

	PSPModule *module = nullptr;
	u32 magic;
	u32 error;
	std::string error_string;
	if (lmoption && lmoption->mpidtext == 5) {
		INFO_LOG(Log::Loader, "LLE utility: loading %s into the volatile partition", name);
		g_elfAllocatorOverride = &volatileMemory;
	}
	module = __KernelLoadELFFromPtr(fileData.data(), fileData.size(), 0, lmoption ? lmoption->position == PSP_SMEM_High : false, &error_string, &magic, name, error, havePrxSeed ? prxSeed : secureId, fuseId);
	g_elfAllocatorOverride = nullptr;

	if (!module) {
		if (magic == 0x46535000) {
			// TODO: What's actually going on here? This is needed to keep Tekken 6 working, the "proper" error breaks it, when it tries to load PARAM.SFO as a module.
			ERROR_LOG(Log::Loader, "sceKernelLoadModule(%s): Game tried to load an SFO as a module. Go figure? Magic = %08x", name, magic);
			return (u32)-1;
		}

		PSPFileInfo info = pspFileSystem.GetFileInfo(name);
		if (info.name == "BOOT.BIN") {
			NOTICE_LOG_REPORT(Log::Loader, "Module %s is blacklisted or undecryptable - we try __KernelLoadExec", name);
			*tryLoadExec = true;
			return 0;
		}
		ERROR_LOG(Log::Loader, "sceKernelLoadModule(%s): failed to load (%08x)", name, error);
		return error;
	}

	if (lmoption) {
		INFO_LOG(Log::sceModule,"%i=sceKernelLoadModule(name=%s,flag=%08x,%08x,%08x,%08x,position = %08x)",
			module->GetUID(),name,flags,
			lmoption->size,lmoption->mpidtext,lmoption->mpiddata,lmoption->position);
	} else {
		INFO_LOG(Log::sceModule,"%i=sceKernelLoadModule(name=%s,flag=%08x,(...))", module->GetUID(), name, flags);
	}
	return module->GetUID();
}

u32 sceKernelLoadModule(MIPSState *mips, const char *name, u32 flags, u32 optionAddr) {
	if (!name) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad filename");
	}

	for (size_t i = 0; i < ARRAY_SIZE(lieAboutSuccessModules); i++) {
		if (!strcmp(name, lieAboutSuccessModules[i].path)) {
			PSPModule *module = new PSPModule();
			kernelObjects.Create(module);
			loadedModules.insert(module->GetUID());
			memset(&module->nm, 0, sizeof(module->nm));
			strcpy(module->nm.name, lieAboutSuccessModules[i].name);
			module->isFake = true;
			module->nm.entry_addr = -1;
			module->nm.gp_value = -1;

			u32 moduleSize = sizeof(module->nm);
			char tag[32];
			snprintf(tag, sizeof(tag), "SceModule-%d", module->nm.modid);
			module->modulePtr.ptr = kernelMemory.Alloc(moduleSize, true, tag);

			// Fill the struct.
			if (module->modulePtr.IsValid()) {
				*module->modulePtr = module->nm;
				module->modulePtr.NotifyWrite("KernelModule");
			}

			// TODO: It would be more ideal to allocate memory for this module.
			return hleLogInfo(Log::Loader, module->GetUID(), "created fake module");
		}
	}

	PSPFileInfo info = pspFileSystem.GetFileInfo(name);
	u32 arkModuleSize;
	if (IsArkFlash0Override(name, &arkModuleSize)) {
		info.exists = true;
		info.size = arkModuleSize;
	}
	if (!info.exists) {
		const u32 error = hleLogError(Log::Loader, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "file does not exist");
		return hleDelayResult(error, "module loaded", 500);
	}
	if (info.size == 0) {
		const u32 error = hleLogError(Log::Loader, SCE_KERNEL_ERROR_FILEERR, "module file size is 0");
		return hleDelayResult(error, "module loaded", 500);
	}
	const int fileSize = (int)info.size;

	if (flags != 0) {
		WARN_LOG_REPORT(Log::Loader, "sceKernelLoadModule: unsupported flags: %08x", flags);
	}
	const SceKernelLMOption *lmoption = 0;
	if (optionAddr) {
		if (!Memory::IsValidRange(optionAddr, sizeof(SceKernelLMOption))) {
			return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad option");
		}
		lmoption = (const SceKernelLMOption *)Memory::GetPointerUnchecked(optionAddr);
		if (lmoption->position < PSP_SMEM_Low || lmoption->position > PSP_SMEM_HighAligned) {
			ERROR_LOG_REPORT(Log::Loader, "sceKernelLoadModule(%s): invalid position (%i)", name, (int)lmoption->position);
			return hleDelayResult(SCE_KERNEL_ERROR_ILLEGAL_MEMBLOCKTYPE, "module loaded", 500);
		}
		if (lmoption->position == PSP_SMEM_LowAligned || lmoption->position == PSP_SMEM_HighAligned) {
			ERROR_LOG_REPORT(Log::Loader, "sceKernelLoadModule(%s): invalid position (aligned)", name);
			return hleDelayResult(SCE_KERNEL_ERROR_ILLEGAL_ALIGNMENT_SIZE, "module loaded", 500);
		}
		if (lmoption->position == PSP_SMEM_Addr) {
			ERROR_LOG_REPORT(Log::Loader, "sceKernelLoadModule(%s): invalid position (fixed)", name);
			return hleDelayResult(SCE_KERNEL_ERROR_MEMBLOCK_ALLOC_FAILED, "module loaded", 500);
		}
		WARN_LOG(Log::Loader, "sceKernelLoadModule: unsupported options size=%08x, flags=%08x, pos=%d, access=%d, data=%d, text=%d", lmoption->size, lmoption->flags, lmoption->position, lmoption->access, lmoption->mpiddata, lmoption->mpidtext);
	}

	// Opening and reading the file, then about 1ms plus 30us per KB of loader work, the caller waiting
	// throughout. The loader part is what a load took on hardware beyond an open and a read of the
	// same file (pspautotests threads/scheduling/callcosts, from an SD card in a memory stick adapter).
	const int loadUs = __IoOpenDelayUs(name) + __IoReadDelayUs(fileSize, pspFileSystem.FlagsFromFilename(name)) + 1000 + fileSize / 34;

	// The module only reaches memory once the wait is over, and until then other threads may use
	// the memory it will occupy: SOCOM: Fireteam Bravo 2's EU loader overruns its display list into
	// it while the game module loads (pspautotests modules/loadrace). A BOOT.BIN may turn into a
	// LoadExec, which can't happen from an event, so that loads right away like a call that can't wait.
	if (info.name != "BOOT.BIN" && __KernelIsDispatchEnabled() && !__IsInInterrupt()) {
		const SceUID threadID = __KernelGetCurThread();
		PendingModuleLoad &load = g_pendingModuleLoads[threadID];
		load.name = name;
		// The event loads outside of any thread, so a relative path (Crash Tag Team Racing loads
		// "prx/sc_sascore.prx") has to be resolved against the caller's current directory now.
		// modulemgr.prx's sceKernelLoadModule also opens the file in the caller's thread.
		if (load.name.find(':') == std::string::npos) {
			const std::string cwd = pspFileSystem.GetCurrentDirForThread(threadID);
			if (!cwd.empty()) {
				load.name = cwd + "/" + load.name;
			}
		}
		load.flags = flags;
		load.hasOption = lmoption != nullptr;
		if (lmoption) {
			load.option = *lmoption;
		}
		CoreTiming::ScheduleEvent(usToCycles(loadUs), eventModuleLoadDone, threadID);
		__KernelWaitCurThread(WAITTYPE_HLEDELAY, LOAD_MODULE_WAIT_ID, 0, 0, false, "module loaded");
		return hleLogDebug(Log::Loader, 0, "loading, %d us", loadUs);
	}

	bool tryLoadExec = false;
	const u32 result = KernelLoadModuleFromFile(name, flags, lmoption, &tryLoadExec);
	if (tryLoadExec) {
		std::string error_string;
		// Name might get deleted.
		const std::string safeName = name;
		if (gpu) {
			gpu->Reinitialize();
		}
		return __KernelLoadExec(mips, safeName.c_str(), 0, &error_string);
	}
	return hleDelayResult(hleNoLog(result), "module loaded", loadUs);
}

static void __KernelLoadModuleDone(u64 userdata, int cyclesLate) {
	const SceUID threadID = (SceUID)userdata;
	auto it = g_pendingModuleLoads.find(threadID);
	if (it == g_pendingModuleLoads.end()) {
		ERROR_LOG(Log::Loader, "No pending module load for thread %d", threadID);
		return;
	}
	PendingModuleLoad load = std::move(it->second);
	g_pendingModuleLoads.erase(it);

	u32 error;
	if (__KernelGetWaitID(threadID, WAITTYPE_HLEDELAY, error) != LOAD_MODULE_WAIT_ID || error != 0) {
		WARN_LOG(Log::Loader, "sceKernelLoadModule(%s): thread %d stopped waiting, not loading", load.name.c_str(), threadID);
		return;
	}

	bool tryLoadExec = false;
	const u32 result = KernelLoadModuleFromFile(load.name.c_str(), load.flags, load.hasOption ? &load.option : nullptr, &tryLoadExec);
	_dbg_assert_(!tryLoadExec);
	__KernelResumeThreadFromWait(threadID, result);
	__KernelReSchedule("module loaded");
}

static u32 sceKernelLoadModuleNpDrm(MIPSState *mips, const char *name, u32 flags, u32 optionAddr) {
	// Just forward it, same parameters so the logging will make sense. The NPDRM EDAT wrapper these
	// modules carry is stepped over in there, since that's keyed off the file's own magic.
	return sceKernelLoadModule(mips, name, flags, optionAddr);
}

// The only thread attributes a SceKernelSMOption may carry (VFPU, SCRATCH_SRAM and 0x00F00000).
static const u32 SM_OPTION_ATTR_MASK = 0x00F06000;

// What sceKernelStartModule, sceKernelStopModule and the self-stop calls check in their option
// before anything else.
// Loaded modules have no status of their own here (it stays 0), so anything before STARTING is one.
static bool IsModuleLoadedNotStarted(const PSPModule *module) {
	return module->nm.status < MODULE_STATUS_STARTING;
}

// What stopping a module that isn't started returns (modules/startresult).
static u32 ModuleStopStateError(const PSPModule *module) {
	if (IsModuleLoadedNotStarted(module)) {
		return SCE_KERNEL_ERROR_NOT_STARTED;
	} else if (module->nm.status == MODULE_STATUS_STOPPED) {
		return SCE_KERNEL_ERROR_ALREADY_STOPPED;
	} else if (module->nm.status == MODULE_STATUS_STOPPING) {
		return SCE_KERNEL_ERROR_ALREADY_STOPPING;
	}
	return SCE_KERNEL_ERROR_ERROR;
}

static int ValidateSMOption(const SceKernelSMOption *option) {
	if ((u32)(sceKernelGetCompiledSdkVersion() & 0xFFFF0000) > 0x0207FFFF && option->size != sizeof(SceKernelSMOption)) {
		return SCE_KERNEL_ERROR_ILLEGAL_SIZE;
	}
	if ((option->attribute & ~SM_OPTION_ATTR_MASK) != 0) {
		return SCE_KERNEL_ERROR_ERROR;
	}
	return 0;
}

struct ModuleThreadParams {
	u32 priority;
	u32 stacksize;
	u32 attr;
	// nullptr leaves the stack where the attr puts it, which is where the module itself lives.
	BlockAllocator *stackAllocator;
};

// A module_start/module_stop thread's parameters: a nonzero option field wins, then the module's
// thread parameter export, then the defaults. The default stack is 0x40000 for a user module and
// 0x1000 for a kernel module. The option's attribute bits are added to the module's, and its stack
// partition has to be one the module could use itself (user-accessible for a user module,
// kernel-only for a kernel module); any other, including one that doesn't exist, is a mismatch.
static int ResolveModuleThreadParams(const PSPModule *module, u32 priority, u32 stacksize, u32 attr, const SceKernelSMOption *option, ModuleThreadParams &params) {
	const bool kernelModule = (module->nm.attribute & 0x1000) != 0;
	params.priority = priority != 0 ? priority : 0x20;
	params.stacksize = stacksize != 0 ? stacksize : (kernelModule ? 0x1000 : 0x40000);
	params.attr = attr;
	params.stackAllocator = nullptr;

	if (option) {
		if (option->priority != 0) {
			params.priority = option->priority;
		}
		if (option->stacksize != 0) {
			params.stacksize = option->stacksize;
		}
		params.attr |= option->attribute & SM_OPTION_ATTR_MASK;

		switch (option->mpidstack) {
		case 0:
			break;
		case KERNEL_PARTITION_ID:
		case 3:
		case 4:
			if (!kernelModule) {
				return SCE_KERNEL_ERROR_PARTITION_MISMATCH;
			}
			params.stackAllocator = &kernelMemory;
			break;
		case USER_PARTITION_ID:
		case VSHELL_PARTITION_ID:
		case 6:
			if (kernelModule) {
				return SCE_KERNEL_ERROR_PARTITION_MISMATCH;
			}
			params.stackAllocator = option->mpidstack == VSHELL_PARTITION_ID ? &volatileMemory : &userMemory;
			break;
		default:
			return SCE_KERNEL_ERROR_PARTITION_MISMATCH;
		}
	}

	// The top four bits (user mode and its privilege level) are cleared, and threadman sets them.
	params.attr &= 0x0FFFFFFF;
	return 0;
}

// Custom-firmware "SystemControl" (SystemCtrlForKernel) support. Translation-patch loaders like
// Utawarerumono Portable's run as the game's EBOOT loader and hook module startup through this to
// patch each module (e.g. the Exillusion engine's JIS table) before it starts. NID and behavior
// per JPCSP's SystemCtrlForKernel module and its sceKernelLoadModuleDisc commit.
// A custom-firmware loader registered a start-module handler (sctrlHENSetStartModuleHandler).
// Run it just before module_start with a pointer to the module's native struct, from a
// trampoline the way the CFW and JPCSP's ModuleMgrForUser do. It goes in the unused lower
// part of the thread's k0 exception-scratch area: above the initial stack pointer (so the
// handler's own frames can't reach it) and below the fields FillStack wrote at k0 + 0xC0.
// The thread mustn't have run yet.
static void InstallStartModuleHandlerCall(PSPModule *module, SceUID threadID, u32 entryAddr = 0) {
	if (g_startModuleHandler == 0 || !module->modulePtr.IsValid()) {
		return;
	}
	u32 threadError;
	PSPThread *startThread = kernelObjects.Get<PSPThread>(threadID, threadError);
	u32 k0 = startThread ? startThread->context.r[MIPS_REG_K0] : 0;
	if (!startThread || !Memory::IsValidRange(k0 + 0x80, 0x30)) {
		return;
	}
	if (entryAddr == 0) {
		entryAddr = startThread->context.pc;
	}
	u32 tramp = k0 + 0x80;
	// Split the module struct pointer into LUI/ADDIU halves (ADDIU sign-extends).
	const u32 modPtr = module->modulePtr.ptr;
	s32 lo = (s16)(modPtr & 0xFFFF);
	u32 hi = ((u32)(modPtr - lo)) >> 16;
	Memory::WriteUnchecked_U32(MIPS_MAKE_ADDIU(MIPS_REG_SP, MIPS_REG_SP, -16), tramp + 0x00);
	Memory::WriteUnchecked_U32(0xAC000000 | (MIPS_REG_A0 << 16) | (MIPS_REG_SP << 21) | 0x0, tramp + 0x04);  // sw a0, 0(sp)
	Memory::WriteUnchecked_U32(0xAC000000 | (MIPS_REG_A1 << 16) | (MIPS_REG_SP << 21) | 0x4, tramp + 0x08);  // sw a1, 4(sp)
	Memory::WriteUnchecked_U32(0xAC000000 | (MIPS_REG_RA << 16) | (MIPS_REG_SP << 21) | 0x8, tramp + 0x0C);  // sw ra, 8(sp)
	Memory::WriteUnchecked_U32(MIPS_MAKE_LUI(MIPS_REG_A0, hi), tramp + 0x10);
	Memory::WriteUnchecked_U32(MIPS_MAKE_JAL(g_startModuleHandler), tramp + 0x14);
	Memory::WriteUnchecked_U32(MIPS_MAKE_ADDIU(MIPS_REG_A0, MIPS_REG_A0, lo & 0xFFFF), tramp + 0x18);
	Memory::WriteUnchecked_U32(MIPS_MAKE_LW(MIPS_REG_A0, MIPS_REG_SP, 0), tramp + 0x1C);
	Memory::WriteUnchecked_U32(MIPS_MAKE_LW(MIPS_REG_A1, MIPS_REG_SP, 4), tramp + 0x20);
	Memory::WriteUnchecked_U32(MIPS_MAKE_LW(MIPS_REG_RA, MIPS_REG_SP, 8), tramp + 0x24);
	Memory::WriteUnchecked_U32(MIPS_MAKE_J(entryAddr), tramp + 0x28);
	Memory::WriteUnchecked_U32(MIPS_MAKE_ADDIU(MIPS_REG_SP, MIPS_REG_SP, 16), tramp + 0x2C);
	// Thread stacks get reused, so an older trampoline may already be compiled here.
	currentMIPS->InvalidateICacheRangeDeferred(tramp, 0x30);
	NotifyMemInfo(MemBlockFlags::WRITE, tramp, 0x30, "ModuleStartTrampoline");
	startThread->context.pc = tramp;
	startThread->nt.entrypoint = tramp;
	DEBUG_LOG(Log::sceModule, "Installed start module handler %08x for %s (module struct %08x) at %08x", g_startModuleHandler, module->nm.name, modPtr, tramp);
}

u32 sctrlHENSetStartModuleHandler(u32 handlerAddr) {
	u32 previous = g_startModuleHandler;
	g_startModuleHandler = handlerAddr;

	// The main module's thread is made before anything it loads can register a handler. On the
	// VSH that's vsh_module, which ARK's vshctrl (and ARK-5's XMB Control) patch, and which hasn't
	// started yet when they register: the shell's kernel modules start first. Each registration
	// redoes its trampoline, so it calls the newest handler, which calls the ones before it.
	// A thread's saved context is stale while it runs, so the main thread registering one itself
	// (a game's loader EBOOT) has started, whatever its context says.
	u32 error;
	PSPModule *mainModule = kernelObjects.Get<PSPModule>(g_mainModuleThreadModule, error);
	PSPThread *mainThread = g_mainModuleThread && g_mainModuleThread != __KernelGetCurThread() ? kernelObjects.Get<PSPThread>(g_mainModuleThread, error) : nullptr;
	if (handlerAddr && mainModule && mainThread && mainThread->context.pc == mainThread->nt.entrypoint &&
		mainThread->nt.status != THREADSTATUS_DORMANT && mainModule->nm.status == MODULE_STATUS_STARTED) {
		if (g_mainModuleEntry == 0) {
			g_mainModuleEntry = mainThread->context.pc;
		}
		InstallStartModuleHandlerCall(mainModule, g_mainModuleThread, g_mainModuleEntry);
		INFO_LOG(Log::sceModule, "sctrlHENSetStartModuleHandler: %s hasn't run yet, so it gets the handler too", mainModule->GetName());
	} else {
		// It has run (or there's none), so no later handler gets it.
		g_mainModuleThread = 0;
	}
	return hleLogInfo(Log::sceModule, previous, "handler %08x", handlerAddr);
}

// NID 0x78E46415, per JPCSP's SystemCtrlForKernel. Imported by CLANNAD's chfont.prx to look up
// a driver by name; since no real driver patching is done, always report it as found.
u32 sctrlHENFindDriver(const char *drvname) {
	return hleLogInfo(Log::sceModule, 0, "driver %s", drvname ? drvname : "(null)");
}

// The custom firmware's lookup of a loaded module's export, by module and library name (either may
// be left out) and NID.
// A stub that makes the syscall for an HLE function, which CFW modules can call: functions we HLE
// have no address (ARK's vshctrl wraps sceCtrlReadBufferPositive through one). 0 if none.
static u32 HLEFunctionStub(const char *libraryName, u32 nid) {
	for (const FuncSymbolImport &stub : g_hleFunctionStubs) {
		if (stub.nid == nid && !strncmp(stub.moduleName, libraryName, KERNELOBJECT_MAX_NAME_LENGTH)) {
			return stub.stubAddr;
		}
	}
	u32 stubSize = 8;
	const u32 stubAddr = kernelMemory.Alloc(stubSize, false, "CFW HLE stub");
	if (stubAddr == (u32)-1 || !WriteHLESyscall(libraryName, nid, stubAddr)) {
		return 0;
	}
	FuncSymbolImport stub{};
	truncate_cpy(stub.moduleName, libraryName);
	stub.nid = nid;
	stub.stubAddr = stubAddr;
	g_hleFunctionStubs.push_back(stub);
	currentMIPS->InvalidateICacheRangeDeferred(stubAddr, 8);
	return stubAddr;
}

u32 sctrlHENFindFunction(const char *moduleName, const char *libraryName, u32 nid) {
	// A few firmware driver functions wait on hardware we don't emulate. A CFW gets ours instead.
	if (const char *hleLibrary = libraryName ? __SystemCtrlHardwareLibrary(libraryName, nid) : nullptr) {
		const u32 stub = HLEFunctionStub(hleLibrary, nid);
		return hleLogDebug(Log::sceModule, stub, "%s instead", hleLibrary);
	}

	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module || (moduleName && strcmp(module->GetName(), moduleName) != 0)) {
			continue;
		}
		for (const FuncSymbolExport &func : module->exportedFuncs) {
			if (func.nid == nid && (!libraryName || strcmp(func.moduleName, libraryName) == 0)) {
				return hleLogDebug(Log::sceModule, func.symAddr);
			}
		}
	}

	// The module name is the firmware's, which HLE doesn't go by - the library is what matters.
	if (libraryName && GetHLEFunc(libraryName, nid)) {
		if (const u32 stub = HLEFunctionStub(libraryName, nid)) {
			return hleLogDebug(Log::sceModule, stub, "HLE stub");
		}
	}
	return hleLogWarning(Log::sceModule, 0, "not found");
}

// Adds (or replaces) a redirect of a function's user-mode imports (or with allModes, all of them),
// and applies it to the modules loaded so far. Returns how many imports it rewrote.
static int RedirectImports(const char *moduleName, u32 nid, u32 newAddr, bool allModes) {
	FuncSymbolImport redirect{};
	truncate_cpy(redirect.moduleName, moduleName);
	redirect.nid = nid;
	redirect.stubAddr = newAddr;
	std::vector<FuncSymbolImport> &redirects = allModes ? g_hijackRedirects : g_syscallRedirects;
	redirects.erase(std::remove_if(redirects.begin(), redirects.end(), [&](const FuncSymbolImport &r) {
		return r.nid == nid && !strncmp(r.moduleName, redirect.moduleName, KERNELOBJECT_MAX_NAME_LENGTH);
	}), redirects.end());
	redirects.push_back(redirect);

	int count = 0;
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module) {
			continue;
		}
		for (const FuncSymbolImport &import : module->importedFuncs) {
			if (import.nid == nid && !strncmp(import.moduleName, redirect.moduleName, KERNELOBJECT_MAX_NAME_LENGTH) &&
				(allModes || IsUserModeStub(import.stubAddr)) && g_hookedImportStubs.find(import.stubAddr) == g_hookedImportStubs.end()) {
				if (allModes && IsUserModeStub(import.stubAddr) && FindRedirect(g_syscallRedirects, moduleName, nid)) {
					continue;
				}
				INFO_LOG(Log::sceModule, "%s's import of %s/%08x goes to %08x", module->GetName(), moduleName, nid, newAddr);
				WriteFuncStub(import.stubAddr, newAddr);
				currentMIPS->InvalidateICacheRangeDeferred(import.stubAddr, 8);
				count++;
			}
		}
	}
	return count;
}

// ARK's vshctrl doesn't only hook sceIoOpen's imports: it follows its own import stub into
// IoFileMgr, takes the function's first jal as the open proper, and points it at a hook of its own
// (which notes paths opened with flag 0x40000000, then calls on). An HLE function has no code to
// follow, so it gets a body in kernel memory with the same shape, which every import of it goes
// through as all callers go through the real one:
//   addiu sp, sp, -16 / sw ra, 0(sp) / jal <syscall stub> / nop / lw ra, 0(sp) / jr ra / addiu sp, sp, 16
// The jal leaves every argument register alone, as the hook does.
static void InstallHLEFunctionBody(const char *userLibrary, const char *kernelLibrary, u32 nid) {
	const u32 inner = HLEFunctionStub(userLibrary, nid);
	u32 size = 7 * 4;
	const u32 body = inner ? kernelMemory.Alloc(size, false, "CFW HLE body") : (u32)-1;
	if (body == (u32)-1) {
		WARN_LOG(Log::sceModule, "Couldn't make a body for %s/%08x", userLibrary, nid);
		return;
	}
	Memory::WriteUnchecked_U32(MIPS_MAKE_ADDIU(MIPS_REG_SP, MIPS_REG_SP, -16), body + 0x00);
	Memory::WriteUnchecked_U32(MIPS_MAKE_SW(MIPS_REG_RA, MIPS_REG_SP, 0), body + 0x04);
	Memory::WriteUnchecked_U32(MIPS_MAKE_JAL(inner), body + 0x08);
	Memory::WriteUnchecked_U32(MIPS_MAKE_NOP(), body + 0x0C);
	Memory::WriteUnchecked_U32(MIPS_MAKE_LW(MIPS_REG_RA, MIPS_REG_SP, 0), body + 0x10);
	Memory::WriteUnchecked_U32(MIPS_MAKE_JR_RA(), body + 0x14);
	Memory::WriteUnchecked_U32(MIPS_MAKE_ADDIU(MIPS_REG_SP, MIPS_REG_SP, 16), body + 0x18);
	currentMIPS->InvalidateICacheRangeDeferred(body, size);
	NotifyMemInfo(MemBlockFlags::WRITE, body, size, "CFW HLE body");
	const int count = RedirectImports(userLibrary, nid, body, true) + RedirectImports(kernelLibrary, nid, body, true);
	INFO_LOG(Log::sceModule, "%s/%08x has a body at %08x (%d imports so far)", userLibrary, nid, body, count);
}

// Imports that firmware code makes from inside an export we HLE. Callers of the export get our
// implementation and never run that code, so hooking the import means hooking the export.
static const struct {
	const char *module;
	const char *library;
	u32 nid;
	const char *exportLibrary;
	u32 exportNid;
} g_importsInsideHLEExports[] = {
	// vshCtrlReadBufferPositive, the XMB's way to read the pad. ARK-4 hooks it for its VSH menu.
	{ "sceVshBridge_Driver", "sceCtrl_driver", 0xBE30CED0, "sceVshBridge", 0xC6395C03 },
};

bool __KernelHijackHLEFunction(u32 stubAddr, u32 newAddr) {
	for (const FuncSymbolImport &stub : g_hleFunctionStubs) {
		if ((stub.stubAddr & 0x3FFFFFFF) == (stubAddr & 0x3FFFFFFF)) {
			const int count = RedirectImports(stub.moduleName, stub.nid, newAddr, true);
			INFO_LOG(Log::sceModule, "%s/%08x is HLE, so its imports go to %08x (%d so far)", stub.moduleName, stub.nid, newAddr, count);
			return true;
		}
	}
	return false;
}

static PSPModule *FindModuleByNativePtr(u32 modPtr) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (module && module->modulePtr.ptr != 0 && (module->modulePtr.ptr & 0x3FFFFFFF) == (modPtr & 0x3FFFFFFF)) {
			return module;
		}
	}
	return nullptr;
}

// Points one of a module's imports somewhere else: func, or for func <= 0xFFFF a stub returning
// that value (ARK-4 systemctrl's hooknids.c). The real one uses a syscall where a user module's
// import goes to kernel code, which only matters for privileges - a jump does the same here.
int sctrlHookImportByNID(u32 modPtr, const char *library, u32 nid, u32 func) {
	PSPModule *module = modPtr ? FindModuleByNativePtr(modPtr) : nullptr;
	if (!module || !library) {
		return hleLogError(Log::sceModule, -1, "bad module or library");
	}
	for (const auto &inside : g_importsInsideHLEExports) {
		if (func > 0xFFFF && inside.nid == nid && !strcmp(inside.library, library) && !strcmp(inside.module, module->GetName())) {
			const int count = RedirectImports(inside.exportLibrary, inside.exportNid, func, false);
			INFO_LOG(Log::sceModule, "sctrlHookImportByNID: %s/%08x is inside HLE, so %s/%08x goes to %08x (%d imports so far)", library, nid, inside.exportLibrary, inside.exportNid, func, count);
		}
	}
	for (const FuncSymbolImport &import : module->importedFuncs) {
		if (import.nid != nid || strncmp(import.moduleName, library, KERNELOBJECT_MAX_NAME_LENGTH) != 0) {
			continue;
		}
		if (!Memory::IsValid4AlignedRange(import.stubAddr, 8) || (func > 0xFFFF && !Memory::IsValid4AlignedAddress(func))) {
			return hleLogError(Log::sceModule, -1, "bad stub or target");
		}
		if (func <= 0xFFFF) {
			Memory::WriteUnchecked_U32(MIPS_MAKE_JR_RA(), import.stubAddr);
			Memory::WriteUnchecked_U32(MIPS_MAKE_ADDIU(MIPS_REG_V0, MIPS_REG_ZERO, func), import.stubAddr + 4);  // li v0, func (as ARK does)
		} else {
			WriteFuncStub(import.stubAddr, func);
		}
		g_hookedImportStubs[import.stubAddr] = Memory::ReadUnchecked_U32(import.stubAddr);
		currentMIPS->InvalidateICacheRangeDeferred(import.stubAddr, 8);
		return hleLogInfo(Log::sceModule, 0, "%s now goes to %08x", module->GetName(), func);
	}
	// ARK would try its table of NIDs that changed between firmware versions here.
	return hleLogWarning(Log::sceModule, -2, "%s doesn't import it", module->GetName());
}

// Redirects every user-mode call of the function at addr - a module's export, or one of our
// stubs from sctrlHENFindFunction - to newAddr, now and for modules loaded later.
void sctrlHENPatchSyscall(u32 addr, u32 newAddr) {
	FuncSymbolImport redirect{};
	bool found = false;
	for (const FuncSymbolImport &stub : g_hleFunctionStubs) {
		if ((stub.stubAddr & 0x3FFFFFFF) == (addr & 0x3FFFFFFF)) {
			redirect = stub;
			found = true;
			break;
		}
	}
	u32 error;
	for (auto it = loadedModules.begin(); !found && addr != 0 && it != loadedModules.end(); ++it) {
		PSPModule *module = kernelObjects.Get<PSPModule>(*it, error);
		if (!module) {
			continue;
		}
		for (const FuncSymbolExport &func : module->exportedFuncs) {
			if ((func.symAddr & 0x3FFFFFFF) == (addr & 0x3FFFFFFF)) {
				truncate_cpy(redirect.moduleName, func.moduleName);
				redirect.nid = func.nid;
				found = true;
				break;
			}
		}
	}
	if (!found || !Memory::IsValid4AlignedAddress(newAddr)) {
		WARN_LOG(Log::sceModule, "sctrlHENPatchSyscall(%08x, %08x): no function there", addr, newAddr);
		hleNoLogVoid();
		return;
	}
	const int count = RedirectImports(redirect.moduleName, redirect.nid, newAddr, false);
	INFO_LOG(Log::sceModule, "sctrlHENPatchSyscall: %s/%08x now goes to %08x (%d imports so far)", redirect.moduleName, redirect.nid, newAddr, count);
	hleNoLogVoid();
}

int __KernelStartModule(SceUID moduleId, u32 argsize, u32 argAddr, u32 returnValueAddr, SceKernelSMOption *smoption, bool *needsWait) {
	if (needsWait) {
		*needsWait = false;
	}

	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
	if (!module) {
		return error;
	}

	u32 entryAddr = module->nm.entry_addr;
	if (module->nm.module_start_func != 0 && module->nm.module_start_func != (u32)-1) {
		entryAddr = module->nm.module_start_func;
	}

	if (Memory::IsValidAddress(entryAddr)) {
		ModuleThreadParams params;
		int result = ResolveModuleThreadParams(module, module->nm.module_start_thread_priority, module->nm.module_start_thread_stacksize, module->nm.module_start_thread_attr, smoption, params);
		if (result < 0) {
			return result;
		}

		SceUID threadID = __KernelCreateThread(module->nm.name, moduleId, entryAddr, params.priority, params.stacksize, params.attr, 0, (module->nm.attribute & 0x1000) != 0, nullptr, params.stackAllocator);
		if (threadID < 0) {
			return threadID;
		}
		__KernelStartThreadValidate(threadID, argsize, argAddr);
		__KernelSetThreadRA(threadID, NID_MODULERETURN);

		InstallStartModuleHandlerCall(module, threadID);

		if (needsWait) {
			*needsWait = true;
		}
	} else if (entryAddr == 0 || entryAddr == (u32)-1) {
		INFO_LOG(Log::sceModule, "__KernelStartModule(%d,asize=%08x,aptr=%08x,retptr=%08x): no entry address", moduleId, argsize, argAddr, returnValueAddr);
		module->nm.status = MODULE_STATUS_STARTED;
		// The status is still set to 0 (modules/nostart). R-Type Tactics gives up on its fonts otherwise.
		if (returnValueAddr) {
			Memory::WriteOrException_U32(0, returnValueAddr);
		}
	} else {
		ERROR_LOG(Log::sceModule, "__KernelStartModule(%d,asize=%08x,aptr=%08x,retptr=%08x): invalid entry address", moduleId, argsize, argAddr, returnValueAddr);
		return -1;
	}
	return moduleId;
}

u32 sceKernelStartModule(u32 moduleId, u32 argsize, u32 argAddr, u32 returnValueAddr, u32 optionAddr) {
	auto smoption = PSPPointer<SceKernelSMOption>::Create(optionAddr);
	if (smoption.IsValid()) {
		int result = ValidateSMOption(smoption.PtrOrNull());
		if (result < 0) {
			return hleLogError(Log::sceModule, result, "bad option");
		}
	}

	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
	if (!module) {
		return hleLogWarning(Log::sceModule, error, "error %08x", error);
	} else if (module->isFake) {
		if (returnValueAddr)
			Memory::WriteOrException_U32(0, returnValueAddr);
		return hleLogInfo(Log::sceModule, moduleId, "Faked module");
	} else if (!IsModuleLoadedNotStarted(module)) {
		// Only a module that was never started can be, not a started or a stopped one (modules/startresult).
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ERROR, "module status %d", module->nm.status);
	} else {
		bool needsWait;
		int ret = __KernelStartModule(moduleId, argsize, argAddr, returnValueAddr, smoption.PtrOrNull(), &needsWait);
		if (needsWait) {
			__KernelWaitCurThread(WAITTYPE_MODULE, moduleId, 1, 0, false, "started module");

			const ModuleWaitingThread mwt = {__KernelGetCurThread(), returnValueAddr};
			module->nm.status = MODULE_STATUS_STARTING;
			module->waitingThreads.push_back(mwt);
		}
		return hleLogInfo(Log::sceModule, ret, "'%.*s'", (int)sizeof(module->nm.name), module->nm.name);
	}
}

static u32 sceKernelStopModule(u32 moduleId, u32 argSize, u32 argAddr, u32 returnValueAddr, u32 optionAddr)
{
	auto smoption = PSPPointer<SceKernelSMOption>::Create(optionAddr);
	if (smoption.IsValid()) {
		int result = ValidateSMOption(smoption.PtrOrNull());
		if (result < 0) {
			return hleLogError(Log::sceModule, result, "bad option");
		}
	}

	// TODO: In a lot of cases (even for errors), this should resched.  Needs testing.

	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
	if (!module)
	{
		return hleLogError(Log::sceModule, error, "invalid module id");
	}

	if (module->isFake) {
		if (returnValueAddr)
			Memory::WriteOrException_U32(0, returnValueAddr);
		return hleLogInfo(Log::sceModule, 0, "faking");
	}
	if (module->nm.status != MODULE_STATUS_STARTED) {
		return hleLogError(Log::sceModule, ModuleStopStateError(module), "module status %d", module->nm.status);
	}

	u32 stopFunc = module->nm.module_stop_func;
	if (Memory::IsValid4AlignedAddress(stopFunc)) {
		ModuleThreadParams params;
		int result = ResolveModuleThreadParams(module, module->nm.module_stop_thread_priority, module->nm.module_stop_thread_stacksize, module->nm.module_stop_thread_attr, smoption.PtrOrNull(), params);
		if (result < 0) {
			return hleLogError(Log::sceModule, result, "bad stack partition");
		}
		SceUID threadID = __KernelCreateThread(module->nm.name, moduleId, stopFunc, params.priority, params.stacksize, params.attr, 0, (module->nm.attribute & 0x1000) != 0, nullptr, params.stackAllocator);
		if (threadID < 0) {
			return hleLogError(Log::sceModule, threadID, "couldn't create stop thread");
		}
		__KernelStartThreadValidate(threadID, argSize, argAddr);
		__KernelSetThreadRA(threadID, NID_MODULERETURN);
		__KernelWaitCurThread(WAITTYPE_MODULE, moduleId, 1, 0, false, "stopped module");

		const ModuleWaitingThread mwt = {__KernelGetCurThread(), returnValueAddr};
		module->nm.status = MODULE_STATUS_STOPPING;
		module->waitingThreads.push_back(mwt);
	} else if (stopFunc == 0) {
		module->nm.status = MODULE_STATUS_STOPPED;
		return hleLogInfo(Log::sceModule, 0, "no stop func, skipping");
	} else {
		module->nm.status = MODULE_STATUS_STOPPED;
		return hleLogError(Log::sceModule, 0, "sceKernelStopModule(%08x, %08x, %08x, %08x, %08x): bad stop func address", moduleId, argSize, argAddr, returnValueAddr, optionAddr);
	}
	return hleLogDebug(Log::sceModule, 0);
}

static u32 sceKernelUnloadModule(u32 moduleId) {
	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
	if (!module)
		return hleDelayResult(hleLogError(Log::sceModule, error), "module unloaded", 150);
	// A started module (or one starting or stopping) has to be stopped first (modules/startresult).
	if (!module->isFake && !IsModuleLoadedNotStarted(module) && module->nm.status != MODULE_STATUS_STOPPED) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_NOT_REMOVABLE, "module status %d", module->nm.status);
	}

	module->Cleanup();
	kernelObjects.Destroy<PSPModule>(moduleId);
	// About 400us of work that better threads can preempt, and worse ones don't get in on
	// (tests/threads/scheduling/syscallkinds).
	return __KernelBusyDelayResult(hleLogDebug(Log::sceModule, moduleId), (int)usToCycles(400), "module unloaded");
}

// The module an address belongs to. The range starts at the text and is as long as the text, data
// and bss sizes together, which leaves out any alignment gap before the data, so the end of the
// data or bss may not count (modules/selfunload).
static PSPModule *FindModuleByAddress(u32 addr) {
	PSPModule *found = nullptr;
	kernelObjects.Iterate<PSPModule>([&](int id, PSPModule *module) -> bool {
		const NativeModule &nm = module->nm;
		const u32 size = nm.text_size + nm.data_size + nm.bss_size;
		if (nm.text_addr != 0 && addr >= nm.text_addr && addr - nm.text_addr < size) {
			found = module;
			return false;
		}
		return true;
	});
	return found;
}

// "The caller's module" is the one the return address is in, not the thread's (modules/selfunload).
static SceUID GetCallerModuleId() {
	PSPModule *module = FindModuleByAddress(currentMIPS->r[MIPS_REG_RA]);
	if (module) {
		return module->GetUID();
	}
	// Can't happen on hardware, where all code is in some module.
	WARN_LOG(Log::sceModule, "Caller at %08x isn't in a module, using the thread's", currentMIPS->r[MIPS_REG_RA]);
	return __KernelGetCurThreadModuleId();
}

// A user caller can't pass kernel addresses.
static bool IsUserKernelAddress(u32 addr) {
	return (addr & 0x80000000) != 0 && !__KernelCurThreadIsKernelMode();
}

static bool IsUserKernelRange(u32 addr, u32 size) {
	return ((addr | size | (addr + size)) & 0x80000000) != 0 && !__KernelCurThreadIsKernelMode();
}

static u32 __KernelStopUnloadSelfModule(u32 exitCode, u32 argSize, u32 argp, u32 statusAddr, u32 optionAddr) {
	if (__IsInInterrupt()) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "in interrupt");
	}
	if ((argp != 0 && IsUserKernelRange(argp, argSize)) || (statusAddr != 0 && IsUserKernelRange(statusAddr, 4)) || (optionAddr != 0 && IsUserKernelRange(optionAddr, sizeof(SceKernelSMOption)))) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad pointer");
	}
	auto smoption = PSPPointer<SceKernelSMOption>::Create(optionAddr);
	if (smoption.IsValid()) {
		int result = ValidateSMOption(smoption.PtrOrNull());
		if (result < 0) {
			return hleLogError(Log::sceModule, result, "bad option");
		}
	}

	SceUID moduleID = GetCallerModuleId();
	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(moduleID, error);
	if (!module || (module->nm.attribute & 1) != 0) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_CAN_NOT_STOP, "no module, or it can't be stopped");
	}
	if (module->nm.status != MODULE_STATUS_STARTED) {
		return hleLogError(Log::sceModule, ModuleStopStateError(module), "module status %d", module->nm.status);
	}

	u32 stopFunc = module->nm.module_stop_func;
	if (Memory::IsValid4AlignedAddress(stopFunc)) {
		ModuleThreadParams params;
		int result = ResolveModuleThreadParams(module, module->nm.module_stop_thread_priority, module->nm.module_stop_thread_stacksize, module->nm.module_stop_thread_attr, smoption.PtrOrNull(), params);
		if (result < 0) {
			return hleLogError(Log::sceModule, result, "bad stack partition");
		}
		SceUID threadID = __KernelCreateThread(module->nm.name, moduleID, stopFunc, params.priority, params.stacksize, params.attr, 0, (module->nm.attribute & 0x1000) != 0, nullptr, params.stackAllocator);
		if (threadID < 0) {
			return hleLogError(Log::sceModule, threadID, "couldn't create stop thread");
		}
		__KernelStartThreadValidate(threadID, argSize, argp);
		__KernelSetThreadRA(threadID, NID_MODULERETURN);
		// The wait value keeps the exit code until module_stop returns.
		__KernelWaitCurThread(WAITTYPE_MODULE, moduleID, exitCode, 0, false, "unloadstopped module");

		const ModuleWaitingThread mwt = {__KernelGetCurThread(), statusAddr};
		module->nm.status = MODULE_STATUS_UNLOADING;
		module->waitingThreads.push_back(mwt);
		return hleLogDebug(Log::sceModule, 0);
	}

	// No module_stop: the module is unloaded and the thread exits right away.
	INFO_LOG(Log::sceModule, "No stop func, unloading module %d", moduleID);
	module->Cleanup();
	kernelObjects.Destroy<PSPModule>(moduleID);
	hleCall(ThreadManForKernel, int, sceKernelExitDeleteThread, exitCode);
	return hleNoLog(0);
}

// Used in Tom Clancy's Splinter Cell Essentials, Ghost in the Shell Stand Alone Complex.
static u32 sceKernelSelfStopUnloadModule(u32 exitCode, u32 argSize, u32 argp) {
	return __KernelStopUnloadSelfModule(exitCode, argSize, argp, 0, 0);
}

// No exit code here: the thread exits with 0.
static u32 sceKernelStopUnloadSelfModule(u32 argSize, u32 argp, u32 statusAddr, u32 optionAddr) {
	return __KernelStopUnloadSelfModule(0, argSize, argp, statusAddr, optionAddr);
}

static u32 sceKernelStopUnloadSelfModuleWithStatus(u32 exitCode, u32 argSize, u32 argp, u32 statusAddr, u32 optionAddr) {
	return __KernelStopUnloadSelfModule(exitCode, argSize, argp, statusAddr, optionAddr);
}

void __KernelReturnFromModuleFunc(MIPSState *mips) {
	// Return from the thread as normal.
	hleSkipDeadbeef();
	__KernelReturnFromThread(mips);

	SceUID leftModuleID = __KernelGetCurThreadModuleId();
	SceUID leftThreadID = __KernelGetCurThread();
	int exitStatus = __KernelGetThreadExitStatus(leftThreadID);
	if (exitStatus < 0) {
		ERROR_LOG(Log::sceModule, "%s=GetThreadExitStatus(%d)", KernelErrorToString(exitStatus), leftThreadID);
	}
	// What else should happen with the exit status?

	// Reschedule immediately (to leave the thread) and delete it and its stack.
	__KernelReSchedule("returned from module");
	hleCall(ThreadManForKernel, int, sceKernelDeleteThread, leftThreadID);

	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(leftModuleID, error);
	if (!module) {
		ERROR_LOG_REPORT(Log::sceModule, "Returned from deleted module start/stop func");
		hleNoLogVoid();
		return;
	}

	// What the start or stop call returns (modules/startresult). A nonzero module_start result
	// gets rid of the module, and returns 0 for 1 (no resident) and the value itself otherwise.
	// A nonzero module_stop result leaves the module started; 1 means it refused to stop. When
	// stopping and unloading itself, other values refuse the unload instead (modules/selfunload).
	u32 waitResult = 0;
	bool deleteModule = false;
	bool unloadedSelf = false;
	if (module->nm.status == MODULE_STATUS_STARTING) {
		if (exitStatus == 0) {
			module->nm.status = MODULE_STATUS_STARTED;
			waitResult = leftModuleID;
		} else {
			module->nm.status = MODULE_STATUS_STOPPED;
			waitResult = exitStatus == 1 ? 0 : exitStatus;
			deleteModule = true;
		}
	} else if (module->nm.status == MODULE_STATUS_STOPPING) {
		if (exitStatus == 0) {
			module->nm.status = MODULE_STATUS_STOPPED;
		} else {
			module->nm.status = MODULE_STATUS_STARTED;
			waitResult = exitStatus == 1 ? SCE_KERNEL_ERROR_CAN_NOT_STOP : exitStatus;
		}
	} else if (module->nm.status == MODULE_STATUS_UNLOADING) {
		if (exitStatus == 0) {
			unloadedSelf = true;
		} else {
			module->nm.status = MODULE_STATUS_STARTED;
			waitResult = exitStatus == 1 ? SCE_KERNEL_ERROR_CAN_NOT_STOP : SCE_KERNEL_ERROR_NOT_REMOVABLE;
		}
	}
	for (auto it = module->waitingThreads.begin(), end = module->waitingThreads.end(); it < end; ++it) {
		// Still waiting?
		if (HLEKernel::VerifyWait(it->threadID, WAITTYPE_MODULE, leftModuleID))
		{
			if (it->statusPtr != 0)
				Memory::WriteOrException_U32(exitStatus, it->statusPtr);
			if (unloadedSelf) {
				// The thread that asked exits with its exit code, which was kept as the wait value.
				u32 waitError;
				int exitCode = (int)__KernelGetWaitValue(it->threadID, waitError);
				if (exitCode < 0) {
					exitCode = SCE_KERNEL_ERROR_ILLEGAL_ARGUMENT;
				}
				__KernelDeleteThread(it->threadID, exitCode, "stopped and unloaded own module");
			} else {
				__KernelResumeThreadFromWait(it->threadID, waitResult);
			}
		}
	}
	module->waitingThreads.clear();

	// Check if we need to wake up a plugin waiting thread
	if (module->pluginWaitingThread) {
		u32 error;
		PSPThread *plugin_waiting_thread = kernelObjects.Get<PSPThread>(module->pluginWaitingThread, error);
		if (plugin_waiting_thread && HLEKernel::VerifyWait(module->pluginWaitingThread, WAITTYPE_PLUGIN, plugin_waiting_thread->moduleId)) {
			PSPModule *plugin_waiting_module = kernelObjects.Get<PSPModule>(plugin_waiting_thread->moduleId, error);
			if (plugin_waiting_module) {
				for (auto it = plugin_waiting_module->startingPlugins.begin(), end = plugin_waiting_module->startingPlugins.end(); it < end; ++it) {
					if (*it == leftModuleID) {
						plugin_waiting_module->startingPlugins.erase(it);
						break;
					}
				}
				if (leftModuleID == g_vshModuleStarting) {
					StartNextVshKernelModule(plugin_waiting_module, module->pluginWaitingThread);
				}
				if (plugin_waiting_module->startingPlugins.empty()) {
					INFO_LOG(Log::sceModule, "Resuming LoadExec thread %d", module->pluginWaitingThread);
					__KernelResumeThreadFromWait(module->pluginWaitingThread, 0);
				} else {
					INFO_LOG(Log::sceModule, "LoadExec thread %d still waiting for %d plugin(s)", module->pluginWaitingThread, (int)plugin_waiting_module->startingPlugins.size());
				}
			}
		}
	}

	if (unloadedSelf || deleteModule) {
		module->Cleanup();
		kernelObjects.Destroy<PSPModule>(leftModuleID);
	}
	hleNoLogVoid();
}

// ModuleMgrForUser_D2FBC957. Looks up the gp value of whichever module contains an address, which
// is how a library that is handed function pointers from another module can call them: MIPS code
// needs the callee's gp in place. libmp4.prx uses it on the three callbacks it is given.
// Named after what it does; the official name isn't known.
static u32 sceKernelGetModuleGPByAddress(u32 addr, u32 gpPtr) {
	// Four bytes get written, so check for four - IsValidAddress would pass on the last three
	// bytes of a region. A user caller can't pass kernel addresses (modules/selfunload).
	if (IsUserKernelAddress(addr) || !Memory::IsValidRange(gpPtr, 4) || IsUserKernelRange(gpPtr, 4)) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad address or gp pointer");
	}

	PSPModule *module = FindModuleByAddress(addr);
	if (!module) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_UNKNOWN_MODULE, "no module at %08x", addr);
	}
	Memory::WriteUnchecked_U32(module->nm.gp_value, gpPtr);
	return hleLogDebug(Log::sceModule, 0, "gp=%08x", module->nm.gp_value);
}

static u32 sceKernelGetModuleIdByAddress(u32 moduleAddr) {
	if (IsUserKernelAddress(moduleAddr)) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "kernel address");
	}
	PSPModule *module = FindModuleByAddress(moduleAddr);
	if (!module) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_UNKNOWN_MODULE, "module not found at address");
	}
	return hleLogDebug(Log::sceModule, module->GetUID());
}

static u32 sceKernelGetModuleId() {
	return hleLogDebug(Log::sceModule, GetCallerModuleId());
}

u32 sceKernelFindModuleByUID(u32 uid)
{
	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(uid, error);
	if (!module || module->isFake) {
		return hleLogError(Log::sceModule, 0, "Module Not Found or Fake");
	}
	return hleLogInfo(Log::sceModule, module->modulePtr.ptr);
}

// The firmware's semawm.prx walks the first 0x200 bytes, the registered libraries' 128 hash buckets,
// for libraries a custom firmware adds (decrypted from semawm 6.61, run by PMP Mod and psp-me-bench).
// We don't keep LoadCore's structures, so every bucket is empty.
u32 sceKernelQueryLoadCoreCB() {
	if (!g_loadCoreCB) {
		u32 size = 0x400;
		const u32 addr = kernelMemory.Alloc(size, false, "LoadCoreCB");
		if (addr == (u32)-1)
			return hleLogError(Log::sceModule, 0, "out of kernel memory");
		Memory::Memset(addr, 0, size, "LoadCoreCB");
		g_loadCoreCB = addr;
	}
	return hleLogInfo(Log::sceModule, g_loadCoreCB);
}

u32 __KernelFindModuleByName(const char *name) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (module && !module->isFake && strcmp(name, module->nm.name) == 0) {
			return module->modulePtr.ptr;
		}
	}
	return 0;
}

u32 sceKernelFindModuleByName(const char *name)
{
	if (!name) {
		return hleLogError(Log::sceModule, 0, "null name");
	}
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module)
			continue;
		if (strcmp(name, module->nm.name) == 0) {
			if (!module->isFake) {
				// Debug: on the XMB, ARK's vshctrl asks for its VSH menu on every pad read.
				return hleLogDebug(Log::sceModule, module->modulePtr.ptr);
			} else {
				return hleDelayResult(hleLogWarning(Log::sceModule, 0, "Module Fake"), "Module Fake", 1000 * 1000);
			}
		}
	}
	if (g_runningVSH) {
		// ARK's vshctrl asks for its VSH menu on every pad read.
		return hleLogDebug(Log::sceModule, 0, "Module Not Found");
	}
	return hleLogWarning(Log::sceModule, 0, "Module Not Found");
}

// The id in question here is a file handle.
// On hardware, from a game's own fd on ms0: or host0: this fails with
// SCE_KERNEL_ERROR_PROHIBIT_LOADMODULE_DEVICE: the file has to pass a kernel-only ioctl (0x00208001),
// which a user fd doesn't (it returns ILLEGAL_PERM). sceKernelLoadModule opens the file itself, so it
// passes. Whether a disc0:/umd0: fd passes is untested, so we let every device through.
static u32 sceKernelLoadModuleByID(u32 id, u32 flags, u32 lmoptionPtr) {
	u32 error;
	u32 handle = __IoGetFileHandleFromId(id, error);
	if (handle == (u32)-1) {
		return hleLogError(Log::sceModule, error, "couldn't open file");
	}
	if (flags != 0) {
		WARN_LOG_REPORT(Log::Loader, "sceKernelLoadModuleByID: unsupported flags: %08x", flags);
	}
	const SceKernelLMOption *lmoption = 0;
	if (lmoptionPtr) {
		if (!Memory::IsValidRange(lmoptionPtr, sizeof(SceKernelLMOption))) {
			return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad option");
		}
		lmoption = (const SceKernelLMOption *)Memory::GetPointerUnchecked(lmoptionPtr);
		WARN_LOG(Log::Loader, "sceKernelLoadModuleByID: unsupported options size=%08x, flags=%08x, pos=%d, access=%d, data=%d, text=%d", lmoption->size, lmoption->flags, lmoption->position, lmoption->access, lmoption->mpiddata, lmoption->mpidtext);
	}
	u32 pos = (u32)pspFileSystem.SeekFile(handle, 0, FILEMOVE_CURRENT);
	size_t size = pspFileSystem.SeekFile(handle, 0, FILEMOVE_END);
	std::string error_string;
	pspFileSystem.SeekFile(handle, pos, FILEMOVE_BEGIN);
	PSPModule *module = nullptr;
	// The game may have seeked past the end.
	const size_t remaining = size > pos ? size - pos : 0;
	u8 *temp = new u8[remaining]();
	const size_t bytesRead = pspFileSystem.ReadFile(handle, temp, remaining);

	u32 magic;
	module = __KernelLoadELFFromPtr(temp, std::min(bytesRead, remaining), 0, lmoption ? lmoption->position == PSP_SMEM_High : false, &error_string, &magic, "", error);
	delete [] temp;

	if (!module) {
		// Some games try to load strange stuff as PARAM.SFO as modules and expect it to fail.
		// This checks for the SFO magic number.
		if (magic == 0x46535000) {
			return hleLogError(Log::Loader, error, "Game tried to load an SFO as a module. Go figure? Magic = %08x", magic);
		}

		if ((int)error >= 0)
		{
			// Module was blacklisted or couldn't be decrypted, which means it's a kernel module we don't want to run..
			// Let's just act as if it worked.
			NOTICE_LOG(Log::Loader, "Module %d is blacklisted or undecryptable - we lie about success", id);
			return 1;
		}
		else
		{
			NOTICE_LOG(Log::Loader, "Module %d failed to load: %08x", id, error);
			return hleLogError(Log::Loader, error);
		}
	}

	if (lmoption) {
		INFO_LOG(Log::sceModule,"%i=sceKernelLoadModuleByID(%d,flag=%08x,%08x,%08x,%08x,position = %08x)",
			module->GetUID(),id,flags,
			lmoption->size,lmoption->mpidtext,lmoption->mpiddata,lmoption->position);
	} else {
		INFO_LOG(Log::sceModule,"%i=sceKernelLoadModuleByID(%d,flag=%08x,(...))", module->GetUID(), id, flags);
	}

	return hleNoLog(module->GetUID());
}

// Loads a module installed by the DRM BB install utility (the psheet driver), like the patch
// Killzone: Liberation's Chapter 5 DLC installs as ms0:/PSP/GAME/<id>/KZL.PRX. That's a PGD around a
// type 3 PRX, both keyed to the PSP that installed it (KIRK commands 8 and 3) and to the game by the
// secure install ID passed here, so it only loads with that PSP's Fuse ID in the FuseID setting.
// Killzone's bootloader takes any negative result as "no patch" and loads its stock module from the
// disc. A module that isn't encrypted at all loads as is.
static u32 sceKernelLoadModuleDNAS(const char *name, u32 keyAddr, u32 flags, u32 optionAddr) {
	if (!name) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad filename");
	}
	if (!Memory::IsValidRange(keyAddr, 16)) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad key");
	}
	u8 key[16];
	Memory::Memcpy(key, keyAddr, 16);

	const SceKernelLMOption *lmoption = nullptr;
	if (optionAddr) {
		if (!Memory::IsValidRange(optionAddr, sizeof(SceKernelLMOption))) {
			return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad option");
		}
		lmoption = (const SceKernelLMOption *)Memory::GetPointerUnchecked(optionAddr);
	}

	std::vector<uint8_t> fileData;
	if (pspFileSystem.ReadEntireFile(name, fileData) < 0) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "file does not exist");
	}
	if (fileData.empty()) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_FILEERR, "module file size is 0");
	}
	const int fileSize = (int)fileData.size();
	const int loadUs = __IoOpenDelayUs(name) + __IoReadDelayUs(fileSize, pspFileSystem.FlagsFromFilename(name)) + 1000 + fileSize / 34;

	u32 fuseId[2];
	const bool haveFuseId = pspParseFuseId(g_Config.sFuseID, fuseId);
	if (!haveFuseId && !g_Config.sFuseID.empty()) {
		WARN_LOG(Log::Loader, "FuseID setting '%s' isn't 12 hex digits", g_Config.sFuseID.c_str());
	}

	u32 result;
	if (fileData.size() >= 0x90 && !memcmp(fileData.data(), "\0PGD", 4) && !pspUnwrapDNASPGD(fileData, key, haveFuseId ? fuseId : nullptr)) {
		result = SCE_ERROR_PGD_INVALID_HEADER;
	} else {
		bool tryLoadExec = false;
		result = KernelLoadModuleFromData(name, fileData, flags, lmoption, &tryLoadExec, key, haveFuseId ? fuseId : nullptr);
	}

	if ((s32)result < 0) {
		auto err = GetI18NCategory(I18NCat::ERRORS);
		if (haveFuseId) {
			g_OSD.Show(OSDType::MESSAGE_WARNING, err->T("DNASModuleWrongFuseID", "This game update doesn't decrypt with the Fuse ID that's set. Running without it."), "dnasmodule");
		} else {
			g_OSD.Show(OSDType::MESSAGE_WARNING, err->T("DNASModuleNeedsFuseID", "This game update was installed on a real PSP and needs that PSP's Fuse ID. Running without it."), "dnasmodule");
		}
		return hleDelayResult(hleLogError(Log::Loader, result, "can't decrypt %s%s", name, haveFuseId ? "" : " (no Fuse ID set)"), "module loaded", loadUs);
	}
	return hleDelayResult(hleLogInfo(Log::Loader, result), "module loaded", loadUs);
}

// Pretty sure this is a badly brute-forced function name...
SceUID sceKernelLoadModuleBufferUsbWlan(u32 size, u32 bufPtr, u32 flags, u32 lmoptionPtr)
{
	if (flags != 0) {
		WARN_LOG_REPORT(Log::Loader, "sceKernelLoadModuleBufferUsbWlan: unsupported flags: %08x", flags);
	}
	const SceKernelLMOption *lmoption = 0;
	if (lmoptionPtr) {
		if (!Memory::IsValidRange(lmoptionPtr, sizeof(SceKernelLMOption))) {
			return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad option");
		}
		lmoption = (const SceKernelLMOption *)Memory::GetPointerUnchecked(lmoptionPtr);
		WARN_LOG(Log::Loader, "sceKernelLoadModuleBufferUsbWlan: unsupported options size=%08x, flags=%08x, pos=%d, access=%d, data=%d, text=%d", lmoption->size, lmoption->flags, lmoption->position, lmoption->access, lmoption->mpiddata, lmoption->mpidtext);
	}
	std::string error_string;
	PSPModule *module = nullptr;
	u32 magic;
	u32 error;

	// For dumping only.
	char fakeDebugFilename[512];
	snprintf(fakeDebugFilename, sizeof(fakeDebugFilename), "moduleByPtr_%08x_%d", bufPtr, (int)size);

	if (!Memory::IsValidRange(bufPtr, size)) {
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "Bad module buffer %08x (%d bytes)", bufPtr, size);
	}
	module = __KernelLoadELFFromPtr(Memory::GetPointerOrException(bufPtr), size, 0, lmoption ? lmoption->position == PSP_SMEM_High : false, &error_string, &magic, fakeDebugFilename, error);

	if (!module) {
		// Some games try to load strange stuff as PARAM.SFO as modules and expect it to fail.
		// This checks for the SFO magic number.
		if (magic == 0x46535000) {
			return hleLogError(Log::Loader, error, "Game tried to load an SFO as a module. Go figure? Magic = %08x", magic);
		}

		if ((int)error >= 0) {
			// Module was blacklisted or couldn't be decrypted, which means it's a kernel module we don't want to run..
			// Let's just act as if it worked.
			NOTICE_LOG(Log::Loader, "Module is blacklisted or undecryptable - we lie about success");
			return 1;
		}
		else
		{
			NOTICE_LOG(Log::Loader, "Module failed to load: %08x", error);
			return error;
		}
	}

	if (lmoption) {
		INFO_LOG(Log::sceModule,"%i=sceKernelLoadModuleBufferUsbWlan(%x,%08x,flag=%08x,%08x,%08x,%08x,position = %08x)",
			module->GetUID(),size,bufPtr,flags,
			lmoption->size,lmoption->mpidtext,lmoption->mpiddata,lmoption->position);
	} else {
		INFO_LOG(Log::sceModule,"%i=sceKernelLoadModuleBufferUsbWlan(%x,%08x,flag=%08x,(...))", module->GetUID(), size,bufPtr, flags);
	}

	return hleNoLog(module->GetUID());
}

static u32 sceKernelQueryModuleInfo(u32 uid, u32 infoAddr)
{
	DEBUG_LOG(Log::sceModule, "sceKernelQueryModuleInfo(%i, %08x)", uid, infoAddr);
	// The pointer is checked before the id, and once an SDK version past 2.07 is set, only the
	// two struct sizes are accepted (modules/queryinfo).
	if (!Memory::IsValidRange(infoAddr, 0x40)) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad infoAddr");
	}
	auto info = PSPPointer<ModuleInfo>::Create(infoAddr);
	if ((u32)(sceKernelGetCompiledSdkVersion() & 0xFFFF0000) > 0x0207FFFF && info->size != 0x40 && info->size != 0x60) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_SIZE, "bad size %d", (int)info->size);
	}

	u32 error;
	PSPModule *module = kernelObjects.Get<PSPModule>(uid, error);
	if (!module) {
		return hleLogError(Log::sceModule, error);
	}

	memcpy(info->segmentaddr, module->nm.segmentaddr, sizeof(info->segmentaddr));
	memcpy(info->segmentsize, module->nm.segmentsize, sizeof(info->segmentsize));
	info->nsegment = module->nm.nsegment;
	info->entry_addr = module->nm.entry_addr;
	info->gp_value = module->nm.gp_value;
	info->text_addr = module->nm.text_addr;
	info->text_size = module->nm.text_size;
	info->data_size = module->nm.data_size;
	info->bss_size = module->nm.bss_size;

	// Even if it's bigger, if it's not exactly 96, skip this extra data.
	// Even if it's 0, the above are all written though.
	if (info->size == 96) {
		info->attribute = module->nm.attribute;
		info->version[0] = module->nm.version[0];
		info->version[1] = module->nm.version[1];
		memcpy(info->name, module->nm.name, 28);
	}

	return hleNoLog(0);
}

static u32 sceKernelGetModuleIdList(u32 resultBuffer, u32 resultBufferSize, u32 idCountAddr)
{
	// pspautotests modules/idlist: the size is in bytes, a partial entry at the end still gets
	// written, and the count covers every module whether it fit or not. Both pointers are required.
	if (resultBuffer == 0 || (int)resultBufferSize < 0 || IsUserKernelRange(resultBuffer, resultBufferSize)) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad buffer");
	}
	if (!Memory::IsValidRange(idCountAddr, 4) || IsUserKernelRange(idCountAddr, 4)) {
		return hleLogError(Log::sceModule, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "bad count pointer");
	}

	int idCount = 0;
	u32 resultBufferOffset = 0;

	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module) {
			continue;
		}
		if (!module->isFake || liedAboutThisModule(module)) {
			if (resultBufferOffset < resultBufferSize) {
				Memory::WriteOrException_U32(module->GetUID(), resultBuffer + resultBufferOffset);
				resultBufferOffset += 4;
			}
			idCount++;
		}  // Actually, should we return fake modules too? They wouldn't be fake on the real hardware. Not like any games use this function though.
	}

	Memory::WriteOrException_U32(idCount, idCountAddr);
	return hleLogDebug(Log::sceModule, 0);
}

bool DescribeModuleAddress(u32 address, char *buffer, size_t bufferSize) {
	u32 error;
	for (SceUID moduleId : loadedModules) {
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (!module)
			continue;

		const NativeModule &nm = module->nm;
		u32 dataAddr = module->GetDataAddr();
		u32 bssAddr = module->GetBSSAddr();
		if (nm.text_size != 0 && address >= nm.text_addr && address < nm.text_addr + nm.text_size) {
			snprintf(buffer, bufferSize, "%s.text+%x", nm.name, address - nm.text_addr);
			return true;
		}
		if (nm.data_size != 0 && address >= dataAddr && address < dataAddr + nm.data_size) {
			snprintf(buffer, bufferSize, "%s.data+%x", nm.name, address - dataAddr);
			return true;
		}
		if (nm.bss_size != 0 && address >= bssAddr && address < bssAddr + nm.bss_size) {
			snprintf(buffer, bufferSize, "%s.bss+%x", nm.name, address - bssAddr);
			return true;
		}
		for (int i = 0; i < (int)nm.nsegment && i < 4; i++) {
			if (nm.segmentsize[i] != 0 && address >= nm.segmentaddr[i] && address < nm.segmentaddr[i] + nm.segmentsize[i]) {
				snprintf(buffer, bufferSize, "%s.seg%d+%x", nm.name, i, address - nm.segmentaddr[i]);
				return true;
			}
		}
	}
	return false;
}

//fix for tiger x dragon
static u32 sceKernelLoadModuleForLoadExecVSHDisc(MIPSState *mips, const char *name, u32 flags, u32 optionAddr) {
	return sceKernelLoadModule(mips, name, flags, optionAddr);
}

// How the VSH loads its own plugins - the XMB's UI lives in flash0:/vsh/module/*_plugin.prx and
// vshmain pulls them in through this, not through the user-mode sceKernelLoadModule. Without it
// the import went unresolved, so vshmain got no module id back and the sceKernelStartModule(0)
// that followed failed with UNKNOWN_MODULE - which is why the XMB rendered its containers but
// never had anything to draw inside them.
//
// The apitype the name refers to only affects what the loaded module may itself do; loading is
// otherwise the ordinary path, same as sceKernelLoadModuleForLoadExecVSHDisc above.
static u32 sceKernelLoadModuleVSH(MIPSState *mips, const char *name, u32 flags, u32 optionAddr) {
	return sceKernelLoadModule(mips, name, flags, optionAddr);
}

// Looks up an already-loaded module by the name in its module info, returning its uid.
static u32 sceKernelSearchModuleByName(const char *name) {
	if (!name)
		return hleLogError(Log::Loader, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "null name");
	for (SceUID moduleId : loadedModules) {
		u32 error;
		PSPModule *module = kernelObjects.Get<PSPModule>(moduleId, error);
		if (module && !strncmp(module->nm.name, name, ARRAY_SIZE(module->nm.name)))
			return hleLogInfo(Log::Loader, module->GetUID());
	}
	return hleLogWarning(Log::Loader, SCE_KERNEL_ERROR_UNKNOWN_MODULE, "module '%s' not found", name);
}

const HLEFunction ModuleMgrForUser[] = {
	{0X977DE386, &WrapU_CUU<sceKernelLoadModule>,                       "sceKernelLoadModule",                     'x', "sxx"    },
	{0XB7F46618, &WrapU_UUU<sceKernelLoadModuleByID>,                   "sceKernelLoadModuleByID",                 'x', "xxx"    },
	{0X50F0C1EC, &WrapU_UUUUU<sceKernelStartModule>,                    "sceKernelStartModule",                    'v', "xxxxx", HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED },
	{0XD675EBB8, &WrapU_UUU<sceKernelSelfStopUnloadModule>,             "sceKernelSelfStopUnloadModule",           'x', "xxx"    },
	{0XD1FF982A, &WrapU_UUUUU<sceKernelStopModule>,                     "sceKernelStopModule",                     'x', "xxxxx", HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED },
	{0X2E0911AA, &WrapU_U<sceKernelUnloadModule>,                       "sceKernelUnloadModule",                   'x', "x"      },
	{0X710F61B5, nullptr,                                               "sceKernelLoadModuleMs",                   '?', ""       },
	{0XF9275D98, &WrapI_UUUU<sceKernelLoadModuleBufferUsbWlan>,         "sceKernelLoadModuleBufferUsbWlan",        'i', "xxxx"   }, /// ??
	{0XCC1D3699, &WrapU_UUUU<sceKernelStopUnloadSelfModule>,            "sceKernelStopUnloadSelfModule",           'x', "xxxx"   },
	{0X748CBED9, &WrapU_UU<sceKernelQueryModuleInfo>,                   "sceKernelQueryModuleInfo",                'x', "xx"     },
	{0XD8B73127, &WrapU_U<sceKernelGetModuleIdByAddress>,               "sceKernelGetModuleIdByAddress",           'x', "x"      },
	{0XF0A26395, &WrapU_V<sceKernelGetModuleId>,                        "sceKernelGetModuleId",                    'x', ""       },
	{0X8F2DF740, &WrapU_UUUUU<sceKernelStopUnloadSelfModuleWithStatus>, "sceKernelStopUnloadSelfModuleWithStatus", 'x', "xxxxx"  },
	{0XFEF27DC1, &WrapU_CUUU<sceKernelLoadModuleDNAS>,                  "sceKernelLoadModuleDNAS",                 'x', "sxxx"   },
	{0X644395E2, &WrapU_UUU<sceKernelGetModuleIdList>,                  "sceKernelGetModuleIdList",                'x', "xxx"    },
	{0XF2D8D1B4, &WrapU_CUU<sceKernelLoadModuleNpDrm>,                  "sceKernelLoadModuleNpDrm",                'x', "sxx"    },
	{0XE4C4211C, nullptr,                                               "sceKernelLoadModuleWithBlockOffset",      '?', ""       },
	{0XFBE27467, nullptr,                                               "sceKernelLoadModuleByIDWithBlockOffset",  '?', ""       },
	{0XD2FBC957, &WrapU_UU<sceKernelGetModuleGPByAddress>,              "sceKernelGetModuleGPByAddress",          'x', "xx"     },
};

const HLEFunction ModuleMgrForKernel[] = {
	{0x50F0C1EC, &WrapU_UUUUU<sceKernelStartModule>,                    "sceKernelStartModule",                    'v', "xxxxx", HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED | HLE_KERNEL_SYSCALL },
	{0x977DE386, &WrapU_CUU<sceKernelLoadModule>,                       "sceKernelLoadModule",                     'x', "sxx",   HLE_KERNEL_SYSCALL },
	{0xA1A78C58, &WrapU_CUU<sceKernelLoadModuleForLoadExecVSHDisc>,     "sceKernelLoadModuleForLoadExecVSHDisc",   'x', "sxx",   HLE_KERNEL_SYSCALL }, //fix for tiger x dragon
	{0xCC1D3699, &WrapU_UUUU<sceKernelStopUnloadSelfModule>,            "sceKernelStopUnloadSelfModule",           'x', "xxxx",  HLE_KERNEL_SYSCALL }, // used in Dissidia final fantasy chinese patch
	{0xE5D6087B, &WrapU_UUUUU<sceKernelStopModule>,                     "sceKernelStopModule",                     'x', "xxxxx", HLE_KERNEL_SYSCALL | HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED }, // used in Dissidia final fantasy chinese patch
	{0x748CBED9, &WrapU_UU<sceKernelQueryModuleInfo>,                   "sceKernelQueryModuleInfo",                'x', "xx",    HLE_KERNEL_SYSCALL },
	{0x644395E2, &WrapU_UUU<sceKernelGetModuleIdList>,                  "sceKernelGetModuleIdList",                'x', "xxx",   HLE_KERNEL_SYSCALL },
	{0X2E0911AA, &WrapU_U<sceKernelUnloadModule>,                       "sceKernelUnloadModule",                   'x', "x" ,    HLE_KERNEL_SYSCALL },
	{0xD675EBB8, &WrapU_UUU<sceKernelSelfStopUnloadModule>,             "sceKernelSelfStopUnloadModule",           'x', "xxx",   HLE_KERNEL_SYSCALL },
	{0xD5DDAB1F, &WrapU_CUU<sceKernelLoadModuleVSH>,                    "sceKernelLoadModuleVSH",                  'x', "sxx",   HLE_KERNEL_SYSCALL },
	{0xD86DD11B, &WrapU_C<sceKernelSearchModuleByName>,                 "sceKernelSearchModuleByName",             'x', "s",     HLE_KERNEL_SYSCALL },
	// The 1.x NID for sceKernelLoadModuleVSH - same function.
	// This is how the VSH loads its own plugins.
	{0xA4370E7C, &WrapU_CUU<sceKernelLoadModuleVSH>,                    "sceKernelLoadModuleVSH",                  'x', "sxx",   HLE_KERNEL_SYSCALL },
	// And the 5.x NID for it.
	{0xCCDE84A8, &WrapU_CUU<sceKernelLoadModuleVSH>,                    "sceKernelLoadModuleVSH",                  'x', "sxx",   HLE_KERNEL_SYSCALL },
	// And the four remaining NIDs it has had.
	{0xFE586962, &WrapU_CUU<sceKernelLoadModuleVSH>,                    "sceKernelLoadModuleVSH",                  'x', "sxx",   HLE_KERNEL_SYSCALL },
	{0x329C89DB, &WrapU_CUU<sceKernelLoadModuleVSH>,                    "sceKernelLoadModuleVSH",                  'x', "sxx",   HLE_KERNEL_SYSCALL },
	{0x8909A807, &WrapU_CUU<sceKernelLoadModuleVSH>,                    "sceKernelLoadModuleVSH",                  'x', "sxx",   HLE_KERNEL_SYSCALL },
	{0xBDFEEC4F, &WrapU_CUU<sceKernelLoadModuleVSH>,                    "sceKernelLoadModuleVSH",                  'x', "sxx",   HLE_KERNEL_SYSCALL },
	// 6.60 NIDs.
	{0x939E4270, &WrapU_CUU<sceKernelLoadModule>,                       "sceKernelLoadModuleForKernel",            'x', "sxx",   HLE_KERNEL_SYSCALL },
	{0x3FF74DF1, &WrapU_UUUUU<sceKernelStartModule>,                    "sceKernelStartModule",                    'v', "xxxxx", HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED | HLE_KERNEL_SYSCALL },
	{0x387E3CA9, &WrapU_U<sceKernelUnloadModule>,                       "sceKernelUnloadModule",                   'x', "x" ,    HLE_KERNEL_SYSCALL },
	{0xE5D6087B, &WrapU_UUUUU<sceKernelStopModule>,                     "sceKernelStopModule",                     'x', "xxxxx", HLE_KERNEL_SYSCALL | HLE_NOT_IN_INTERRUPT | HLE_NOT_DISPATCH_SUSPENDED },
};

void Register_ModuleMgrForUser() {
	RegisterHLEModule("ModuleMgrForUser", ARRAY_SIZE(ModuleMgrForUser), ModuleMgrForUser);
}

void Register_ModuleMgrForKernel() {
	RegisterHLEModule("ModuleMgrForKernel", ARRAY_SIZE(ModuleMgrForKernel), ModuleMgrForKernel);
}

