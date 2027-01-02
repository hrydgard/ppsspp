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

#include <algorithm> // std::remove
#include <cstdlib>
#include <set>
#include <thread>
#include <memory>

#include "Common/Thread/ThreadUtil.h"
#include "Common/Profiler/Profiler.h"
#include "Common/TimeUtil.h"
#include "Common/Data/Encoding/Utf8.h"

#include "Common/File/FileUtil.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/Serialize/SerializeMap.h"
#include "Common/Serialize/SerializeSet.h"
#include "Common/StringUtils.h"
#include "Common/System/Request.h"
#include "Core/Core.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/Debugger/MemBlockInfo.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/MemMapHelpers.h"
#include "Core/System.h"
#include "Core/HDRemaster.h"
#include "Core/SaveState.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/HLEHelperThread.h"
#include "Core/HLE/FunctionWrappers.h"
#include "Core/HLE/sceKernel.h"
#include "Core/HLE/sceUmd.h"
#include "Core/HLE/sceChnnlsv.h"
#include "Core/HW/Display.h"
#include "Core/MIPS/MIPS.h"
#include "Core/HW/MemoryStick.h"
#include "Core/HW/AsyncIOManager.h"
#include "Core/CoreTiming.h"
#include "Core/Reporting.h"

#include "Core/FileSystems/FileSystem.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/FileSystems/ISOFileSystem.h"
#include "Core/FileSystems/DirectoryFileSystem.h"

#include "ext/libkirk/amctrl.h"

#include "Core/HLE/sceIo.h"
#include "Core/HLE/sceRtc.h"
#include "Core/HLE/sceKernelMemory.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceKernelInterrupt.h"
#include "Core/HLE/KernelWaitHelpers.h"

// For headless screenshots.
#include "Core/HLE/sceDisplay.h"
// For EMULATOR_DEVCTL__GET_SCALE
#include "System/Display.h"
// For EMULATOR_DEVCTL__GET_AXIS/VKEY
#include "Core/HLE/Plugins.h"
#include "Input/KeyCodes.h"

// TODO: Should actually report the real free space like we do in the savedata code.
static constexpr int FAKE_FREE_SPACE = (1024 + 512) * 1024 * 1024;

/*

TODO: async io is missing features!

flash0: - fat access - system file volume
flash1: - fat access - configuration file volume
flashfat#: this too

lflash: - block access - entire flash
fatms: memstick
isofs: fat access - umd
disc0: fat access - umd
ms0: - fat access - memcard
umd: - block access - umd
irda?: - (?=0..9) block access - infra-red port (doesnt support seeking, maybe send/recieve data from port tho)
mscm0: - block access - memstick cm??
umd00: block access - umd
umd01: block access - umd
*/

#define PSP_O_RDONLY        0x0001
#define PSP_O_WRONLY        0x0002
#define PSP_O_RDWR          0x0003
#define PSP_O_NBLOCK        0x0010
#define PSP_O_APPEND        0x0100
#define PSP_O_CREAT         0x0200
#define PSP_O_TRUNC         0x0400
#define PSP_O_EXCL          0x0800
#define PSP_O_NOWAIT        0x8000
#define PSP_O_NPDRM         0x40000000

// chstat
#define SCE_CST_MODE    0x0001
#define SCE_CST_ATTR    0x0002
#define SCE_CST_SIZE    0x0004
#define SCE_CST_CT      0x0008
#define SCE_CST_AT      0x0010
#define SCE_CST_MT      0x0020
#define SCE_CST_PRVT    0x0040

typedef s32 SceMode;
typedef s64 SceOff;
typedef u64 SceIores;

const int PSP_COUNT_FDS = 64;
// TODO: stdin/stdout/stderr are special values aliased to 0?
const int PSP_MIN_FD = 3;
const int PSP_STDOUT = 1;
const int PSP_STDERR = 2;
const int PSP_STDIN = 0;
static int asyncNotifyEvent = -1;
static int syncNotifyEvent = -1;
static SceUID fds[PSP_COUNT_FDS];

static std::vector<SceUID> memStickCallbacks;
static std::vector<SceUID> memStickFatCallbacks;
static MemStickState lastMemStickState;
static MemStickFatState lastMemStickFatState;

static AsyncIOManager ioManager;
static bool ioManagerThreadEnabled = false;
static std::thread ioManagerThread;

// TODO: Is it better to just put all on the thread?
// Let's try. (was 256)
const int IO_THREAD_MIN_DATA_SIZE = 0;

#define SCE_STM_FDIR 0x1000
#define SCE_STM_FREG 0x2000
#define SCE_STM_FLNK 0x4000

enum {
	TYPE_DIR  = 0x10,
	TYPE_FILE = 0x20
};

struct SceIoStat {
	SceMode_le st_mode;
	u32_le st_attr;
	SceOff_le st_size;
	ScePspDateTime st_c_time;
	ScePspDateTime st_a_time;
	ScePspDateTime st_m_time;
	u32_le st_private[6];
};

struct SceIoDirEnt {
	SceIoStat d_stat;
	char d_name[256];
	u32_le d_private;
};

enum class IoAsyncOp {
	NONE,
	OPEN,
	CLOSE,
	READ,
	WRITE,
	SEEK,
	IOCTL,
};

struct IoAsyncParams {
	IoAsyncOp op = IoAsyncOp::NONE;
	int priority = -1;
	union {
		struct {
			u32 filenameAddr;
			int flags;
			int mode;
			// -1 in states from before it was saved, then it comes from filenameAddr.
			int delayUs;
		} open;
		struct {
			u32 addr;
			u32 size;
		} std;
		struct {
			s64 pos;
			int whence;
		} seek;
		struct {
			u32 cmd;
			u32 inAddr;
			u32 inSize;
			u32 outAddr;
			u32 outSize;
		} ioctl;
	};
};

static IoAsyncParams asyncParams[PSP_COUNT_FDS];
static HLEHelperThread *asyncThreads[PSP_COUNT_FDS]{};
static int asyncDefaultPriority = -1;
// See sceIoDevctl("fatmsOem0:"). Not saved in states, since nothing reads it but the guest.
static u32 g_fatmsOemValue = 0;
// See sceIoDevctl("mscmhc0:", 0x0201580B / 0x0202580A). Not saved in states either.
static u32 g_mscmhcCounters[4]{};
// See sceIoDevctl("usbpspcm:"). Not saved in states: after a load, a register can fail as already
// registered, or an unregister as not registered.
static SceUID g_usbPspcmThread = -1;

class FileNode : public KernelObject {
public:
	FileNode() {}
	~FileNode() {
		if (handle != -1)
			pspFileSystem.CloseFile(handle);
		pgd_close(pgdInfo);
	}
	const char *GetName() override { return fullpath.c_str(); }
	const char *GetTypeName() override { return GetStaticTypeName(); }
	static const char *GetStaticTypeName() { return "OpenFile"; }
	void GetQuickInfo(char *buf, int bufSize) override {
		snprintf(buf, bufSize, "Seekpos: %08x", (u32)pspFileSystem.GetSeekPos(handle));
	}
	static u32 GetMissingErrorCode() { return SCE_KERNEL_ERROR_BADF; }
	static int GetStaticIDType() { return PPSSPP_KERNEL_TMID_File; }
	int GetIDType() const override { return PPSSPP_KERNEL_TMID_File; }

	bool asyncBusy() {
		return pendingAsyncResult || hasAsyncResult;
	}

	const PSPFileInfo &FileInfo() {
		if (!infoReady) {
			info = pspFileSystem.GetFileInfo(fullpath);
			if (!info.exists) {
				ERROR_LOG(Log::IO, "File %s no longer exists when reading info", fullpath.c_str());
			}
			infoReady = true;
		}
		return info;
	}

	void DoState(PointerWrap &p) override {
		auto s = p.Section("FileNode", 1, 4);
		if (!s)
			return;

		Do(p, fullpath);
		Do(p, handle);
		Do(p, callbackID);
		Do(p, callbackArg);
		Do(p, asyncResult);
		Do(p, hasAsyncResult);
		Do(p, pendingAsyncResult);
		Do(p, sectorBlockMode);
		Do(p, closePending);
		Do(p, info);
		Do(p, openMode);
		if (p.mode == p.MODE_READ) {
			infoReady = info.exists;
		}

		Do(p, npdrm);
		Do(p, pgd_offset);
		bool hasPGD = pgdInfo != NULL;
		Do(p, hasPGD);
		if (hasPGD) {
			if (p.mode == p.MODE_READ) {
				pgdInfo = (PGD_DESC*) malloc(sizeof(PGD_DESC));
			}
			if (pgdInfo)
				p.DoVoid(pgdInfo, sizeof(PGD_DESC));
			if (p.mode == p.MODE_READ && pgdInfo) {
				pgdInfo->block_buf = nullptr;
				if (pgd_valid_block_size(pgdInfo->block_size)) {
					pgdInfo->block_buf = (u8 *)malloc(pgdInfo->block_size * 2);
				}
				if (!pgdInfo->block_buf) {
					ERROR_LOG(Log::sceIo, "Savestate has an invalid PGD block size");
					p.SetError(p.ERROR_FAILURE);
					pgd_close(pgdInfo);
					pgdInfo = nullptr;
					return;
				}
				// The buffer isn't saved, so make the next read fill it.
				pgdInfo->current_block = -1;
			}
		}

		Do(p, waitingThreads);
		if (s >= 2) {
			Do(p, waitingSyncThreads);
		}
		if (s >= 3) {
			Do(p, isTTY);
		}
		Do(p, pausedWaits);
		if (s >= 4) {
			Do(p, closingThread);
			Do(p, closingHadWaiter);
		} else {
			closingThread = 0;
			closingHadWaiter = false;
		}
	}

	std::string fullpath;
	u32 handle;

	u32 callbackID = 0;
	u32 callbackArg = 0;

	s64 asyncResult = 0;
	bool hasAsyncResult = false;
	bool pendingAsyncResult = false;

	bool sectorBlockMode = false;
	// TODO: Use an enum instead?
	bool closePending = false;
	// A thread blocked in sceIoClose until the running async op finishes (old SDKs only).
	SceUID closingThread = 0;
	// Whether a thread was already waiting for the result when that close began.
	bool closingHadWaiter = false;

	bool infoReady = false;
	PSPFileInfo info;
	u32 openMode = 0;

	u32 npdrm = 0;
	u32 pgd_offset = 0;
	PGD_DESC *pgdInfo = nullptr;

	std::vector<SceUID> waitingThreads;
	std::vector<SceUID> waitingSyncThreads;
	// Key is the callback id it was for, or if no callback, the thread id.
	// Value is actually meaningless but kept for consistency with other wait types.
	std::map<SceUID, u64> pausedWaits;

	bool isTTY = false;
};

/******************************************************************************/



/******************************************************************************/

u64 __IoCompleteAsyncIO(FileNode *f);

static void IoAsyncCleanupThread(int fd) {
	if (asyncThreads[fd]) {
		if (!asyncThreads[fd]->Stopped()) {
			asyncThreads[fd]->Terminate();
		}
		delete asyncThreads[fd];
		asyncThreads[fd] = nullptr;
	}
}

static int GetIOTimingMethod() {
	if (PSP_CoreParameter().compat.flags().ForceUMDDelay) {
		return IOTIMING_REALISTIC;
	} else {
		return g_Config.iIOTimingMethod;
	}
}

static void TellFsThreadEnded (SceUID threadID) {
	pspFileSystem.ThreadEnded(threadID);
}

static FileNode *__IoGetFd(int fd, u32 &error) {
	if (fd < 0 || fd >= PSP_COUNT_FDS) {
		error = SCE_KERNEL_ERROR_BADF;
		return NULL;
	}

	return kernelObjects.Get<FileNode>(fds[fd], error);
}

static int __IoAllocFd(FileNode *f) {
	// The PSP takes the lowest available id after stderr/etc.
	for (int possible = PSP_MIN_FD; possible < PSP_COUNT_FDS; ++possible) {
		if (fds[possible] == 0) {
			fds[possible] = f->GetUID();
			return possible;
		}
	}

	// Bugger, out of fds...
	return SCE_KERNEL_ERROR_MFILE;
}

static void __IoFreeFd(int fd, u32 &error) {
	if (fd == PSP_STDIN || fd == PSP_STDERR || fd == PSP_STDOUT) {
		error = SCE_KERNEL_ERROR_ILLEGAL_PERM;
	} else if (fd < PSP_MIN_FD || fd >= PSP_COUNT_FDS) {
		error = SCE_KERNEL_ERROR_BADF;
	} else {
		FileNode *f = __IoGetFd(fd, error);
		if (f) {
			// If there are pending results, don't allow closing.
			if (ioManager.HasOperation(f->handle)) {
				error = SCE_KERNEL_ERROR_ASYNC_BUSY;
				return;
			}

			if (f->closingThread) {
				HLEKernel::ResumeFromWait(f->closingThread, WAITTYPE_IO, fd, 0);
				f->closingThread = 0;
			}

			// Wake anyone waiting on the file before closing it.
			for (size_t i = 0; i < f->waitingThreads.size(); ++i) {
				HLEKernel::ResumeFromWait(f->waitingThreads[i], WAITTYPE_ASYNCIO, f->GetUID(), (int)SCE_KERNEL_ERROR_WAIT_DELETE);
			}

			CoreTiming::UnscheduleEvent(asyncNotifyEvent, fd);
			for (size_t i = 0; i < f->waitingSyncThreads.size(); ++i) {
				CoreTiming::UnscheduleEvent(syncNotifyEvent, ((u64)f->waitingSyncThreads[i] << 32) | fd);
			}

			PROFILE_THIS_SCOPE("io_rw");

			// Discard any pending results.
			AsyncIOResult managerResult;
			ioManager.WaitResult(f->handle, managerResult);

			IoAsyncCleanupThread(fd);
		}
		error = kernelObjects.Destroy<FileNode>(fds[fd]);
		fds[fd] = 0;
	}
}

// Async IO seems to work roughly like this:
// 1. Game calls SceIo*Async() to start the process.
// 2. This runs a thread with a customizable priority.
// 3. The operation runs, which takes an inconsistent amount of time from UMD.
// 4. Once done (regardless of other syscalls), the fd-registered callback is notified.
// 5. The game can find out via *CB() or sceKernelCheckCallback().
// 6. At this point, the fd is STILL not usable.
// 7. One must call sceIoWaitAsync / sceIoWaitAsyncCB / sceIoPollAsync / possibly sceIoGetAsyncStat.
// 8. Finally, the fd is usable (or closed via sceIoCloseAsync.)  Presumably the io thread has joined now.

// TODO: Closed files are a bit special: until the fd is reused (?), the async result is still available.
// Clearly a buffer is used, it doesn't seem like they are actually kernel objects.

// For now, let's at least delay the callback notification.
static void __IoAsyncNotify(u64 userdata, int cyclesLate) {
	int fd = (int) userdata;

	u32 error;
	FileNode *f = __IoGetFd(fd, error);
	if (!f) {
		ERROR_LOG_REPORT(Log::sceIo, "__IoAsyncNotify: file no longer exists?");
		return;
	}

	int ioTimingMethod = GetIOTimingMethod();
	if (ioTimingMethod == IOTIMING_HOST) {
		// Not all async operations actually queue up.  Maybe should separate them?
		if (!ioManager.HasResult(f->handle) && ioManager.HasOperation(f->handle)) {
			// Try again in another 0.5ms until the IO completes on the host.
			CoreTiming::ScheduleEvent(usToCycles(500) - cyclesLate, asyncNotifyEvent, userdata);
			return;
		}
		__IoCompleteAsyncIO(f);
	} else if (ioTimingMethod == IOTIMING_REALISTIC) {
		u64 finishTicks = __IoCompleteAsyncIO(f);
		if (finishTicks > CoreTiming::GetTicks(currentMIPS)) {
			// Reschedule for later, since we now know how long it ought to take.
			CoreTiming::ScheduleEvent(finishTicks - CoreTiming::GetTicks(currentMIPS), asyncNotifyEvent, userdata);
			return;
		}
	} else {
		__IoCompleteAsyncIO(f);
	}

	// The callback for a CloseAsync isn't run by the sceIoWaitAsyncCB that collects it, only by a
	// later wait (pspautotests io/async/async).
	const SceUID lateCallback = f->closePending ? f->callbackID : 0;
	const u32 lateCallbackArg = f->callbackArg;
	const SceUID closingThread = f->closingThread;
	if (f->waitingThreads.empty() && !closingThread) {
		if (lateCallback) {
			__KernelNotifyCallback(lateCallback, lateCallbackArg);
		}
		return;
	}

	bool woke = false;
	// Skip threads that stopped waiting (released, or deleted) since they started.
	while (!woke && !f->waitingThreads.empty()) {
		SceUID threadID = f->waitingThreads.front();
		f->waitingThreads.erase(f->waitingThreads.begin());

		u32 address = __KernelGetWaitValue(threadID, error);
		if (HLEKernel::VerifyWait(threadID, WAITTYPE_ASYNCIO, f->GetUID())) {
			// A thread that started waiting while sceIoClose was blocked gets the result, but fails
			// since the close already deleted the semaphore (pspautotests io/async/async).
			int waitResult = closingThread && !f->closingHadWaiter ? (int)SCE_KERNEL_ERROR_UNKNOWN_SEMID : 0;
			HLEKernel::ResumeFromWait(threadID, WAITTYPE_ASYNCIO, f->GetUID(), waitResult);
			// Someone woke up, so it's no longer got one.
			f->hasAsyncResult = false;

			if (Memory::IsValid4AlignedAddress(address)) {
				Memory::WriteUnchecked_U64((u64)f->asyncResult, address);
			}
			woke = true;
		}
	}

	if (closingThread) {
		// The op sceIoClose was waiting for is done, so the close finishes now.
		f->closingThread = 0;
		HLEKernel::ResumeFromWait(closingThread, WAITTYPE_IO, fd, 0);
		__IoFreeFd(fd, error);
	} else if (woke && f->closePending) {
		// If this was a sceIoCloseAsync, we should close it at this point.
		__IoFreeFd(fd, error);
	}
	if (lateCallback) {
		__KernelNotifyCallback(lateCallback, lateCallbackArg);
	}
	if (woke || closingThread) {
		// Like any interrupt that wakes a thread, this dispatches right away, so a better
		// priority waiter doesn't sit ready until something else happens to reschedule.
		__KernelReSchedule("async io completed");
	}
}

static void __IoSyncNotify(u64 userdata, int cyclesLate) {
	PROFILE_THIS_SCOPE("io_rw");

	SceUID threadID = userdata >> 32;
	int fd = (int) (userdata & 0xFFFFFFFF);

	s64 result = -1;
	u32 error;
	FileNode *f = __IoGetFd(fd, error);
	if (!f) {
		ERROR_LOG_REPORT(Log::sceIo, "__IoSyncNotify: file no longer exists?");
		return;
	}

	int ioTimingMethod = GetIOTimingMethod();
	if (ioTimingMethod == IOTIMING_HOST) {
		if (!ioManager.HasResult(f->handle)) {
			// Try again in another 0.5ms until the IO completes on the host.
			CoreTiming::ScheduleEvent(usToCycles(500) - cyclesLate, syncNotifyEvent, userdata);
			return;
		}
	} else if (ioTimingMethod == IOTIMING_REALISTIC) {
		u64 finishTicks = ioManager.ResultFinishTicks(f->handle);
		if (finishTicks > CoreTiming::GetTicks(currentMIPS)) {
			// Reschedule for later when the result should finish.
			CoreTiming::ScheduleEvent(finishTicks - CoreTiming::GetTicks(currentMIPS), syncNotifyEvent, userdata);
			return;
		}
	}

	f->pendingAsyncResult = false;
	f->hasAsyncResult = false;

	AsyncIOResult managerResult;
	if (ioManager.WaitResult(f->handle, managerResult)) {
		result = managerResult.result;
	} else {
		ERROR_LOG(Log::sceIo, "Unable to complete IO operation on %s", f->GetName());
	}

	f->pendingAsyncResult = false;
	f->hasAsyncResult = false;

	HLEKernel::ResumeFromWait(threadID, WAITTYPE_IO, fd, result);
	f->waitingSyncThreads.erase(std::remove(f->waitingSyncThreads.begin(), f->waitingSyncThreads.end(), threadID), f->waitingSyncThreads.end());
	__KernelReSchedule("io completed");
}

static void __IoAsyncBeginCallback(SceUID threadID, SceUID prevCallbackId) {
	auto result = HLEKernel::WaitBeginCallback<FileNode, WAITTYPE_ASYNCIO, SceUID>(threadID, prevCallbackId, -1);
	if (result == HLEKernel::WAIT_CB_SUCCESS) {
		DEBUG_LOG(Log::sceIo, "sceIoWaitAsync: Suspending wait for callback");
	} else if (result == HLEKernel::WAIT_CB_BAD_WAIT_ID) {
		WARN_LOG_REPORT(Log::sceIo, "sceIoWaitAsync: beginning callback with bad wait id?");
	}
}

static bool __IoCheckAsyncWait(FileNode *f, SceUID threadID, u32 &error, int result, bool &wokeThreads)
{
	int fd = -1;
	for (int i = 0; i < (int)ARRAY_SIZE(fds); ++i) {
		if (fds[i] == f->GetUID()) {
			fd = i;
			break;
		}
	}
	if (fd == -1) {
		ERROR_LOG_REPORT(Log::sceIo, "__IoCheckAsyncWait: could not find io handle");
		return true;
	}

	if (!HLEKernel::VerifyWait(threadID, WAITTYPE_ASYNCIO, f->GetUID())) {
		return true;
	}

	// If result is an error code, we're just letting it go.
	if (result == 0) {
		if (f->pendingAsyncResult || !f->hasAsyncResult) {
			return false;
		}

		u32 address = __KernelGetWaitValue(threadID, error);
		if (Memory::IsValid4AlignedRange(address, 8)) {
			Memory::WriteUnchecked_U64((u64)f->asyncResult, address);
		}
		f->hasAsyncResult = false;

		if (f->closePending) {
			__IoFreeFd(fd, error);
		}
	}

	__KernelResumeThreadFromWait(threadID, result);
	wokeThreads = true;
	return true;
}

