// Copyright (C) 2003 Dolphin Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official SVN repository and contact information can be found at
// http://code.google.com/p/dolphin-emu/

#include "ppsspp_config.h"

#if PPSSPP_PLATFORM(SWITCH)
#include <cstring>
#include <cstdlib>

#ifdef __SWITCH2__
// Before CommonTypes.h, which defines u64 as _u64 and undefines BIT after
// it includes switch.h: kaihen.h's inline functions use both.
#include <switch.h>
#include <kaihen.h>
#endif

#include "Common/CommonTypes.h"
#include "Common/Log.h"
#include "Common/MemoryUtil.h"
#include "Common/StringUtils.h"
#include "Common/SysError.h"

#include <errno.h>
#include <stdio.h>

#include <malloc.h> // memalign

#ifdef __SWITCH2__
#include <algorithm>
#include <mutex>
#include <vector>
#include "Common/CodeBlock.h"
#endif

#define MEM_PAGE_SIZE (0x1000)
#define MEM_PAGE_MASK ((MEM_PAGE_SIZE)-1)
#define ppsspp_round_page(x) ((((uintptr_t)(x)) + MEM_PAGE_MASK) & ~(MEM_PAGE_MASK))

// On Switch we dont support allocating executable memory here
// See CodeBlock.h
void *AllocateExecutableMemory(size_t size) {
	return nullptr;
}

void *AllocateMemoryPages(size_t size, uint32_t memProtFlags) {
	void* ptr = nullptr;
	size = ppsspp_round_page(size);
	ptr = memalign(MEM_PAGE_SIZE, size);
	return ptr;
}

// No lazy commit here, the whole reservation is backed (and zeroed) up front.
void *ReserveMemoryPages(size_t size) {
	size = ppsspp_round_page(size);
	void *ptr = memalign(MEM_PAGE_SIZE, size);
	if (ptr) {
		memset(ptr, 0, size);
	}
	return ptr;
}

bool CommitMemoryPages(void *ptr, size_t size) {
	return true;
}

void *AllocateAlignedMemory(size_t size, size_t alignment) {
	void* ptr = memalign(alignment, size);

	_assert_msg_(ptr != nullptr, "Failed to allocate aligned memory of size %lu", size);
	return ptr;
}

void FreeMemoryPages(void *ptr, size_t size) {
	if (!ptr)
		return;

	free(ptr);
	return;
}

void FreeExecutableMemory(void *ptr, size_t size) {
	return; // Not supported on Switch
}

void FreeAlignedMemory(void* ptr) {
	if (!ptr)
		return;
		
	free(ptr);
}

bool PlatformIsWXExclusive() {
	return false; // Switch technically is W^X but we use dual mappings instead of reprotecting the pages to allow a W and X mapping
}

bool ProtectMemoryPages(const void* ptr, size_t size, uint32_t memProtFlags) {
	return true;
}

#ifdef __SWITCH2__
static std::mutex jitLock;
static std::vector<Jit *> jits;

Result Switch2JitCreate(Jit *jit, size_t size) {
	Result rc = jitCreate(jit, size);
	if (R_FAILED(rc))
		return rc;
	// Code is patched while the rest of it stays mapped (and may be running): that takes a writable
	// view apart from the running one, which the unmap-write-map kind of JIT doesn't have.
	if (jit->type != JitType_CodeMemory && jit->rw_addr == jit->src_addr) {
		jitClose(jit);
		return MAKERESULT(Module_Libnx, LibnxError_JitUnavailable);
	}
	std::lock_guard<std::mutex> guard(jitLock);
	jits.push_back(jit);
	return rc;
}

void Switch2JitClose(Jit *jit) {
	{
		std::lock_guard<std::mutex> guard(jitLock);
		jits.erase(std::remove(jits.begin(), jits.end(), jit), jits.end());
	}
	jitClose(jit);
}

// start and end are addresses of the executable view.
void Switch2JitPublish(const u8 *start, const u8 *end) {
	if (end <= start)
		return;
	std::lock_guard<std::mutex> guard(jitLock);
	for (Jit *jit : jits) {
		const u8 *rx = (const u8 *)jit->rx_addr;
		if (start < rx || start >= rx + jit->size)
			continue;
		const size_t offset = start - rx;
		const size_t size = end - start;
		u8 *written = (u8 *)jit->rw_addr + offset;
		if (jit->type == JitType_CodeMemory) {
			armDCacheFlush(written, size);
		} else {
			const Result rc = kaihenPublishJitAlias(jit, offset, written, size);
			// What would run next isn't the code that was compiled.
			_assert_msg_(R_SUCCEEDED(rc), "Publishing JIT code failed: %08x", (unsigned)rc);
		}
		return;
	}
}

bool Switch2JitAvailable() {
	static const bool available = [] {
		Jit jit{};
		if (R_FAILED(Switch2JitCreate(&jit, 0x1000)))
			return false;
		Switch2JitClose(&jit);
		return true;
	}();
	return available;
}
#endif

int GetMemoryProtectPageSize() {
	return MEM_PAGE_SIZE;
}
#endif // PPSSPP_PLATFORM(SWITCH)