static void __IoAsyncEndCallback(SceUID threadID, SceUID prevCallbackId) {
	auto result = HLEKernel::WaitEndCallback<FileNode, WAITTYPE_ASYNCIO, SceUID>(threadID, prevCallbackId, -1, __IoCheckAsyncWait);
	if (result == HLEKernel::WAIT_CB_RESUMED_WAIT) {
		DEBUG_LOG(Log::sceIo, "sceKernelWaitEventFlagCB: Resuming lock wait for callback");
	}
}

static void __IoManagerThread() {
	SetCurrentThreadName("IO");
	INFO_LOG(Log::sceIo, "Entering __IoManagerThread");
	AndroidJNIThreadContext jniContext;
	while (ioManagerThreadEnabled) {
		ioManager.RunEventsUntil(CoreTiming::GetTicks(currentMIPS) + msToCycles(1000));
	}
	INFO_LOG(Log::sceIo, "Leaving __IoManagerThread");
}

static void __IoWakeManager(CoreLifecycle stage) {
	// Ping the thread so that it knows to check coreState.
	if (stage == CoreLifecycle::STOPPING) {
		ioManagerThreadEnabled = false;
		ioManager.FinishEventLoop();
	}
}

void __IoVblank() {
	// We update memstick status here just to avoid possible thread safety issues.
	// It doesn't actually need to be on a vblank.

	// This will only change status if g_Config was changed.
	MemoryStick_SetState(g_Config.bMemStickInserted ? PSP_MEMORYSTICK_STATE_INSERTED : PSP_MEMORYSTICK_STATE_NOT_INSERTED);

	MemStickState newState = MemoryStick_State();
	MemStickFatState newFatState = MemoryStick_FatState();

	// First, the fat callbacks, these are easy.
	if (lastMemStickFatState != newFatState) {
		int notifyMsg = 0;
		if (newFatState == PSP_FAT_MEMORYSTICK_STATE_ASSIGNED) {
			notifyMsg = 1;
		} else if (newFatState == PSP_FAT_MEMORYSTICK_STATE_UNASSIGNED) {
			notifyMsg = 2;
		}
		if (notifyMsg != 0) {
			for (SceUID cbId : memStickFatCallbacks) {
				__KernelNotifyCallback(cbId, notifyMsg);
			}
		}
	}

	// Next, the controller notifies mounting (fat) too.
	if (lastMemStickState != newState || lastMemStickFatState != newFatState) {
		int notifyMsg = 0;
		if (newState == PSP_MEMORYSTICK_STATE_INSERTED && newFatState == PSP_FAT_MEMORYSTICK_STATE_ASSIGNED) {
			notifyMsg = 1;
		} else if (newState == PSP_MEMORYSTICK_STATE_INSERTED && newFatState == PSP_FAT_MEMORYSTICK_STATE_UNASSIGNED) {
			// Still mounting (1 will come later.)
			notifyMsg = 4;
		} else if (newState == PSP_MEMORYSTICK_STATE_NOT_INSERTED) {
			notifyMsg = 2;
		}
		if (notifyMsg != 0) {
			for (SceUID cbId : memStickCallbacks) {
				__KernelNotifyCallback(cbId, notifyMsg);
			}
		}
	}

	lastMemStickState = newState;
	lastMemStickFatState = newFatState;
}

void __IoInit() {
	asyncNotifyEvent = CoreTiming::RegisterEvent("IoAsyncNotify", __IoAsyncNotify);
	syncNotifyEvent = CoreTiming::RegisterEvent("IoSyncNotify", __IoSyncNotify);

	__KernelListenThreadEnd(&TellFsThreadEnded);

	memset(fds, 0, sizeof(fds));
	g_fatmsOemValue = 0;
	memset(g_mscmhcCounters, 0, sizeof(g_mscmhcCounters));
	g_usbPspcmThread = -1;

	ioManagerThreadEnabled = true;
	ioManager.SetThreadEnabled(true);
	Core_ListenLifecycle(&__IoWakeManager);
	ioManagerThread = std::thread(&__IoManagerThread);

	__KernelRegisterWaitTypeFuncs(WAITTYPE_ASYNCIO, __IoAsyncBeginCallback, __IoAsyncEndCallback);

	MemoryStick_Init();
	lastMemStickState = MemoryStick_State();
	lastMemStickFatState = MemoryStick_FatState();
}

// Savestates call this, also while stepping, when a plain SyncThread() wouldn't wait.
void __IoWaitForAsync() {
	ioManager.SyncThread(true);
}

void __IoShutdown() {
	ioManagerThreadEnabled = false;
	ioManager.SyncThread();
	ioManager.FinishEventLoop();
	if (ioManagerThread.joinable()) {
		ioManagerThread.join();
		ioManager.Shutdown();
	}

	for (int i = 0; i < PSP_COUNT_FDS; ++i) {
		asyncParams[i].op = IoAsyncOp::NONE;
		asyncParams[i].priority = -1;
		if (asyncThreads[i])
			asyncThreads[i]->Forget();
		delete asyncThreads[i];
		asyncThreads[i] = nullptr;
	}
	asyncDefaultPriority = -1;

	MemoryStick_Shutdown();
	memStickCallbacks.clear();
	memStickFatCallbacks.clear();
}

void __IoDoState(PointerWrap &p) {
	auto s = p.Section("sceIo", 1, 6);
	if (!s)
		return;

	ioManager.DoState(p);
	DoArray(p, fds, ARRAY_SIZE(fds));
	Do(p, asyncNotifyEvent);
	CoreTiming::RestoreRegisterEvent(asyncNotifyEvent, "IoAsyncNotify", __IoAsyncNotify);
	Do(p, syncNotifyEvent);
	CoreTiming::RestoreRegisterEvent(syncNotifyEvent, "IoSyncNotify", __IoSyncNotify);
	if (s < 2) {
		std::set<SceUID> legacy;
		memStickCallbacks.clear();
		memStickFatCallbacks.clear();

		// Convert from set to vector.
		Do(p, legacy);
		for (SceUID id : legacy) {
			memStickCallbacks.push_back(id);
		}
		Do(p, legacy);
		for (SceUID id : legacy) {
			memStickFatCallbacks.push_back(id);
		}
	} else {
		Do(p, memStickCallbacks);
		Do(p, memStickFatCallbacks);
	}

	if (s >= 3) {
		Do(p, lastMemStickState);
		Do(p, lastMemStickFatState);
	} else if (p.mode == p.MODE_READ) {
		lastMemStickState = MemoryStick_State();
		lastMemStickFatState = MemoryStick_FatState();
	}

	for (int i = 0; i < PSP_COUNT_FDS; ++i) {
		auto clearThread = [&]() {
			if (asyncThreads[i])
				asyncThreads[i]->Forget();
			delete asyncThreads[i];
			asyncThreads[i] = nullptr;
		};

		if (s >= 4) {
			p.DoVoid(&asyncParams[i], (int)sizeof(IoAsyncParams));
			if (s < 6 && asyncParams[i].op == IoAsyncOp::OPEN) {
				asyncParams[i].open.delayUs = -1;
			}
			bool hasThread = asyncThreads[i] != nullptr;
			Do(p, hasThread);
			if (hasThread) {
				if (p.GetMode() == p.MODE_READ)
					clearThread();
				DoClass(p, asyncThreads[i]);
			} else if (!hasThread) {
				clearThread();
			}
		} else {
			asyncParams[i].op = IoAsyncOp::NONE;
			asyncParams[i].priority = -1;
			clearThread();
		}
	}

	if (s >= 5) {
		Do(p, asyncDefaultPriority);
	} else {
		asyncDefaultPriority = -1;
	}
}

static std::string IODetermineFilename(const FileNode *f) {
	uint64_t offset = pspFileSystem.GetSeekPos(f->handle);
	if ((pspFileSystem.DevType(f->handle) & PSPDevType::BLOCK) != 0) {
		return StringFromFormat("%s offset 0x%08llx", f->fullpath.c_str(), offset * 2048);
	}
	return StringFromFormat("%s offset 0x%08llx", f->fullpath.c_str(), offset);
}

u32 __IoGetFileHandleFromId(u32 id, u32 &outError)
{
	FileNode *f = __IoGetFd(id, outError);
	if (!f) {
		return (u32)-1;
	}
	return f->handle;
}

static void IoStartAsyncThread(int id, FileNode *f) {
	// Starting an async op turns dispatch back on (pspautotests io/async/async, IoctlAsync untested).
	if (!__KernelIsDispatchEnabled()) {
		hleCall(ThreadManForUser, u32, sceKernelResumeDispatchThread, 1);
	}
	if (asyncThreads[id] && !asyncThreads[id]->Stopped()) {
		// Wake the thread up.
		if (asyncParams[id].priority == -1 && sceKernelGetCompiledSdkVersion() >= 0x04020000) {
			asyncThreads[id]->ChangePriority(KernelCurThreadPriority());
		}
		asyncThreads[id]->Resume(WAITTYPE_ASYNCIO, id, 0);
	} else {
		IoAsyncCleanupThread(id);
		int priority = asyncParams[id].priority;
		if (priority == -1)
			priority = KernelCurThreadPriority();
		asyncThreads[id] = new HLEHelperThread("SceIoAsync", "IoFileMgrForUser", "__IoAsyncFinish", priority, 0x200);
		asyncThreads[id]->Start(id, 0);
	}
	f->pendingAsyncResult = true;
}

static u32 sceIoAssign(u32 alias_addr, u32 physical_addr, u32 filesystem_addr, int mode, u32 arg_addr, int argSize) {
	if (!Memory::IsValidNullTerminatedString(alias_addr) ||
		!Memory::IsValidNullTerminatedString(physical_addr) ||
		!Memory::IsValidNullTerminatedString(filesystem_addr)) {
		return hleLogError(Log::sceIo, -1, "Bad parameters");
	}

	std::string alias = Memory::GetCharPointer(alias_addr);
	std::string physical_dev = Memory::GetCharPointer(physical_addr);
	std::string filesystem_dev = Memory::GetCharPointer(filesystem_addr);
	std::string perm;

	switch (mode) {
		case 0:
			perm = "IOASSIGN_RDWR";
			break;
		case 1:
			perm = "IOASSIGN_RDONLY";
			break;
		default:
			perm = "unhandled";
			break;
	}
	// We don't actually assign. This seems to assign device names to other devices.
	INFO_LOG(Log::sceIo, "sceIoAssign(%s, %s, %s, %s, %08x, %i): Ignored", alias.c_str(), physical_dev.c_str(), filesystem_dev.c_str(), perm.c_str(), arg_addr, argSize);
	return 0;
}

static u32 sceIoUnassign(const char *alias)
{
	return hleLogWarning(Log::sceIo, 0, "UNIMPL");
}

static u32 sceKernelStdin() {
	return hleLogDebug(Log::sceIo, PSP_STDIN);
}

static u32 sceKernelStdout() {
	return hleLogDebug(Log::sceIo, PSP_STDOUT);
}

static u32 sceKernelStderr() {
	return hleLogDebug(Log::sceIo, PSP_STDERR);
}

u64 __IoCompleteAsyncIO(FileNode *f) {
	PROFILE_THIS_SCOPE("io_rw");

	int ioTimingMethod = GetIOTimingMethod();
	if (ioTimingMethod == IOTIMING_REALISTIC) {
		u64 finishTicks = ioManager.ResultFinishTicks(f->handle);
		if (finishTicks > CoreTiming::GetTicks(currentMIPS)) {
			return finishTicks;
		}
	}
	AsyncIOResult managerResult;
	if (ioManager.WaitResult(f->handle, managerResult)) {
		f->asyncResult = managerResult.result;
	} else {
		// It's okay, not all operations are deferred.
	}
	// A CloseAsync notifies only once its waiter is woken, see __IoAsyncNotify.
	if (f->callbackID && !f->closePending) {
		__KernelNotifyCallback(f->callbackID, f->callbackArg);
	}
	f->pendingAsyncResult = false;
	f->hasAsyncResult = true;

	return 0;
}

void ConvertTmToPspDateTime(ScePspDateTime& date_out, const tm& date_in, int microSeconds) {
	date_out.year = date_in.tm_year + 1900;
	date_out.month = date_in.tm_mon + 1;
	date_out.day = date_in.tm_mday;
	date_out.hour = date_in.tm_hour;
	date_out.minute = date_in.tm_min;
	date_out.second = date_in.tm_sec;
	date_out.microsecond = microSeconds;
}

void RoundToFATDateTimes(ScePspDateTime &ctime, ScePspDateTime &atime, ScePspDateTime &mtime) {
	// pspautotests utility/savedata/listtimes: a real memory stick reports no microseconds, the
	// modification time to two seconds, and the last access as a date only, which reading the
	// file doesn't move within the day. Passing on the host's atime let any read on the host change
	// it, and Crush compares a whole LIST entry with the one it took after saving (issue #18664).
	ctime.microsecond = 0;
	atime.hour = 0;
	atime.minute = 0;
	atime.second = 0;
	atime.microsecond = 0;
	mtime.second &= ~1;
	mtime.microsecond = 0;
}

// isFAT is whether the file lives on a FAT volume (the memory stick), which changes both the
// permissions reported and whether st_private means anything.
// dest is in PSP memory and need not be aligned, so the struct is filled in a local copy: storing
// st_size straight into a misaligned buffer is a SIGBUS on 32-bit ARM.
static void __IoGetStat(void *dest, const PSPFileInfo &info, bool isFAT) {
	// Deliberately no memset: pspautotests io/stat poisons the struct and shows a real PSP writes
	// only as far as the timestamps - the six st_private words come back exactly as the caller
	// left them. Clearing the whole struct would destroy 24 bytes the kernel never touches.
	SceIoStat local;
	memcpy(&local, dest, sizeof(local));
	SceIoStat *stat = &local;

	int type, attr;
	if (info.type & FILETYPE_DIRECTORY) {
		type = SCE_STM_FDIR;
		attr = TYPE_DIR;
	} else {
		type = SCE_STM_FREG;
		attr = TYPE_FILE;
	}

	if (isFAT) {
		// FAT has no permissions of its own, so everything reads back as 0777 - including the
		// execute bits, which is what Beats needed (issue #14812). Clearing the write bits is
		// the read-only attribute, and that shows up in st_attr too.
		const bool readOnly = (info.access & 0222) == 0;
		stat->st_mode = type | (readOnly ? 0555 : 0777);
		stat->st_attr = attr | (readOnly ? 0x01 : 0x00);
	} else {
		stat->st_mode = type | info.access;
		stat->st_attr = attr;
	}
	stat->st_size = info.size;
	ConvertTmToPspDateTime(stat->st_a_time, info.atime, info.atimeUs);
	ConvertTmToPspDateTime(stat->st_c_time, info.ctime, info.ctimeUs);
	ConvertTmToPspDateTime(stat->st_m_time, info.mtime, info.mtimeUs);
	if (isFAT) {
		RoundToFATDateTimes(stat->st_c_time, stat->st_a_time, stat->st_m_time);
	}
	// st_private[0] carries the LBN on a UMD, which games read to build disc0:/sce_lbn paths -
	// see umd/raw_access. On the memory stick a real PSP leaves it alone entirely.
	if (!isFAT) {
		stat->st_private[0] = info.startSector;
	}
	memcpy(dest, &local, sizeof(local));
}

static void __IoSchedAsync(FileNode *f, int fd, int usec) {
	CoreTiming::ScheduleEvent(usToCycles(usec), asyncNotifyEvent, fd);

	f->pendingAsyncResult = true;
	f->hasAsyncResult = false;
}

static void __IoSchedSync(FileNode *f, int fd, int usec) {
	u64 param = ((u64)__KernelGetCurThread()) << 32 | fd;
	CoreTiming::ScheduleEvent(usToCycles(usec), syncNotifyEvent, param);

	f->pendingAsyncResult = false;
	f->hasAsyncResult = false;
}

// With the memory stick out, there's no device behind ms0: (pspautotests utility/savedata/nomemstick).
static bool IsRemovedMemstickPath(const char *path) {
	if (MemoryStick_State() == PSP_MEMORYSTICK_STATE_INSERTED) {
		return false;
	}
	return startsWithNoCase(path, "ms0:") || startsWithNoCase(path, "fatms0:") || startsWithNoCase(path, "msoem0:");
}

static u32 sceIoGetstat(const char *filename, u32 addr) {
	// TODO: Improve timing (although this seems normally slow..)
	int usec = 1000;

	if (IsRemovedMemstickPath(filename)) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_NODEV, "memory stick removed"), "io getstat", usec);
	}

	// A real PSP refuses to stat the root of a volume - io/stat records sceIoGetstat("ms0:/")
	// coming back as an invalid argument rather than describing the directory.
	const char *colon = strchr(filename, ':');
	if (colon != nullptr) {
		const char *rest = colon + 1;
		while (*rest == '/') {
			++rest;
		}
		if (*rest == '\0') {
			return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "volume root"), "io getstat", usec);
		}
	}

	const bool isFAT = pspFileSystem.FlagsFromFilename(filename) & FileSystemFlags::SIMULATE_FAT32;
	auto stat = PSPPointer<SceIoStat>::Create(addr);
	PSPFileInfo info = pspFileSystem.GetFileInfo(filename);
	if (info.exists) {
		if (stat.IsValid()) {
			__IoGetStat(stat, info, isFAT);
			stat.NotifyWrite("IoGetstat");
			return hleDelayResult(hleLogDebug(Log::sceIo, 0, "sector = %08x", info.startSector), "io getstat", usec);
		} else {
			return hleDelayResult(hleLogError(Log::sceIo, -1, "bad address"), "io getstat", usec);
		}
	} else {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "FILE NOT FOUND"), "io getstat", usec);
	}
}

static u32 sceIoChstat(const char *filename, u32 iostatptr, u32 changebits) {
	auto iostat = PSPPointer<SceIoStat>::Create(iostatptr);
	if (!iostat.IsValid())
		return hleReportError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad address");

	// On a FAT volume the write bits in st_mode and the 0x01 bit in st_attr are two views of the
	// same read-only flag: io/stat/readonly records that setting either one produces both, and
	// that it's reversible. Anything else in the struct is still ignored.
	bool haveWritable = false;
	bool writable = false;
	if (changebits & SCE_CST_MODE) {
		writable = (iostat->st_mode & 0222) != 0;
		haveWritable = true;
	}
	if (changebits & SCE_CST_ATTR) {
		// The attribute wins if both were asked for, since it names the flag directly.
		writable = (iostat->st_attr & 0x01) == 0;
		haveWritable = true;
	}
	if (haveWritable) {
		if (!pspFileSystem.SetFileWritable(filename, writable)) {
			// Nothing to be done on a host that can't express it - Android content URIs, or a
			// read-only filesystem. Hardware would have succeeded, so don't fail the call.
			WARN_LOG(Log::sceIo, "sceIoChstat: could not make %s %s", filename, writable ? "writable" : "read-only");
		}
	}
	if (changebits & SCE_CST_SIZE)
		ERROR_LOG(Log::sceIo, "sceIoChstat: change size requested");
	if (changebits & SCE_CST_CT)
		ERROR_LOG(Log::sceIo, "sceIoChstat: change creation time requested");
	if (changebits & SCE_CST_AT)
		ERROR_LOG(Log::sceIo, "sceIoChstat: change access time requested");
	if (changebits & SCE_CST_MT)  // This is used by iso_tool, XMB, uo_snes9x and nothing else.
		ERROR_LOG(Log::sceIo, "sceIoChstat: change modification time to %04d-%02d-%02d requested", iostat->st_m_time.year, iostat->st_m_time.month, iostat->st_m_time.day);
	if (changebits & SCE_CST_PRVT)
		ERROR_LOG(Log::sceIo, "sceIoChstat: change private data requested");
	return 0;
}

static u32 npdrmRead(FileNode *f, u8 *data, int size) {
	PGD_DESC *pgd = f->pgdInfo;
	if (!pgd) {
		// When pgdInfo is null, fall back to reading the file in non-encrypted mode
		DEBUG_LOG(Log::IO, "npdrmRead: pgdInfo is null for file %s, reading as non-encrypted", f->fullpath.c_str());
		return (u32)pspFileSystem.ReadFile(f->handle, data, size);
	}
	u32 block, offset, blockPos;
	u32 remain_size, copy_size;

	block  = pgd->file_offset/pgd->block_size;
	offset = pgd->file_offset%pgd->block_size;

	// Unsigned: data_size comes from the (forgeable) header, and a value over 2^31 turned the
	// clamp into a huge read. Only what's left of the file can be read, too.
	const u32 available = pgd->file_offset < pgd->data_size ? pgd->data_size - pgd->file_offset : 0;
	if (size < 0)
		size = 0;
	if ((u32)size > available)
		size = (int)available;
	remain_size = size;

	KirkState *kirk = __ChnnlsvKirkState();

	while(remain_size){
	
		if(pgd->current_block!=block){
			blockPos = block*pgd->block_size;
			pspFileSystem.SeekFile(f->handle, (s32)pgd->data_offset+blockPos, FILEMOVE_BEGIN);
			pspFileSystem.ReadFile(f->handle, pgd->block_buf, pgd->block_size);
			pgd_decrypt_block(kirk, pgd, block);
			pgd->current_block = block;
		}

		if(offset+remain_size>pgd->block_size){
			copy_size = pgd->block_size-offset;
			memcpy(data, pgd->block_buf+offset, copy_size);
			block += 1;
			offset = 0;
		} else {
			copy_size = remain_size;
			memcpy(data, pgd->block_buf+offset, copy_size);
		}

		data += copy_size;
		remain_size -= copy_size;
		pgd->file_offset += copy_size;
	}

	return size;
}

// With dispatch suspended, a call fails in the driver when it tries to wait. The memory stick driver
// returns SCE_KERNEL_ERROR_CAN_NOT_WAIT, while usbhostfs (host0: under PSPLink, what homebrew
// developers run from) returns -1, which is what host0: does here too.
static u32 IoDispatchDisabledError(const std::string &filename) {
	std::string outPath;
	IFileSystem *system = nullptr;
	IFileSystem *host = pspFileSystem.GetSystem("host0:");
	if (host && pspFileSystem.MapFilePath(filename, &outPath, &system) == 0 && system == host) {
		return (u32)-1;
	}
	return SCE_KERNEL_ERROR_CAN_NOT_WAIT;
}

static int OpenDelayUs(FileSystemFlags flags, bool found) {
	if (flags & FileSystemFlags::FLASH) {
		// 0.3-1.3ms, found or not, but up to 7ms in a big directory (pspautotests umd/timing/readtiming).
		return 1000;
	}
	if (flags & FileSystemFlags::UMD) {
		// Found: Speed varies from 1-6ms.
		// Not found: Varies between 5-10ms, could take longer if disc spins up.
		//      TODO: Bad filename at root (disc0:/no.exist) should take ~200us.
		// TODO: If a UMD and spun down, this can easily take 1s+.
		return found ? 4000 : 6000;
	}
	// Card: Path depth matters, but typically between 10-13ms on a standard Pro Duo.
	return 10000;
}

int __IoOpenDelayUs(const char *filename) {
	return OpenDelayUs(pspFileSystem.FlagsFromFilename(filename), true);
}

int __IoReadDelayUs(int size, FileSystemFlags flags) {
	int us;
	// Not for the flash: the XMB doesn't play its startup sound if mpeg_vsh.prx takes over a frame to load (#23646).
	// The memory stick is slowed down too, since some ForceUMDReadSpeed games need that (PSN games, DLC).
	const bool isFlash = flags & FileSystemFlags::FLASH;
	if (!isFlash && (PSP_CoreParameter().compat.flags().ForceUMDReadSpeed || g_Config.iIOTimingMethod == IOTIMING_UMDSLOWREALISTIC)) {
		us = size / 4.2;
	} else {
		us = size / 100;
	}
	return std::max(us, 100);
}

static bool __IoRead(int &result, int id, u32 data_addr, int size, int &us) {
	PROFILE_THIS_SCOPE("io_rw");
	u32 error;
	FileNode *f = id == PSP_STDIN ? nullptr : __IoGetFd(id, error);
	// Low estimate, may be improved later from the ReadFile result.
	us = __IoReadDelayUs(size, f ? pspFileSystem.FlagsFromHandle(f->handle) : FileSystemFlags::NONE);

	if (id == PSP_STDIN) {
		DEBUG_LOG(Log::sceIo, "sceIoRead STDIN");
		result = 0; //stdin
		return true;
	}

	if (f) {
		if (f->asyncBusy()) {
			result = SCE_KERNEL_ERROR_ASYNC_BUSY;
			return true;
		}
		if (!(f->openMode & FILEACCESS_READ)) {
			result = SCE_KERNEL_ERROR_BADF;
			return true;
		} else if (size < 0) {
			result = SCE_KERNEL_ERROR_ILLEGAL_ADDR;
			return true;
		} else if (data_addr == 0) {
			// Even for 0 bytes, on ms0: (pspautotests io/file/file).
			result = SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
			return true;
		} else if (Memory::IsValidAddress(data_addr)) {
			const std::string tag = "IoRead/" + IODetermineFilename(f);
			NotifyMemInfo(MemBlockFlags::WRITE, data_addr, size, tag.c_str(), tag.size());
			u8 *data = (u8 *)Memory::GetPointerUnchecked(data_addr);
			u32 validSize = Memory::ClampValidSizeAt(data_addr, size);
			// Block devices count the size in sectors, so clamp what that many sectors cover.
			if ((pspFileSystem.DevType(f->handle) & PSPDevType::BLOCK) != 0) {
				const u32 bytes = (u32)std::min<u64>((u64)size * 2048, 0xFFFFFFFF);
				validSize = Memory::ClampValidSizeAt(data_addr, bytes) / 2048;
			}
			if (f->npdrm) {
				result = npdrmRead(f, data, validSize);
				currentMIPS->InvalidateICacheRangeDeferred(data_addr, validSize);
				return true;
			}

			bool useThread = __KernelIsDispatchEnabled() && ioManagerThreadEnabled && size > IO_THREAD_MIN_DATA_SIZE;
			if (useThread) {
				// If there's a pending operation on this file, wait for it to finish and don't overwrite it.
				useThread = !ioManager.HasOperation(f->handle);
				if (!useThread) {
					ioManager.SyncThread();
				}
			}
			if (useThread) {
				AsyncIOEvent ev = IO_EVENT_READ;
				ev.handle = f->handle;
				ev.buf = data;
				ev.bytes = validSize;
				ev.invalidateAddr = data_addr;
				ioManager.ScheduleOperation(ev);
				return false;
			} else {
				if (GetIOTimingMethod() != IOTIMING_REALISTIC) {
					result = (int)pspFileSystem.ReadFile(f->handle, data, validSize);
				} else {
					result = (int)pspFileSystem.ReadFile(f->handle, data, validSize, us);
				}
				currentMIPS->InvalidateICacheRangeDeferred(data_addr, validSize);
				return true;
			}
		} else {
			if (size != 0) {
				// TODO: For some combinations of bad pointer + size, SCE_KERNEL_ERROR_ILLEGAL_ADDR.
				// Seems like only for kernel RAM.  For most cases, it really is -1.
				result = -1;
			} else {
				result = 0;
			}
			return true;
		}
	} else {
		result = error;
		return true;
	}
}

static u32 sceIoRead(int id, u32 data_addr, int size) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (!f) {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}

	if (id > 2) {
		if (f->asyncBusy()) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
		}
		if (!__KernelIsDispatchEnabled()) {
			return hleLogError(Log::sceIo, IoDispatchDisabledError(f->fullpath), "dispatch disabled");
		}
		if (__IsInInterrupt()) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "inside interrupt");
		}
	}

	int result;
	int us;
	bool complete = __IoRead(result, id, data_addr, size, us);
	if (!complete) {
		__IoSchedSync(f, id, us);
		__KernelWaitCurThread(WAITTYPE_IO, id, 0, 0, false, "io read");
		f->waitingSyncThreads.push_back(__KernelGetCurThread());
		return hleLogDebug(Log::sceIo, 0, "deferring result");
	} else if (result >= 0 || result == (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT) {
		// The driver refuses a NULL buffer, after the call got as far as rescheduling
		// (pspautotests audio/mp3/notifyadd reads 0 bytes into NULL).
		return hleDelayResult(hleLogDebug(Log::sceIo, result), "io read", us);
	} else {
		return hleLogWarning(Log::ME, result, "error %08x", result);
	}
}

static u32 sceIoReadAsync(int id, u32 data_addr, int size) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (f->asyncBusy()) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
		}
		// Checked before queueing, so it's returned here, not as the async result.
		if (!(f->openMode & FILEACCESS_READ)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "wrong access mode");
		}

		auto &params = asyncParams[id];
		params.op = IoAsyncOp::READ;
		params.std.addr = data_addr;
		params.std.size = size;
		IoStartAsyncThread(id, f);
		return hleLogDebug(Log::sceIo, 0);
	} else {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}
}

void SanitizeControlChars(std::string &buf) {
	for (auto &c : buf) {
		// Eat BEL characters and other bad ones before echoing.
		if (c < 32 && c != 10 && c != 13) {
			c = ' ';
		}
	}
}

// Output the emulated program wrote to stdout, stderr or a tty. A host that wants it (headless)
// gets the bytes exactly as written, so its stdout is a faithful copy of the program's. Otherwise
// it goes in the log, sanitized and with the trailing newline trimmed, since the log adds one.
static void __IoWriteToHostOutput(DebugOutputChannel channel, const char *str, u32 validSize, int size, const char *name) {
	if (Core_SendHostOutput(channel, std::string_view(str, validSize))) {
		return;
	}
	const int str_size = size <= 0 || validSize == 0 ? 0 : (str[validSize - 1] == '\n' ? validSize - 1 : validSize);
	// buffer so we can edit the string.
	std::string buf(str, str_size);
	SanitizeControlChars(buf);
	INFO_LOG(Log::Printf, "%s: %.*s", name, (int)buf.size(), buf.data());
}

static bool __IoWrite(int &result, int id, u32 data_addr, int size, int &us) {
	PROFILE_THIS_SCOPE("io_rw");
	// Low estimate, may be improved later from the WriteFile result.
	us = size / 100;
	if (us < 100) {
		us = 100;
	}

	const u32 validSize = Memory::ClampValidSizeAt(data_addr, size);
	const void *data_ptr = validSize ? Memory::GetPointerUnchecked(data_addr) : nullptr;
	// Let's handle stdout/stderr specially.
	if (id == PSP_STDOUT || id == PSP_STDERR) {
		__IoWriteToHostOutput(id == PSP_STDERR ? DebugOutputChannel::StdErr : DebugOutputChannel::StdOut,
			(const char *)data_ptr, validSize, size, id == PSP_STDOUT ? "stdout" : "stderr");
		result = validSize;
		return true;
	}
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (f->asyncBusy()) {
			result = SCE_KERNEL_ERROR_ASYNC_BUSY;
			return true;
		}
		if (!(f->openMode & FILEACCESS_WRITE)) {
			result = SCE_KERNEL_ERROR_BADF;
			return true;
		}
		// Checked in this order on ms0: (pspautotests io/file/file).
		if (size < 0 || (data_addr & 0x80000000) != 0) {
			result = SCE_KERNEL_ERROR_ILLEGAL_ADDR;
			return true;
		}
		if (data_addr == 0) {
			result = SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
			return true;
		}

		const std::string tag = "IoWrite/" + IODetermineFilename(f);
		NotifyMemInfo(MemBlockFlags::READ, data_addr, size, tag.c_str(), tag.size());

		if (f->isTTY) {
			__IoWriteToHostOutput(DebugOutputChannel::StdOut, (const char *)data_ptr, validSize, size, "tty");
			result = validSize;
			return true;
		}

		bool useThread = __KernelIsDispatchEnabled() && ioManagerThreadEnabled && size > IO_THREAD_MIN_DATA_SIZE;
		if (useThread) {
			// If there's a pending operation on this file, wait for it to finish and don't overwrite it.
			useThread = !ioManager.HasOperation(f->handle);
			if (!useThread) {
				ioManager.SyncThread();
			}
		}
		if (useThread) {
			AsyncIOEvent ev = IO_EVENT_WRITE;
			ev.handle = f->handle;
			ev.buf = (u8 *) data_ptr;
			ev.bytes = validSize;
			ev.invalidateAddr = 0;
			ioManager.ScheduleOperation(ev);
			return false;
		} else {
			if (GetIOTimingMethod() != IOTIMING_REALISTIC) {
				result = (int)pspFileSystem.WriteFile(f->handle, (u8 *) data_ptr, validSize);
			} else {
				result = (int)pspFileSystem.WriteFile(f->handle, (u8 *) data_ptr, validSize, us);
			}
		}
		return true;
	} else {
		ERROR_LOG(Log::sceIo, "sceIoWrite ERROR: no file open");
		result = (s32) error;
		return true;
	}
}

static u32 sceIoWrite(int id, u32 data_addr, int size) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (id > 2 && f != NULL) {
		if (!__KernelIsDispatchEnabled()) {
			return hleLogError(Log::sceIo, IoDispatchDisabledError(f->fullpath), "dispatch disabled");
		}
		if (__IsInInterrupt()) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "inside interrupt");
		}
	}

	int result;
	int us;
	bool complete = __IoWrite(result, id, data_addr, size, us);
	if (!complete) {
		if (!f) {
			return hleLogError(Log::sceIo, error, "bad file descriptor");
		}
		__IoSchedSync(f, id, us);
		__KernelWaitCurThread(WAITTYPE_IO, id, 0, 0, false, "io write");
		f->waitingSyncThreads.push_back(__KernelGetCurThread());
		return hleLogDebug(Log::sceIo, 0, "deferring result");
	} else if (result >= 0) {
		if (__KernelIsDispatchEnabled()) {
			// If we wrote to stdout, return an error (even though we did log it) rather than delaying.
			// On actual hardware, it would just return this... we just want the log output.
			if (__IsInInterrupt()) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT);
			}
			if (id <= 2) {
				// A write to stdout or stderr doesn't give up the CPU (pspautotests threads/scheduling/dispatch).
				return hleLogDebug(Log::sceIo, result);
			}
			return hleDelayResult(hleLogDebug(Log::sceIo, result), "io write", us);
		} else {
			return hleLogDebug(Log::sceIo, result);
		}
	} else {
		return hleLogWarning(Log::sceIo, result, "%08x", result);
	}
}

static u32 sceIoWriteAsync(int id, u32 data_addr, int size) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (f->asyncBusy()) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
		}
		// Checked before queueing, so it's returned here, not as the async result.
		if (!(f->openMode & FILEACCESS_WRITE)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "wrong access mode");
		}

		auto &params = asyncParams[id];
		params.op = IoAsyncOp::WRITE;
		params.std.addr = data_addr;
		params.std.size = size;
		IoStartAsyncThread(id, f);
		return hleLogDebug(Log::sceIo, 0);
	} else {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}
}

static u32 sceIoGetDevType(int id) {
	if (id == PSP_STDOUT || id == PSP_STDERR || id == PSP_STDIN) {
		DEBUG_LOG(Log::sceIo, "sceIoGetDevType(%d)", id);
		return (u32)PSPDevType::FILE;
	}

	u32 error;
	FileNode *f = __IoGetFd(id, error);
	int result;
	if (f) {
		// TODO: When would this return PSP_DEV_TYPE_ALIAS?
		WARN_LOG(Log::sceIo, "sceIoGetDevType(%d - %s)", id, f->fullpath.c_str());
		if (f->isTTY)
			result = (u32)PSPDevType::FILE;
		else
			result = (u32)pspFileSystem.DevType(f->handle) & (u32)PSPDevType::EMU_MASK;
	} else {
		ERROR_LOG(Log::sceIo, "sceIoGetDevType: unknown id %d", id);
		result = SCE_KERNEL_ERROR_BADF;
	}

	return result;
}

static u32 sceIoCancel(int id)
{
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		// It seems like this is unsupported for UMDs and memory sticks, based on tests.
		return hleReportError(Log::sceIo, SCE_KERNEL_ERROR_UNSUP, "unimplemented or unsupported");
	} else {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "invalid fd");
	}
}

static s64 npdrmLseek(FileNode *f, s64 where, FileMove whence)
{
	if (!f->pgdInfo) {
		//WARN_LOG(Log::IO, "npdrmLseek: pgdInfo is null for file %s, seeking as non-encrypted", f->fullpath.c_str());
		return (s64)pspFileSystem.SeekFile(f->handle, where, whence);
	}
	s64 newPos;
	if(whence==FILEMOVE_BEGIN){
		newPos = where;
	}else if(whence==FILEMOVE_CURRENT){
		newPos = (s64)f->pgdInfo->file_offset+where;
	}else{
		newPos = (s64)f->pgdInfo->data_size+where;
	}

	if (newPos < 0 || newPos > f->pgdInfo->data_size)
		return -EINVAL;

	f->pgdInfo->file_offset = (u32)newPos;
	const u32 blockPos = (u32)newPos & ~(f->pgdInfo->block_size-1);
	pspFileSystem.SeekFile(f->handle, (s64)f->pgdInfo->data_offset+blockPos, FILEMOVE_BEGIN);

	return newPos;
}

static s64 __IoLseekDest(FileNode *f, s64 offset, int whence, FileMove &seek) {
	PROFILE_THIS_SCOPE("io_rw");
	seek = FILEMOVE_BEGIN;

	// Let's make sure this isn't incorrect mid-operation.
	if (ioManager.HasOperation(f->handle)) {
		ioManager.SyncThread();
	}

	s64 newPos = 0;
	switch (whence) {
	case 0:
		newPos = offset;
		break;
	case 1:
		newPos = pspFileSystem.GetSeekPos(f->handle) + offset;
		seek = FILEMOVE_CURRENT;
		break;
	case 2:
		newPos = f->FileInfo().size + offset;
		seek = FILEMOVE_END;
		break;
	default:
		return (s32)SCE_KERNEL_ERROR_INVAL;
	}

	// On ms0:, a position before the start or past what a u32 holds (pspautotests io/file/file).
	// PSPLink's host0: returns -1 instead.
	if (newPos < 0 || newPos > 0xFFFFFFFFLL)
		return (s32)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
	return newPos;
}

static s64 __IoLseek(SceUID id, s64 offset, int whence) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (f->asyncBusy()) {
			WARN_LOG(Log::sceIo, "sceIoLseek*(%d, %llx, %i): async busy", id, offset, whence);
			return SCE_KERNEL_ERROR_ASYNC_BUSY;
		}
		FileMove seek;
		s64 newPos = __IoLseekDest(f, offset, whence, seek);

		if (newPos < 0)
			return newPos;
		if (f->npdrm)
			return npdrmLseek(f, offset, seek);
		return pspFileSystem.SeekFile(f->handle, offset, seek);
	} else {
		return (s32) error;
	}
}

static s64 sceIoLseek(int id, s64 offset, int whence) {
	s64 result = __IoLseek(id, offset, whence);
	if (result >= 0 || result == (s32)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT) {
		// Educated guess at timing.
		hleEatCycles(1400);
		hleReSchedule("io seek");
		return hleLogDebug(Log::sceIo, result);
	} else {
		return hleLogError(Log::sceIo, result, "bad file descriptor");
	}
}

static u32 sceIoLseek32(int id, int offset, int whence) {
	s32 result = (s32) __IoLseek(id, offset, whence);
	if (result >= 0 || result == (s32)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT) {
		// Educated guess at timing.
		hleEatCycles(1400);
		hleReSchedule("io seek");
		return hleLogDebug(Log::sceIo, result);
	} else {
		return hleLogError(Log::sceIo, result, "bad file descriptor");
	}
}

static u32 sceIoLseekAsync(int id, s64 offset, int whence) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (whence < 0 || whence > 2) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_INVAL, "invalid whence");
		}
		if (f->asyncBusy()) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
		}

		auto &params = asyncParams[id];
		params.op = IoAsyncOp::SEEK;
		params.seek.pos = offset;
		params.seek.whence = whence;
		IoStartAsyncThread(id, f);
		return hleLogDebug(Log::sceIo, 0);
	} else {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}
	return 0;
}

static u32 sceIoLseek32Async(int id, int offset, int whence) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (whence < 0 || whence > 2) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_INVAL, "invalid whence");
		}
		if (f->asyncBusy()) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
		}

		auto &params = asyncParams[id];
		params.op = IoAsyncOp::SEEK;
		params.seek.pos = offset;
		params.seek.whence = whence;
		IoStartAsyncThread(id, f);
		return hleLogDebug(Log::sceIo, 0);
	} else {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}
	return 0;
}

static FileNode *__IoOpen(int &error, const char *filename, int flags, int mode) {
	if (!filename) {
		// To prevent crashes. Not sure about the correct value.
		error = SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND;
		return nullptr;
	}
	if (IsRemovedMemstickPath(filename)) {
		error = SCE_KERNEL_ERROR_NODEV;
		return nullptr;
	}

	int access = FILEACCESS_NONE;
	if (flags & PSP_O_RDONLY)
		access |= FILEACCESS_READ;
	if (flags & PSP_O_WRONLY)
		access |= FILEACCESS_WRITE;
	if (flags & PSP_O_APPEND)
		access |= FILEACCESS_APPEND;
	if (flags & PSP_O_CREAT)
		access |= FILEACCESS_CREATE;
	if (flags & PSP_O_TRUNC)
		access |= FILEACCESS_TRUNCATE;
	if (flags & PSP_O_EXCL)
		access |= FILEACCESS_EXCL;

	// Characters FAT can't store make the memory stick driver reject the path outright rather than
	// report a missing file (utility/savedata/idlist opens a file under "TEST99901A?C").
	const char *colon = strchr(filename, ':');
	if (colon && (pspFileSystem.FlagsFromFilename(filename) & FileSystemFlags::SIMULATE_FAT32) &&
		strpbrk(colon + 1, "?*<>|\"") != nullptr) {
		error = SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		return nullptr;
	}

	PSPFileInfo info;
	int h = -1;
	bool isTTY = false;
	// TODO: Technically, tty1, etc. too and space doesn't matter.
	if (startsWithNoCase(filename, "tty0:")) {
		info.name = filename;
		info.access = 0777;
		info.exists = true;

		isTTY = true;
	} else if (startsWithNoCase(filename, "msstor")) {
		// The memory stick's raw block device. Nothing reads through it yet: the VSH's Saved Data
		// Utility opens it only to ask (sceIoIoctl 0x02125008/9) whether a stick is in and writable,
		// so a node with nothing behind it does, as for tty0:.
		info.name = filename;
		info.access = 0777;
		info.exists = true;

		isTTY = true;
	} else {
		h = pspFileSystem.OpenFile(filename, (FileAccess)(access | (int)FileAccess::FILEACCESS_PPSSPP_QUIET));
		if (h < 0) {
			error = h;
			return nullptr;
		}
	}
	error = 0;

	FileNode *f = new FileNode();
	kernelObjects.Create(f);
	f->handle = h;
	f->fullpath = filename;
	f->asyncResult = h;
	if (isTTY) {
		f->info = info;
		f->infoReady = true;
	}
	f->openMode = access;
	f->isTTY = isTTY;

	f->npdrm = (flags & PSP_O_NPDRM)? true: false;
	f->pgd_offset = 0;

	return f;
}

static u32 sceIoOpen(const char *filename, int flags, int mode) {
	hleEatCycles(18000);

	if (!filename) {
		// Not tested on the PSP.
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "nullptr file not found");
	}

	if (!__KernelIsDispatchEnabled()) {
		hleEatCycles(48000);
		return hleLogError(Log::sceIo, IoDispatchDisabledError(filename), "dispatch disabled");
	}

	int error;
	FileNode *f = __IoOpen(error, filename, flags, mode);
	if (!f) {
		_assert_(error != 0);
		if (error == (int)SCE_KERNEL_ERROR_NOCWD) {
			// TODO: Timing is not accurate.
			return hleDelayResult(hleLogError(Log::sceIo, error, "no current working directory"), "file opened", 10000);
		} else if (error == (int)SCE_KERNEL_ERROR_NODEV) {
			return hleLogError(Log::sceIo, error, "device not found");
		} else if (error == (int)SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND) {
			const int delay = OpenDelayUs(pspFileSystem.FlagsFromFilename(filename), false);
			return hleDelayResult(hleLogWarning(Log::sceIo, error, "file not found"), "file opened", delay);
		} else {
			return hleDelayResult(hleLogError(Log::sceIo, error), "file opened", 10000);
		}
	}

	int id = __IoAllocFd(f);
	if (id < 0) {
		kernelObjects.Destroy<FileNode>(f->GetUID());
		return hleDelayResult(hleLogError(Log::sceIo, id, "out of fds"), "file opened", 1000);
	} else {
		asyncParams[id].priority = asyncDefaultPriority;
		IFileSystem *sys = pspFileSystem.GetSystemFromFilename(filename);
		if (sys && !f->isTTY && (sys->DevType(f->handle) & (PSPDevType::BLOCK | PSPDevType::EMU_LBN))) {
			// These are fast to open, no delay or even rescheduling happens.
			return hleLogDebug(Log::sceIo, id);
		}
		if (startsWithNoCase(filename, "msstor")) {
			// Nor does the memory stick's raw device (pspautotests io/msstor/msstor).
			return hleLogDebug(Log::sceIo, id);
		}
		return hleDelayResult(hleLogDebug(Log::sceIo, id), "file opened", __IoOpenDelayUs(filename));
	}
}

static u32 sceIoClose(int id) {
	// Even with no async op (pspautotests io/async/async).
	if (__IsInInterrupt()) {
		return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "illegal context");
	}
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f && f->asyncBusy()) {
		// Past SDK 2.06, an async op that's pending or not yet collected keeps the fd open.
		// Misshitsu no Sacrifice closes right after sceIoReadAsync and collects the read later.
		if (sceKernelGetCompiledSdkVersion() > 0x02060010) {
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
		}
		// Before that, the close waits for the op, whether it's queued, running or done.
		if (!__KernelIsDispatchEnabled()) {
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_CAN_NOT_WAIT, "dispatch disabled");
		}
		// A queued op is cancelled, but one already running is waited for, and the thread waiting
		// on it gets its result (pspautotests io/async/async).
		if (f->pendingAsyncResult && asyncParams[id].op == IoAsyncOp::NONE && !f->closingThread) {
			HLEKernel::CleanupWaitingThreads(WAITTYPE_ASYNCIO, f->GetUID(), f->waitingThreads);
			f->closingThread = __KernelGetCurThread();
			f->closingHadWaiter = !f->waitingThreads.empty();
			__KernelWaitCurThread(WAITTYPE_IO, id, 0, 0, false, "io close");
			return hleLogDebug(Log::sceIo, 0, "waiting for async op");
		}
	}
	// Closing the memory stick's raw device doesn't reschedule (pspautotests io/msstor/msstor).
	const bool rawMemstick = f && startsWithNoCase(f->fullpath, "msstor");
	__IoFreeFd(id, error);
	if (rawMemstick) {
		return hleLogDebug(Log::sceIo, error);
	}
	// Timing is not accurate, aiming low for now.
	return hleDelayResult(hleLogDebug(Log::sceIo, error), "file closed", 100);
}

static bool IoMapPath(const std::string &name, IFileSystem **sys, std::string *path) {
	return pspFileSystem.MapFilePath(name, path, sys) == 0;
}

static bool IoIsFileOpen(IFileSystem *sys, const std::string &path) {
	for (int i = PSP_MIN_FD; i < PSP_COUNT_FDS; ++i) {
		u32 error;
		FileNode *f = fds[i] ? __IoGetFd(i, error) : nullptr;
		IFileSystem *fsys = nullptr;
		std::string fpath;
		if (f && f->handle != (u32)-1 && IoMapPath(f->fullpath, &fsys, &fpath) && fsys == sys && equalsNoCase(fpath, path)) {
			return true;
		}
	}
	return false;
}

static bool IoIsRootPath(const std::string &path) {
	return path.empty() || path == "/";
}

// The error codes for Remove, Mkdir and Rmdir are from ms0: (pspautotests io/file/file). Working
// them out here keeps them from depending on what the host's file calls allow.
static u32 sceIoRemove(const char *filename) {
	IFileSystem *sys;
	std::string path;
	if (!IoMapPath(filename, &sys, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_NODEV, "no such device");
	}
	const PSPFileInfo info = sys->GetFileInfo(path);
	if (!info.exists) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND), "file removed", 100);
	}
	if (info.type == FILETYPE_DIRECTORY || IoIsFileOpen(sys, path)) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_NO_PERM), "file removed", 100);
	}

	if (!pspFileSystem.RemoveFile(filename)) {
		// The host refused (read-only, locked by another program). Not a case the PSP has.
		return hleDelayResult(hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_NO_PERM, "host delete failed"), "file removed", 100);
	}
	// TODO: This timing isn't necessarily accurate, low end for now.
	return hleDelayResult(hleLogDebug(Log::sceIo, 0), "file removed", 100);
}

static u32 sceIoMkdir(const char *dirname, int mode) {
	IFileSystem *sys;
	std::string path;
	if (!IoMapPath(dirname, &sys, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_NODEV, "no such device");
	}
	if (IoIsRootPath(path)) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT), "mkdir", 1000);
	}
	if (sys->GetFileInfo(path).exists) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_ALREADY_EXISTS), "mkdir", 1000);
	}
	const size_t slash = path.find_last_of('/');
	if (slash != std::string::npos && slash != 0) {
		const PSPFileInfo parent = sys->GetFileInfo(path.substr(0, slash));
		if (!parent.exists || parent.type != FILETYPE_DIRECTORY) {
			return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND), "mkdir", 1000);
		}
	}

	// TODO: Improve timing.
	if (pspFileSystem.MkDir(dirname))
		return hleDelayResult(hleLogDebug(Log::sceIo, 0), "mkdir", 1000);
	else
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_ALREADY_EXISTS), "mkdir", 1000);
}

static u32 sceIoRmdir(const char *dirname) {
	IFileSystem *sys;
	std::string path;
	if (!IoMapPath(dirname, &sys, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_NODEV, "no such device");
	}
	const PSPFileInfo info = sys->GetFileInfo(path);
	if (!info.exists) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND), "rmdir", 1000);
	}
	bool empty = true;
	if (info.type == FILETYPE_DIRECTORY) {
		for (const PSPFileInfo &entry : sys->GetDirListing(path)) {
			if (entry.name != "." && entry.name != "..") {
				empty = false;
				break;
			}
		}
	}
	// A file and a directory that isn't empty fail the same way.
	if (info.type != FILETYPE_DIRECTORY || !empty) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_NO_PERM), "rmdir", 1000);
	}

	// TODO: Improve timing.
	if (pspFileSystem.RmDir(dirname))
		return hleDelayResult(hleLogDebug(Log::sceIo, 0), "rmdir", 1000);
	else
		return hleDelayResult(hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND), "rmdir", 1000);
}

static u32 sceIoSync(const char *devicename, int flag) {
	return hleLogDebug(Log::sceIo, 0);
}

struct DeviceSize {
	u32_le maxClusters;
	u32_le freeClusters;
	u32_le maxSectors;
	u32_le sectorSize;
	u32_le sectorCount;
};

static u32 IoOpenFatSearch(u32 argAddr, int argLen);
static u32 IoGetstatFatComponentPath(u32 argAddr, int argLen);
static u32 IoOpenFatComponentPath(u32 argAddr, int argLen);
static u32 IoMkdirFatComponentPath(u32 argAddr, int argLen);
static u32 IoRemoveFatComponentPath(u32 argAddr, int argLen);
static u32 IoChstatFatComponentPath(u32 argAddr, int argLen);
static u32 IoRenameFullPaths(u32 argAddr, int argLen);

// Devctl 0x02425856: sets the code page for 8.3 names. From fatms.prx (6.61), which passes the
// word to sceCodepage_driver_b0ae63aa. The XMB sets it at boot and from System Settings >
// Character Set. We keep host file names, so there's nothing to do.
static u32 IoSetFatCodepage(u32 argAddr, int argLen) {
	if (!Memory::IsValid4AlignedAddress(argAddr) || argLen != 4) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
	}
	return hleLogDebug(Log::sceIo, 0, "set code page %d", Memory::ReadUnchecked_U32(argAddr));
}

// iofilemgr.prx's sceIoDevctl (6.61, 08001a18) refuses a command with bit 15 set from user mode,
// with ILLEGAL_PERM (pspautotests io/fatmsdevctl, fatms0: 0x0240D81E). Only checked for the
// commands that call this, in case we misjudge a VSH caller's mode.
static bool IoDevctlNeedsKernel(int cmd) {
	return (cmd & 0x8000) != 0 && !hleIsKernelMode() && !__KernelCurThreadIsKernelMode();
}

// usbpspcm.prx (6.61), devctl handler at 08002d5c: 0x03415001 registers a thread with the PS3
// connectivity driver and 0x03415002 unregisters it (both run 080022bc). The argument is the
// thread's UID. The driver also starts a thread of its own on register, and on unregister
// terminates both; we don't terminate the game's thread. Not recorded on hardware: the device only
// appears once sceUsbStart("USBPSPCommunicationDriver") succeeds, and it doesn't with PSPLink on
// the bus.
static u32 IoUsbPspcmRegisterThread(bool doRegister, u32 argAddr, int argLen) {
	if (argLen < 4 || !Memory::IsValid4AlignedAddress(argAddr)) {
		return hleLogError(Log::sceIo, SCE_ERROR_USBPSPCM_INVALID_PARAMS, "bad args");
	}
	const SceUID threadID = (SceUID)Memory::ReadUnchecked_U32(argAddr);
	u32 error;
	if (!kernelObjects.Get<PSPThread>(threadID, error)) {
		return hleLogError(Log::sceIo, SCE_ERROR_USBPSPCM_INVALID_PARAMS, "not a thread: %d", threadID);
	}
	if (doRegister) {
		if (g_usbPspcmThread > 0) {
			return hleLogError(Log::sceIo, SCE_ERROR_USBPSPCM_ALREADY_REGISTERED);
		}
		g_usbPspcmThread = threadID;
		return hleLogDebug(Log::sceIo, 0, "registered thread %d", threadID);
	}
	if (g_usbPspcmThread < 0) {
		return hleLogError(Log::sceIo, SCE_ERROR_USBPSPCM_NOT_REGISTERED);
	}
	if (g_usbPspcmThread != threadID) {
		return hleLogError(Log::sceIo, SCE_ERROR_USBPSPCM_INVALID_PARAMS, "thread %d isn't registered", threadID);
	}
	g_usbPspcmThread = -1;
	return hleLogDebug(Log::sceIo, 0, "unregistered thread %d", threadID);
}

static u32 sceIoDevctl(const char *name, int cmd, u32 argAddr, int argLen, u32 outPtr, int outLen) {
	if (strcmp(name, "emulator:")) {
		DEBUG_LOG(Log::sceIo,"sceIoDevctl(\"%s\", %08x, %08x, %i, %08x, %i)", name, cmd, argAddr, argLen, outPtr, outLen);
	}

	// The memory stick's raw device (see sceIoIoctl). 0x02125802 is the stick's type code, from
	// msstor.prx's devctl handler (6.61, 08002988): a PSP with its stick answers 0x40 (pspautotests
	// io/msstor/msstor), which the VSH's Saved Data Utility checks against 0x11 and 0x41.
	// 0x02125801 copies 5 bytes of the stick's state (08002920), which we don't know; only its size
	// check is here.
	if (startsWithNoCase(name, "msstor") && cmd == 0x02125801 && (!Memory::IsValidRange(outPtr, 5) || outLen < 5)) {
		return hleLogError(Log::sceIo, SCE_ERROR_MSSTOR_BAD_PARAMS, "bad output buffer");
	}
	if (startsWithNoCase(name, "msstor") && cmd == 0x02125802) {
		if (!Memory::IsValidRange(outPtr, 4) || outLen < 4) {
			return hleLogError(Log::sceIo, SCE_ERROR_MSSTOR_BAD_PARAMS, "bad output buffer");
		}
		Memory::WriteUnchecked_U32(0x40, outPtr);
		return hleLogDebug(Log::sceIo, 0, "stick type 40");
	}

	// UMD checks
	switch (cmd) {
	case 0x01E18030:
		// Check whether the disc's region matches the console's. Unusually, the answer is the
		// return value rather than something written to outPtr: 1 matches, 0 doesn't. We have no
		// notion of a region-locked disc - anything PPSSPP can load is something it should run -
		// so this always matches. Leaving it unimplemented made the VSH open with "This disc
		// cannot be started. The region code is not correct."
		if (argLen >= 16) {
			return hleLogDebug(Log::sceIo, 1, "region matches");
		} else {
			return hleLogError(Log::sceIo, -1, "bad params");
		}
		break;
	case 0x01F20001:
		// Get UMD disc type
		if (Memory::IsValid4AlignedRange(outPtr, 8) && outLen >= 8) {
			// What's on the disc, or none in an empty drive (as JPCSP answers without a disc).
			Memory::WriteUnchecked_U32(__UmdDiscType(), outPtr + 4);
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F20002:  
		// Get UMD current LBA
		if (Memory::IsValid4AlignedRange(outPtr, 4) && outLen >= 4) {
			Memory::WriteUnchecked_U32(0x10, outPtr);  // Assume first sector
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F20003:
		if (Memory::IsValid4AlignedRange(argAddr, 4) && argLen >= 4 && Memory::IsValid4AlignedRange(outPtr, 4) && outLen >= 4) {
			PSPFileInfo info = pspFileSystem.GetFileInfo("umd1:");
			Memory::WriteUnchecked_U32((u32) (info.size) - 1, outPtr);
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F100A3:  
		// Seek UMD disc (raw)
		if (Memory::IsValidAddress(argAddr) && argLen >= 4) {
			return hleDelayResult(hleLogDebug(Log::sceIo, 0), "dev seek", 100);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F100A4:  
		// Prepare UMD data into cache.
		if (Memory::IsValidAddress(argAddr) && argLen >= 4) {
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F300A5:  
		// Prepare UMD data into cache and get status
		if (Memory::IsValidAddress(argAddr) && argLen >= 4) {
			if (Memory::IsValid4AlignedAddress(outPtr)) {
				Memory::WriteUnchecked_U32(1, outPtr); // Status (unitary index of the requested read, greater or equal to 1)
			} else {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS, "bad outptr");
			}
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F300A7:
		// Wait for the UMD data cache thread
		if (Memory::IsValidAddress(argAddr) && argLen >= 4) {
			// TODO : 
			// Place the calling thread in wait state
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F300A8:
		// Poll the UMD data cache thread
		if (Memory::IsValidAddress(argAddr) && argLen >= 4) {
			// 0 - UMD data cache thread has finished
			// 0x10 - UMD data cache thread is waiting
			// 0x20 - UMD data cache thread is running
			return hleLogDebug(Log::sceIo, 0); // Return finished
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F300A9:
		// Cancel the UMD data cache thread
		if (Memory::IsValidAddress(argAddr) && argLen >= 4) {
			// TODO :
			// Wake up the thread waiting for the UMD data cache handling.
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
		}
		break;
	case 0x01F100A6:
		// The UMD file seek ioctl (see sceIoIoctl), sent to the device. LocoRoco does this on umd1:
		// with a 4-byte argument and runs fine with a 0, so don't report it.
		return hleLogWarning(Log::sceIo, 0, "UNIMPL sceIoDevctl(\"%s\", %08x, %08x, %i, %08x, %i)", name, cmd, argAddr, argLen, outPtr, outLen);
	// TODO: What do these do?  Seem to require a u32 in, no output.
	case 0x01F100A8:
	case 0x01F100A9:
		return hleReportError(Log::sceIo, 0, "UNIMPL sceIoDevctl(\"%s\", %08x, %08x, %i, %08x, %i)", name, cmd, argAddr, argLen, outPtr, outLen);
	}

	// loadexec asks the boot device whether LoadExec may run from it: 0x00208811 for a UMD boot,
	// 0x00208813 from the memory stick. umd9660.prx (2.81, 08000cb0) returns 0 for 0x00208810 and
	// 0x00208811 without looking at the arguments.
	if (!strcmp(name, "disc0:") && (cmd == 0x00208810 || cmd == 0x00208811)) {
		if (IoDevctlNeedsKernel(cmd)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_PERM);
		}
		return hleLogDebug(Log::sceIo, 0);
	}

	// lfatfs.prx (6.61, 08003178) flushes the flash FAT for 0x00005802 without reading the
	// arguments. registry.prx sends it to flashfat1: after writing. Returns 0 on flashfat0: and
	// flashfat1: (pspautotests io/xmbdevctl).
	if (startsWithNoCase(name, "flashfat") && cmd == 0x00005802) {
		return hleLogDebug(Log::sceIo, 0, "flush");
	}

	// The PSP Go's internal storage. The 6.x XMB asks it for free space on any model, and a PSP that
	// isn't a Go has no such device (pspautotests io/xmbdevctl). We don't emulate a Go.
	if (!strcmp(name, "ef0:")) {
		return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_NODEV, "no ef0:");
	}

	if (!strcmp(name, "usbpspcm:") && (cmd == 0x03415001 || cmd == 0x03415002)) {
		return IoUsbPspcmRegisterThread(cmd == 0x03415001, argAddr, argLen);
	}

	// This should really send it on to a FileSystem implementation instead.

	if (!strcmp(name, "mscmhc0:") || !strcmp(name, "ms0:") || !strcmp(name, "memstick:"))
	{
		// MemoryStick checks
		switch (cmd) {
		case 0x02025801:	
			// Check the MemoryStick's driver status (mscmhc0: only.)
			if (Memory::IsValidRange(outPtr, 4) && outLen >= 4) {
				if (MemoryStick_State() == PSP_MEMORYSTICK_STATE_INSERTED) {
					// 1 = not inserted (ready), 4 = inserted
					Memory::WriteUnchecked_U32(PSP_MEMORYSTICK_STATE_DEVICE_INSERTED, outPtr);
				} else {
					Memory::WriteUnchecked_U32(PSP_MEMORYSTICK_STATE_DRIVER_READY, outPtr);
				}
				return hleLogDebug(Log::sceIo, 0);
			} else {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			break;
		case 0x02015804:
			// Register MemoryStick's insert/eject callback (mscmhc0)
			if (Memory::IsValid4AlignedAddress(argAddr) && outPtr == 0 && argLen >= 4) {
				u32 cbId = Memory::ReadUnchecked_U32(argAddr);
				int type = -1;
				kernelObjects.GetIDType(cbId, &type);

				if (memStickCallbacks.size() < 32 && type == SCE_KERNEL_TMID_Callback) {
					memStickCallbacks.push_back(cbId);
					if (MemoryStick_State() == PSP_MEMORYSTICK_STATE_INSERTED) {
						// Only fired immediately if the card is currently inserted.
						// Values observed:
						//  * 1 = Memory stick inserted
						//  * 2 = Memory stick removed
						//  * 4 = Memory stick mounting? (followed by a 1 about 500ms later)
						DEBUG_LOG(Log::sceIo, "sceIoDevctl: Memstick callback %i registered, notifying immediately", cbId);
						__KernelNotifyCallback(cbId, MemoryStick_State());
					} else {
						DEBUG_LOG(Log::sceIo, "sceIoDevctl: Memstick callback %i registered", cbId);
					}
					return hleNoLog(0);
				} else {
					return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
				}
			} else {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			break;
		case 0x02015805:	
			// Unregister MemoryStick's insert/eject callback (mscmhc0)
			if (Memory::IsValid4AlignedAddress(argAddr) && argLen >= 4) {
				SceUID cbId = Memory::ReadUnchecked_U32(argAddr);
				size_t slot = (size_t)-1;
				// We want to only remove one at a time.
				for (size_t i = 0; i < memStickCallbacks.size(); ++i) {
					if (memStickCallbacks[i] == cbId) {
						slot = i;
						break;
					}
				}

				if (slot != (size_t)-1) {
					memStickCallbacks.erase(memStickCallbacks.begin() + slot);
					return hleLogDebug(Log::sceIo, 0, "sceIoDevctl: Unregistered memstick callback %i", cbId);
				} else {
					return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
				}
			} else {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			break;
		case 0x02025806:	
			// Check if the device is inserted (mscmhc0)
			if (Memory::IsValid4AlignedAddress(outPtr) && outLen >= 4) {
				// 1 = Inserted.
				// 2 = Not inserted.
				Memory::WriteUnchecked_U32(MemoryStick_State(), outPtr);
				return hleLogDebug(Log::sceIo, 0);
			} else {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			break;
		case 0x02425818:  
			// Get MS capacity (fatms0).
			if (MemoryStick_State() != PSP_MEMORYSTICK_STATE_INSERTED) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_DEVICE_NOT_FOUND);
			}
			// TODO: Pretend we have a 2GB memory stick?  Should we check MemoryStick_FreeSpace?
			if (Memory::IsValidRange(argAddr, 4) && argLen >= 4) {  // NOTE: not outPtr
				u32 pointer = Memory::ReadUnchecked_U32(argAddr);
				u32 sectorSize = 0x200;
				u32 memStickSectorSize = 32 * 1024;
				u32 sectorCount = memStickSectorSize / sectorSize;
				
				u64 freeSize = FAKE_FREE_SPACE;

				auto deviceSize = PSPPointer<DeviceSize>::Create(pointer);
				if (deviceSize.IsValid()) {
					deviceSize->maxClusters = (u32)((freeSize * 95 / 100) / (sectorSize * sectorCount));
					deviceSize->freeClusters = deviceSize->maxClusters;
					deviceSize->maxSectors = deviceSize->maxClusters;
					deviceSize->sectorSize = sectorSize;
					deviceSize->sectorCount = sectorCount;
					deviceSize.NotifyWrite("ms0:02425818");
				}

				return hleLogDebug(Log::sceIo, 0);
			} else {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			break;
		case 0x02425824:
			// Check if write protected
			if (MemoryStick_State() != PSP_MEMORYSTICK_STATE_INSERTED) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_DEVICE_NOT_FOUND);
			}
			if (Memory::IsValidRange(outPtr, 4) && outLen == 4) {
				Memory::WriteUnchecked_U32(0, outPtr);
				return hleLogDebug(Log::sceIo, 0);
			} else {
				return hleLogError(Log::sceIo, -1, "Failed 0x02425824 fat");
			}
			break;
		case 0x02425856:
			return IoSetFatCodepage(argAddr, argLen);
		case 0x02415864:
			// Directory search, used by the VSH media browsers before 3.80.
			return IoOpenFatSearch(argAddr, argLen);
		case 0x02435865:
			// Getstat, with the path given the same way as 0x02415864.
			return IoGetstatFatComponentPath(argAddr, argLen);
		case 0x02435860:
			// Open, with the path given the same way as 0x02415864.
			return IoOpenFatComponentPath(argAddr, argLen);
		case 0x02415862:
			// Mkdir, with the path given the same way as 0x02415864.
			return IoMkdirFatComponentPath(argAddr, argLen);
		case 0x02435861:
			// Remove, with the path given the same way as 0x02415864.
			return IoRemoveFatComponentPath(argAddr, argLen);
		case 0x02435867:
			// Chstat, with the path given the same way as 0x02415864.
			return IoChstatFatComponentPath(argAddr, argLen);
		case 0x02415830:
			return IoRenameFullPaths(argAddr, argLen);
		case 0x0201580B:
		{
			// mscmhc0: only. { u32 values[4], u32 mask }, where mask bit i stores values[i] in the
			// driver (a negative mask stores all four). They're counters, probably errors or retries.
			if (strcmp(name, "mscmhc0:")) {
				break;
			}
			if (!Memory::IsValidRange(argAddr, 20) || argLen < 20) {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			const u32 mask = Memory::ReadUnchecked_U32(argAddr + 16);
			for (int i = 0; i < 4; i++) {
				if ((s32)mask < 0 || (mask & (1 << i))) {
					g_mscmhcCounters[i] = Memory::ReadUnchecked_U32(argAddr + i * 4);
				}
			}
			return hleLogDebug(Log::sceIo, 0, "mask %08x", mask);
		}
		case 0x0202580A:
			// mscmhc0: only. Reads back the four counters 0x0201580B sets (msstor.prx 6.61, case at
			// 0800dbf4). Fails unless outLen >= 16 and the output pointer is non-NULL.
			if (strcmp(name, "mscmhc0:")) {
				break;
			}
			if (!Memory::IsValidRange(outPtr, 16) || outLen < 16) {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			for (int i = 0; i < 4; i++) {
				Memory::WriteUnchecked_U32(g_mscmhcCounters[i], outPtr + i * 4);
			}
			NotifyMemInfo(MemBlockFlags::WRITE, outPtr, 16, "ms0:0202580A");
			return hleLogDebug(Log::sceIo, 0);
		}
	}

	if (!strcmp(name, "fatmsOem0:")) {
		// From fatmsmod.prx (1.50): 0x02405852 stores a word in the driver and 0x02405853 reads it
		// back into the argument. Probably the OEM code page for 8.3 names (the 1.50 VSH sets it
		// at boot). We don't use it.
		switch (cmd) {
		case 0x02405852:
			if (!Memory::IsValid4AlignedAddress(argAddr) || argLen < 4) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			}
			g_fatmsOemValue = Memory::ReadUnchecked_U32(argAddr);
			return hleLogDebug(Log::sceIo, 0, "set %d", g_fatmsOemValue);
		case 0x02405853:
			if (!Memory::IsValid4AlignedAddress(argAddr) || argLen < 4) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			}
			Memory::WriteUnchecked_U32(g_fatmsOemValue, argAddr);
			return hleLogDebug(Log::sceIo, 0, "get %d", g_fatmsOemValue);
		}
	}

	if (!strcmp(name, "fatms0:"))
	{
		switch (cmd) {
		case 0x02425856:
			return IoSetFatCodepage(argAddr, argLen);
		case 0x0240d81e:
			// Invalidate the driver's file table cache. We have none.
			if (IoDevctlNeedsKernel(cmd)) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_PERM);
			}
			return hleLogDebug(Log::sceIo, 0);
		case 0x0241d813:
			// sysconf_plugin and update_plugin (6.61) send it through vshbridge, with a pointer to
			// an empty string. fatms.prx (6.61, 08006e80) passes the string's first character to the
			// storage driver, then a second driver call; not traced further. Kernel only
			// (pspautotests io/xmbdevctl).
			if (IoDevctlNeedsKernel(cmd)) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_PERM);
			}
			if (argLen < 4 || !Memory::IsValid4AlignedAddress(argAddr) || !Memory::ReadUnchecked_U32(argAddr)) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
			}
			return hleLogDebug(Log::sceIo, 0);
		case 0x02415830:
			return IoRenameFullPaths(argAddr, argLen);
		case 0x02415821:
			// MScmRegisterMSInsertEjectCallback
			if (Memory::IsValidRange(argAddr, argLen) && argLen >= 4) {
				u32 cbId = Memory::ReadUnchecked_U32(argAddr);
				int type = -1;
				kernelObjects.GetIDType(cbId, &type);

				if (memStickFatCallbacks.size() < 32 && type == SCE_KERNEL_TMID_Callback) {
					memStickFatCallbacks.push_back(cbId);
					if (MemoryStick_State() == PSP_MEMORYSTICK_STATE_INSERTED) {
						// Only fired immediately if the card is currently inserted.
						// Values observed:
						//  * 1 = Memory stick inserted
						//  * 2 = Memory stick removed
						DEBUG_LOG(Log::sceIo, "sceIoDevCtl: Memstick FAT callback %i registered, notifying immediately", cbId);
						__KernelNotifyCallback(cbId, MemoryStick_FatState());
					} else {
						DEBUG_LOG(Log::sceIo, "sceIoDevCtl: Memstick FAT callback %i registered", cbId);
					}
					return hleNoLog(0);
				} else {
					return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
				}
			} else {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			}
			break;
		case 0x02415822:
			// MScmUnregisterMSInsertEjectCallback
			if (Memory::IsValidRange(argAddr,4 ) && argLen >= 4) {
				SceUID cbId = Memory::ReadUnchecked_U32(argAddr);
				size_t slot = (size_t)-1;
				// We want to only remove one at a time.
				for (size_t i = 0; i < memStickFatCallbacks.size(); ++i) {
					if (memStickFatCallbacks[i] == cbId) {
						slot = i;
						break;
					}
				}

				if (slot != (size_t)-1) {
					memStickFatCallbacks.erase(memStickFatCallbacks.begin() + slot);
					DEBUG_LOG(Log::sceIo, "sceIoDevCtl: Unregistered memstick FAT callback %i", cbId);
					return hleLogDebug(Log::sceIo, 0);
				} else {
					return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
				}
			}
			break;
		case 0x02415823:  
			// Set FAT as enabled
			if (Memory::IsValidRange(argAddr, 4) && argLen == 4) {
				MemoryStick_SetFatState((MemStickFatState)Memory::ReadUnchecked_U32(argAddr));
				return hleLogDebug(Log::sceIo, 0);
			} else {
				return hleLogError(Log::sceIo, -1, "Failed 0x02415823 fat");
			}
			break;
		case 0x02425823:  
			// Check if FAT enabled
			// If the values added together are >= 0x80000000, or less than outPtr, invalid address.
			if (((int)outPtr + outLen) < (int)outPtr) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "sceIoDevctl: fatms0: 0x02425823 command, bad address");
			} else if (!Memory::IsValidRange(outPtr, 4)) {
				// Technically, only checks for NULL, crashes for many bad addresses.
				ERROR_LOG(Log::sceIo, "sceIoDevctl: ");
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "fatms0: 0x02425823 command, no output address");
			} else {
				// Does not care about outLen, even if it's 0.
				// Note: writes 1 when inserted, 0 when not inserted.
				Memory::WriteUnchecked_U32(MemoryStick_FatState(), outPtr);
				return hleDelayResult(hleLogDebug(Log::sceIo, 0), "check fat state", cyclesToUs(23500));
			}
			break;
		case 0x02425824:  
			// Check if write protected
			if (MemoryStick_State() != PSP_MEMORYSTICK_STATE_INSERTED) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_DEVICE_NOT_FOUND);
			}
			if (Memory::IsValidRange(outPtr, 4) && outLen == 4) {
				Memory::WriteUnchecked_U32(0, outPtr);
				return hleLogDebug(Log::sceIo, 0);
			} else {
				return hleLogError(Log::sceIo, -1, "Failed 0x02425824 fat");
			}
			break;
		case 0x02425818:  
			// Get MS capacity (fatms0).
			if (MemoryStick_State() != PSP_MEMORYSTICK_STATE_INSERTED) {
				return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_DEVICE_NOT_FOUND);
			}
			// TODO: Pretend we have a 2GB memory stick?  Should we check MemoryStick_FreeSpace?
			if (Memory::IsValidRange(argAddr, 4) && argLen >= 4) {  // NOTE: not outPtr
				u32 pointer = Memory::ReadUnchecked_U32(argAddr);
				u32 sectorSize = 0x200;
				u32 memStickSectorSize = 32 * 1024;
				u32 sectorCount = memStickSectorSize / sectorSize;
				u64 freeSize = FAKE_FREE_SPACE;

				auto deviceSize = PSPPointer<DeviceSize>::Create(pointer);
				if (deviceSize.IsValid()) {
					deviceSize->maxClusters = (u32)((freeSize  * 95 / 100) / (sectorSize * sectorCount));
					deviceSize->freeClusters = deviceSize->maxClusters;
					deviceSize->maxSectors = deviceSize->maxClusters;
					deviceSize->sectorSize = sectorSize;
					deviceSize->sectorCount = sectorCount;
					deviceSize.NotifyWrite("fatms0:02425818");
				}
				return hleLogDebug(Log::sceIo, 0);
			} else {
				return hleLogError(Log::sceIo, SCE_ERROR_MEMSTICK_DEVCTL_BAD_PARAMS);
			}
			break;
		}
	}

	if (!strcmp(name, "kemulator:") || !strcmp(name, "emulator:")) {
		// Emulator special tricks!
		
		enum {
			EMULATOR_DEVCTL__GET_HAS_DISPLAY = 1,
			EMULATOR_DEVCTL__SEND_OUTPUT,
			EMULATOR_DEVCTL__IS_EMULATOR,
			EMULATOR_DEVCTL__VERIFY_STATE,

			EMULATOR_DEVCTL__EMIT_SCREENSHOT = 0x20,
			
			EMULATOR_DEVCTL__TOGGLE_FASTFORWARD = 0x30,
			EMULATOR_DEVCTL__GET_ASPECT_RATIO,
			EMULATOR_DEVCTL__GET_SCALE,
			EMULATOR_DEVCTL__GET_AXIS,
			EMULATOR_DEVCTL__GET_VKEY,
		};

		switch (cmd) {
		case EMULATOR_DEVCTL__GET_HAS_DISPLAY:
			if (Memory::IsValidRange(outPtr, 4))
				Memory::WriteUnchecked_U32(PSP_CoreParameter().headLess ? 0 : 1, outPtr);
			return hleLogDebug(Log::sceIo, 0);
		case EMULATOR_DEVCTL__SEND_OUTPUT:
			if (Memory::IsValidRange(argAddr, argLen)) {
				std::string data(Memory::GetCharPointerUnchecked(argAddr), argLen);
				Core_SendDebugOutput(LogLevel::LINFO, data);
				if (PSP_CoreParameter().collectDebugOutput)
					*PSP_CoreParameter().collectDebugOutput += data;
			}
			return hleNoLog(0);
		case EMULATOR_DEVCTL__IS_EMULATOR:
			if (Memory::IsValidRange(outPtr, 4))
				Memory::WriteUnchecked_U32(1, outPtr);
			return hleLogDebug(Log::sceIo, 0);
		case EMULATOR_DEVCTL__VERIFY_STATE:
			// Note that this is async, and makes sure the save state matches up.
			SaveState::Verify();
			// TODO: Maybe save/load to a file just to be sure?
			return hleLogDebug(Log::sceIo, 0);

		case EMULATOR_DEVCTL__EMIT_SCREENSHOT:
		{
			// TODO: Add a high-res path for screenshots, and maybe a way to specify the filename.
			// TODO: Convert based on pixel format / mode / something?
			DebugScreenshotDesc desc;
			PSPPointer<u8> topaddr;
			__DisplayGetFramebuf(&topaddr, &desc.stride, &desc.format, 0);
			desc.data = &topaddr[0];
			desc.height = 272;
			Core_SendDebugScreenshot(desc);
			return hleLogDebug(Log::sceIo, 0);
		}
		case EMULATOR_DEVCTL__TOGGLE_FASTFORWARD:
			if (argAddr)
				PSP_CoreParameter().fastForward = true;
			else
				PSP_CoreParameter().fastForward = false;
			return hleLogDebug(Log::sceIo, 0);
		case EMULATOR_DEVCTL__GET_ASPECT_RATIO:
			// NOTE: This currently only works correctly in landscape mode!
			if (Memory::IsValidRange(outPtr, 4)) {
				// TODO: Share code with CalculateDisplayOutputRect to take a few more things into account.
				// I have a planned further refactoring.
				float ar;
				if (g_Config.displayLayoutLandscape.bDisplayStretch) {
					ar = (float)g_display.dp_xres / (float)g_display.dp_yres;
				} else {
					ar = g_Config.displayLayoutLandscape.fDisplayAspectRatio * (480.0f / 272.0f);
				}
				Memory::WriteUnchecked_Float(ar, outPtr);
			}
			return hleLogDebug(Log::sceIo, 0);
		case EMULATOR_DEVCTL__GET_SCALE:
			// NOTE: This currently only works correctly in landscape mode!
			if (Memory::IsValidRange(outPtr, 4)) {
				// TODO: Maybe do something more sophisticated taking the longest side and screen rotation
				// into account, etc.
				float scale = (float)g_display.dp_xres * g_Config.displayLayoutLandscape.fDisplayScale / 480.0f;
				Memory::WriteUnchecked_Float(scale, outPtr);
			}
			return hleLogDebug(Log::sceIo, 0);
		case EMULATOR_DEVCTL__GET_AXIS:
			if (Memory::IsValidRange(outPtr, 4) && (argAddr >= 0 && argAddr < JOYSTICK_AXIS_MAX)) {
				Memory::WriteUnchecked_Float(HLEPlugins::PluginDataAxis[argAddr], outPtr);
			}
			return hleLogDebug(Log::sceIo, 0);
		case EMULATOR_DEVCTL__GET_VKEY:
			if (Memory::IsValidAddress(outPtr) && (argAddr >= 0 && argAddr < NKCODE_MAX)) {
				Memory::WriteUnchecked_U8(HLEPlugins::GetKey(argAddr), outPtr);
			}
			return hleLogDebug(Log::sceIo, 0);
		}

		return hleLogError(Log::sceIo, 0, "UNKNOWN PARAMETERS");
	}

	//089c6d1c weird branch
	/*
	089c6bdc ]: HLE: sceKernelCreateCallback(name= MemoryStick Detection ,entry= 089c7484 ) (z_un_089c6bc4)
	089c6c40 ]: HLE: sceKernelCreateCallback(name= MemoryStick Assignment ,entry= 089c7534 ) (z_un_089c6bc4)
	*/
	// Keeping this report intact
	ERROR_LOG_REPORT(Log::sceIo, "UNIMPL sceIoDevctl(\"%s\", %08x, %08x, %i, %08x, %i)", name, cmd, argAddr, argLen, outPtr, outLen);
	return hleNoLog(SCE_KERNEL_ERROR_UNSUP);
}

static bool IoPathHasWildcard(const char *path) {
	return path && strpbrk(path, "*?") != nullptr;
}

// move: 'to' is a full path, which may be in another directory. Otherwise, only its last component
// counts, and the file stays in its directory.
static u32 IoRename(const char *from, const char *to, bool move) {
	// TODO: Timing isn't terribly accurate.

	// sceIoRename doesn't expand wildcards, it refuses them - in either path, and before it
	// looks at whether anything is actually there.
	if (IoPathHasWildcard(from) || IoPathHasWildcard(to)) {
		return hleDelayResult(hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "wildcard in path"), "file renamed", 1000);
	}

	if (!pspFileSystem.GetFileInfo(from).exists)
		return hleDelayResult(hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND), "file renamed", 1000);

	// The PSP won't rename onto something that already exists, and renaming a file onto itself
	// counts. Host rename() would happily replace the destination. For a plain rename that's the
	// new name in the old file's directory, wherever 'to' points (pspautotests io/fatmsdevctl).
	// Another device is refused further down, as XDEV.
	std::string dest = to;
	const char *fromColon = strchr(from, ':');
	const char *toColon = strchr(to, ':');
	const bool sameDevice = !toColon || (fromColon && toColon - to == fromColon - from && !strncmp(from, to, toColon - to));
	if (!move && sameDevice) {
		const char *fromSlash = strrchr(from, '/');
		const char *toSlash = strrchr(to, '/');
		if (fromSlash) {
			dest = std::string(from, fromSlash + 1 - from) + (toSlash ? toSlash + 1 : to);
		}
	}
	if (pspFileSystem.GetFileInfo(dest).exists)
		return hleDelayResult(hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_ALREADY_EXISTS, "destination exists"), "file renamed", 1000);

	int result = move ? pspFileSystem.MoveFileToPath(from, to) : pspFileSystem.RenameFile(from, to);
	if (result == (int)SCE_KERNEL_ERROR_XDEV) {
		// Renaming across devices is refused up front, without the wait the other errors take.
		return hleLogError(Log::sceIo, result, "cannot rename across devices");
	}
	if (result < 0)
		WARN_LOG(Log::sceIo, "Could not move %s to %s", from, to);
	return hleDelayResult(hleLogDebug(Log::sceIo, result), "file renamed", 1000);
}

static u32 sceIoRename(const char *from, const char *to) {
	return IoRename(from, to, false);
}

// sceIoDevctl("ms0:", 0x02415830): a rename that takes the new name as a full path, so it can move
// the file to another directory. The argument is { const char *oldPath, const char *newPath }, both
// on the device. From fatms.prx (6.61, 08007108) and fatmsmod.prx (2.81, case at 08002dd4), which
// resolve both paths, where sceIoRename resolves only the old one and keeps the new name in its
// directory. The 6.61 XMB uses it, from dd_helper and the file browsers. It moves directories too,
// and refuses an existing destination (pspautotests io/fatmsdevctl).
static u32 IoRenameFullPaths(u32 argAddr, int argLen) {
	if (argLen < 8 || !Memory::IsValid4AlignedRange(argAddr, 8)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const u32 oldAddr = Memory::ReadUnchecked_U32(argAddr);
	const u32 newAddr = Memory::ReadUnchecked_U32(argAddr + 4);
	if (!oldAddr || !newAddr || !Memory::IsValidNullTerminatedString(oldAddr) || !Memory::IsValidNullTerminatedString(newAddr)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad path");
	}
	const char *oldPath = Memory::GetCharPointerUnchecked(oldAddr);
	const char *newPath = Memory::GetCharPointerUnchecked(newAddr);
	// The paths are on the device: "ms0:/PSP/..." is refused (pspautotests io/fatmsdevctl).
	if (strchr(oldPath, ':') || strchr(newPath, ':')) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "device in path");
	}
	const std::string from = std::string("ms0:") + oldPath;
	const std::string to = std::string("ms0:") + newPath;
	return IoRename(from.c_str(), to.c_str(), true);
}

static u32 sceIoChdir(const char *dirname) {
	return hleLogDebug(Log::sceIo, pspFileSystem.ChDir(dirname));
}

static int sceIoChangeAsyncPriority(int id, int priority) {
	// priority = -1 is valid,means the current thread'priority
	if (priority != -1 && (priority < 0x08 || priority > 0x77)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_PRIORITY, "illegal priority %d", priority);
	}

	if (id == -1) {
		asyncDefaultPriority = priority;
		return hleLogDebug(Log::sceIo, 0);
	}

	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (!f) {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}

	// From SDK 4.02, -1 stays -1 and the thread takes on each submitter's priority (pspautotests io/async/async).
	const bool inherit = priority == -1 && sceKernelGetCompiledSdkVersion() >= 0x04020000;
	if (asyncThreads[id] && !asyncThreads[id]->Stopped() && !inherit) {
		if (priority == -1) {
			priority = KernelCurThreadPriority();
		}
		asyncThreads[id]->ChangePriority(priority);
	}

	asyncParams[id].priority = priority;
	return hleLogDebug(Log::sceIo, 0);
}

static int sceIoCloseAsync(int id) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (!f) {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}
	if (f->asyncBusy()) {
		return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
	}

	f->closePending = true;

	auto &params = asyncParams[id];
	params.op = IoAsyncOp::CLOSE;
	IoStartAsyncThread(id, f);
	return hleLogDebug(Log::sceIo, 0);
}

static u32 sceIoSetAsyncCallback(int id, u32 clbckId, u32 clbckArg) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		// 0 doesn't clear it (pspautotests io/async/async).
		u32 cbError;
		if (!kernelObjects.Get<PSPCallback>(clbckId, cbError)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_ARGUMENT, "not a callback");
		}
		f->callbackID = clbckId;
		f->callbackArg = clbckArg;
		return hleLogDebug(Log::sceIo, 0);
	} else {
		return hleLogError(Log::sceIo, error);
	}
}

// See notes on timing in sceIoOpen.
static int IoAsyncOpenDelayUs(const FileNode *f, const std::string &filename, int error) {
	IFileSystem *sys = pspFileSystem.GetSystemFromFilename(filename);
	if (!sys) {
		return 80;
	}
	if (error == (int)SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND) {
		return OpenDelayUs(sys->Flags(), false);
	}
	if (sys->DevType(f->handle) & (PSPDevType::BLOCK | PSPDevType::EMU_LBN)) {
		// These are fast to open, no delay or even rescheduling happens.
		return 80;
	}
	return OpenDelayUs(sys->Flags(), true);
}

static u32 sceIoOpenAsync(MIPSState *mips, const char *filename, int flags, int mode) {
	hleEatCycles(18000);
	if (!filename) {
		// Not tested on the PSP.
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "nullptr file not found");
	}

	// TODO: Use an internal method so as not to pollute the log?
	// Intentionally does not work when interrupts disabled.
	if (!__KernelIsDispatchEnabled()) {
		hleCall(ThreadManForUser, u32, sceKernelResumeDispatchThread, 1);
	}

	int error;
	FileNode *f = __IoOpen(error, filename, flags, mode);

	// We have to return an fd here, which may have been destroyed when we reach Wait if it failed.
	if (!f) {
		_assert_(error != 0);
		if (error == SCE_KERNEL_ERROR_NODEV)
			return hleLogError(Log::sceIo, error, "device not found");

		f = new FileNode();
		kernelObjects.Create(f);
		f->handle = -1;
		f->fullpath = filename;
		f->closePending = true;
	}

	// We need an fd even for errors, since it's async.
	int fd = __IoAllocFd(f);
	if (fd < 0) {
		kernelObjects.Destroy<FileNode>(f->GetUID());
		return hleDelayResult(hleLogError(Log::sceIo, fd, "out of fds"), "file opened", 1000);
	}

	auto &params = asyncParams[fd];
	params.op = IoAsyncOp::OPEN;
	params.priority = asyncDefaultPriority;
	params.open.filenameAddr = PARAM(0);
	params.open.flags = flags;
	params.open.mode = mode;
	// The game may reuse the filename buffer before the open runs.
	params.open.delayUs = IoAsyncOpenDelayUs(f, filename, error);
	IoStartAsyncThread(fd, f);

	if (error != 0) {
		f->asyncResult = (s64)error;
		// This is not necessarily an error, a lot of games check for the presence of files and are fine with no.
		return hleLogWarning(Log::sceIo, fd, "file not found");
	}

	f->asyncResult = fd;
	return hleLogDebug(Log::sceIo, fd);
}

// Later SDKs refuse a NULL result pointer before looking at the fd's state (pspautotests io/async/async).
static bool IsMissingAsyncResultAddr(u32 address) {
	return address == 0 && sceKernelGetCompiledSdkVersion() > 0x0506FFFF;
}

static u32 sceIoGetAsyncStat(int id, u32 poll, u32 address) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (__IsInInterrupt()) {
			DEBUG_LOG(Log::sceIo, "%lli = sceIoGetAsyncStat(%i, %i, %08x): illegal context", f->asyncResult, id, poll, address);
			return SCE_KERNEL_ERROR_ILLEGAL_CONTEXT;
		}
		if (IsMissingAsyncResultAddr(address)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "null result pointer");
		}
		if (f->pendingAsyncResult) {
			if (poll) {
				DEBUG_LOG(Log::sceIo, "%lli = sceIoGetAsyncStat(%i, %i, %08x): not ready", f->asyncResult, id, poll, address);
				return 1;
			} else {
				if (!__KernelIsDispatchEnabled()) {
					DEBUG_LOG(Log::sceIo, "%lli = sceIoGetAsyncStat(%i, %i, %08x): dispatch disabled", f->asyncResult, id, poll, address);
					return SCE_KERNEL_ERROR_CAN_NOT_WAIT;
				}

				DEBUG_LOG(Log::sceIo, "%lli = sceIoGetAsyncStat(%i, %i, %08x): waiting", f->asyncResult, id, poll, address);
				f->waitingThreads.push_back(__KernelGetCurThread());
				__KernelWaitCurThread(WAITTYPE_ASYNCIO, f->GetUID(), address, 0, false, "io waited");
			}
		} else if (f->hasAsyncResult) {
			// A ready result is collected even with dispatch disabled (pspautotests io/async/async).
			DEBUG_LOG(Log::sceIo, "%lli = sceIoGetAsyncStat(%i, %i, %08x)", f->asyncResult, id, poll, address);
			if (Memory::IsValid4AlignedRange(address, 8)) {
				Memory::WriteUnchecked_U64((u64)f->asyncResult, address);
			}
			f->hasAsyncResult = false;

			if (f->closePending) {
				__IoFreeFd(id, error);
			}
		} else {
			WARN_LOG(Log::sceIo, "SCE_KERNEL_ERROR_NOASYNC = sceIoGetAsyncStat(%i, %i, %08x)", id, poll, address);
			return SCE_KERNEL_ERROR_NOASYNC;
		}
		return 0; //completed
	} else {
		if (id == 0) {
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_BADF, "ERROR - sceIoGetAsyncStat with invalid id %d", id);
		} else {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "ERROR - sceIoGetAsyncStat with invalid id %d", id);
		}
	}
}

static int sceIoWaitAsync(int id, u32 address) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (__IsInInterrupt()) {
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "illegal context");
		}
		if (IsMissingAsyncResultAddr(address)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "null result pointer");
		}
		if (f->pendingAsyncResult) {
			if (!__KernelIsDispatchEnabled()) {
				return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_CAN_NOT_WAIT, "dispatch disabled");
			}
			f->waitingThreads.push_back(__KernelGetCurThread());
			__KernelWaitCurThread(WAITTYPE_ASYNCIO, f->GetUID(), address, 0, false, "io waited");
			return hleLogDebug(Log::sceIo, 0, "waiting");
		} else if (f->hasAsyncResult) {
			if (Memory::IsValid4AlignedRange(address, 8)) {
				Memory::WriteUnchecked_U64((u64)f->asyncResult, address);
			}
			f->hasAsyncResult = false;

			if (f->closePending) {
				__IoFreeFd(id, error);
			}

			return hleLogDebug(Log::sceIo, 0, "complete");
		} else {
			// This is normal.
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_NOASYNC, "no async pending");
		}
	} else {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "invalid fd");
	}
}

static int sceIoWaitAsyncCB(int id, u32 address) {
	// Should process callbacks here
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (__IsInInterrupt()) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "illegal context");
		}
		if (IsMissingAsyncResultAddr(address)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "null result pointer");
		}

		if (f->pendingAsyncResult && !__KernelIsDispatchEnabled()) {
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_CAN_NOT_WAIT, "dispatch disabled");
		}

		hleCheckCurrentCallbacks();
		if (f->pendingAsyncResult) {
			f->waitingThreads.push_back(__KernelGetCurThread());
			__KernelWaitCurThread(WAITTYPE_ASYNCIO, f->GetUID(), address, 0, true, "io waited");
			return hleLogDebug(Log::sceIo, 0, "waiting");
		} else if (f->hasAsyncResult) {
			if (Memory::IsValid4AlignedRange(address, 8)) {
				Memory::WriteUnchecked_U64((u64)f->asyncResult, address);
			}
			f->hasAsyncResult = false;

			if (f->closePending) {
				__IoFreeFd(id, error);
			}

			return hleLogDebug(Log::sceIo, 0, "complete");
		} else {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_NOASYNC, "no async pending");
		}
	} else {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "invalid fd");
	}
}

static u32 sceIoPollAsync(int id, u32 address) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (__IsInInterrupt()) {
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_CONTEXT, "illegal context");
		}
		if (IsMissingAsyncResultAddr(address)) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "null result pointer");
		}
		if (f->pendingAsyncResult) {
			return hleLogVerbose(Log::sceIo, 1, "not ready");
		} else if (f->hasAsyncResult) {
			if (Memory::IsValid4AlignedRange(address, 8)) {
				Memory::WriteUnchecked_U64((u64)f->asyncResult, address);
			}
			f->hasAsyncResult = false;

			if (f->closePending) {
				__IoFreeFd(id, error);
			}
			return hleLogDebug(Log::sceIo, 0);
		} else {
			return hleLogDebug(Log::sceIo, SCE_KERNEL_ERROR_NOASYNC, "no async pending");
		}
	} else {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "invalid fd");
	}
}

class DirListing : public KernelObject {
public:
	const char *GetName() override { return name.c_str(); }
	const char *GetTypeName() override { return GetStaticTypeName(); }
	static const char *GetStaticTypeName() { return "DirListing"; }
	static u32 GetMissingErrorCode() { return SCE_KERNEL_ERROR_BADF; }
	static int GetStaticIDType() { return PPSSPP_KERNEL_TMID_DirList; }
	int GetIDType() const override { return PPSSPP_KERNEL_TMID_DirList; }

	// The FAT short name for an entry, which games read out of d_private. Derived from the listing
	// rather than stored, so it needs no savestate of its own - it's rebuilt on first use, which
	// includes after loading a state.
	const std::string &ShortName(int i) {
		if (shortNames_.size() != listing.size()) {
			GenerateFatShortNames(listing, &shortNames_);
		}
		return shortNames_[i];
	}

	void DoState(PointerWrap &p) override {
		auto s = p.Section("DirListing", 1);
		if (!s)
			return;

		Do(p, name);
		Do(p, index);

		// TODO: Is this the right way for it to wake up?
		int count = (int) listing.size();
		Do(p, count);
		// sceIoDread only checks for index == count.
		if (count < 0 || index < 0 || index > count || !p.CheckRead(count)) {
			ERROR_LOG(Log::sceIo, "Savestate has an invalid dir listing");
			p.SetError(p.ERROR_FAILURE);
			index = 0;
			return;
		}
		listing.resize(count);
		for (int i = 0; i < count; ++i) {
			listing[i].DoState(p);
		}
	}

	std::string name;
	std::vector<PSPFileInfo> listing;
	int index;

private:
	std::vector<std::string> shortNames_;
};

// Matches ms0:/PSP/SAVEDATA however the game spells it ("ms0:PSP/SAVEDATA", trailing slash...)
static bool IsSaveDataRoot(std::string_view path) {
	if (!startsWithNoCase(path, "ms0:")) {
		return false;
	}
	path.remove_prefix(4);
	while (!path.empty() && path.front() == '/') {
		path.remove_prefix(1);
	}
	while (!path.empty() && path.back() == '/') {
		path.remove_suffix(1);
	}
	return equalsNoCase(path, "PSP/SAVEDATA");
}

static u32 sceIoDopen(const char *path) {
	if (!path) {
		// Not tested on the PSP. Matches sceIoOpen.
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "nullptr file not found");
	}

	if (IsRemovedMemstickPath(path)) {
		return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_NODEV, "memory stick removed");
	}

	double startTime = time_now_d();

	bool listingExists = false;
	auto listing = pspFileSystem.GetDirListing(path, &listingExists);

	if (!listingExists) {
		return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND);
	}

	DirListing *dir = new DirListing();
	SceUID id = kernelObjects.Create(dir);

	dir->listing = listing;
	dir->index = 0;
	dir->name = std::string(path);

	double listTime = time_now_d() - startTime;

	if (listTime > 0.01) {
		INFO_LOG(Log::IO, "Dir listing '%s' took %0.3f", path, listTime);
	}

	// Blacklist some directories that games should not be able to find out about.
	// Speeds up directory iteration on slow Android Scoped Storage implementations :(
	// Might also want to filter out PSP/GAME if not a homebrew, maybe also irrelevant directories
	// in PSP/SAVEDATA, though iffy to know which ones are irrelevant..
	// Also if we're stripping PSP from the path due to setting a directory named PSP as the memstick root,
	// these will also show up at ms0: which is not ideal. Should find some other way to deal with that.
	if (!strcmp(path, "ms0:/PSP") || !strcmp(path, "ms0:")) {
		static const char *const pspFolderBlacklist[] = {
			"CHEATS",
			"PPSSPP_STATE",
			"PLUGINS",
			"SYSTEM",
			"SCREENSHOT",
			"TEXTURES",
			"DUMP",
			"SHADERS",
			"DRIVERS",
		};
		std::vector<PSPFileInfo> filtered;
		for (const auto &entry : dir->listing) {
			bool blacklisted = false;
			for (auto black : pspFolderBlacklist) {
				if (!strcasecmp(entry.name.c_str(), black)) {
					blacklisted = true;
					break;
				}
			}
			// Also don't let games see a GAME directory in the root. This confuses Wipeout...
			if (!strcasecmp(entry.name.c_str(), "GAME") && !strcmp(path, "ms0:")) {
				blacklisted = true;
			}

			if (!blacklisted) {
				filtered.push_back(entry);
			}
		}

		dir->listing = filtered;
	}

	// NHL 07 reads one SAVEDATA entry every other frame, three times over, before going online. With
	// the hundreds of save folders an emulator memstick often has, that takes close to a minute.
	if (PSP_CoreParameter().compat.flags().HideOtherGamesSaveData && IsSaveDataRoot(path)) {
		const std::string discID = g_paramSFO.GetDiscID();
		std::vector<PSPFileInfo> filtered;
		for (const auto &entry : dir->listing) {
			if (entry.name == "." || entry.name == ".." || startsWithNoCase(entry.name, discID)) {
				filtered.push_back(entry);
			}
		}
		dir->listing = filtered;
	}

	// TODO: The result is delayed only from the memstick, it seems.
	return hleLogDebug(Log::sceIo, id);
}

// For some reason strncpy will fill up the entire output buffer. No reason to do that,
// so we use this trivial replacement.
static void strcpy_limit(char *dest, const char *src, int limit) {
	int i;
	for (i = 0; i < limit - 1; i++) {
		if (!src[i])
			break;
		dest[i] = src[i];
	}
	// Always null terminate.
	dest[i] = 0;
}

static u32 sceIoDread(MIPSState *mips, int id, u32 dirent_addr) {
	u32 error;
	DirListing *dir = kernelObjects.Get<DirListing>(id, error);
	if (dir) {
		if (!Memory::IsValidRange(dirent_addr, sizeof(SceIoDirEnt))) {
			Core_MemoryException(dirent_addr, sizeof(SceIoDirEnt), mips->pc, MemoryExceptionType::WRITE_BLOCK, "sceIoDread");
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ILLEGAL_ADDR, "invalid address");
		}
		SceIoDirEnt *entry = (SceIoDirEnt*) Memory::GetPointerOrException(dirent_addr);

		if (dir->index == (int) dir->listing.size()) {
			entry->d_name[0] = '\0';
			return hleLogDebug(Log::sceIo, 0, "end");
		}

		PSPFileInfo &info = dir->listing[dir->index];
		const bool isFATDir = pspFileSystem.FlagsFromFilename(dir->name) & FileSystemFlags::SIMULATE_FAT32;
		__IoGetStat(&entry->d_stat, info, isFATDir);

		strncpy(entry->d_name, info.name.c_str(), 256);
		entry->d_name[255] = '\0';

		// Only write d_private for memory stick
		if (isFATDir) {
			const std::string &shortName = dir->ShortName(dir->index);
			// write d_private for supporting Custom BGM
			// ref JPCSP https://code.google.com/p/jpcsp/source/detail?r=3468
			if (Memory::IsValidAddress(entry->d_private)){
				// What's written depends on the layout, so check each one's whole range below.
				if (sceKernelGetCompiledSdkVersion() <= 0x0307FFFF){
					// d_private is pointing to an area of unknown size
					// - [0..12] "8.3" file name (null-terminated), could be empty.
					// - [13..???] long file name (null-terminated)
					if (Memory::IsValidRange(entry->d_private, 13 + (u32)ARRAY_SIZE(entry->d_name))) {
						strcpy_limit((char*)Memory::GetPointerUnchecked(entry->d_private), shortName.c_str(), 13);
						strcpy_limit((char*)Memory::GetPointerUnchecked(entry->d_private + 13), (const char*)entry->d_name, ARRAY_SIZE(entry->d_name));
					}
				}
				else {
					// d_private is pointing to an area of total size 1044
					// - [0..3] size of area
					// - [4..19] "8.3" file name (null-terminated), could be empty.
					// - [20..???] long file name (null-terminated)
					auto size = Memory::IsValidRange(entry->d_private, 4) ? Memory::ReadUnchecked_U32(entry->d_private) : 0;
					if (size >= 1044 && Memory::IsValidRange(entry->d_private, 1044)) {
						strcpy_limit((char*)Memory::GetPointerUnchecked(entry->d_private + 4), shortName.c_str(), 16);
						strcpy_limit((char*)Memory::GetPointerUnchecked(entry->d_private + 20), (const char*)entry->d_name, ARRAY_SIZE(entry->d_name));
					}
				}
			}
		}
		// TODO: Improve timing.  Only happens on the *first* entry read, ms and umd.
		if (dir->index++ == 0) {
			return hleDelayResult(hleLogDebug(Log::sceIo, 1, "%s", entry->d_name), "readdir", 1000);
		}
		return hleLogDebug(Log::sceIo, 1, "%s", entry->d_name);
	} else {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_BADF, "invalid listing");
	}
}

static u32 sceIoDclose(int id) {
	return hleLogDebug(Log::sceIo, kernelObjects.Destroy<DirListing>(id));
}

// Reads a null-terminated UTF-16 string from guest memory.
static bool ReadGuestUTF16(u32 addr, std::string *out) {
	std::u16string str;
	for (int i = 0; i < 256; i++) {
		if (!Memory::IsValidRange(addr + i * 2, 2)) {
			return false;
		}
		const char16_t c = Memory::ReadUnchecked_U16(addr + i * 2);
		if (c == 0) {
			*out = ConvertUCS2ToUTF8(str);
			return true;
		}
		str.push_back(c);
	}
	return false;
}

// Reads a null-terminated list of pointers to UTF-16 strings.
static bool ReadGuestUTF16List(u32 addr, std::vector<std::string> *out) {
	for (int i = 0; i < 64; i++) {
		if (!Memory::IsValid4AlignedAddress(addr + i * 4)) {
			return false;
		}
		const u32 ptr = Memory::ReadUnchecked_U32(addr + i * 4);
		if (ptr == 0) {
			return true;
		}
		std::string str;
		if (!ReadGuestUTF16(ptr, &str)) {
			return false;
		}
		out->push_back(str);
	}
	return false;
}

// A path given as a list of UTF-16 components, like "/", "PSP", "MUSIC".
static bool ReadFatComponentPath(u32 addr, std::string *path) {
	std::vector<std::string> components;
	if (!ReadGuestUTF16List(addr, &components)) {
		return false;
	}
	*path = "ms0:";
	for (const std::string &component : components) {
		if (component != "/") {
			*path += "/" + component;
		}
	}
	if (*path == "ms0:") {
		*path += "/";
	}
	return true;
}

// sceIoDevctl("ms0:", 0x02435865): sceIoGetstat with the path given as UTF-16 components (see
// IoOpenFatSearch). The argument is { path list, SceIoStat *, options }.
static u32 IoGetstatFatComponentPath(u32 argAddr, int argLen) {
	if (argLen < 12 || !Memory::IsValid4AlignedAddress(argAddr)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const u32 pathListAddr = Memory::ReadUnchecked_U32(argAddr);
	const u32 statAddr = Memory::ReadUnchecked_U32(argAddr + 4);
	const u32 optionsAddr = Memory::ReadUnchecked_U32(argAddr + 8);
	std::string path;
	if (!pathListAddr || !optionsAddr || !Memory::IsValidRange(statAddr, sizeof(SceIoStat)) || !ReadFatComponentPath(pathListAddr, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const PSPFileInfo info = pspFileSystem.GetFileInfo(path);
	if (!info.exists) {
		return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "%s not found", path.c_str());
	}
	__IoGetStat((SceIoStat *)Memory::GetPointerUnchecked(statAddr), info, true);
	return hleLogDebug(Log::sceIo, 0, "%s", path.c_str());
}

// sceIoDevctl("ms0:", 0x02435860): sceIoOpen with the path given as UTF-16 components (see
// IoOpenFatSearch). The argument is { path list, flags, mode, options }, and the result a file fd.
static u32 IoOpenFatComponentPath(u32 argAddr, int argLen) {
	if (argLen < 16 || !Memory::IsValid4AlignedAddress(argAddr)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const u32 pathListAddr = Memory::ReadUnchecked_U32(argAddr);
	const int flags = (int)Memory::ReadUnchecked_U32(argAddr + 4);
	const int mode = (int)Memory::ReadUnchecked_U32(argAddr + 8);
	const u32 optionsAddr = Memory::ReadUnchecked_U32(argAddr + 12);
	std::string path;
	if (!pathListAddr || !optionsAddr || !ReadFatComponentPath(pathListAddr, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	int error = 0;
	FileNode *f = __IoOpen(error, path.c_str(), flags, mode);
	if (!f) {
		return hleLogWarning(Log::sceIo, error, "%s: open failed", path.c_str());
	}
	const int id = __IoAllocFd(f);
	if (id < 0) {
		kernelObjects.Destroy<FileNode>(f->GetUID());
		return hleLogError(Log::sceIo, id, "out of fds");
	}
	asyncParams[id].priority = asyncDefaultPriority;
	return hleLogDebug(Log::sceIo, id, "%s", path.c_str());
}

// sceIoDevctl("ms0:", 0x02415862): sceIoMkdir with the path given as UTF-16 components (see
// IoOpenFatSearch). The argument is { path list, mode, options }. music_common.prx (2.81) uses it
// for a path it has no 8-bit name for. From fatmsmod.prx (2.81, 08004018): FAT request 0x62, which
// runs sceIoMkdir's handler.
static u32 IoMkdirFatComponentPath(u32 argAddr, int argLen) {
	if (argLen < 12 || !Memory::IsValid4AlignedRange(argAddr, 12)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const u32 pathListAddr = Memory::ReadUnchecked_U32(argAddr);
	std::string path;
	if (!pathListAddr || !ReadFatComponentPath(pathListAddr, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad path");
	}
	if (!pspFileSystem.MkDir(path)) {
		return hleDelayResult(hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_ALREADY_EXISTS, "%s", path.c_str()), "mkdir", 1000);
	}
	return hleDelayResult(hleLogDebug(Log::sceIo, 0, "%s", path.c_str()), "mkdir", 1000);
}

// sceIoDevctl("ms0:", 0x02435861): sceIoRemove with the path given as UTF-16 components (see
// IoOpenFatSearch). The argument is { path list, options }. From fatmsmod.prx (2.81, 08003fb8):
// FAT request 0x59, which runs sceIoRemove's handler. 6.61's fatms.prx doesn't have it.
static u32 IoRemoveFatComponentPath(u32 argAddr, int argLen) {
	if (argLen < 8 || !Memory::IsValid4AlignedRange(argAddr, 8)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const u32 pathListAddr = Memory::ReadUnchecked_U32(argAddr);
	std::string path;
	if (!pathListAddr || !ReadFatComponentPath(pathListAddr, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad path");
	}
	DEBUG_LOG(Log::sceIo, "devctl remove %s", path.c_str());
	return sceIoRemove(path.c_str());
}

// sceIoDevctl("ms0:", 0x02435867): sceIoChstat with the path given as UTF-16 components (see
// IoOpenFatSearch). The argument is { path list, SceIoStat *, bits }. From fatmsmod.prx (2.81,
// 080043ac): FAT request 0x5F, which runs the handler in slot 15 of the driver's function table
// (IoChstat). The 2.81 photo browser sends it after copying a file. 6.61's fatms.prx doesn't have it.
static u32 IoChstatFatComponentPath(u32 argAddr, int argLen) {
	if (argLen < 12 || !Memory::IsValid4AlignedRange(argAddr, 12)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const u32 pathListAddr = Memory::ReadUnchecked_U32(argAddr);
	const u32 statAddr = Memory::ReadUnchecked_U32(argAddr + 4);
	const u32 bits = Memory::ReadUnchecked_U32(argAddr + 8);
	std::string path;
	if (!pathListAddr || !ReadFatComponentPath(pathListAddr, &path)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad path");
	}
	if (!pspFileSystem.GetFileInfo(path).exists) {
		return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "%s not found", path.c_str());
	}
	DEBUG_LOG(Log::sceIo, "devctl chstat %s, bits %08x", path.c_str(), bits);
	return sceIoChstat(path.c_str(), statAddr, bits);
}

// Case-insensitive, like FAT. Only * and ?.
static bool FatPatternMatch(const char *pattern, const char *name) {
	if (*pattern == '\0') {
		return *name == '\0';
	}
	if (*pattern == '*') {
		for (const char *n = name; ; n++) {
			if (FatPatternMatch(pattern + 1, n)) {
				return true;
			}
			if (*n == '\0') {
				return false;
			}
		}
	}
	if (*name == '\0') {
		return false;
	}
	if (*pattern != '?' && tolower((unsigned char)*pattern) != tolower((unsigned char)*name)) {
		return false;
	}
	return FatPatternMatch(pattern + 1, name + 1);
}

// The memory stick FAT driver's directory search, which the VSH's media browsers used before
// 3.80 switched them to sceIoDopen/sceIoDread. sceIoDevctl("ms0:", 0x02415864) takes three
// pointers: a null-terminated list of UTF-16 path components ("/", "PSP", "MUSIC"), a list of
// UTF-16 name patterns, and an options struct. It returns a directory fd, read with
// sceIoIoctl(0x02425069) and closed with sceIoDclose.
// From fatmsmod.prx (3.71): the devctl opens "ms0:....****DOPEN MAGIC NAME****...." and passes
// the arguments on to the dir with ioctl 0x0243D85F, which starts a FAT find-first.
static u32 IoOpenFatSearch(u32 argAddr, int argLen) {
	if (argLen < 12 || !Memory::IsValid4AlignedAddress(argAddr)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad args");
	}
	const u32 pathListAddr = Memory::ReadUnchecked_U32(argAddr);
	const u32 patternListAddr = Memory::ReadUnchecked_U32(argAddr + 4);
	const u32 optionsAddr = Memory::ReadUnchecked_U32(argAddr + 8);
	if (!pathListAddr || !patternListAddr || !optionsAddr) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "null arg");
	}

	std::string path;
	std::vector<std::string> patterns;
	if (!ReadFatComponentPath(pathListAddr, &path) || !ReadGuestUTF16List(patternListAddr, &patterns)) {
		return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT, "bad path or pattern list");
	}

	bool exists = false;
	std::vector<PSPFileInfo> listing = pspFileSystem.GetDirListing(path, &exists);
	if (!exists) {
		return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FILE_NOT_FOUND, "%s not found", path.c_str());
	}

	DirListing *dir = new DirListing();
	for (const PSPFileInfo &info : listing) {
		if (info.name == "." || info.name == "..") {
			continue;
		}
		for (const std::string &pattern : patterns) {
			if (FatPatternMatch(pattern.c_str(), info.name.c_str())) {
				dir->listing.push_back(info);
				break;
			}
		}
	}
	dir->index = 0;
	dir->name = path;
	const SceUID id = kernelObjects.Create(dir);
	return hleLogDebug(Log::sceIo, id, "%s: %d matching entries", path.c_str(), (int)dir->listing.size());
}

static void WriteGuestUTF16(u32 addr, const std::string &str, int maxChars) {
	const std::u16string utf16 = ConvertUTF8ToUCS2(str);
	int i = 0;
	for (; i < (int)utf16.size() && i < maxChars - 1; i++) {
		Memory::WriteUnchecked_U16(utf16[i], addr + i * 2);
	}
	Memory::WriteUnchecked_U16(0, addr + i * 2);
}

// Fills a SceIoDirent with the next entry of dir, like sceIoDread, but with d_private always in
// the old layout (8.3 name at +0, long name at +13), which is what fatms writes for these ioctls.
// Returns the entry's index, or -1 at the end.
static int IoReadFatDirent(DirListing *dir, u32 direntAddr) {
	if (dir->index >= (int)dir->listing.size()) {
		return -1;
	}
	const int index = dir->index++;
	const PSPFileInfo &info = dir->listing[index];
	const std::string &shortName = dir->ShortName(index);

	SceIoDirEnt *entry = (SceIoDirEnt *)Memory::GetPointerUnchecked(direntAddr);
	__IoGetStat(&entry->d_stat, info, true);
	strcpy_limit(entry->d_name, info.name.c_str(), ARRAY_SIZE(entry->d_name));
	if (Memory::IsValidRange(entry->d_private, 13 + 256)) {
		strcpy_limit((char *)Memory::GetPointerUnchecked(entry->d_private), shortName.c_str(), 13);
		strcpy_limit((char *)Memory::GetPointerUnchecked(entry->d_private + 13), entry->d_name, 256);
	}
	return index;
}

// On FAT, a name that's already a valid 8.3 name has no long name entry.
static std::string FatLongName(DirListing *dir, int index) {
	const std::string &name = dir->listing[index].name;
	return name == dir->ShortName(index) ? std::string() : name;
}

// Reads the next entry of a search started by IoOpenFatSearch. The 0x224 byte argument holds:
//   +0x000  SceIoDirent *, filled as by sceIoDread
//   +0x004  the 8.3 name in UTF-16, 13 chars
//   +0x01E  the long name in UTF-16, 256 chars, empty if the entry has none
//   +0x220  int *, gets the status of converting the 8.3 name to UTF-16 (1 = lossy, which the
//           music browser skips if there's no long name either)
// Returns 1 per entry, 0 at the end.
static int IoReadFatSearchEntry(DirListing *dir, u32 argAddr, u32 argLen) {
	if (argLen != 0x224 || !Memory::IsValidRange(argAddr, 0x224)) {
		return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
	}
	const u32 direntAddr = Memory::ReadUnchecked_U32(argAddr);
	if (!Memory::IsValidRange(direntAddr, sizeof(SceIoDirEnt))) {
		return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
	}
	const int index = IoReadFatDirent(dir, direntAddr);
	if (index < 0) {
		return 0;
	}
	WriteGuestUTF16(argAddr + 0x4, dir->ShortName(index), 13);
	WriteGuestUTF16(argAddr + 0x1E, FatLongName(dir, index), 256);
	const u32 statusAddr = Memory::ReadUnchecked_U32(argAddr + 0x220);
	if (Memory::IsValid4AlignedAddress(statusAddr)) {
		Memory::WriteUnchecked_U32(0, statusAddr);
	}
	return 1;
}

// ioctl 0x02425051 on a memory stick directory fd: sceIoDread plus the name in UTF-16, which the
// 1.50 XMB's music browser reads folders with. From fatmsmod.prx (1.50). The 0x208 byte argument:
//   +0x000  SceIoDirent *, filled as by sceIoDread
//   +0x004  the long name in UTF-16, 256 chars. If the entry has none: the 8.3 name if the flag
//           at +0x204 is 1, else empty.
//   +0x204  int flag, see above
// Returns 1 per entry, 0 at the end.
static int IoReadFatDirentUTF16(DirListing *dir, u32 argAddr, u32 argLen) {
	if (argLen < 0x208 || !Memory::IsValidRange(argAddr, 0x208)) {
		return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
	}
	const u32 direntAddr = Memory::ReadUnchecked_U32(argAddr);
	if (!Memory::IsValidRange(direntAddr, sizeof(SceIoDirEnt))) {
		return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
	}
	const int index = IoReadFatDirent(dir, direntAddr);
	if (index < 0) {
		return 0;
	}
	std::string name = FatLongName(dir, index);
	if (name.empty() && Memory::ReadUnchecked_U32(argAddr + 0x204) == 1) {
		name = dir->ShortName(index);
	}
	WriteGuestUTF16(argAddr + 0x4, name, 256);
	return 1;
}

int __IoIoctl(u32 id, u32 cmd, u32 indataPtr, u32 inlen, u32 outdataPtr, u32 outlen, int &usec) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (error) {
		return error;
	}

	if (f->asyncBusy()) {
		ERROR_LOG(Log::sceIo, "__IoIoctl: async busy");
		return SCE_KERNEL_ERROR_ASYNC_BUSY;
	}

	// TODO: Move this into each command, probably?
	usec += 100;

	//KD Hearts:
	//56:46:434 HLE\sceIo.cpp:886 E[HLE]: UNIMPL 0=sceIoIoctrl id: 0000011f, cmd 04100001, indataPtr 08b313d8, inlen 00000010, outdataPtr 00000000, outLen 0
	//	0000000

	// TODO: This kind of stuff should be moved to the devices (wherever that would be)
	// and does not belong in this file. Same thing with Devctl.

	switch (cmd) {
	// Define decryption key (amctrl.prx DRM)
	case 0x04100001: {
		u8 keybuf[16];
		u8 *key_ptr;
		// Zeroed in case the file is shorter.
		u8 pgd_header[0x90]{};
		u8 pgd_magic[4] = {0x00, 0x50, 0x47, 0x44};

		if (Memory::IsValidRange(indataPtr, 16) && inlen == 16) {
			memcpy(keybuf, Memory::GetPointerUnchecked(indataPtr), 16);
			key_ptr = keybuf;
		}else{
			key_ptr = nullptr;
		}

		INFO_LOG(Log::sceIo, "ioctl: Decrypting PGD DRM files from '%s'", f->fullpath.c_str());
		pspFileSystem.SeekFile(f->handle, (s32)f->pgd_offset, FILEMOVE_BEGIN);
		pspFileSystem.ReadFile(f->handle, pgd_header, 0x90);
		KirkState *kirk = __ChnnlsvKirkState();
		// Calling this again would otherwise leak the previous one.
		if (f->pgdInfo) {
			pgd_close(f->pgdInfo);
			f->pgdInfo = nullptr;
		}
		f->pgdInfo = pgd_open(kirk, pgd_header, 2, key_ptr);
		if (!f->pgdInfo) {
			f->npdrm = false;
			const u32 plainOffset = f->pgd_offset;
			f->pgd_offset = 0;  // Reset PGD offset so file can be read as regular file
			if (memcmp(pgd_header, pgd_magic, 4) == 0) {
				pspFileSystem.SeekFile(f->handle, (s32)0, FILEMOVE_BEGIN);
				// File is PGD file, but key mismatch
				ERROR_LOG(Log::sceIo, "%s is PGD file, but there's likely a key mismatch. Returning error.", f->fullpath.c_str());
				return SCE_ERROR_PGD_INVALID_HEADER;
			} else {
				// File is not encrypted. Read from where the PGD would start (0 for an ordinary file): a
				// converted PS1 PBP's disc image is plain, and POPS reads it right after this.
				pspFileSystem.SeekFile(f->handle, (s32)plainOffset, FILEMOVE_BEGIN);
				WARN_LOG(Log::sceIo, "%s is not an encrypted PGD file as was expected. Proceeding anyway.", f->fullpath.c_str());
				return 0;
			}
		} else {
			// Everything OK.
			f->npdrm = true;
			f->pgdInfo->data_offset += f->pgd_offset;
			return 0;
		}
		break;
	}

	// Set PGD offset. Called from sceNpDrmEdataSetupKey
	case 0x04100002:
		// The POPS manager passes a pointer to the offset, with inlen 4. Our sceNpDrmEdataSetupKey
		// passes the offset itself.
		if (inlen == 4 && Memory::IsValidRange(indataPtr, 4)) {
			f->pgd_offset = Memory::ReadUnchecked_U32(indataPtr);
		} else {
			f->pgd_offset = indataPtr;
		}
		break;

	// Get PGD data size. Called from sceNpDrmEdataGetDataSize
	case 0x04100010:
		if (f->pgdInfo)
			return f->pgdInfo->data_size;
		else
			return (int)f->FileInfo().size;
		break;

	// Get UMD sector size
	case 0x01020003:
		// TODO: Should not work for umd0:/, ms0:/, etc.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		INFO_LOG(Log::sceIo, "sceIoIoctl: Asked for sector size of file %i", id);
		if (Memory::IsValidRange(outdataPtr, 4) && outlen >= 4) {
			// ISOs always use 2048 sized sectors.
			Memory::WriteUnchecked_U32(2048, outdataPtr);
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	// Get UMD file offset
	case 0x01020004:
		// TODO: Should not work for umd0:/, ms0:/, etc.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		DEBUG_LOG(Log::sceIo, "sceIoIoctl: Asked for file offset of file %d", id);
		if (Memory::IsValidRange(outdataPtr, 4) && outlen >= 4) {
			u32 offset = (u32)pspFileSystem.GetSeekPos(f->handle);
			Memory::WriteUnchecked_U32(offset, outdataPtr);
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	case 0x01010005:
	{
		// TODO: Should not work for umd0:/, ms0:/, etc.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		INFO_LOG(Log::sceIo, "sceIoIoctl: Seek for file %i", id);
		// Even if the size is 4, it still actually reads a 16 byte struct, it seems.
		struct SeekInfo {
			u64_le offset;
			u32_le unk;
			u32_le whence;
		};
		if (Memory::IsValidRange(indataPtr, sizeof(SeekInfo)) && inlen >= 4) {
			// Copied out: indataPtr need not be aligned, and a misaligned u64 read faults on 32-bit ARM.
			SeekInfo seekInfo;
			Memory::Memcpy(&seekInfo, indataPtr, sizeof(seekInfo), "IoctlSeek");
			FileMove seek;
			s64 newPos = __IoLseekDest(f, seekInfo.offset, seekInfo.whence, seek);
			if (newPos < 0 || newPos > f->FileInfo().size) {
				// Not allowed to seek past the end of the file with this API.
				return SCE_KERNEL_ERROR_ERRNO_IO_ERROR;
			}
			pspFileSystem.SeekFile(f->handle, (s32)seekInfo.offset, seek);
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;
	}

	// Get UMD file start sector.
	case 0x01020006:
		// TODO: Should not work for umd0:/, ms0:/, etc.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		DEBUG_LOG(Log::sceIo, "sceIoIoctl: Asked for start sector of file %i", id);
		if (Memory::IsValidRange(outdataPtr, 4) && outlen >= 4) {
			Memory::WriteUnchecked_U32(f->FileInfo().startSector, outdataPtr);
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	// Get UMD file size in bytes.
	case 0x01020007:
		// TODO: Should not work for umd0:/, ms0:/, etc.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		DEBUG_LOG(Log::sceIo, "sceIoIoctl: Asked for size of file %i", id);
		if (Memory::IsValid4AlignedRange(outdataPtr, 8)) {
			Memory::WriteUnchecked_U64(f->FileInfo().size, outdataPtr);
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	// Read from UMD file.
	case 0x01030008:
		// TODO: Should not work for umd0:/, ms0:/, etc.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		INFO_LOG(Log::sceIo, "sceIoIoctl: Read from file %i", id);
		if (Memory::IsValidRange(indataPtr, 4) && inlen >= 4) {
			u32 size = Memory::ReadUnchecked_U32(indataPtr);
			if (Memory::IsValidRange(outdataPtr, size) && size <= outlen) {
				// sceIoRead does its own delaying (and deferring.)
				usec = 0;
				return hleCall(IoFileMgrForUser, u32, sceIoRead, id, outdataPtr, size);
			} else {
				return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
			}
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	// Get current sector seek pos from UMD device file.
	case 0x01d20001:
		// TODO: Should work only for umd0:/, etc. not for ms0:/ or disc0:/.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		INFO_LOG(Log::sceIo, "sceIoIoctl: Sector tell from file %i", id);
		if (Memory::IsValidRange(outdataPtr, 4) && outlen >= 4) {
			Memory::WriteUnchecked_U32((u32)pspFileSystem.GetSeekPos(f->handle), outdataPtr);
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	// Read raw sectors from UMD device file.
	case 0x01f30003:
		// TODO: Should work only for umd0:/, etc. not for ms0:/ or disc0:/.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		INFO_LOG(Log::sceIo, "sceIoIoctl: Sector read from file %i", id);
		if (Memory::IsValidRange(indataPtr, 4) && inlen >= 4) {
			u32 size = Memory::ReadUnchecked_U32(indataPtr);
			// Note that size is specified in sectors, not bytes.
			if (size > 0 && Memory::IsValidRange(outdataPtr, size) && size <= outlen) {
				// sceIoRead does its own delaying (and deferring.)
				usec = 0;
				return hleCall(IoFileMgrForUser, u32, sceIoRead, id, outdataPtr, size);
			} else {
				return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
			}
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	// Seek by sector in UMD device file.
	case 0x01f100a6:
		// TODO: Should work only for umd0:/, etc. not for ms0:/ or disc0:/.
		// TODO: Should probably move this to something common between ISOFileSystem and VirtualDiscSystem.
		INFO_LOG(Log::sceIo, "sceIoIoctl: Sector seek for file %i", id);
		// Even if the size is 4, it still actually reads a 16 byte struct, it seems.

		//if (GetIOTimingMethod() == IOTIMING_REALISTIC) // Need a check for io timing method?
		usec += 15000;// Fantasy Golf Pangya Portable(KS) needs a delay over 15000us.

		// The whole struct is read, whatever inlen says.
		if (Memory::IsValidRange(indataPtr, 16) && inlen >= 4) {
			struct SeekInfo {
				u64_le offset;
				u32_le unk;
				u32_le whence;
			};
			// Copied out: indataPtr need not be aligned, and a misaligned u64 read faults on 32-bit ARM.
			SeekInfo seekInfo;
			Memory::Memcpy(&seekInfo, indataPtr, sizeof(seekInfo), "IoctlSeek");
			FileMove seek;
			s64 newPos = __IoLseekDest(f, seekInfo.offset, seekInfo.whence, seek);
			// Position is in sectors, don't forget.
			if (newPos < 0 || newPos > f->FileInfo().size) {
				// Not allowed to seek past the end of the file with this API.
				return SCE_KERNEL_ERROR_ERRNO_INVALID_FILE_SIZE;
			}
			pspFileSystem.SeekFile(f->handle, (s32)seekInfo.offset, seek);
		} else {
			return SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT;
		}
		break;

	// The memory stick's raw device, from msstor.prx's ioctl handler (6.61, 08001620). Both read the
	// same two state words: 0x02125008 gives 1 when a medium is in and the second isn't 1, and
	// 0x02125009 gives 1 when it is (write protected, as far as we can tell). A Memory Stick Duo has
	// no lock switch, so: in, and writable.
	case 0x02125008:
	case 0x02125009:
		// It only reads the driver's state, without rescheduling (pspautotests io/msstor/msstor).
		usec = 0;
		if (!startsWithNoCase(f->fullpath, "msstor")) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED, "msstor ioctl on %s", f->fullpath.c_str());
		}
		if (!Memory::IsValidRange(outdataPtr, 4) || outlen < 4) {
			return SCE_ERROR_MSSTOR_BAD_PARAMS;
		}
		Memory::WriteUnchecked_U32(cmd == 0x02125008 ? 1 : 0, outdataPtr);
		return 0;

	// The 0x60-byte system information block the driver read from the stick (its own copy, for an
	// MS Pro, which 0x02125802 says we are). The camera plugin takes the 16 bytes at 0xC (assembly
	// date, serial number, maker and model) as the stick's identity and refuses a stick without one,
	// so these must be stable. Laid out like an MS Pro's system information, values made up.
	case 0x02125803:
	{
		usec = 0;
		if (!startsWithNoCase(f->fullpath, "msstor")) {
			return hleLogError(Log::sceIo, SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED, "msstor ioctl on %s", f->fullpath.c_str());
		}
		if (!Memory::IsValidRange(outdataPtr, 0x60) || outlen < 0x60) {
			return SCE_ERROR_MSSTOR_BAD_PARAMS;
		}
		u8 info[0x60]{};
		info[0x00] = 0x02;  // Class: MS Pro.
		info[0x09] = 0x02;  // Page size, big endian: 0x200.
		// Assembly date: time zone, then 2012-01-01 00:00:00 (year big endian).
		static const u8 assemblyDate[8] = { 0x00, 0x07, 0xDC, 0x01, 0x01, 0x00, 0x00, 0x00 };
		memcpy(info + 0x0C, assemblyDate, sizeof(assemblyDate));
		// Serial number, big endian.
		info[0x14] = 0x50;
		info[0x15] = 0x50;
		info[0x16] = 0x53;
		info[0x17] = 0x50;
		Memory::Memcpy(outdataPtr, info, sizeof(info), "MsstorSystemInfo");
		return 0;
	}

	default:
		{
			int result = pspFileSystem.Ioctl(f->handle, cmd, indataPtr, inlen, outdataPtr, outlen, usec);
			if (result == (int)SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED) {
				// These ISOFS ioctls are implemented in ISOFileSystem and intentionally return
				// FUNCTION_NOT_SUPPORTED on block devices (umd0:), loose directories
				// (VirtualDiscFileSystem for 0x01020001/2), or non-ISO filesystems.
				const bool knownIsofsCmd = cmd == 0x01020001 || cmd == 0x01020002 || cmd == 0x01010009 || cmd == 0x0101000A;
				if (knownIsofsCmd) {
					WARN_LOG(Log::sceIo, "Unsupported ISOFS ioctl %08x on %s (id: %08x)", cmd, f->fullpath.c_str(), id);
				} else {
					char temp[256];
					// We want the reported message to include the cmd, so it's unique.
					snprintf(temp, sizeof(temp), "sceIoIoctl(%%s, %08x, %%08x, %%x, %%08x, %%x)", cmd);
					Reporting::ReportMessage(temp, f->fullpath.c_str(), indataPtr, inlen, outdataPtr, outlen);
					ERROR_LOG(Log::sceIo, "UNIMPL 0=sceIoIoctl id: %08x, cmd %08x, indataPtr %08x, inlen %08x, outdataPtr %08x, outLen %08x", id, cmd, indataPtr, inlen, outdataPtr, outlen);
				}
			}
			return result;
		}
		break;
	}

	return 0;
}

u32 sceIoIoctl(u32 id, u32 cmd, u32 indataPtr, u32 inlen, u32 outdataPtr, u32 outlen) {
	if (cmd == 0x02425069 || cmd == 0x02425051) {
		// Reading a memory stick directory, so these work on a directory fd.
		u32 error;
		if (DirListing *dir = kernelObjects.Get<DirListing>(id, error)) {
			const int result = cmd == 0x02425069 ? IoReadFatSearchEntry(dir, indataPtr, inlen) : IoReadFatDirentUTF16(dir, indataPtr, inlen);
			if (result == 1) {
				return hleLogDebug(Log::sceIo, result, "%s", dir->listing[dir->index - 1].name.c_str());
			}
			return hleLogDebugOrError(Log::sceIo, result);
		}
	}
	int usec = 0;
	int result = __IoIoctl(id, cmd, indataPtr, inlen, outdataPtr, outlen, usec);
	if (usec != 0) {
		return hleDelayResult(hleLogDebugOrError(Log::sceIo, result), "io ctrl command", usec);
	}
	return hleLogDebugOrError(Log::sceIo, result);
}

static u32 sceIoIoctlAsync(u32 id, u32 cmd, u32 indataPtr, u32 inlen, u32 outdataPtr, u32 outlen) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		if (f->asyncBusy()) {
			return hleLogWarning(Log::sceIo, SCE_KERNEL_ERROR_ASYNC_BUSY, "async busy");
		}

		auto &params = asyncParams[id];
		params.op = IoAsyncOp::IOCTL;
		params.ioctl.cmd = cmd;
		params.ioctl.inAddr = indataPtr;
		params.ioctl.inSize = inlen;
		params.ioctl.outAddr = outdataPtr;
		params.ioctl.outSize = outlen;
		IoStartAsyncThread(id, f);
		return hleLogDebug(Log::sceIo, 0);
	} else {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}
}

static u32 sceIoGetFdList(u32 outAddr, int outSize, u32 fdNumAddr) {
	WARN_LOG(Log::sceIo, "sceIoGetFdList(%08x, %i, %08x)", outAddr, outSize, fdNumAddr);

	int count = 0;
	// outSize comes from the game, so check each entry's address.
	auto add = [&](int fd) {
		if (count < outSize && Memory::IsValidRange(outAddr + count * 4, 4)) {
			Memory::WriteUnchecked_U32(fd, outAddr + count * 4);
		}
		++count;
	};

	// Always have the first three.
	for (int i = 0; i < PSP_MIN_FD; ++i) {
		// TODO: Technically it seems like these are fixed ids > PSP_COUNT_FDS.
		add(i);
	}

	for (int i = PSP_MIN_FD; i < PSP_COUNT_FDS; ++i) {
		if (fds[i] != 0) {
			add(i);
		}
	}

	if (Memory::IsValidRange(fdNumAddr, 4))
		Memory::WriteUnchecked_U32(count, fdNumAddr);
	if (count >= outSize) {
		return outSize;
	} else {
		return count;
	}
}

// Presumably lets you hook up stderr to a MsgPipe.
static u32 sceKernelRegisterStderrPipe(u32 msgPipeUID) {
	ERROR_LOG_REPORT(Log::sceIo, "UNIMPL sceKernelRegisterStderrPipe(%08x)", msgPipeUID);
	return 0;
}

static u32 sceKernelRegisterStdoutPipe(u32 msgPipeUID) {
	ERROR_LOG_REPORT(Log::sceIo, "UNIMPL sceKernelRegisterStdoutPipe(%08x)", msgPipeUID);
	return 0;
}

static int IoAsyncFinish(MIPSState *mips, int id) {
	u32 error;
	FileNode *f = __IoGetFd(id, error);
	if (f) {
		// Reset this so the Io funcs don't reject the request.
		f->pendingAsyncResult = false;
		// Reset the PC back so we will run again on resume.
		mips->pc = asyncThreads[id]->Entry();

		auto &params = asyncParams[id];

		int result;
		int us;
		bool complete;

		switch (params.op) {
		case IoAsyncOp::READ:
			complete = __IoRead(result, id, params.std.addr, params.std.size, us);
			if (complete) {
				f->asyncResult = (s64)result;
				DEBUG_LOG(Log::sceIo, "ASYNC %llx=sceIoReadAsync(%d, %08x, %x)", f->asyncResult, id, params.std.addr, params.std.size);
			} else {
				DEBUG_LOG(Log::sceIo, "ASYNC sceIoReadAsync(%d, %08x, %x): deferring result", id, params.std.addr, params.std.size);
			}
			break;

		case IoAsyncOp::WRITE:
			complete = __IoWrite(result, id, params.std.addr, params.std.size, us);
			if (complete) {
				f->asyncResult = (s64)result;
				DEBUG_LOG(Log::sceIo, "ASYNC %llx=sceIoWriteAsync(%d, %08x, %x)", f->asyncResult, id, params.std.addr, params.std.size);
			} else {
				DEBUG_LOG(Log::sceIo, "ASYNC sceIoWriteAsync(%d, %08x, %x): deferring result", id, params.std.addr, params.std.size);
			}
			break;

		case IoAsyncOp::SEEK:
			f->asyncResult = __IoLseek(id, params.seek.pos, params.seek.whence);
			// Educated guess at timing.
			us = 100;
			DEBUG_LOG(Log::sceIo, "ASYNC %lli = sceIoLseekAsync(%d, %llx, %i)", f->asyncResult, id, params.seek.pos, params.seek.whence);
			break;

		case IoAsyncOp::OPEN:
			if (params.open.delayUs >= 0) {
				us = params.open.delayUs;
			} else if (Memory::IsValidNullTerminatedString(params.open.filenameAddr)) {
				us = IoAsyncOpenDelayUs(f, Memory::GetCharPointerUnchecked(params.open.filenameAddr), (int)f->asyncResult);
			} else {
				ERROR_LOG(Log::sceIo, "Bad pointer to filename %08x", params.open.filenameAddr);
				us = 80;
			}
			break;

		case IoAsyncOp::CLOSE:
			f->asyncResult = 0;
			// CLOSE shouldn't have a delay. See #12549.
			us = 0;
			DEBUG_LOG(Log::sceIo, "ASYNC %lli = sceIoCloseAsync(%d)", f->asyncResult, id);
			break;

		case IoAsyncOp::IOCTL:
			us = 0;  // __IoIoctl will add 100.
			f->asyncResult = __IoIoctl(id, params.ioctl.cmd, params.ioctl.inAddr, params.ioctl.inSize, params.ioctl.outAddr, params.ioctl.outSize, us);
			DEBUG_LOG(Log::sceIo, "ASYNC sceIoIoctlAsync(%08x, %08x, %08x, %08x, %08x, %08x)", id, params.ioctl.cmd, params.ioctl.inAddr, params.ioctl.inSize, params.ioctl.outAddr, params.ioctl.outSize);
			break;

		default:
			ERROR_LOG_REPORT(Log::sceIo, "Unknown async op %d", (int)params.op);
			us = 0;
			break;
		}

		__IoSchedAsync(f, id, us);
		__KernelWaitCurThread(WAITTYPE_ASYNCIO, id, 0, 0, false, "async io");
		hleSkipDeadbeef();

		params.op = IoAsyncOp::NONE;
		return hleLogDebug(Log::sceIo, 0);
	} else {
		return hleLogError(Log::sceIo, error, "bad file descriptor");
	}
}

KernelObject *__KernelFileNodeObject() {
	return new FileNode;
}

KernelObject *__KernelDirListingObject() {
	return new DirListing;
}

const HLEFunction IoFileMgrForUser[] = {
	{0xB29DDF9C, &WrapU_C<sceIoDopen>,                  "sceIoDopen",                  'i', "s"     },
	{0xE3EB004C, &WrapU_IU<sceIoDread>,                 "sceIoDread",                  'i', "ix"    },
	{0xEB092469, &WrapU_I<sceIoDclose>,                 "sceIoDclose",                 'i', "i"     },
	{0xE95A012B, &WrapU_UUUUUU<sceIoIoctlAsync>,        "sceIoIoctlAsync",             'i', "ixpipi"},
	{0x63632449, &WrapU_UUUUUU<sceIoIoctl>,             "sceIoIoctl",                  'i', "ixpipi"},
	{0xACE946E8, &WrapU_CU<sceIoGetstat>,               "sceIoGetstat",                'i', "sx"    },
	{0xB8A740F4, &WrapU_CUU<sceIoChstat>,               "sceIoChstat",                 'i', "sxx"   },
	{0x55F4717D, &WrapU_C<sceIoChdir>,                  "sceIoChdir",                  'i', "s"     },
	{0X08BD7374, &WrapU_I<sceIoGetDevType>,             "sceIoGetDevType",             'x', "i"     },
	{0xB2A628C1, &WrapU_UUUIUI<sceIoAssign>,            "sceIoAssign",                 'i', "sssixi"},
	{0XE8BC6571, &WrapU_I<sceIoCancel>,                 "sceIoCancel",                 'i', "i"     },
	{0XB293727F, &WrapI_II<sceIoChangeAsyncPriority>,   "sceIoChangeAsyncPriority",    'i', "ix"    },
	{0X810C4BC3, &WrapU_I<sceIoClose>,                  "sceIoClose",                  'i', "i"     },
	{0XFF5940B6, &WrapI_I<sceIoCloseAsync>,             "sceIoCloseAsync",             'i', "i"     },
	{0x54F5FB11, &WrapU_CIUIUI<sceIoDevctl>,            "sceIoDevctl",                 'i', "sxpipi"},
	{0XCB05F8D6, &WrapU_IUU<sceIoGetAsyncStat>,         "sceIoGetAsyncStat",           'i', "iiP"   },
	{0x27EB27B8, &WrapI64_II64I<sceIoLseek>,            "sceIoLseek",                  'I', "iIi"   },
	{0x68963324, &WrapU_III<sceIoLseek32>,              "sceIoLseek32",                'i', "iii"   },
	{0X1B385D8F, &WrapU_III<sceIoLseek32Async>,         "sceIoLseek32Async",           'i', "iii"   },
	{0X71B19E77, &WrapU_II64I<sceIoLseekAsync>,         "sceIoLseekAsync",             'i', "iIi"   },
	{0x109F50BC, &WrapU_CII<sceIoOpen>,                 "sceIoOpen",                   'i', "sii",    HLE_NOT_IN_INTERRUPT },
	{0x89AA9906, &WrapU_CII<sceIoOpenAsync>,            "sceIoOpenAsync",              'i', "sii"   },
	{0x06A70004, &WrapU_CI<sceIoMkdir>,                 "sceIoMkdir",                  'i', "si"    },
	{0x3251EA56, &WrapU_IU<sceIoPollAsync>,             "sceIoPollAsync",              'i', "iP"    },
	{0x6A638D83, &WrapU_IUI<sceIoRead>,                 "sceIoRead",                   'i', "ixi"   },
	{0xA0B5A7C2, &WrapU_IUI<sceIoReadAsync>,            "sceIoReadAsync",              'i', "ixi"   },
	{0xF27A9C51, &WrapU_C<sceIoRemove>,                 "sceIoRemove",                 'i', "s"     },
	{0x779103A0, &WrapU_CC<sceIoRename>,                "sceIoRename",                 'i', "ss"    },
	{0x1117C65F, &WrapU_C<sceIoRmdir>,                  "sceIoRmdir",                  'i', "s"     },
	{0XA12A0514, &WrapU_IUU<sceIoSetAsyncCallback>,     "sceIoSetAsyncCallback",       'i', "ixx"   },
	{0xAB96437F, &WrapU_CI<sceIoSync>,                  "sceIoSync",                   'i', "si"    },
	{0x6D08A871, &WrapU_C<sceIoUnassign>,               "sceIoUnassign",               'i', "s"     },
	{0x42EC03AC, &WrapU_IUI<sceIoWrite>,                "sceIoWrite",                  'i', "ixi"   },
	{0x0FACAB19, &WrapU_IUI<sceIoWriteAsync>,           "sceIoWriteAsync",             'i', "ixi"   },
	{0x35DBD746, &WrapI_IU<sceIoWaitAsyncCB>,           "sceIoWaitAsyncCB",            'i', "iP"    },
	{0xE23EEC33, &WrapI_IU<sceIoWaitAsync>,             "sceIoWaitAsync",              'i', "iP"    },
	{0X5C2BE2CC, &WrapU_UIU<sceIoGetFdList>,            "sceIoGetFdList",              'i', "xip"   },
	{0x13370001, &WrapI_I<IoAsyncFinish>,               "__IoAsyncFinish",             'i', "i"     },
};

void Register_IoFileMgrForUser() {
	RegisterHLEModule("IoFileMgrForUser", ARRAY_SIZE(IoFileMgrForUser), IoFileMgrForUser);
}

const HLEFunction IoFileMgrForKernel[] = {
	{0XA905B705, nullptr,                               "sceIoCloseAll",               '?', ""        },
	{0X411106BA, nullptr,                               "sceIoGetThreadCwd",           '?', ""        },
	{0XCB0A151F, nullptr,                               "sceIoChangeThreadCwd",        '?', ""        },
	{0X8E982A74, nullptr,                               "sceIoAddDrv",                 '?', ""        },
	{0XC7F35804, nullptr,                               "sceIoDelDrv",                 '?', ""        },
	{0X3C54E908, nullptr,                               "sceIoReopen",                 '?', ""        },
	{0xB29DDF9C, &WrapU_C<sceIoDopen>,                  "sceIoDopen",                  'i', "s",      HLE_KERNEL_SYSCALL },
	{0xE3EB004C, &WrapU_IU<sceIoDread>,                 "sceIoDread",                  'i', "ix",     HLE_KERNEL_SYSCALL },
	{0xEB092469, &WrapU_I<sceIoDclose>,                 "sceIoDclose",                 'i', "i",      HLE_KERNEL_SYSCALL },
	{0X109F50BC, &WrapU_CII<sceIoOpen>,                 "sceIoOpen",                   'i', "sii",    HLE_KERNEL_SYSCALL },
	{0x6A638D83, &WrapU_IUI<sceIoRead>,                 "sceIoRead",                   'i', "ixi",    HLE_KERNEL_SYSCALL },
	{0x42EC03AC, &WrapU_IUI<sceIoWrite>,                "sceIoWrite",                  'i', "ixi",    HLE_KERNEL_SYSCALL },
	{0x68963324, &WrapU_III<sceIoLseek32>,              "sceIoLseek32",                'i', "iii",    HLE_KERNEL_SYSCALL },
	{0x27EB27B8, &WrapI64_II64I<sceIoLseek>,            "sceIoLseek",                  'I', "iIi",    HLE_KERNEL_SYSCALL },
	{0x810C4BC3, &WrapU_I<sceIoClose>,                  "sceIoClose",                  'i', "i",      HLE_KERNEL_SYSCALL },
	{0x779103A0, &WrapU_CC<sceIoRename>,                "sceIoRename",                 'i', "ss",     HLE_KERNEL_SYSCALL },
	{0xF27A9C51, &WrapU_C<sceIoRemove>,                 "sceIoRemove",                 'i', "s",      HLE_KERNEL_SYSCALL },
	{0x55F4717D, &WrapU_C<sceIoChdir>,                  "sceIoChdir",                  'i', "s",      HLE_KERNEL_SYSCALL },
	{0x06A70004, &WrapU_CI<sceIoMkdir>,                 "sceIoMkdir",                  'i', "si",     HLE_KERNEL_SYSCALL },
	{0x1117C65F, &WrapU_C<sceIoRmdir>,                  "sceIoRmdir",                  'i', "s",      HLE_KERNEL_SYSCALL },
	{0x54F5FB11, &WrapU_CIUIUI<sceIoDevctl>,            "sceIoDevctl",                 'i', "sxpipi", HLE_KERNEL_SYSCALL },
	{0x63632449, &WrapU_UUUUUU<sceIoIoctl>,             "sceIoIoctl",                  'i', "ixpipi", HLE_KERNEL_SYSCALL },
	{0xAB96437F, &WrapU_CI<sceIoSync>,                  "sceIoSync",                   'i', "si",     HLE_KERNEL_SYSCALL },
	{0xB2A628C1, &WrapU_UUUIUI<sceIoAssign>,            "sceIoAssign",                 'i', "sssixi", HLE_KERNEL_SYSCALL },
	{0x6D08A871, &WrapU_C<sceIoUnassign>,               "sceIoUnassign",               'i', "s",      HLE_KERNEL_SYSCALL },
	{0xACE946E8, &WrapU_CU<sceIoGetstat>,               "sceIoGetstat",                'i', "sx",     HLE_KERNEL_SYSCALL },
	{0xB8A740F4, &WrapU_CUU<sceIoChstat>,               "sceIoChstat",                 'i', "sxx",    HLE_KERNEL_SYSCALL },
	{0xA0B5A7C2, &WrapU_IUI<sceIoReadAsync>,            "sceIoReadAsync",              'i', "ixi",    HLE_KERNEL_SYSCALL },
	{0x3251EA56, &WrapU_IU<sceIoPollAsync>,             "sceIoPollAsync",              'i', "iP",     HLE_KERNEL_SYSCALL },
	{0xE23EEC33, &WrapI_IU<sceIoWaitAsync>,             "sceIoWaitAsync",              'i', "iP",     HLE_KERNEL_SYSCALL },
	{0x35DBD746, &WrapI_IU<sceIoWaitAsyncCB>,           "sceIoWaitAsyncCB",            'i', "iP",     HLE_KERNEL_SYSCALL },
	{0xBD17474F, nullptr,                               "sceIoGetIobUserLevel",        '?', ""        },
	{0x76DA16E3, nullptr,                               "sceIoTerminateFd",            '?', ""        },
};

void Register_IoFileMgrForKernel() {
	RegisterHLEModule("IoFileMgrForKernel", ARRAY_SIZE(IoFileMgrForKernel), IoFileMgrForKernel);
}

const HLEFunction StdioForUser[] = {
	{0X172D316E, &WrapU_V<sceKernelStdin>,              "sceKernelStdin",              'i', ""      },
	{0XA6BAB2E9, &WrapU_V<sceKernelStdout>,             "sceKernelStdout",             'i', ""      },
	{0XF78BA90A, &WrapU_V<sceKernelStderr>,             "sceKernelStderr",             'i', ""      },
	{0X432D8F5C, &WrapU_U<sceKernelRegisterStdoutPipe>, "sceKernelRegisterStdoutPipe", 'i', "x"     },
	{0X6F797E03, &WrapU_U<sceKernelRegisterStderrPipe>, "sceKernelRegisterStderrPipe", 'i', "x"     },
	{0XA46785C9, nullptr,                               "sceKernelStdioSendChar",      '?', ""      },
	{0X0CBB0571, nullptr,                               "sceKernelStdioLseek",         '?', ""      },
	{0X3054D478, nullptr,                               "sceKernelStdioRead",          '?', ""      },
	{0XA3B931DB, nullptr,                               "sceKernelStdioWrite",         '?', ""      },
	{0X924ABA61, nullptr,                               "sceKernelStdioOpen",          '?', ""      },
	{0X9D061C19, nullptr,                               "sceKernelStdioClose",         '?', ""      },
};

void Register_StdioForUser() {
	RegisterHLEModule("StdioForUser", ARRAY_SIZE(StdioForUser), StdioForUser);
}

const HLEFunction StdioForKernel[] = {
	{0X98220F3E, nullptr,                                            "sceKernelStdoutReopen",                   '?', ""   },
	{0XFB5380C5, nullptr,                                            "sceKernelStderrReopen",                   '?', ""   },
	{0XCAB439DF, nullptr,                                            "printf",                                  '?', ""   },
	{0X2CCF071A, nullptr,                                            "fdprintf",                                '?', ""   },
	{0XD97C8CB9, nullptr,                                            "puts",                                    '?', ""   },
	{0X172D316E, nullptr,                                            "sceKernelStdin",                          '?', ""   },
	{0XA6BAB2E9, &WrapU_V<sceKernelStdout>,                          "sceKernelStdout",                         'i', "" ,HLE_KERNEL_SYSCALL },	
	{0XF78BA90A, nullptr,                                            "sceKernelStderr",                         '?', ""   },
};

void Register_StdioForKernel() {
	RegisterHLEModule("StdioForKernel", ARRAY_SIZE(StdioForKernel), StdioForKernel);
}
