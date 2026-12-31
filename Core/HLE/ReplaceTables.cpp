// Copyright (c) 2013- PPSSPP Project.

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

#include "ppsspp_config.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <unordered_map>

#include "Common/CommonTypes.h"
#include "Common/Log.h"
#include "Common/Swap.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/System.h"
#include "Core/CoreTiming.h"
#include "Core/Debugger/Breakpoints.h"
#include "Core/Debugger/MemBlockInfo.h"
#include "Core/Debugger/SymbolMap.h"
#include "Core/MemMap.h"
#include "Core/MIPS/JitCommon/JitCommon.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/MIPSCodeUtils.h"
#include "Core/MIPS/MIPSAnalyst.h"
#include "Core/MIPS/MIPSTables.h"
#include "Core/HLE/ReplaceTables.h"
#include "Core/HLE/FunctionWrappers.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HW/Display.h"
#include "Core/HW/MMIO.h"

#include "GPU/Math3D.h"
#include "GPU/GPU.h"
#include "GPU/GPUCommon.h"
#include "Common/Math/SIMDHeaders.h"
#include "ext/xxhash.h"

enum class GPUReplacementSkip {
	MEMSET = 1,
	MEMCPY = 2,
	MEMMOVE = 4,
};

static int skipGPUReplacements = 0;

// I think these have to be pretty accurate as these are libc replacements,
// but we can probably get away with approximating the VFPU vsin/vcos and vrot
// pretty roughly.
static int Replace_sinf(MIPSState *mips) {
	float f = PARAMF(0);
	RETURNF(sinf(f));
	return 80;  // guess number of cycles
}

static int Replace_cosf(MIPSState *mips) {
	float f = PARAMF(0);
	RETURNF(cosf(f));
	return 80;  // guess number of cycles
}

static int Replace_tanf(MIPSState *mips) {
	float f = PARAMF(0);
	RETURNF(tanf(f));
	return 80;  // guess number of cycles
}

static int Replace_acosf(MIPSState *mips) {
	float f = PARAMF(0);
	RETURNF(acosf(f));
	return 80;  // guess number of cycles
}

static int Replace_asinf(MIPSState *mips) {
	float f = PARAMF(0);
	RETURNF(asinf(f));
	return 80;  // guess number of cycles
}

static int Replace_atanf(MIPSState *mips) {
	float f = PARAMF(0);
	RETURNF(atanf(f));
	return 80;  // guess number of cycles
}

static int Replace_sqrtf(MIPSState *mips) {
	float f = PARAMF(0);
	RETURNF(sqrtf(f));
	return 80;  // guess number of cycles
}

static int Replace_atan2f(MIPSState *mips) {
	float f1 = PARAMF(0);
	float f2 = PARAMF(1);
	RETURNF(atan2f(f1, f2));
	return 120;  // guess number of cycles
}

static int Replace_floorf(MIPSState *mips) {
	float f1 = PARAMF(0);
	RETURNF(floorf(f1));
	return 30;  // guess number of cycles
}

static int Replace_ceilf(MIPSState *mips) {
	float f1 = PARAMF(0);
	RETURNF(ceilf(f1));
	return 30;  // guess number of cycles
}

// Should probably do JIT versions of this, possibly ones that only delegate
// large copies to a C function.
static int Replace_memcpy(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u32 srcPtr = PARAM(1);
	u32 bytes = PARAM(2);
	bool skip = false;
	if (!bytes) {
		RETURN(destPtr);
		return 10;
	}

	if ((skipGPUReplacements & (int)GPUReplacementSkip::MEMCPY) == 0) {
		if (Memory::IsVRAMAddress(destPtr) || Memory::IsVRAMAddress(srcPtr)) {
			skip = gpu->PerformMemoryCopy(destPtr, srcPtr, bytes);
		}
	}
	gpu->NotifyVideoCopy(destPtr, srcPtr, bytes);
	if (!skip && bytes != 0 && !MMIO::Copy(mips, destPtr, srcPtr, bytes)) {
		u8 *dst = Memory::GetPointerWriteRangeOrException(destPtr, bytes);
		const u8 *src = Memory::GetPointerRangeOrException(srcPtr, bytes);

		if (!dst || !src) {
			// Already logged.
		} else if (std::min(destPtr, srcPtr) + bytes > std::max(destPtr, srcPtr)) {
			// Overlap.  Star Ocean breaks if it's not handled in 16 bytes blocks.
			// Each block is loaded whole before it's stored, which memmove does on every host (memcpy of
			// a block that overlaps itself depends on the C library).
			const u32 blocks = bytes & ~0x0f;
			for (u32 offset = 0; offset < blocks; offset += 0x10) {
				memmove(dst + offset, src + offset, 0x10);
			}
			for (u32 offset = blocks; offset < bytes; ++offset) {
				dst[offset] = src[offset];
			}
		} else {
			memmove(dst, src, bytes);
		}
	}
	RETURN(destPtr);

	if (MemBlockInfoDetailed(bytes)) {
		// It's pretty common that games will copy video data.
		// Detect that by manually reading the tag when the size looks right.
		if (bytes == 512 * 272 * 4) {
			char tagData[128];
			size_t tagSize = FormatMemWriteTagAt(tagData, sizeof(tagData), "ReplaceMemcpy/", srcPtr, bytes);
			NotifyMemInfo(MemBlockFlags::READ, srcPtr, bytes, tagData, tagSize);
			NotifyMemInfo(MemBlockFlags::WRITE, destPtr, bytes, tagData, tagSize);

			if (!strcmp(tagData, "ReplaceMemcpy/VideoDecode") || !strcmp(tagData, "ReplaceMemcpy/VideoDecodeRange")) {
				gpu->PerformWriteFormattedFromMemory(destPtr, bytes, 512, GE_FORMAT_8888);
			}
		} else {
			NotifyMemInfoCopy(destPtr, srcPtr, bytes, "ReplaceMemcpy/");
		}
	}

	return 10 + bytes / 4;  // approximation
}

static int Replace_memcpy_jak(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u32 srcPtr = PARAM(1);
	u32 bytes = PARAM(2);

	if (bytes == 0) {
		RETURN(destPtr);
		return 5;
	}

	bool skip = false;
	bool sliced = false;
	static constexpr uint32_t SLICE_SIZE = 32768;

	if ((skipGPUReplacements & (int)GPUReplacementSkip::MEMCPY) == 0) {
		if (Memory::IsVRAMAddress(destPtr) || Memory::IsVRAMAddress(srcPtr)) {
			skip = gpu->PerformMemoryCopy(destPtr, srcPtr, bytes);
		}
	}
	gpu->NotifyVideoCopy(destPtr, srcPtr, bytes);
	if (!skip && bytes > SLICE_SIZE && bytes != 512 * 272 * 4 && !PSP_CoreParameter().compat.flags().DisableMemcpySlicing) {
		// This is a very slow func.  To avoid thread blocking, do a slice at a time.
		// Avoiding exactly 512 * 272 * 4 to detect videos, though.
		bytes = SLICE_SIZE;
		sliced = true;
	}
	if (!skip && bytes != 0) {
		u8 *dst = Memory::GetPointerWriteRangeOrException(destPtr, bytes);
		const u8 *src = Memory::GetPointerRangeOrException(srcPtr, bytes);

		if (dst && src) {
			// Jak style overlap.
			for (u32 i = 0; i < bytes; i++) {
				dst[i] = src[i];
			}
		}
	}

	if (sliced) {
		mips->r[MIPS_REG_A0] += SLICE_SIZE;
		mips->r[MIPS_REG_A1] += SLICE_SIZE;
		mips->r[MIPS_REG_A2] -= SLICE_SIZE;
	} else {
		// Jak relies on more registers coming out right than the ABI specifies.
		// See the disassembly of the function for the explanations for these...
		mips->r[MIPS_REG_T0] = 0;
		mips->r[MIPS_REG_A0] = -1;
		mips->r[MIPS_REG_A2] = 0;
		// Even after slicing, this ends up correct.
		mips->r[MIPS_REG_A3] = destPtr + bytes;
		RETURN(destPtr);
	}

	if (MemBlockInfoDetailed(bytes)) {
		// It's pretty common that games will copy video data.
		// Detect that by manually reading the tag when the size looks right.
		if (bytes == 512 * 272 * 4) {
			char tagData[128];
			size_t tagSize = FormatMemWriteTagAt(tagData, sizeof(tagData), "ReplaceMemcpy/", srcPtr, bytes);
			NotifyMemInfo(MemBlockFlags::READ, srcPtr, bytes, tagData, tagSize);
			NotifyMemInfo(MemBlockFlags::WRITE, destPtr, bytes, tagData, tagSize);

			if (!strcmp(tagData, "ReplaceMemcpy/VideoDecode") || !strcmp(tagData, "ReplaceMemcpy/VideoDecodeRange")) {
				gpu->PerformWriteFormattedFromMemory(destPtr, bytes, 512, GE_FORMAT_8888);
			}
		} else {
			NotifyMemInfoCopy(destPtr, srcPtr, bytes, "ReplaceMemcpy/");
		}
	}

	if (sliced) {
		// Negative causes the function to be run again for the next slice.
		return 5 + bytes * -8 + 2;
	}
	return 5 + bytes * 8 + 2;  // approximation. This is a slow memcpy - a byte copy loop..
}

static int Replace_memcpy16(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u32 srcPtr = PARAM(1);
	u32 bytes = PARAM(2) * 16;
	bool skip = false;

	if ((skipGPUReplacements & (int)GPUReplacementSkip::MEMCPY) == 0 && bytes != 0) {
		if (Memory::IsVRAMAddress(destPtr) || Memory::IsVRAMAddress(srcPtr)) {
			skip = gpu->PerformMemoryCopy(destPtr, srcPtr, bytes);
		}
	}
	gpu->NotifyVideoCopy(destPtr, srcPtr, bytes);
	if (!skip && bytes != 0 && !MMIO::Copy(mips, destPtr, srcPtr, bytes)) {
		u8 *dst = Memory::GetPointerWriteRangeOrException(destPtr, bytes);
		const u8 *src = Memory::GetPointerRangeOrException(srcPtr, bytes);
		if (dst && src) {
			memmove(dst, src, bytes);
		}
	}
	RETURN(destPtr);

	if (MemBlockInfoDetailed(bytes)) {
		NotifyMemInfoCopy(destPtr, srcPtr, bytes, "ReplaceMemcpy16/");
	}

	return 10 + bytes / 4;  // approximation
}

static int Replace_memcpy_swizzled(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u32 srcPtr = PARAM(1);
	u32 pitch = PARAM(2);
	u32 h = PARAM(4);
	if ((skipGPUReplacements & (int)GPUReplacementSkip::MEMCPY) == 0) {
		if (Memory::IsVRAMAddress(srcPtr)) {
			gpu->PerformReadbackToMemory(srcPtr, pitch * h);
		}
	}
	// The loops go in whole 16x8 blocks, so they can touch more than pitch * h.
	const u64 rows = ((u64)h + 7) & ~7ULL;
	const u64 cols = ((u64)pitch + 15) & ~15ULL;
	const u64 dstSize = rows * cols;
	const u64 srcSize = rows ? (rows - 1) * pitch + cols : 0;
	u8 *dstp = dstSize <= 0xFFFFFFFF ? Memory::GetPointerWriteRangeOrException(destPtr, (u32)dstSize) : nullptr;
	const u8 *srcp = srcSize <= 0xFFFFFFFF ? Memory::GetPointerRangeOrException(srcPtr, (u32)srcSize) : nullptr;

	if (dstp && srcp && h != 0 && pitch != 0) {
		const u8 *ysrcp = srcp;
		for (u32 y = 0; y < h; y += 8) {
			const u8 *xsrcp = ysrcp;
			for (u32 x = 0; x < pitch; x += 16) {
				const u8 *src = xsrcp;
				for (int n = 0; n < 8; ++n) {
					memcpy(dstp, src, 16);
					src += pitch;
					dstp += 16;
				}
				xsrcp += 16;
			}
			ysrcp += 8 * pitch;
		}
	}

	RETURN(0);

	if (MemBlockInfoDetailed(pitch * h)) {
		NotifyMemInfoCopy(destPtr, srcPtr, pitch * h, "ReplaceMemcpySwizzle/");
	}

	return 10 + (pitch * h) / 4;  // approximation
}

static int Replace_memmove(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u32 srcPtr = PARAM(1);
	u32 bytes = PARAM(2);
	bool skip = false;

	if ((skipGPUReplacements & (int)GPUReplacementSkip::MEMMOVE) == 0 && bytes != 0) {
		if (Memory::IsVRAMAddress(destPtr) || Memory::IsVRAMAddress(srcPtr)) {
			skip = gpu->PerformMemoryCopy(destPtr, srcPtr, bytes);
		}
	}
	gpu->NotifyVideoCopy(destPtr, srcPtr, bytes);
	if (!skip && bytes != 0 && !MMIO::Copy(mips, destPtr, srcPtr, bytes)) {
		u8 *dst = Memory::GetPointerWriteRangeOrException(destPtr, bytes);
		const u8 *src = Memory::GetPointerRangeOrException(srcPtr, bytes);
		if (dst && src) {
			memmove(dst, src, bytes);
		}
	}
	RETURN(destPtr);

	if (MemBlockInfoDetailed(bytes)) {
		NotifyMemInfoCopy(destPtr, srcPtr, bytes, "ReplaceMemmove/");
	}

	return 10 + bytes / 4;  // approximation
}

static int Replace_memset(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u8 value = PARAM(1);
	u32 bytes = PARAM(2);
	bool skip = false;
	if (Memory::IsVRAMAddress(destPtr) && (skipGPUReplacements & (int)GPUReplacementSkip::MEMSET) == 0) {
		skip = gpu->PerformMemorySet(destPtr, value, bytes);
	}
	if (!skip && bytes != 0) {
		u8 *dst = Memory::GetPointerWriteRangeOrException(destPtr, bytes);
		if (dst) {
			memset(dst, value, bytes);
		}
	}
	RETURN(destPtr);

	NotifyMemInfo(MemBlockFlags::WRITE, destPtr, bytes, "ReplaceMemset");

	return 10 + bytes / 4;  // approximation
}

static int Replace_memset_jak(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u8 value = PARAM(1);
	u32 bytes = PARAM(2);

	if (bytes == 0) {
		RETURN(destPtr);
		return 5;
	}

	bool skip = false;
	bool sliced = false;
	static constexpr uint32_t SLICE_SIZE = 32768;
	if (Memory::IsVRAMAddress(destPtr) && (skipGPUReplacements & (int)GPUReplacementSkip::MEMSET) == 0) {
		skip = gpu->PerformMemorySet(destPtr, value, bytes);
	}
	if (!skip && bytes > SLICE_SIZE && !PSP_CoreParameter().compat.flags().DisableMemcpySlicing) {
		// This is a very slow func.  To avoid thread blocking, do a slice at a time.
		bytes = SLICE_SIZE;
		sliced = true;
	}
	if (!skip && bytes != 0) {
		u8 *dst = Memory::GetPointerWriteRangeOrException(destPtr, bytes);
		if (dst) {
			memset(dst, value, bytes);
		}
	}

	NotifyMemInfo(MemBlockFlags::WRITE, destPtr, bytes, "ReplaceMemset");

	if (sliced) {
		mips->r[MIPS_REG_A0] += SLICE_SIZE;
		mips->r[MIPS_REG_A2] -= SLICE_SIZE;

		// This is approximate, and must be a negative value.
		// Negative causes the function to be run again for the next slice.
		return 5 + (int)SLICE_SIZE * -6 + 2;
	}

	// Even after slicing, this ends up correct.
	mips->r[MIPS_REG_T0] = destPtr + bytes;
	mips->r[MIPS_REG_A2] = -1;
	mips->r[MIPS_REG_A3] = -1;
	RETURN(destPtr);

	return 5 + bytes * 6 + 2;  // approximation
}

static uint32_t SafeStringLen(const uint32_t ptr, uint32_t maxLen = 0x07FFFFFF) {
	maxLen = Memory::ClampValidSizeAt(ptr, 0x07FFFFFF);
	const uint8_t *p = Memory::GetPointerRangeOrException(ptr, maxLen);
	if (!p)
		return 0;
	const uint8_t *end = (const uint8_t *)memchr(p, '\0', maxLen);
	if (!end)
		return 0;
	return (uint32_t)(end - p);
}

static int Replace_strlen(MIPSState *mips) {
	u32 srcPtr = PARAM(0);
	u32 len = SafeStringLen(srcPtr);
	RETURN(len);
	return 7 + len * 4;  // approximation
}

static int Replace_strcpy(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u32 srcPtr = PARAM(1);
	u32 len = SafeStringLen(srcPtr);
	char *dst = (char *)Memory::GetPointerWriteRangeOrException(destPtr, len);
	const char *src = (const char *)Memory::GetPointerRangeOrException(srcPtr, len);
	if (dst && src && len != 0) {
		strcpy(dst, src);
	}
	RETURN(destPtr);
	return 10;  // approximation
}

static int Replace_strncpy(MIPSState *mips) {
	u32 destPtr = PARAM(0);
	u32 srcPtr = PARAM(1);
	u32 bytes = PARAM(2);
	char *dst = (char *)Memory::GetPointerRangeOrException(destPtr, bytes);
	u32 srcLen = SafeStringLen(srcPtr, bytes);
	const char *src = (const char *)Memory::GetPointerRangeOrException(srcPtr, srcLen == 0 ? bytes : srcLen);
	if (dst && src && bytes != 0) {
		strncpy(dst, src, bytes);
	}
	RETURN(destPtr);
	return 10;  // approximation
}

static int Replace_strcmp(MIPSState *mips) {
	u32 aLen = SafeStringLen(PARAM(0));
	const char *a = (const char *)Memory::GetPointerRangeOrException(PARAM(0), aLen);
	u32 bLen = SafeStringLen(PARAM(1));
	const char *b = (const char *)Memory::GetPointerRangeOrException(PARAM(1), bLen);
	if (a && b && aLen != 0 && bLen != 0) {
		RETURN(strcmp(a, b));
	} else {
		RETURN(0);
	}
	return 10;  // approximation
}

static int Replace_strncmp(MIPSState *mips) {
	u32 bytes = PARAM(2);
	u32 aLen = SafeStringLen(PARAM(0), bytes);
	const char *a = (const char *)Memory::GetPointerRangeOrException(PARAM(0), aLen == 0 ? bytes : aLen);
	u32 bLen = SafeStringLen(PARAM(1), bytes);
	const char *b = (const char *)Memory::GetPointerRangeOrException(PARAM(1), bLen == 0 ? bytes : bLen);
	if (a && b && bytes != 0) {
		RETURN(strncmp(a, b, bytes));
	} else {
		RETURN(0);
	}
	return 10 + bytes / 4;  // approximation
}

static int Replace_fabsf(MIPSState *mips) {
	RETURNF(fabsf(PARAMF(0)));
	return 4;
}

static int Replace_vmmul_q_transp(MIPSState *mips) {
	float_le *out = (float_le *)Memory::GetPointerRangeOrException(PARAM(0), 16 * 4);
	const float_le *a = (const float_le *)Memory::GetPointerRangeOrException(PARAM(1), 16 * 4);
	const float_le *b = (const float_le *)Memory::GetPointerRangeOrException(PARAM(2), 16 * 4);

	// TODO: Actually use an optimized matrix multiply here...
	if (out && b && a) {
#ifdef COMMON_BIG_ENDIAN
		float outn[16], an[16], bn[16];
		for (int i = 0; i < 16; ++i) {
			an[i] = a[i];
			bn[i] = b[i];
		}
		Matrix4ByMatrix4(outn, bn, an);
		for (int i = 0; i < 16; ++i) {
			out[i] = outn[i];
		}
#else
		Matrix4ByMatrix4(out, b, a);
#endif
	}
	return 16;
}

// a0 = pointer to destination address
// a1 = matrix
// a2 = source address
static int Replace_gta_dl_write_matrix(MIPSState *mips) {
	u32_le *ptr = (u32_le *)Memory::GetPointerWriteRangeOrException(PARAM(0), 4);
	const u32_le *src = (const u32_le *)Memory::GetPointerRangeOrException(PARAM(2), 16);
	u32 matrix = PARAM(1) << 24;

	if (!ptr || !src) {
		RETURN(0);
		return 38;
	}

	u32_le *dest = (u32_le *)Memory::GetPointerWriteRangeOrException(ptr[0], 12 * 4);
	if (!dest) {
		RETURN(0);
		return 38;
	}

#if PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64)
	__m128i topBytes = _mm_set1_epi32(matrix);
	__m128i m0 = _mm_loadu_si128((const __m128i *)src);
	__m128i m1 = _mm_loadu_si128((const __m128i *)(src + 4));
	__m128i m2 = _mm_loadu_si128((const __m128i *)(src + 8));
	__m128i m3 = _mm_loadu_si128((const __m128i *)(src + 12));
	m0 = _mm_or_si128(_mm_srli_epi32(m0, 8), topBytes);
	m1 = _mm_or_si128(_mm_srli_epi32(m1, 8), topBytes);
	m2 = _mm_or_si128(_mm_srli_epi32(m2, 8), topBytes);
	m3 = _mm_or_si128(_mm_srli_epi32(m3, 8), topBytes);
	// These three stores overlap by a word, due to the offsets.
	_mm_storeu_si128((__m128i *)dest, m0);
	_mm_storeu_si128((__m128i *)(dest + 3), m1);
	_mm_storeu_si128((__m128i *)(dest + 6), m2);
	// Store the last one in parts to not overwrite forwards (probably mostly risk free though)
	_mm_storel_epi64((__m128i *)(dest + 9), m3);
	m3 = _mm_srli_si128(m3, 8);
	_mm_store_ss((float *)(dest + 11), _mm_castsi128_ps(m3));
#else
	// Bit tricky to SIMD (note the offsets) but should be doable if not perfect
	dest[0] = matrix | (src[0] >> 8);
	dest[1] = matrix | (src[1] >> 8);
	dest[2] = matrix | (src[2] >> 8);
	dest[3] = matrix | (src[4] >> 8);
	dest[4] = matrix | (src[5] >> 8);
	dest[5] = matrix | (src[6] >> 8);
	dest[6] = matrix | (src[8] >> 8);
	dest[7] = matrix | (src[9] >> 8);
	dest[8] = matrix | (src[10] >> 8);
	dest[9] = matrix | (src[12] >> 8);
	dest[10] = matrix | (src[13] >> 8);
	dest[11] = matrix | (src[14] >> 8);
#endif

	(*ptr) += 0x30;

	RETURN(0);
	return 38;
}


// TODO: Inline into a few NEON or SSE instructions - especially if a1 is a known immediate!
// Anyway, not sure if worth it. There's not that many matrices written per frame normally.
static int Replace_dl_write_matrix(MIPSState *mips) {
	u32_le *dlStruct = (u32_le *)Memory::GetPointerWriteRangeOrException(PARAM(0), 3 * 4);
	const u32_le *src = (const u32_le *)Memory::GetPointerRangeOrException(PARAM(2), 16 * 4);

	if (!dlStruct || !src) {
		RETURN(0);
		return 60;
	}

	u32 matrix = 0;
	int count = 12;
	switch (PARAM(1)) {
	case 3:
		matrix = 0x40000000;  // tex mtx
		break;
	case 2:
		matrix = 0x3A000000;
		break;
	case 1:
		matrix = 0x3C000000;
		break;
	case 0:
		matrix = 0x3E000000;
		count = 16;
		break;
	}

	u32_le *dest = (u32_le *)Memory::GetPointerWriteRangeOrException(dlStruct[2], 4 + count * 4);
	if (!dest) {
		RETURN(0);
		return 60;
	}
	
	*dest++ = matrix;
	matrix += 0x01000000;

	if (count == 16) {
		// Ultra SIMD friendly! These intrinsics generate pretty much perfect code,
		// no point in hand rolling.
#if PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64)
		__m128i topBytes = _mm_set1_epi32(matrix);
		__m128i m0 = _mm_loadu_si128((const __m128i *)src);
		__m128i m1 = _mm_loadu_si128((const __m128i *)(src + 4));
		__m128i m2 = _mm_loadu_si128((const __m128i *)(src + 8));
		__m128i m3 = _mm_loadu_si128((const __m128i *)(src + 12));
		m0 = _mm_or_si128(_mm_srli_epi32(m0, 8), topBytes);
		m1 = _mm_or_si128(_mm_srli_epi32(m1, 8), topBytes);
		m2 = _mm_or_si128(_mm_srli_epi32(m2, 8), topBytes);
		m3 = _mm_or_si128(_mm_srli_epi32(m3, 8), topBytes);
		_mm_storeu_si128((__m128i *)dest, m0);
		_mm_storeu_si128((__m128i *)(dest + 4), m1);
		_mm_storeu_si128((__m128i *)(dest + 8), m2);
		_mm_storeu_si128((__m128i *)(dest + 12), m3);
#else
#if 0
		//TODO: Finish NEON, make conditional somehow
		uint32x4_t topBytes = vdupq_n_u32(matrix);
		uint32x4_t m0 = vld1q_u32(dataPtr);
		uint32x4_t m1 = vld1q_u32(dataPtr + 4);
		uint32x4_t m2 = vld1q_u32(dataPtr + 8);
		uint32x4_t m3 = vld1q_u32(dataPtr + 12);
		m0 = vorr_u32(vsri_n_u32(m0, 8), topBytes);  // TODO: look into VSRI
		m1 = vorr_u32(vshr_n_u32(m1, 8), topBytes);
		m2 = vorr_u32(vshr_n_u32(m2, 8), topBytes);
		m3 = vorr_u32(vshr_n_u32(m3, 8), topBytes);
		vst1q_u32(dlPtr, m0);
		vst1q_u32(dlPtr + 4, m1);
		vst1q_u32(dlPtr + 8, m2);
		vst1q_u32(dlPtr + 12, m3);
#endif
		for (int i = 0; i < count; i++) {
			dest[i] = matrix | (src[i] >> 8);
		}
#endif
	} else {
#if PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64)
		__m128i topBytes = _mm_set1_epi32(matrix);
		__m128i m0 = _mm_loadu_si128((const __m128i *)src);
		__m128i m1 = _mm_loadu_si128((const __m128i *)(src + 4));
		__m128i m2 = _mm_loadu_si128((const __m128i *)(src + 8));
		__m128i m3 = _mm_loadu_si128((const __m128i *)(src + 12));
		m0 = _mm_or_si128(_mm_srli_epi32(m0, 8), topBytes);
		m1 = _mm_or_si128(_mm_srli_epi32(m1, 8), topBytes);
		m2 = _mm_or_si128(_mm_srli_epi32(m2, 8), topBytes);
		m3 = _mm_or_si128(_mm_srli_epi32(m3, 8), topBytes);
		// These three stores overlap by a word, due to the offsets.
		_mm_storeu_si128((__m128i *)dest, m0);
		_mm_storeu_si128((__m128i *)(dest + 3), m1);
		_mm_storeu_si128((__m128i *)(dest + 6), m2);
		// Store the last one in parts to not overwrite forwards (probably mostly risk free though)
		_mm_storel_epi64((__m128i *)(dest + 9), m3);
		m3 = _mm_srli_si128(m3, 8);
		_mm_store_ss((float *)(dest + 11), _mm_castsi128_ps(m3));
#else
		// Bit tricky to SIMD (note the offsets) but should be doable if not perfect
		dest[0] = matrix | (src[0] >> 8);
		dest[1] = matrix | (src[1] >> 8);
		dest[2] = matrix | (src[2] >> 8);
		dest[3] = matrix | (src[4] >> 8);
		dest[4] = matrix | (src[5] >> 8);
		dest[5] = matrix | (src[6] >> 8);
		dest[6] = matrix | (src[8] >> 8);
		dest[7] = matrix | (src[9] >> 8);
		dest[8] = matrix | (src[10] >> 8);
		dest[9] = matrix | (src[12] >> 8);
		dest[10] = matrix | (src[13] >> 8);
		dest[11] = matrix | (src[14] >> 8);
#endif
	}

	NotifyMemInfo(MemBlockFlags::READ, PARAM(2), 16 * sizeof(float), "ReplaceDLWriteMatrix");
	NotifyMemInfo(MemBlockFlags::WRITE, PARAM(0) + 2 * sizeof(u32), sizeof(u32), "ReplaceDLWriteMatrix");
	NotifyMemInfo(MemBlockFlags::WRITE, dlStruct[2], (count + 1) * sizeof(u32), "ReplaceDLWriteMatrix");

	dlStruct[2] += (1 + count) * 4;
	RETURN(dlStruct[2]);
	return 60;
}

static bool GetMIPSStaticAddress(const MIPSState *mips, u32 &addr, s32 lui_offset, s32 lw_offset) {
	const MIPSOpcode upper = Memory::Read_Instruction(mips->pc + lui_offset);
	if (upper != MIPS_MAKE_LUI(MIPS_GET_RT(upper), upper & 0xffff)) {
		return false;
	}
	const MIPSOpcode lower = Memory::Read_Instruction(mips->pc + lw_offset);
	if (lower != MIPS_MAKE_LW(MIPS_GET_RT(lower), MIPS_GET_RS(lower), lower & 0xffff)) {
		if (lower != MIPS_MAKE_ORI(MIPS_GET_RT(lower), MIPS_GET_RS(lower), lower & 0xffff)) {
			return false;
		}
	}
	addr = ((upper & 0xffff) << 16) + (s16)(lower & 0xffff);
	return true;
}

static bool GetMIPSGPAddress(const MIPSState *mips, u32 &addr, s32 offset) {
	const MIPSOpcode loadOp = Memory::Read_Instruction(mips->pc + offset);
	if (MIPS_GET_RS(loadOp) == MIPS_REG_GP) {
		s16 gpoff = (s16)(u16)(loadOp & 0x0000FFFF);
		addr = mips->r[MIPS_REG_GP] + gpoff;
		return true;
	}

	return false;
}

static int Hook_godseaterburst_blit_texture(MIPSState *mips) {
	u32 texaddr;
	// Only if there's no texture.
	if (!GetMIPSStaticAddress(mips, texaddr, 0x000c, 0x0030) || !Memory::IsValid4AlignedAddress(texaddr)) {
		return 0;
	}

	u32 fb_infoaddr;
	if (Memory::ReadUnchecked_U32(texaddr) != 0 || !GetMIPSStaticAddress(mips, fb_infoaddr, 0x01d0, 0x01d4) || !Memory::IsValid4AlignedAddress(fb_infoaddr)) {
		return 0;
	}

	const u32 fb_info = Memory::ReadUnchecked_U32(fb_infoaddr);
	if (!Memory::IsValid4AlignedAddress(fb_info)) {
		return 0;
	}

	const u32 fb_address = Memory::ReadUnchecked_U32(fb_info);
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "godseaterburst_blit_texture");
	}
	return 0;
}

static int Hook_godseaterburst_depthmask_5551(MIPSState *mips) {
	// This function copies the 5551 framebuffer to a temporary, generating alpha based on depth.
	// Depth is optional, in which case all pixels get full alpha.
	// Called when your avatar changes to screenshot for save data.
	uint32_t colorBuffer = mips->r[MIPS_REG_A1];
	uint32_t depthBuffer = mips->r[MIPS_REG_T2];
	uint32_t byteStride = mips->r[MIPS_REG_A2];
	uint32_t height = mips->r[MIPS_REG_T1];
	const u64 size64 = (u64)byteStride * height;
	if (size64 > 0xFFFFFFFF)
		return 0;
	uint32_t size = (uint32_t)size64;

	if (!Memory::IsVRAMAddress(colorBuffer) || !Memory::IsValidRange(colorBuffer, size))
		return 0;
	if (depthBuffer != 0) {
		if (!Memory::IsVRAMAddress(depthBuffer) || !Memory::IsValidRange(depthBuffer, size))
			return 0;

		// This is added to read from the linearized mirror.
		uint32_t depthMirror = depthBuffer + 0x00200000;
		// Depth download required, or it won't work and will be transparent.
		gpu->PerformMemoryCopy(depthMirror, depthMirror, size, GPUCopyFlag::FORCE_DST_MATCH_MEM | GPUCopyFlag::DEPTH_REQUESTED);
		NotifyMemInfo(MemBlockFlags::WRITE, depthMirror, size, "godseaterburst_depthmask_5551");
	}

	gpu->PerformReadbackToMemory(colorBuffer, size);
	NotifyMemInfo(MemBlockFlags::WRITE, colorBuffer, size, "godseaterburst_depthmask_5551");

	return 0;
}

static int Hook_hexyzforce_monoclome_thread(MIPSState *mips) {
	u32 fb_info;
	if (!GetMIPSStaticAddress(mips, fb_info, -4, 0)) {
		return 0;
	}
	if (!Memory::IsValid4AlignedAddress(fb_info)) {
		return 0;
	}
	const u32 fb_address = Memory::ReadUnchecked_U32(fb_info);
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "hexyzforce_monoclome_thread");
	}
	return 0;
}

static int Hook_starocean_write_stencil(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_T7];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformWriteStencilFromMemory(fb_address, 0x00088000, WriteStencil::IGNORE_ALPHA);
	}
	return 0;
}

static int Hook_topx_create_saveicon(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_V0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformMemoryCopy(fb_address, fb_address, 0x00044000, GPUCopyFlag::FORCE_DST_MATCH_MEM | GPUCopyFlag::DISALLOW_CREATE_VFB);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "topx_create_saveicon");
	}
	return 0;
}

static int Hook_ff1_battle_effect(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A1];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "ff1_battle_effect");
	}
	return 0;
}

static int Hook_dissidia_recordframe_avi(MIPSState *mips) {
	// This is called once per frame, and records that frame's data to avi.
	const u32 fb_address = mips->r[MIPS_REG_A1];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "dissidia_recordframe_avi");
	}
	return 0;
}

static int Hook_brandish_download_frame(MIPSState *mips) {
	u32 fb_infoaddr;
	if (!GetMIPSStaticAddress(mips, fb_infoaddr, 0x2c, 0x30)) {
		return 0;
	}
	if (!Memory::IsValid4AlignedRange(fb_infoaddr, 256)) {  // TODO: Figure out the right range to check.
		return 0;
	}
	const u32 fb_info = Memory::ReadUnchecked_U32(fb_infoaddr);
	const MIPSOpcode fb_index_load = Memory::Read_Instruction(mips->pc + 0x38);
	if (fb_index_load != MIPS_MAKE_LW(MIPS_GET_RT(fb_index_load), MIPS_GET_RS(fb_index_load), fb_index_load & 0xffff)) {
		return 0;
	}
	const int fb_index_offset = (s16)(fb_index_load & 0xffff);
	const u32 fb_index = (Memory::ReadUnchecked_U32(fb_info + fb_index_offset) + 1) & 1;
	const u32 fb_address = 0x4000000 + (0x44000 * fb_index);
	const u32 dest_address = mips->r[MIPS_REG_A1];
	if (Memory::IsRAMAddress(dest_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "brandish_download_frame");
	}
	return 0;
}

static int Hook_growlanser_create_saveicon(MIPSState *mips) {
	const u32 fb_address = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_SP] + 4);
	const u32 fmt = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_SP]);
	const u32 sz = fmt == GE_FORMAT_8888 ? 0x00088000 : 0x00044000;
	if (Memory::IsVRAMAddress(fb_address) && fmt <= 3) {
		gpu->PerformMemoryCopy(fb_address, fb_address, sz, GPUCopyFlag::FORCE_DST_MATCH_MEM | GPUCopyFlag::DISALLOW_CREATE_VFB);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, sz, "growlanser_create_saveicon");
	}
	return 0;
}

static int Hook_sd_gundam_g_generation_download_frame(MIPSState *mips) {
	const u32 fb_address = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_SP] + 8);
	const u32 fmt = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_SP] + 4);
	const u32 sz = fmt == GE_FORMAT_8888 ? 0x00088000 : 0x00044000;
	if (Memory::IsVRAMAddress(fb_address) && fmt <= 3) {
		gpu->PerformReadbackToMemory(fb_address, sz);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, sz, "sd_gundam_g_generation_download_frame");
	}
	return 0;
}

static int Hook_narisokonai_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_V0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "narisokonai_download_frame");
	}
	return 0;
}

static int Hook_kirameki_school_life_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A2];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "kirameki_school_life_download_frame");
	}
	return 0;
}

static int Hook_orenoimouto_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A4];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "orenoimouto_download_frame");
	}
	return 0;
}

static int Hook_sakurasou_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_V0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "sakurasou_download_frame");
	}
	return 0;
}

static int Hook_suikoden1_and_2_download_frame_1(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_S4];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "suikoden1_and_2_download_frame_1");
	}
	return 0;
}

static int Hook_suikoden1_and_2_download_frame_2(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_S2];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "suikoden1_and_2_download_frame_2");
	}
	return 0;
}

static int Hook_rezel_cross_download_frame(MIPSState *mips) {
	const u32 fb_address = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_SP] + 0x1C);
	const u32 fmt = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_SP] + 0x14);
	const u32 sz = fmt == GE_FORMAT_8888 ? 0x00088000 : 0x00044000;
	if (Memory::IsVRAMAddress(fb_address) && fmt <= 3) {
		gpu->PerformReadbackToMemory(fb_address, sz);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, sz, "rezel_cross_download_frame");
	}
	return 0;
}

static int Hook_kagaku_no_ensemble_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_V0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "kagaku_no_ensemble_download_frame");
	}
	return 0;
}

static int Hook_soranokiseki_fc_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A2];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "soranokiseki_fc_download_frame");
	}
	return 0;
}

static int Hook_soranokiseki_sc_download_frame(MIPSState *mips) {
	u32 fb_infoaddr;
	if (!GetMIPSStaticAddress(mips, fb_infoaddr, 0x28, 0x2C)) {
		return 0;
	}
	if (!Memory::IsValid4AlignedAddress(fb_infoaddr)) {
		return 0;
	}

	const u32 fb_info = Memory::ReadUnchecked_U32(fb_infoaddr);
	const MIPSOpcode fb_index_load = Memory::Read_Instruction(mips->pc + 0x34);
	if (fb_index_load != MIPS_MAKE_LW(MIPS_GET_RT(fb_index_load), MIPS_GET_RS(fb_index_load), fb_index_load & 0xffff)) {
		return 0;
	}
	const int fb_index_offset = (s16)(fb_index_load & 0xffff);
	const u32 fb_index = (Memory::ReadUnchecked_U32(fb_info + fb_index_offset) + 1) & 1;
	const u32 fb_address = 0x4000000 + (0x44000 * fb_index);
	const u32 dest_address = mips->r[MIPS_REG_A1];
	if (Memory::IsRAMAddress(dest_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "soranokiseki_sc_download_frame");
	}
	return 0;
}

static int Hook_bokunonatsuyasumi4_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A3];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "bokunonatsuyasumi4_download_frame");
	}
	return 0;
}

static int Hook_danganronpa2_1_download_frame(MIPSState *mips) {
	const u32 fb_base = mips->r[MIPS_REG_V0];
	const u32 fb_offset = mips->r[MIPS_REG_V1];
	const u32 fb_offset_fix = fb_offset & 0xFFFFFFFC;
	const u32 fb_address = fb_base + fb_offset_fix;
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "danganronpa2_1_download_frame");
	}
	return 0;
}

static int Hook_danganronpa2_2_download_frame(MIPSState *mips) {
	const u32 fb_base = mips->r[MIPS_REG_V0];
	const u32 fb_offset = mips->r[MIPS_REG_V1];
	const u32 fb_offset_fix = fb_offset & 0xFFFFFFFC;
	const u32 fb_address = fb_base + fb_offset_fix;
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "danganronpa2_2_download_frame");
	}
	return 0;
}

static int Hook_danganronpa1_1_download_frame(MIPSState *mips) {
	const u32 fb_base = mips->r[MIPS_REG_A5];
	const u32 fb_offset = mips->r[MIPS_REG_V0];
	const u32 fb_offset_fix = fb_offset & 0xFFFFFFFC;
	const u32 fb_address = fb_base + fb_offset_fix;
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "danganronpa1_1_download_frame");
	}
	return 0;
}

static int Hook_danganronpa1_2_download_frame(MIPSState *mips) {
	const MIPSOpcode instruction = Memory::Read_Instruction(mips->pc + 0x8);
	const int reg_num = instruction >> 11 & 31;
	const u32 fb_base = mips->r[reg_num];
	const u32 fb_offset = mips->r[MIPS_REG_V0];
	const u32 fb_offset_fix = fb_offset & 0xFFFFFFFC;
	const u32 fb_address = fb_base + fb_offset_fix;
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "danganronpa1_2_download_frame");
	}
	return 0;
}

static int Hook_kankabanchoutbr_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A1];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "kankabanchoutbr_download_frame");
	}
	return 0;
}

// The bloom's bright pass runs on the CPU: it thresholds the 128x128 565 buffer the game renders the
// scene into, 0x8000 bytes past its output (0417c000 -> 04174000), and the output is drawn over the scene.
// Without a readback here it thresholds whatever frame was last downloaded, which sticks on screen.
// The function starts 8 bytes in, after a `b self` stub the analyzer counts as part of it.
static int Hook_kankabanchoutbr_bloom_threshold(MIPSState *mips) {
	const u32 obj = mips->r[MIPS_REG_A0];
	if (!Memory::IsValid4AlignedAddress(obj + 0x10)) {
		return 0;
	}
	const u32 src = Memory::ReadUnchecked_U32(obj + 0x10) + 0x8000;
	if (Memory::IsVRAMAddress(src)) {
		gpu->PerformReadbackToMemory(src, 0x8000);
		NotifyMemInfo(MemBlockFlags::WRITE, src, 0x8000, "kankabanchoutbr_bloom_threshold");
	}
	return 0;
}

static int Hook_orenoimouto_download_frame_2(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A4];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "orenoimouto_download_frame_2");
	}
	return 0;
}

static int Hook_rewrite_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "rewrite_download_frame");
	}
	return 0;
}

static int Hook_kudwafter_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "kudwafter_download_frame");
	}
	return 0;
}

static int Hook_kumonohatateni_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "kumonohatateni_download_frame");
	}
	return 0;
}

static int Hook_otomenoheihou_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "otomenoheihou_download_frame");
	}
	return 0;
}

static int Hook_grisaianokajitsu_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "grisaianokajitsu_download_frame");
	}
	return 0;
}

static int Hook_kokoroconnect_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A3];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "kokoroconnect_download_frame");
	}
	return 0;
}

static int Hook_toheart2_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A1];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "toheart2_download_frame");
	}
	return 0;
}

static int Hook_toheart2_download_frame_2(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "toheart2_download_frame_2");
	}
	return 0;
}

static int Hook_flowers_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "flowers_download_frame");
	}
	return 0;
}

static int Hook_motorstorm_download_frame(MIPSState *mips) {
	if (!Memory::IsValid4AlignedAddress(mips->r[MIPS_REG_A1] + 0x18)) {
		return 0;
	}
	const u32 fb_address = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_A1] + 0x18);
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "motorstorm_download_frame");
	}
	return 0;
}

static int Hook_utawarerumono_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "utawarerumono_download_frame");
	}
	return 0;
}

static int Hook_photokano_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A1];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "photokano_download_frame");
	}
	return 0;
}

static int Hook_photokano_download_frame_2(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A1];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "photokano_download_frame_2");
	}
	return 0;
}

static int Hook_gakuenheaven_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "gakuenheaven_download_frame");
	}
	return 0;
}

static int Hook_youkosohitsujimura_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_V0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "youkosohitsujimura_download_frame");
	}
	return 0;
}

static int Hook_zettai_hero_update_minimap_tex(MIPSState *mips) {
	const MIPSOpcode storeOffset = Memory::Read_Instruction(mips->pc + 4);
	const uint32_t texAddr = mips->r[MIPS_REG_A0] + SignExtend16ToS32(storeOffset);
	const uint32_t texSize = 64 * 64 * 1;
	const uint32_t writeAddr = mips->r[MIPS_REG_V1] + SignExtend16ToS32(storeOffset);
	if (Memory::IsValidRange(texAddr, texSize) && writeAddr >= texAddr && writeAddr < texAddr + texSize) {
		const uint8_t currentValue = Memory::ReadUnchecked_U8(writeAddr);
		if (currentValue != mips->r[MIPS_REG_A3]) {
			gpu->InvalidateCache(texAddr, texSize, GPU_INVALIDATE_FORCE);
		}
	}
	return 0;
}

static int Hook_tonyhawkp8_upload_tutorial_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformWriteColorFromMemory(fb_address, 0x00088000);
	}
	return 0;
}

static int Hook_sdgundamggenerationportable_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A3];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "sdgundamggenerationportable_download_frame");
	}
	return 0;
}

static int Hook_atvoffroadfurypro_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_S2];
	const u32 fb_size = (mips->r[MIPS_REG_S4] >> 3) * mips->r[MIPS_REG_S3];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, fb_size);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, fb_size, "atvoffroadfurypro_download_frame");
	}
	return 0;
}

static int Hook_atvoffroadfuryblazintrails_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_S5];
	const u32 fb_size = (mips->r[MIPS_REG_S3] >> 3) * mips->r[MIPS_REG_S2];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, fb_size);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, fb_size, "atvoffroadfuryblazintrails_download_frame");
	}
	return 0;
}

static int Hook_littlebustersce_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "littlebustersce_download_frame");
	}
	return 0;
}

static int Hook_shinigamitoshoujo_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_S2];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "shinigamitoshoujo_download_frame");
	}
	return 0;
}

static int Hook_atvoffroadfuryprodemo_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_S5];
	const u32 fb_size = ((mips->r[MIPS_REG_A0] + mips->r[MIPS_REG_A1]) >> 3) * mips->r[MIPS_REG_S2];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, fb_size);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, fb_size, "atvoffroadfuryprodemo_download_frame");
	}
	return 0;
}

static int Hook_unendingbloodycall_download_frame(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_T3];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "unendingbloodycall_download_frame");
	}
	return 0;
}

static int Hook_omertachinmokunookitethelegacy_download_frame(MIPSState *mips) {
	const u32 fb_address = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_SP] + 4);
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00044000, "omertachinmokunookitethelegacy_download_frame");
	}
	return 0;
}

// Function at 0886665C in US version (Persona 1)
// Function at 08807DC4 in EU version (Persona 2)
static int Hook_persona_download_frame(MIPSState *mips) {
	// Depending on a global (curframe kind of thing), this either reads from
	// 0x04088000 or 0x04000000 (the two addresses are hardcoded).
	// We'd have to do some gnarly stuff to get this address, so let's just download both.
	for (int i = 0; i < 2; i++) {
		const u32 fb_address = i == 0 ? 0x04000000 : 0x04088000;
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "persona1_download_frame");
	}
	return 0;
}

static int Hook_steinsgate_download_frame(MIPSState *mips) {
	u32 fb_offset_addr;
	if (!GetMIPSStaticAddress(mips, fb_offset_addr, 0x1C, 0x20)) {
		return 0;
	}
	if (!Memory::IsValid4AlignedAddress(fb_offset_addr)) {
		return 0;
	}
	const u32 fb_address = 0x04000000 + Memory::ReadUnchecked_U32(fb_offset_addr);
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "steinsgate_download_frame");
	}
	return 0;
}

static int Hook_infinity_download_frame(MIPSState *mips) {
	// There are a few games that share this same function.
	// The hash matches, but due to relocations, the addresses it references differ.
	// Because of this, the address, even though hardcoded, has to be fetched from the function.
	u32 magic_value_addr;
	if (!GetMIPSStaticAddress(mips, magic_value_addr, 0x08, 0x1C)) {
		return 0;
	}
	if (!Memory::IsValid4AlignedAddress(magic_value_addr)) {
		return 0;
	}
	// Not sure why it was done like this, but that's what the actual function does.
	const u32 fb_address = (Memory::ReadUnchecked_U32(magic_value_addr) & 1) ? 0x04000000 : 0x04088000;

	gpu->PerformReadbackToMemory(fb_address, 0x00088000);
	NotifyMemInfo(MemBlockFlags::WRITE, fb_address, 0x00088000, "infinity_download_frame");
	return 0;
}

static int Hook_koori_download_frame(MIPSState *mips) {
	u32 stateAddress;
	// The matched CPU copy reads its source from this renderer state.
	if (!GetMIPSStaticAddress(mips, stateAddress, 0x0C, 0x10) || !Memory::IsValidRange(stateAddress, 4)) {
		return 0;
	}
	const u32 state = Memory::ReadUnchecked_U32(stateAddress);
	if (!Memory::IsValidRange(state, 0x54)) {
		return 0;
	}
	const u32 fb = (Memory::ReadUnchecked_U32(state + 0x24) + Memory::ReadUnchecked_U32(state + 0x50)) & 0x3FFFFFFF;
	if (fb == 0x04000000 || fb == 0x04080000) {
		gpu->PerformReadbackToMemory(fb, 0x00044000);
		NotifyMemInfo(MemBlockFlags::WRITE, fb, 0x00044000, "koori_download_frame");
	}
	return 0;
}

static int Hook_takuyo_download_frame(MIPSState *mips) {
	gpu->PerformReadbackToMemory(0x04088000, 0x00088000); // The offset is hardcoded.
	NotifyMemInfo(MemBlockFlags::WRITE, 0x04088000, 0x00088000, "takuyo_download_frame");
	return 0;
}

// Offsets in comments are valid for the US version of "KINGDOM HEARTS Birth by Sleep".
// Function at 0x0881EF68
static int Hook_kingdomhearts_download_frame(MIPSState *mips) {
	const u32 fb_base = 0x04000000; // Set in 0x0880C458, doesn't seem like it's ever overwriten.

	const u32 get_fb_offset = MIPSCodeUtils::GetJumpTarget(mips->pc + 0x5C); // Jump to function at 0x08821EB0. Said function returns the framebuffer offset.
	if (get_fb_offset == INVALIDTARGET) {
		return 0;
	}
	u32 fb_offset_index_addr;
	if (!GetMIPSStaticAddress(mips, fb_offset_index_addr, get_fb_offset - mips->pc, get_fb_offset + 0x04 - mips->pc)) {
		return 0;
	}
	if (!Memory::IsValidRange(fb_offset_index_addr, 4)) {
		return 0;
	}

	const u32 fb_offset_index = Memory::ReadUnchecked_U32(fb_offset_index_addr); // 0x08821E90-0x08821E98
	if (fb_offset_index > 2) {
		return 0;
	}

	const MIPSOpcode fb_offset_table_lui = Memory::Read_Instruction(get_fb_offset + 0x08); // 0x08821EB8
	if (fb_offset_table_lui != MIPS_MAKE_LUI(MIPS_REG_A1, fb_offset_table_lui & 0xFFFF)) {
		return 0;
	}
	const MIPSOpcode fb_offset_table_addiu = Memory::Read_Instruction(get_fb_offset + 0x10); // 0x08821EC0
	if (fb_offset_table_addiu != MIPS_MAKE_ADDIU(MIPS_REG_A1, MIPS_REG_A1, fb_offset_table_addiu & 0xFFFF)) {
		return 0;
	}
	const u32 fb_offset_table = ((fb_offset_table_lui & 0xFFFF) << 16) + (s16)(fb_offset_table_addiu & 0xFFFF);
	if (!Memory::IsValidRange(fb_offset_table, 12)) {
		return 0;
	}
	const u32 fb_offset = Memory::ReadUnchecked_U32(fb_offset_table + fb_offset_index*4); // 0x08821E98-0x08821EB0

	u32 magic_ptr_addr;
	if (!GetMIPSStaticAddress(mips, magic_ptr_addr, 0x08, 0x10)) {
		return 0;
	}
	const u32 magic_ptr = Memory::ReadUnchecked_U32(magic_ptr_addr); // 0x0881EF70, 0x0881EF78

	// Function of the variable guessed.
	const u8 bytes_per_pixel = Memory::ReadUnchecked_U8(magic_ptr+0x50); // 0x0881EFE0

	const u32 fb_address = fb_base + fb_offset;
	const u32 fb_size = (bytes_per_pixel == 2) ? 0x044000 : 0x088000; // Branch at 0x0881EFE8, s3 set at 0x0881EFB8
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformReadbackToMemory(fb_address, fb_size);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, fb_size, "kingdomhearts_download_frame");
	}
	return 0;
}

// The Everybody's Golf games and Everybody's Tennis build player portraits the same way.
// copy_portrait(dst, x, y, w, h) memcpys a rect of the 512-stride 5551 framebuffer into a texture,
// one row at a time, which memcpy's replacement can't match to a framebuffer when it's a partial row.
// The caller then sets each texel's alpha bit from the depth buffer, read straight from the linear
// mirror at 0x04288000. So both are read back here, whole rows at a time.
// Each version is hooked after the GE sync at the start, where y and h are in registers and the
// framebuffer pointer is loaded from a global soon after.
static void EverybodysCopyPortrait(MIPSState *mips, u32 y, u32 h, s32 luiOffset, s32 lwOffset) {
	u32 fb_info;
	if (!GetMIPSStaticAddress(mips, fb_info, luiOffset, lwOffset) || !Memory::IsValid4AlignedAddress(fb_info)) {
		return;
	}
	const u32 fb_address = Memory::ReadUnchecked_U32(fb_info);
	const u32 colorAddr = fb_address + y * 0x400;
	const u32 depthAddr = 0x04288000 + y * 0x400;
	const u32 size = h * 0x400;
	if (!Memory::IsVRAMAddress(colorAddr) || !Memory::IsValidRange(colorAddr, size) || !Memory::IsValidRange(depthAddr, size)) {
		return;
	}
	gpu->PerformReadbackToMemory(colorAddr, size);
	NotifyMemInfo(MemBlockFlags::WRITE, colorAddr, size, "everybodys_copy_portrait");
	gpu->PerformMemoryCopy(depthAddr, depthAddr, size, GPUCopyFlag::FORCE_DST_MATCH_MEM | GPUCopyFlag::DEPTH_REQUESTED);
	NotifyMemInfo(MemBlockFlags::WRITE, depthAddr, size, "everybodys_copy_portrait");
}

// Golf 2 (caller 0x0887C060) and Tennis (caller 0x0889B13C).
static int Hook_everybodys_copy_portrait(MIPSState *mips) {
	EverybodysCopyPortrait(mips, mips->r[MIPS_REG_S4], mips->r[MIPS_REG_S1], 0x0C, 0x10);
	return 0;
}

// Golf (caller 0x088A1FEC).
static int Hook_everybodysgolf_copy_portrait(MIPSState *mips) {
	EverybodysCopyPortrait(mips, mips->r[MIPS_REG_S0], mips->r[MIPS_REG_S4], 0x00, 0x08);
	return 0;
}

static int Hook_everybodysgolf_spinner_background(MIPSState *mips) {
	// The loading screen spinner copies the displayed framebuffer under it into the transparent texels
	// of each of its frames, then memcpys a frame back to the screen every so often.
	// Hooked after the call to sceDisplayGetFrameBuf, where v0 is the framebuffer and s0 the spinner,
	// with y at 0x14 and the frame height at 0x1C.
	const u32 fb_address = mips->r[MIPS_REG_V0];
	const u32 obj = mips->r[MIPS_REG_S0];
	if (!Memory::IsVRAMAddress(fb_address) || !Memory::IsValidRange(obj + 0x14, 0xC)) {
		return 0;
	}
	const s32 y = std::max((s32)Memory::ReadUnchecked_U32(obj + 0x14), 0);
	const s32 yEnd = std::min((s32)Memory::ReadUnchecked_U32(obj + 0x14) + (s32)Memory::ReadUnchecked_U32(obj + 0x1C), 272);
	if (yEnd <= y) {
		return 0;
	}
	const u32 addr = fb_address + y * 0x400;
	const u32 size = (yEnd - y) * 0x400;
	if (Memory::IsValidRange(addr, size)) {
		gpu->PerformReadbackToMemory(addr, size);
		NotifyMemInfo(MemBlockFlags::WRITE, addr, size, "everybodysgolf_spinner_background");
	}
	return 0;
}

static int Hook_codedarms_stencil_check(MIPSState *mips) {
	// The crosshair turns red, and lock-on works, when stencil bit 3 is set at the centre of the frame
	// just rendered, which the game tests by reading the pixel from VRAM (#17936). Hooked at the load,
	// where v0 is the pixel's address. Read back the stencil of the row it's in (the game's stride is
	// 512). Only stencil: the alpha the hardware backends keep doesn't follow it everywhere.
	const u32 addr = mips->r[MIPS_REG_V0];
	if (!Memory::IsVRAMAddress(addr)) {
		return 0;
	}
	const u32 row = addr & ~0x7FF;
	if (Memory::IsValidRange(row, 0x800)) {
		gpu->PerformReadbackStencilToMemory(row, 0x800);
	}
	return 0;
}

// Shared by Resistance: Retribution and Syphon Filter: Logan's Shadow (the same engine).
static void SkipTrailIfDisplayListFull(MIPSState *mips, s32 luiOffset, s32 lwOffset) {
	// Smoke trails get a new node per update rather than per unit of time, while the nodes expire by
	// time, so the higher the frame rate, the more of them are alive. After the angel boss in Bonn the
	// trails behind the debris make the display list overflow its buffer at 60fps, into the music
	// stream and beyond (#19755). Locking the CPU to 222MHz, which slows the frame rate, avoids it.
	// The update_trail hooks now limit the node rate, so this is a backstop.
	// The game keeps its two list buffers and their limits next to the write pointer, but doesn't
	// check them here. Hooked where the node count is about to become the loop count: when the
	// current buffer is nearly full, skip the trail by making the count zero.
	u32 listPtrAddr;
	if (!GetMIPSStaticAddress(mips, listPtrAddr, luiOffset, lwOffset) || !Memory::IsValid4AlignedRange(listPtrAddr - 0x10, 0x14 + 8)) {
		return;
	}
	const u32 ptr = Memory::ReadUnchecked_U32(listPtrAddr) & 0x0FFFFFFF;
	for (int i = 0; i < 2; i++) {
		const u32 base = Memory::ReadUnchecked_U32(listPtrAddr - 0x10 + i * 4) & 0x0FFFFFFF;
		const u32 limit = Memory::ReadUnchecked_U32(listPtrAddr + 4 + i * 4) & 0x0FFFFFFF;
		if (ptr >= base && ptr <= limit) {
			// A trail is at most 17 nodes, of six sprites (0x84 bytes each) in Resistance and of up to
			// 30 (0x5A0 bytes) in Syphon Filter's explosion smoke, so this leaves room for it and for
			// everything drawn after it.
			if (limit - ptr < 0x18000) {
				mips->r[MIPS_REG_A1] = (u32)-1;
			}
			break;
		}
	}
}

static int Hook_resistance_draw_trail(MIPSState *mips) {
	SkipTrailIfDisplayListFull(mips, 0x6C, 0x3A4);
	return 0;
}

static int Hook_syphonfilterls_draw_trail(MIPSState *mips) {
	SkipTrailIfDisplayListFull(mips, 0x68, 0x490);
	return 0;
}

static int Hook_medievil_projectile_update(MIPSState *mips) {
	// The dragon armour's fire breath only works at 30fps, on hardware too. Each flame is a projectile
	// whose init looks up the "Volume_Attached_Hurt" node in its model and keeps it at +0x3F8. The
	// projectile dies on its first update if the node wasn't found. The model's node list is filled
	// from a resource that's only loaded after init. At 30fps a dying flame is still alive when the
	// next one spawns, which keeps the resource loaded, so later flames find the node. At 60fps
	// each flame dies first, the resource is freed and reloaded, and no flame ever finds it.
	// Hooked where the update checks for the node: by then the list is filled, so look again.
	const u32 obj = mips->r[MIPS_REG_S2];
	if (!Memory::IsValid4AlignedRange(obj + 0xBC, 4) || !Memory::IsValid4AlignedRange(obj + 0x3F8, 4)) {
		return 0;
	}
	if (Memory::ReadUnchecked_U32(obj + 0x3F8) != 0) {
		return 0;
	}
	const u32 model = Memory::ReadUnchecked_U32(obj + 0xBC);
	if (!Memory::IsValid4AlignedRange(model + 0x4C, 0xC)) {
		return 0;
	}
	// The list's nodes link through a pointer at an offset kept in the list header.
	const u32 nextOffset = Memory::ReadUnchecked_U32(model + 0x4C + 8);
	static const char nodeName[] = "Volume_Attached_Hurt";
	u32 node = Memory::ReadUnchecked_U32(model + 0x4C);
	for (int i = 0; i < 1024 && node != 0; i++) {
		if (!Memory::IsValidRange(node, 0x20) || !Memory::IsValid4AlignedRange(node + nextOffset, 4)) {
			break;
		}
		// The game reads the name pointer with lwl/lwr, so it may be unaligned.
		u32 namePtr;
		memcpy(&namePtr, Memory::GetPointerUnchecked(node + 0x14), 4);
		if (Memory::IsValidRange(namePtr, sizeof(nodeName) - 1) && memcmp(Memory::GetPointerUnchecked(namePtr), nodeName, sizeof(nodeName) - 1) == 0) {
			Memory::WriteUnchecked_U32(Memory::ReadUnchecked_U32(node + 0x1C), obj + 0x3F8);
			break;
		}
		node = Memory::ReadUnchecked_U32(node + nextOffset);
	}
	return 0;
}

// Lumines' VS lobby. The console that accepts a challenge looks for the matching ESTABLISHED event
// once, in its next logic update, and goes back to the opponent list if it isn't there. A PSP delivers
// it 4-7 ms after SelectTarget (pspautotests net/adhoc/pair/matchingaccept), in time for that update,
// but here the update comes 1.3 ms of emulated time later, so the match usually never started. Hooked
// in the check for a request of our own still being answered, which keeps the lobby waiting: count a
// peer we've accepted and aren't established with yet as one too, for up to 100 ms.
static int Hook_lumines_vs_accept_wait(MIPSState *mips) {
	static u64 waitingSince = 0;
	static u64 lastCall = 0;
	const u64 now = CoreTiming::GetGlobalTimeUs();
	if (now - lastCall > 50000) {
		// Not the accept we timed last.
		waitingSince = 0;
	}
	lastCall = now;

	// Ten 0x80-byte peers: flags (bit 0 is ESTABLISHED), then the game's state (3 is accepted).
	const u32 peers = mips->r[MIPS_REG_S1] + 0x46B0;
	const u32 result = mips->r[MIPS_REG_SP];
	if (!Memory::IsValid4AlignedRange(peers, 10 * 0x80) || !Memory::IsValidRange(result, 1)) {
		return 0;
	}
	bool accepted = false;
	for (int i = 0; i < 10; i++) {
		const u32 peer = peers + i * 0x80;
		if ((Memory::ReadUnchecked_U32(peer) & 1) == 0 && Memory::ReadUnchecked_U32(peer + 4) == 3) {
			accepted = true;
		}
	}
	if (!accepted) {
		waitingSince = 0;
		return 0;
	}
	if (waitingSince == 0) {
		waitingSince = now;
	}
	if (now - waitingSince < 100000) {
		// 0 is "still waiting".
		Memory::WriteUnchecked_U8(0, result);
	}
	return 0;
}

// Syphon Filter: Dark Mirror's actor steering (#22669). When a scripted move reaches its target, the
// actor stops, the AI notices on the next update and only issues the next command (usually "face
// this way") on the one after, so the actor coasts on for two updates before it turns. The turn
// curves the slide, and if that carries the actor 1.0 from the target, the steering seeks the
// target again and the actor spins around. At 60fps it coasts for 33ms, starts turning further from
// the target, slides out and spins, and Gabe faces the wrong way in the in-mission cutscenes. At
// 20fps it coasts for 0.1s and the poses match PSP footage, so hold the turn for 0.1s at any rate.
struct SyphonFilterArrival {
	u64 startUs;
	u64 lastUs;
	bool arrivedThisUpdate;
};
static std::unordered_map<u32, SyphonFilterArrival> syphonFilterArrivals;

static int Hook_syphonfilter_steer_arrived(MIPSState *mips) {
	// Runs on every update the actor is stopped inside the target radius.
	const u64 now = CoreTiming::GetGlobalTimeUs();
	auto iter = syphonFilterArrivals.find(mips->r[MIPS_REG_S2]);
	// Also start over if the entry is stale (a savestate load, or a new actor at the same address).
	if (iter == syphonFilterArrivals.end() || now - iter->second.lastUs > 200000) {
		syphonFilterArrivals[mips->r[MIPS_REG_S2]] = { now, now, true };
		return 0;
	}
	iter->second.lastUs = now;
	iter->second.arrivedThisUpdate = true;
	return 0;
}

static int Hook_syphonfilter_steer_turn_rate(MIPSState *mips) {
	// Hooked where the turn rate (f20) is stored, which every update reaches.
	auto iter = syphonFilterArrivals.find(mips->r[MIPS_REG_S2]);
	if (iter == syphonFilterArrivals.end()) {
		return 0;
	}
	SyphonFilterArrival &arrival = iter->second;
	if (!arrival.arrivedThisUpdate) {
		syphonFilterArrivals.erase(iter);
		return 0;
	}
	arrival.arrivedThisUpdate = false;
	// A bit under 0.1s, so that at 20fps the turn still starts on the second update after arriving.
	if (CoreTiming::GetGlobalTimeUs() - arrival.startUs < 95000) {
		mips->f[20] = 0.0f;
	}
	return 0;
}

// Syphon Filter: Logan's Shadow's screen fades (#22669). An in-mission cutscene starts on a black
// screen held for a number of updates given by the cutscene (12 at the start of Episode 1 Part 4)
// before the fade in. The scene's setup moves the actors meanwhile, at a speed set in time. At 60fps
// the hold is over in 0.2s and Gabe is seen sliding across the room to his start position, while on
// the PSP it lasts about 0.6s and the fade starts as he gets there. Count the hold at 20fps.
struct SyphonFilterFadeHold {
	u64 startUs;
	u64 lastUs;
	s16 frames;
	s16 expected;
};
static std::unordered_map<u32, SyphonFilterFadeHold> syphonFilterFadeHolds;

static int Hook_syphonfilterls_fade_hold(MIPSState *mips) {
	// Hooked where the countdown at 0x5E is loaded, to be decremented and tested for > 0.
	const u32 obj = mips->r[MIPS_REG_S0];
	const u32 addr = obj + 0x5E;
	if (!Memory::IsValidRange(addr, 2)) {
		return 0;
	}
	const s16 count = (s16)Memory::ReadUnchecked_U16(addr);
	const u64 now = CoreTiming::GetGlobalTimeUs();
	auto iter = syphonFilterFadeHolds.find(obj);
	if (count <= 0) {
		if (iter != syphonFilterFadeHolds.end()) {
			syphonFilterFadeHolds.erase(iter);
		}
		return 0;
	}
	// A count we didn't leave behind is a new hold (or a savestate load).
	if (iter == syphonFilterFadeHolds.end() || count != iter->second.expected || now - iter->second.lastUs > 200000) {
		syphonFilterFadeHolds[obj] = { now, now, count, (s16)(count - 1) };
		return 0;
	}
	SyphonFilterFadeHold &hold = iter->second;
	hold.lastUs = now;
	const s16 left = (s16)std::max<s64>(1, hold.frames - (s64)((now - hold.startUs) / 50000));
	Memory::WriteUnchecked_U16((u16)left, addr);
	hold.expected = left - 1;
	return 0;
}

// Syphon Filter: Logan's Shadow, sliding down a ladder at 60fps (#22837). When a body collides, the
// game pushes it out and moves its previous position by the same push, keeping its velocity. Gabe
// lands from the slide with a falling speed that the floor's push only removes over several
// updates, so at 60fps he sinks into the floor and his legs fold, and walking back keeps him stuck
// there. At 30fps he bounces and stands up. Leave the vertical push out of the previous position, so
// it stops the fall. Hooked after the push (s2) is added to the previous position (s0).
static int Hook_syphonfilterls_collide_push(MIPSState *mips) {
	const u32 prev = mips->r[MIPS_REG_S0];
	const u32 push = mips->r[MIPS_REG_S2];
	if (!Memory::IsValid4AlignedAddress(prev + 8) || !Memory::IsValid4AlignedAddress(push + 8)) {
		return 0;
	}
	Memory::WriteUnchecked_Float(Memory::ReadUnchecked_Float(prev + 8) - Memory::ReadUnchecked_Float(push + 8), prev + 8);
	return 0;
}

// Syphon Filter: Dark Mirror, Episode 2 Part 2 (#22669, location 2). At the end of an actor's
// update, its collision body is moved to the new position, but the body's previous position stays,
// so a jump becomes velocity on the next update. When a cutscene shot snaps Gabe (about 1 unit) on
// the catwalk, the body is flung on through the fence, and at 60fps it ends up behind it, misses
// the floor and falls. Treat a jump of a cutscene actor as a teleport and drop the velocity.
static int Hook_syphonfilter_body_snap(MIPSState *mips) {
	// Hooked at the call that sets the body (a0) to the new position (v0), the actor is s5.
	const u32 actor = mips->r[MIPS_REG_S5];
	const u32 body = mips->r[MIPS_REG_A0];
	const u32 pos = mips->r[MIPS_REG_V0];
	if (!Memory::IsValid4AlignedAddress(actor) || !Memory::IsValid4AlignedRange(body + 0x20, 0x2C) || !Memory::IsValid4AlignedRange(pos, 12)) {
		return 0;
	}
	// 2: driven by a cutscene.
	if (Memory::ReadUnchecked_U32(actor) != 2) {
		return 0;
	}
	float dist2 = 0.0f;
	for (int i = 0; i < 3; i++) {
		const float d = Memory::ReadUnchecked_Float(pos + i * 4) - Memory::ReadUnchecked_Float(body + 0x20 + i * 4);
		dist2 += d * d;
	}
	// Normal movement is well under 0.1 per update, even at 30fps.
	if (dist2 <= 0.5f * 0.5f) {
		return 0;
	}
	for (int i = 0; i < 3; i++) {
		Memory::WriteUnchecked_U32(Memory::ReadUnchecked_U32(pos + i * 4), body + 0x30 + i * 4);
		Memory::WriteUnchecked_Float(0.0f, body + 0x40 + i * 4);
	}
	return 0;
}

static int Hook_resistance_update_trail(MIPSState *mips) {
	// The trail adds a node on every update that its emitter's rate allows (one per update at most,
	// and the explosion debris always allow one), and the effect's clock advances 1/60 per update
	// at 60fps. Keep the nodes at least 1/30 of that clock apart, as if the game ran at 30fps, so
	// running faster doesn't pack the smoke denser and multiply the trails (#19755). Hooked where the
	// accumulator is about to be tested: holding it under the threshold postpones the node.
	// Also used for Syphon Filter: Logan's Shadow, whose trails are the same code. There the smoke
	// from the exploding tank overflowed the display list into the heap at 60fps and crashed.
	const u32 trail = mips->r[MIPS_REG_S0];
	if (!Memory::IsValid4AlignedRange(trail + 0x140, 0x3C)) {
		return 0;
	}
	const u32 emitter = Memory::ReadUnchecked_U32(trail + 0x140);
	const u32 nodes = Memory::ReadUnchecked_U32(trail + 0x144);
	const s32 count = (s32)Memory::ReadUnchecked_U32(trail + 0x178);
	if (count <= 0 || !Memory::IsValid4AlignedAddress(emitter + 8) || !Memory::IsValid4AlignedAddress(nodes + (count - 1) * 4)) {
		return 0;
	}
	const u32 lastNode = Memory::ReadUnchecked_U32(nodes + (count - 1) * 4);
	if (!Memory::IsValid4AlignedAddress(lastNode + 0x50)) {
		return 0;
	}
	const float now = mips->f[20];
	const float lastNodeTime = Memory::ReadUnchecked_Float(lastNode + 0x50);
	// Updates come 1/60 apart, so this lets every other one through.
	if (now - lastNodeTime < 1.0f / 30.0f - 0.001f) {
		const float rate = Memory::ReadUnchecked_Float(emitter + 8);
		const float acc = Memory::ReadUnchecked_Float(trail + 0x170);
		Memory::WriteUnchecked_Float(std::min(acc, 1.0f - rate - 0.001f), trail + 0x170);
	}
	return 0;
}

static int Hook_resistance_muzzle_light(MIPSState *mips) {
	// Each shot spawns a light that is removed once its effect's clock reaches 0.1s, and the new
	// one only lights up an update after it's spawned. At 30fps the 303 assault rifle fires every
	// third update (0.1s), so the wall goes dark for one frame per shot and flickers. At 60fps it
	// fires every fifth update (1/12s), the light outlives the gap and the wall stays lit (#20420).
	// 0.075s keeps the 30fps pattern and gives 60fps four lit updates out of five. Hooked where
	// f13 holds the lifetime, about to be added to the clock.
	mips->f[13] = 0.075f;
	return 0;
}

static int Hook_katamari_render_check(MIPSState *mips) {
	if (!Memory::IsValidRange(mips->r[MIPS_REG_A0] + 0x3C, 8)) {
		return 0;
	}

	const u32 fb_address = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_A0] + 0x3C);
	const u32 fbInfoPtr = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_A0] + 0x40);
	if (Memory::IsVRAMAddress(fb_address) && fbInfoPtr != 0 && Memory::IsValid4AlignedRange(fbInfoPtr, 0x10)) {
		const u32 sizeInfoPtr = Memory::ReadUnchecked_U32(fbInfoPtr + 0x0C);
		if (Memory::IsValidRange(sizeInfoPtr, 0x10)) {
			// These are the values it uses to control the loop.
			// Width in memory appears to be stride / 8.
			const u32 width = Memory::ReadUnchecked_U16(sizeInfoPtr + 0x08) * 8;
			// Height in memory is also divided by 8 (but this one isn't hardcoded.)
			const u32 heightBlocks = Memory::ReadUnchecked_U16(sizeInfoPtr + 0x0A);
			// For some reason this is the number of heightBlocks less 1.
			const u32 heightBlockCount = Memory::ReadUnchecked_U8(fbInfoPtr + 0x08) + 1;

			const u32 totalBytes = width * heightBlocks * heightBlockCount;
			gpu->PerformReadbackToMemory(fb_address, totalBytes);
			NotifyMemInfo(MemBlockFlags::WRITE, fb_address, totalBytes, "katamari_render_check");
		}
	}
	return 0;
}

static int Hook_katamari_screenshot_to_565(MIPSState *mips) {
	u32 fb_address;
	if (GetMIPSStaticAddress(mips, fb_address, 0x0040, 0x0044)) {
		gpu->PerformReadbackToMemory(0x04000000 | fb_address, 0x00088000);
		NotifyMemInfo(MemBlockFlags::WRITE, 0x04000000 | fb_address, 0x00088000, "katamari_screenshot_to_565");
	}
	return 0;
}

static int Hook_mytranwars_upload_frame(MIPSState *mips) {
	u32 fb_address = mips->r[MIPS_REG_S0];
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformWriteColorFromMemory(fb_address, 0x00088000);
	}
	return 0;
}

static u32 marvelalliance1_copy_src = 0;
static u32 marvelalliance1_copy_dst = 0;
static u32 marvelalliance1_copy_size = 0;

static int Hook_marvelalliance1_copy_a1_before(MIPSState *mips) {
	marvelalliance1_copy_src = mips->r[MIPS_REG_A1];
	marvelalliance1_copy_dst = mips->r[MIPS_REG_V1];
	marvelalliance1_copy_size = mips->r[MIPS_REG_V0] - mips->r[MIPS_REG_A1];

	if (Memory::IsValidRange(marvelalliance1_copy_src, marvelalliance1_copy_size)) {
		gpu->PerformReadbackToMemory(marvelalliance1_copy_src, marvelalliance1_copy_size);
		NotifyMemInfo(MemBlockFlags::WRITE, marvelalliance1_copy_src, marvelalliance1_copy_size, "marvelalliance1_copy_a1_before");
	}

	return 0;
}

static int Hook_marvelalliance1_copy_a2_before(MIPSState *mips) {
	marvelalliance1_copy_src = mips->r[MIPS_REG_A2];
	marvelalliance1_copy_dst = mips->r[MIPS_REG_V0];
	marvelalliance1_copy_size = mips->r[MIPS_REG_A1] - mips->r[MIPS_REG_A2];

	if (Memory::IsValidRange(marvelalliance1_copy_src, marvelalliance1_copy_size)) {
		gpu->PerformReadbackToMemory(marvelalliance1_copy_src, marvelalliance1_copy_size);
		NotifyMemInfo(MemBlockFlags::WRITE, marvelalliance1_copy_src, marvelalliance1_copy_size, "marvelalliance1_copy_a2_before");
	}

	return 0;
}

static int Hook_marvelalliance1_copy_after(MIPSState *mips) {
	if (Memory::IsValidRange(marvelalliance1_copy_dst, marvelalliance1_copy_size)) {
		gpu->PerformWriteColorFromMemory(marvelalliance1_copy_dst, marvelalliance1_copy_size);
		NotifyMemInfo(MemBlockFlags::READ, marvelalliance1_copy_dst, marvelalliance1_copy_size, "marvelalliance1_copy_after");
	}

	return 0;
}

static int Hook_starocean_clear_framebuf_before(MIPSState *mips) {
	skipGPUReplacements |= (int)GPUReplacementSkip::MEMSET;
	return 0;
}

static int Hook_starocean_clear_framebuf_after(MIPSState *mips) {
	skipGPUReplacements &= ~(int)GPUReplacementSkip::MEMSET;

	// This hook runs after the copy, this is the final memcpy destination.
	u32 framebuf = mips->r[MIPS_REG_V0] - 512 * 4 * 271;
	u32 y_address, h_address;

	if (GetMIPSGPAddress(mips, y_address, -204) && GetMIPSGPAddress(mips, h_address, -200)) {
		if (Memory::IsValid2AlignedAddress(y_address) && Memory::IsValid2AlignedAddress(h_address)) {
			int y = (s16)Memory::ReadUnchecked_U16(y_address);
			int h = (s16)Memory::ReadUnchecked_U16(h_address);
			DEBUG_LOG(Log::HLE, "starocean_clear_framebuf() - %08x y=%d-%d", framebuf, y, h);
			// TODO: This is always clearing to 0, actually, which could be faster than an upload.
			gpu->PerformWriteColorFromMemory(framebuf + 512 * y * 4, 512 * h * 4);
		}
	}
	return 0;
}

static int Hook_motorstorm_pixel_read(MIPSState *mips) {
	if (!Memory::IsValidRange(mips->r[MIPS_REG_A0] + 0x18, 0x20)) {
		return 0;
	}
	const u32 fb_address = Memory::ReadUnchecked_U32(mips->r[MIPS_REG_A0] + 0x18);
	const u32 fb_height = Memory::ReadUnchecked_U16(mips->r[MIPS_REG_A0] + 0x26);
	const u32 fb_stride = Memory::ReadUnchecked_U16(mips->r[MIPS_REG_A0] + 0x28);
	gpu->PerformReadbackToMemory(fb_address, fb_height * fb_stride);
	NotifyMemInfo(MemBlockFlags::WRITE, fb_address, fb_height * fb_stride, "motorstorm_pixel_read");
	return 0;
}

static int Hook_worms_copy_normalize_alpha(MIPSState *mips) {
	// At this point in the function (0x0CC), s1 is the framebuf and a2 is the size.
	const u32 fb_address = mips->r[MIPS_REG_S1];
	const u32 fb_size = mips->r[MIPS_REG_A2];
	if (Memory::IsVRAMAddress(fb_address) && Memory::IsValidRange(fb_address, fb_size)) {
		gpu->PerformReadbackToMemory(fb_address, fb_size);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, fb_size, "worms_copy_normalize_alpha");
	}
	return 0;
}

static int Hook_openseason_data_decode(MIPSState *mips) {
	static u32 firstWritePtr = 0;

	u32 curWritePtr = mips->r[MIPS_REG_A0];
	u32 endPtr = mips->r[MIPS_REG_A1];
	u32 writeBytes = mips->r[MIPS_REG_V0];
	u32 startPtr = curWritePtr - writeBytes;
	if (Memory::IsVRAMAddress(startPtr) && (firstWritePtr == 0 || startPtr < firstWritePtr)) {
		firstWritePtr = startPtr;
	}
	if (Memory::IsVRAMAddress(endPtr) && curWritePtr == endPtr) {
		gpu->PerformWriteColorFromMemory(firstWritePtr, endPtr - firstWritePtr);
		firstWritePtr = 0;
	}
	return 0;
}

static int Hook_soltrigger_render_ucschar(MIPSState *mips) {
	u32 targetInfoPtrPtr = mips->r[MIPS_REG_A2];
	u32 targetInfoPtr = Memory::IsValidRange(targetInfoPtrPtr, 4) ? Memory::ReadUnchecked_U32(targetInfoPtrPtr) : 0;
	if (Memory::IsValidRange(targetInfoPtr, 32)) {
		u32 targetPtr = Memory::ReadUnchecked_U32(targetInfoPtr + 8);
		u32 targetByteStride = Memory::ReadUnchecked_U32(targetInfoPtr + 16);

		// We don't know the height specifically.
		gpu->InvalidateCache(targetPtr, targetByteStride * 512, GPU_INVALIDATE_HINT);
	}
	return 0;
}

// Hooks the game's flip function on entry: its only syscall is sceDisplaySetFrameBuf, so the wait comes
// right after the flip.
static int Hook_gow_fps_hack(MIPSState *mips) {
	if (PSP_CoreParameter().compat.flags().GoWFramerateHack60 || PSP_CoreParameter().compat.flags().FramerateHack30) {
		if (PSP_CoreParameter().compat.flags().FramerateHack30) {
			hleWaitVblanksAfterNextSyscall(2);
		} else {
			hleWaitVblanksAfterNextSyscall(1);
		}
	}
	return 0;
}

static int Hook_blitz_fps_hack(MIPSState *mips) {
	if (PSP_CoreParameter().compat.flags().FramerateHack30) {
		hleWaitVblanksAfterNextSyscall(1);
	}
	return 0;
}

static int Hook_activisionhits_frame_limit(MIPSState *mips) {
	// The manual pages flip from a GE finish callback, and the loop only sleeps 100us between frames,
	// so how fast the GE draws sets the frame rate. Ours draws instantly, so it ran at ~800fps (#20287).
	// Allow one frame per vblank. Screens that wait for vblank on their own already pass this.
	static int lastVCount = -1;
	const int vcount = __DisplayGetVCount();
	if (vcount <= lastVCount) {
		hleWaitVblanksAfterNextSyscall(1);
		lastVCount = vcount + 1;
	} else {
		lastVCount = vcount;
	}
	return 0;
}

static int Hook_brian_lara_fps_hack(MIPSState *mips) {
	if (PSP_CoreParameter().compat.flags().FramerateHack30) {
		hleWaitVblanksAfterNextSyscall(1);
	}
	return 0;
}

static int Hook_gow_vortex_hack(MIPSState *mips) {
	if (PSP_CoreParameter().compat.flags().GoWFramerateHack60) {
		// from my tests both ==0x3F800000 and !=0x3F800000 takes around 1:40-1:50, that seems to match correct behaviour
		if (mips->r[MIPS_REG_S1] == 0 && mips->r[MIPS_REG_A0] == 0xC0 && mips->r[MIPS_REG_T4] != 0x3F800000) {
			mips->r[MIPS_REG_S1] = 1;
			mips->downcount = 0;
		}
	}
	return 0;
}

// God of War: Ghost of Sparta: when Kratos jumps down in the Nexus of Atlantis, the game often unloads a
// group of animation clips a few frames before a model stops playing one of them (#14958). Destroying the
// clip clears its pointer to its list of tracks, which the three functions below read each frame. They check
// that a clip and a track (index != -1) are selected, but not that the clip still has its list, so they read
// near address 0 and crash.
// The hooks are on the "li reg, -1" that the index is about to be compared with. If the list is gone, we make
// the index -1 too, so the function returns as when no track is selected.
static int GoWCheckAnimClip(MIPSState *mips, MIPSGPReg clipReg, MIPSGPReg indexReg) {
	// The hash masks immediates, so check that the list is where we expect: lw reg, 0x2C(clip)
	const u32 op = Memory::Read_Instruction(mips->pc + 0xC).encoding;
	if ((op & 0xFFE0FFFF) != (0x8C00002C | ((u32)clipReg << 21))) {
		return 0;
	}
	const u32 clip = mips->r[clipReg];
	if (Memory::IsValid4AlignedRange(clip, 0x30) && Memory::ReadUnchecked_U32(clip + 0x2C) == 0) {
		mips->r[indexReg] = 0xFFFFFFFF;
	}
	return 0;
}

static int Hook_gow_anim_update(MIPSState *mips) {
	return GoWCheckAnimClip(mips, MIPS_REG_A2, MIPS_REG_A3);
}

static int Hook_gow_anim_sample(MIPSState *mips) {
	return GoWCheckAnimClip(mips, MIPS_REG_S2, MIPS_REG_A0);
}

static int Hook_gow_anim_sample_2(MIPSState *mips) {
	return GoWCheckAnimClip(mips, MIPS_REG_A0, MIPS_REG_S2);
}

static int Hook_ZZT3_select_hack(MIPSState *mips) {
	if (PSP_CoreParameter().compat.flags().ZZT3SelectHack) {
		if (mips->r[MIPS_REG_V0] == 0) {
			mips->r[MIPS_REG_V0] = 1;
		}
	}
	return 0;
}

// Bejeweled 2 only presents once mNextDrawTick has passed, and while the loading thread runs, it moves
// it 35-50ms on per present to hold the loading screen to 20fps. The PSP port presents every frame while
// loading, but still moves it on, so by the end of loading it's seconds ahead.
// Whether that's undone depends on a race: if mLoadingThreadCompleted is set during a present, the present
// ends by setting mNextDrawTick to now. If not, nothing is presented for those seconds while every frame
// still draws into the same display list, which overruns its 128KB into the game's globals and crashes.
// So, we do what the present would have, once loading has completed.
static int Hook_bejeweled2_draw_dirty_stuff(MIPSState *mips) {
	const u32 func = mips->pc;
	const u32 app = mips->r[MIPS_REG_A0];
	// The hash masks immediates, so check the fields are where we expect.
	if (Memory::Read_Instruction(func + 0x48).encoding != 0x90840411 ||  // lbu a0, 0x411(a0) - mLoadingThreadStarted
		Memory::Read_Instruction(func + 0x58).encoding != 0x90840412 ||  // lbu a0, 0x412(a0) - mLoadingThreadCompleted
		Memory::Read_Instruction(func + 0xC0).encoding != 0x8C8403C8 ||  // lw a0, 0x3C8(a0) - mLastDrawTick
		Memory::Read_Instruction(func + 0xDC).encoding != 0x8C8403CC) {  // lw a0, 0x3CC(a0) - mNextDrawTick
		return 0;
	}
	if (!Memory::IsValidRange(app, 0x414) || Memory::ReadUnchecked_U8(app + 0x412) == 0) {
		return 0;
	}
	// After loading, a present leaves mNextDrawTick at mLastDrawTick.
	const u32 lastDrawTick = Memory::ReadUnchecked_U32(app + 0x3C8);
	const u32 nextDrawTick = Memory::ReadUnchecked_U32(app + 0x3CC);
	if ((s32)(nextDrawTick - lastDrawTick) > 1000) {
		Memory::WriteUnchecked_U32(lastDrawTick, app + 0x3CC);
	}
	return 0;
}

// Zuma keeps the PC version's XInput-style gamepad code. It scales each stick axis to +-32640 and
// gives each its own dead zone, so the stick's angle bends towards the nearest axis, and an axis
// inside the dead zone reads exactly 0 (at half deflection, 15 degrees off horizontal is
// horizontal). Here, after the floats are stored, the left stick gets a circular dead zone of the
// same size instead.
static int Hook_zuma_pad_analog(MIPSState *mips) {
	const u32 func = mips->pc - 0x234;
	// The hash masks immediates, so check the fields are where we expect.
	if (Memory::Read_Instruction(func + 0x198).encoding != 0x8FC40070 ||  // lw a0, 0x70(fp) - left stick x
		Memory::Read_Instruction(func + 0x1A0).encoding != 0x8FC50078 ||  // lw a1, 0x78(fp) - left stick y
		Memory::Read_Instruction(func + 0x1F4).encoding != 0xE6E00000 ||  // swc1 f0, 0x0(s7)
		Memory::Read_Instruction(func + 0x208).encoding != 0xE6E00004) {  // swc1 f0, 0x4(s7)
		return 0;
	}
	const u32 axes = mips->r[MIPS_REG_FP];
	const u32 floats = mips->r[MIPS_REG_S7];
	const u32 pad = mips->r[MIPS_REG_S0];
	if (!Memory::IsValidRange(axes + 0x70, 0xC) || !Memory::IsValidRange(floats, 8) || !Memory::IsValidRange(pad + 0x514, 4)) {
		return 0;
	}

	// The same scaling the game applies before its dead zone, except that it reads each axis as 127
	// minus the PSP's value, so a stick at rest (128) is -1, which the old dead zone hid.
	const float x = -255.0f * (float)((s32)Memory::ReadUnchecked_U32(axes + 0x70) + 1);
	const float y = 255.0f * (float)((s32)Memory::ReadUnchecked_U32(axes + 0x78) + 1);
	const float deadZone = (float)(s32)Memory::ReadUnchecked_U32(pad + 0x514);
	const float length = sqrtf(x * x + y * y);
	float fx = 0.0f;
	float fy = 0.0f;
	if (length > deadZone && deadZone >= 0.0f && deadZone < 32767.0f) {
		const float scale = (std::min(length, 32767.0f) - deadZone) / (32767.0f - deadZone) / length;
		fx = x * scale;
		fy = y * scale;
	}
	Memory::WriteUnchecked_Float(fx, floats);
	Memory::WriteUnchecked_Float(fy, floats + 4);
	return 0;
}

// Zuma aims the frog at a cursor it puts 450 pixels out along the stick, but only moves each
// coordinate of the cursor when that axis is non-zero. With the stick straight up, say, the cursor
// keeps whatever x it had, and the frog points there instead. Hooked where the two updates meet:
// a coordinate that wasn't moved goes to the frog's own.
static int Hook_zuma_aim_cursor(MIPSState *mips) {
	const u32 func = mips->pc - 0x210;
	if (Memory::Read_Instruction(func + 0x1A0).encoding != 0xAFA50034 ||  // sw a1, 0x34(sp) - frog x
		Memory::Read_Instruction(func + 0x1A4).encoding != 0xAFA40038 ||  // sw a0, 0x38(sp) - frog y
		Memory::Read_Instruction(func + 0x1B4).encoding != 0xC7AC0010 ||  // lwc1 f12, 0x10(sp) - x offset
		Memory::Read_Instruction(func + 0x1D0).encoding != 0xAC850208 ||  // sw a1, 0x208(a0) - cursor x
		Memory::Read_Instruction(func + 0x1F0).encoding != 0xC7AC0014 ||  // lwc1 f12, 0x14(sp) - y offset
		Memory::Read_Instruction(func + 0x20C).encoding != 0xAC85020C) {  // sw a1, 0x20C(a0) - cursor y
		return 0;
	}
	const u32 sp = mips->r[MIPS_REG_SP];
	if (!Memory::IsValidRange(sp, 0x3C)) {
		return 0;
	}
	const u32 aim = Memory::ReadUnchecked_U32(sp);
	const float dx = Memory::ReadUnchecked_Float(sp + 0x10);
	const float dy = Memory::ReadUnchecked_Float(sp + 0x14);
	if ((dx == 0.0f) == (dy == 0.0f) || !Memory::IsValidRange(aim + 0x208, 8)) {
		return 0;
	}
	if (dx == 0.0f) {
		Memory::WriteUnchecked_U32(Memory::ReadUnchecked_U32(sp + 0x34), aim + 0x208);
	} else {
		Memory::WriteUnchecked_U32(Memory::ReadUnchecked_U32(sp + 0x38), aim + 0x20C);
	}
	return 0;
}

// GTA: Vice City Stories (#13200). A vehicle that moves less than 0.005 a frame with its gas pedal up gets
// stopped dead, so that parked vehicles don't drift. Planes never set the pedal (the Bovver '64 hovercraft
// is one), so where the frame rate is high enough that they cover less than that per frame, they stick to
// the ground. It happens on a PSP too, in light enough scenes. The plane control code clears the pedal
// in a branch delay slot, which a hook can't follow, so we hook both instructions the branch leads to,
// and set the pedal from the throttle at 0x78C. The fix is Parik27's, from the issue.
static int GTAVCSPlaneGasPedal(MIPSState *mips, u32 hookOffset) {
	const u32 func = mips->pc - hookOffset;
	// The hash masks immediates, so check it's the store we expect.
	if (Memory::Read_Instruction(func + 0x61C).encoding != 0xE61C025C) {  // swc1 f28, 0x25C(s0)
		return 0;
	}
	const u32 vehicle = mips->r[MIPS_REG_S0];
	if (Memory::IsValid4AlignedRange(vehicle + 0x25C, 4) && Memory::IsValid4AlignedRange(vehicle + 0x78C, 4)) {
		Memory::WriteUnchecked_U32(Memory::ReadUnchecked_U32(vehicle + 0x78C), vehicle + 0x25C);
	}
	return 0;
}

static int Hook_gtavcs_plane_control_1(MIPSState *mips) {
	return GTAVCSPlaneGasPedal(mips, 0x620);
}

static int Hook_gtavcs_plane_control_2(MIPSState *mips) {
	return GTAVCSPlaneGasPedal(mips, 0x6AC);
}

// SOCOM: Fireteam Bravo 3 reduces the scene to a 4x4 block at the top left of a small framebuffer, and on
// levels with brightness adaptation (mission 4), this function, called from its GE interrupt handler, sums
// that block's RGB to set the ambient light. Without a readback, those levels get very dark (#6963). The hook
// is past the function's checks that adaptation is on, where a1 holds the buffer (rows of 0x200 bytes).
// Data a frame or so old is fine for this, so the readback doesn't wait for the GPU.
static int Hook_socomftb3_read_luminance(MIPSState *mips) {
	const u32 fb_address = mips->r[MIPS_REG_A1];
	const u32 size = 3 * 0x200 + 4 * 4;
	if (Memory::IsVRAMAddress(fb_address)) {
		gpu->PerformDelayedReadbackToMemory(fb_address, size);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, size, "socomftb3_read_luminance");
	}
	return 0;
}

// Split/Second draws the area around the sun from the scene into an 8x8 565 framebuffer, through a CLUT that
// leaves dark pixels black, and the next frame this function (which also queues that pass) counts the non-zero
// pixels to set the lens flare's visibility (#15785). The hook is just before the count, where a0 points to the
// buffer's description: its address at 0x10, its stride in pixels at 0x18. Without a readback, the count never
// changes and the flare shows through buildings. A frame or two old is fine for a fading flare.
static int Hook_splitsecond_sun_visibility(MIPSState *mips) {
	const u32 desc = mips->r[MIPS_REG_A0];
	if (!Memory::IsValidRange(desc, 0x1C)) {
		return 0;
	}
	const u32 fb_address = Memory::ReadUnchecked_U32(desc + 0x10);
	const u32 size = 7 * Memory::ReadUnchecked_U32(desc + 0x18) * 2 + 8 * 2;
	if (Memory::IsVRAMAddress(fb_address) && Memory::IsValidRange(fb_address, size)) {
		gpu->PerformDelayedReadbackToMemory(fb_address, size);
		NotifyMemInfo(MemBlockFlags::WRITE, fb_address, size, "splitsecond_sun_visibility");	}
	return 0;
}

// Gran Turismo's "Display Optimisation: Screen Display" option (the default) antialiases using the slow
// PSP LCD: while the game keeps up 60fps, every other frame its 3D camera is offset by half a pixel, by
// adding 0.5/width and 0.5/height to the projection. That shows as shaking on any other display, and
// more so at higher resolutions. "Video Out" turns it off. The hook is in the main render function,
// where the offsets are stored into the camera wrapper (f4 for x, f0 for y), on the path that sets them;
// zeroing them leaves the wrapper's projection unchanged.
static int Hook_granturismo_lcd_jitter(MIPSState *mips) {
	const u32 func = mips->pc - 0x22C;
	// The hash masks immediates, so check these are the stores we expect.
	if (Memory::Read_Instruction(func + 0x22C).encoding != 0xE7A40024 || Memory::Read_Instruction(func + 0x234).encoding != 0xE7A00028) {  // swc1 f4,0x24(sp) / swc1 f0,0x28(sp)
		return 0;
	}
	mips->f[0] = 0.0f;
	mips->f[4] = 0.0f;
	return 0;
}

// Jeanne d'Arc's main loop measures each frame from the start of the frame before it. At the start of a
// frame it sets last = the previous frame's start vcount and elapsed = now - last (its time step). Before
// the flip it waits for vblanks until vcount - last > min (min is 2), then syncs with the GE and calls
// sceDisplayWaitVblankCB, which returns at once while still in the vblank the wait ended in. Whether that
// sync runs past the vblank decides if the flip comes then or a vblank later, so the cadence depends on
// GE timing: 3, 1 vblanks between flips (uneven 30fps), or 1 (60fps) when the sync is quick. Its vblank
// handler releases the main thread from any wait, sceGeDrawSync included, so making the GE look slower
// doesn't reliably hold the flip back.
// The hook is at the start of that wait (after the checks that skip it), and makes it end at the vblank
// two after this frame's start, or one with the 30fps limit off. The flip comes in that vblank, or the next
// if the GE is still busy. The game handles 60fps since its time step is measured. min is reloaded every
// frame and only used here, and last is set again at the next frame's start.
static int Hook_jeannedarc_frame_limit(MIPSState *mips) {
	const u32 func = mips->pc - 0x19C;
	// The hash masks immediates, so check the instructions and take the variables' addresses from them.
	auto address = [&](u32 luiOffset, u32 hiMatch, u32 memOffset, u32 loMatch) -> u32 {
		const u32 lui = Memory::Read_Instruction(func + luiOffset).encoding;
		const u32 mem = Memory::Read_Instruction(func + memOffset).encoding;
		if ((lui & 0xFFFF0000) != hiMatch || (mem & 0xFFFF0000) != loMatch) {
			return 0;
		}
		return (lui << 16) + (u32)(s32)(s16)(mem & 0xFFFF);
	};
	const u32 lastAddr = address(0x38, 0x3C020000, 0x40, 0xAC430000);  // lui v0 / sw v1,last(v0)
	const u32 curAddr = address(0x44, 0x3C030000, 0x48, 0xAC620000);  // lui v1 / sw v0,cur(v1)
	const u32 elapsedAddr = address(0x54, 0x3C030000, 0x60, 0xAC620000);  // lui v1 / sw v0,elapsed(v1)
	const u32 minAddr = address(0x1A4, 0x3C020000, 0x1A8, 0x8C420000);  // lui v0 / lw v0,min(v0)
	if (!Memory::IsValidRange(lastAddr, 4) || !Memory::IsValidRange(curAddr, 4) || !Memory::IsValidRange(elapsedAddr, 4) || !Memory::IsValidRange(minAddr, 4)) {
		return 0;
	}

	const bool limit30 = (FrameRateLimit30)g_Config.iLimitFrameRateTo30 != FrameRateLimit30::OFF;
	const s32 min = (s32)Memory::ReadUnchecked_U32(minAddr);
	if (limit30 && min < 2) {
		// The game wants more than 30fps here.
		return 0;
	}
	const u32 cur = Memory::ReadUnchecked_U32(curAddr);
	const s32 elapsed = (s32)Memory::ReadUnchecked_U32(elapsedAddr);
	// The wait ends at this vcount, and the flip comes right after.
	const u32 waitUntil = cur + (limit30 ? 2 : 1);
	if ((s32)((u32)__DisplayGetVCount() - waitUntil) < 0) {
		// Enter the wait, and leave it at waitUntil. It sets elapsed to min + 1 on the way out, as usual.
		Memory::WriteUnchecked_U32((u32)min, elapsedAddr);
		Memory::WriteUnchecked_U32(waitUntil - (u32)min - 1, lastAddr);
	} else if (elapsed <= min) {
		// Skip it.
		Memory::WriteUnchecked_U32((u32)(elapsed - 1), minAddr);
	}
	return 0;
}

// PES 2012-2014 look up a menu item's text by ID and copy it with strlcpy, without checking for the NULL they get
// for an ID that doesn't exist. eFootball mods have such items. The function has just cleared a buffer at
// sp+0x38, so use that as an empty string. The hook is right after the lookup returns.
static int Hook_pes_menu_text(MIPSState *mips) {
	if (mips->r[MIPS_REG_V0] != 0) {
		return 0;
	}
	// The hash masks immediates, so check where the buffer is.
	const u32 func = mips->pc - 0xA8;
	const u32 buffer = mips->r[MIPS_REG_SP] + 0x38;
	if (Memory::Read_Instruction(func + 0x14).encoding != 0x27A30038 || !Memory::IsValidAddress(buffer)) {  // addiu v1,sp,0x38
		return 0;
	}
	if (Memory::ReadUnchecked_U8(buffer) == 0) {
		mips->r[MIPS_REG_V0] = buffer;
	}
	return 0;
}

#define JITFUNC(f) (&MIPSComp::MIPSFrontendInterface::f)

// Can either replace with C functions or functions emitted in Asm/ArmAsm.
static const ReplacementTableEntry entries[] = {
	// TODO: I think some games can be helped quite a bit by implementing the
	// double-precision soft-float routines: __adddf3, __subdf3 and so on. These
	// should of course be implemented JIT style, inline.

	/*  These two collide (same hash) and thus can't be replaced :/
	{ "asinf", &Replace_asinf, 0, REPFLAG_DISABLED },
	{ "acosf", &Replace_acosf, 0, REPFLAG_DISABLED },
	*/

	{ "sinf", &Replace_sinf, 0, REPFLAG_DISABLED },
	{ "cosf", &Replace_cosf, 0, REPFLAG_DISABLED },
	{ "tanf", &Replace_tanf, 0, REPFLAG_DISABLED },
	{ "atanf", &Replace_atanf, 0, REPFLAG_DISABLED },
	{ "sqrtf", &Replace_sqrtf, 0, REPFLAG_DISABLED },
	{ "atan2f", &Replace_atan2f, 0, REPFLAG_DISABLED },
	{ "floorf", &Replace_floorf, 0, REPFLAG_DISABLED },
	{ "ceilf", &Replace_ceilf, 0, REPFLAG_DISABLED },

	{ "memcpy", &Replace_memcpy, 0, 0 },
	{ "memcpy_jak", &Replace_memcpy_jak, 0, REPFLAG_SLICED },
	{ "memcpy16", &Replace_memcpy16, 0, 0 },
	{ "memcpy_swizzled", &Replace_memcpy_swizzled, 0, 0 },
	{ "memmove", &Replace_memmove, 0, 0 },
	{ "memset", &Replace_memset, 0, 0 },
	{ "memset_jak", &Replace_memset_jak, 0, REPFLAG_SLICED },
	{ "strlen", &Replace_strlen, 0, REPFLAG_DISABLED },
	{ "strcpy", &Replace_strcpy, 0, REPFLAG_DISABLED },
	{ "strncpy", &Replace_strncpy, 0, REPFLAG_DISABLED },
	{ "strcmp", &Replace_strcmp, 0, REPFLAG_DISABLED },
	{ "strncmp", &Replace_strncmp, 0, REPFLAG_DISABLED },
	{ "fabsf", &Replace_fabsf, JITFUNC(Replace_fabsf), REPFLAG_DISABLED },
	{ "dl_write_matrix", &Replace_dl_write_matrix, 0, REPFLAG_DISABLED },
	{ "dl_write_matrix_2", &Replace_dl_write_matrix, 0, REPFLAG_DISABLED },
	{ "gta_dl_write_matrix", &Replace_gta_dl_write_matrix, 0, REPFLAG_DISABLED },
	// dl_write_matrix_3 doesn't take the dl as a parameter, it accesses a global instead. Need to extract the address of the global from the code when replacing...
	// Haven't investigated write_matrix_4 and 5 but I think they are similar to 1 and 2.

	// { "vmmul_q_transp", &Replace_vmmul_q_transp, 0, REPFLAG_DISABLED },

	{ "godseaterburst_blit_texture", &Hook_godseaterburst_blit_texture, 0, REPFLAG_HOOK },
	{ "godseaterburst_depthmask_5551", &Hook_godseaterburst_depthmask_5551, 0, REPFLAG_HOOK },
	{ "hexyzforce_monoclome_thread", &Hook_hexyzforce_monoclome_thread, 0, REPFLAG_HOOK, 0x58 },
	{ "starocean_write_stencil", &Hook_starocean_write_stencil, 0, REPFLAG_HOOK, 0x260 },
	{ "topx_create_saveicon", &Hook_topx_create_saveicon, 0, REPFLAG_HOOK, 0x34 },
	{ "ff1_battle_effect", &Hook_ff1_battle_effect, 0, REPFLAG_HOOK },
	// This is actually used in other games, not just Dissidia.
	{ "dissidia_recordframe_avi", &Hook_dissidia_recordframe_avi, 0, REPFLAG_HOOK },
	{ "brandish_download_frame", &Hook_brandish_download_frame, 0, REPFLAG_HOOK },
	{ "growlanser_create_saveicon", &Hook_growlanser_create_saveicon, 0, REPFLAG_HOOK, 0x7C },
	{ "sd_gundam_g_generation_download_frame", &Hook_sd_gundam_g_generation_download_frame, 0, REPFLAG_HOOK, 0x48},
	{ "narisokonai_download_frame", &Hook_narisokonai_download_frame, 0, REPFLAG_HOOK, 0x14 },
	{ "kirameki_school_life_download_frame", &Hook_kirameki_school_life_download_frame, 0, REPFLAG_HOOK },
	{ "orenoimouto_download_frame", &Hook_orenoimouto_download_frame, 0, REPFLAG_HOOK },
	{ "sakurasou_download_frame", &Hook_sakurasou_download_frame, 0, REPFLAG_HOOK, 0xF8 },
	{ "suikoden1_and_2_download_frame_1", &Hook_suikoden1_and_2_download_frame_1, 0, REPFLAG_HOOK, 0x9C },
	{ "suikoden1_and_2_download_frame_2", &Hook_suikoden1_and_2_download_frame_2, 0, REPFLAG_HOOK, 0x48 },
	{ "rezel_cross_download_frame", &Hook_rezel_cross_download_frame, 0, REPFLAG_HOOK, 0x54 },
	{ "kagaku_no_ensemble_download_frame", &Hook_kagaku_no_ensemble_download_frame, 0, REPFLAG_HOOK, 0x38 },
	{ "soranokiseki_fc_download_frame", &Hook_soranokiseki_fc_download_frame, 0, REPFLAG_HOOK, 0x180 },
	{ "soranokiseki_sc_download_frame", &Hook_soranokiseki_sc_download_frame, 0, REPFLAG_HOOK, },
	{ "bokunonatsuyasumi4_download_frame", &Hook_bokunonatsuyasumi4_download_frame, 0, REPFLAG_HOOK, 0x8C },
	{ "danganronpa2_1_download_frame", &Hook_danganronpa2_1_download_frame, 0, REPFLAG_HOOK, 0x68 },
	{ "danganronpa2_2_download_frame", &Hook_danganronpa2_2_download_frame, 0, REPFLAG_HOOK, 0x94 },
	{ "danganronpa1_1_download_frame", &Hook_danganronpa1_1_download_frame, 0, REPFLAG_HOOK, 0x78 },
	{ "danganronpa1_2_download_frame", &Hook_danganronpa1_2_download_frame, 0, REPFLAG_HOOK, 0xA8 },
	{ "kankabanchoutbr_download_frame", &Hook_kankabanchoutbr_download_frame, 0, REPFLAG_HOOK, },
	{ "orenoimouto_download_frame_2", &Hook_orenoimouto_download_frame_2, 0, REPFLAG_HOOK, },
	{ "rewrite_download_frame", &Hook_rewrite_download_frame, 0, REPFLAG_HOOK, 0x5C },
	{ "kudwafter_download_frame", &Hook_kudwafter_download_frame, 0, REPFLAG_HOOK, 0x58 },
	{ "kumonohatateni_download_frame", &Hook_kumonohatateni_download_frame, 0, REPFLAG_HOOK, },
	{ "otomenoheihou_download_frame", &Hook_otomenoheihou_download_frame, 0, REPFLAG_HOOK, 0x14 },
	{ "grisaianokajitsu_download_frame", &Hook_grisaianokajitsu_download_frame, 0, REPFLAG_HOOK, 0x14 },
	{ "kokoroconnect_download_frame", &Hook_kokoroconnect_download_frame, 0, REPFLAG_HOOK, 0x60 },
	{ "toheart2_download_frame", &Hook_toheart2_download_frame, 0, REPFLAG_HOOK, },
	{ "toheart2_download_frame_2", &Hook_toheart2_download_frame_2, 0, REPFLAG_HOOK, 0x18 },
	{ "flowers_download_frame", &Hook_flowers_download_frame, 0, REPFLAG_HOOK, 0x44 },
	{ "motorstorm_download_frame", &Hook_motorstorm_download_frame, 0, REPFLAG_HOOK, },
	{ "utawarerumono_download_frame", &Hook_utawarerumono_download_frame, 0, REPFLAG_HOOK, },
	{ "photokano_download_frame", &Hook_photokano_download_frame, 0, REPFLAG_HOOK, 0x2C },
	{ "photokano_download_frame_2", &Hook_photokano_download_frame_2, 0, REPFLAG_HOOK, },
	{ "gakuenheaven_download_frame", &Hook_gakuenheaven_download_frame, 0, REPFLAG_HOOK, },
	{ "youkosohitsujimura_download_frame", &Hook_youkosohitsujimura_download_frame, 0, REPFLAG_HOOK, 0x94 },
	{ "zettai_hero_update_minimap_tex", &Hook_zettai_hero_update_minimap_tex, 0, REPFLAG_HOOKEXIT, },
	{ "tonyhawkp8_upload_tutorial_frame", &Hook_tonyhawkp8_upload_tutorial_frame, 0, REPFLAG_HOOK, },
	{ "sdgundamggenerationportable_download_frame", &Hook_sdgundamggenerationportable_download_frame, 0, REPFLAG_HOOK, 0x34 },
	{ "atvoffroadfurypro_download_frame", &Hook_atvoffroadfurypro_download_frame, 0, REPFLAG_HOOK, 0xA0 },
	{ "atvoffroadfuryblazintrails_download_frame", &Hook_atvoffroadfuryblazintrails_download_frame, 0, REPFLAG_HOOK, 0x80 },
	{ "littlebustersce_download_frame", &Hook_littlebustersce_download_frame, 0, REPFLAG_HOOK, },
	{ "shinigamitoshoujo_download_frame", &Hook_shinigamitoshoujo_download_frame, 0, REPFLAG_HOOK, 0xBC },
	{ "atvoffroadfuryprodemo_download_frame", &Hook_atvoffroadfuryprodemo_download_frame, 0, REPFLAG_HOOK, 0x80 },
	{ "unendingbloodycall_download_frame", &Hook_unendingbloodycall_download_frame, 0, REPFLAG_HOOK, 0x54 },
	{ "omertachinmokunookitethelegacy_download_frame", &Hook_omertachinmokunookitethelegacy_download_frame, 0, REPFLAG_HOOK, 0x88 },
	{ "katamari_render_check", &Hook_katamari_render_check, 0, REPFLAG_HOOK, 0, },
	{ "katamari_screenshot_to_565", &Hook_katamari_screenshot_to_565, 0, REPFLAG_HOOK, 0 },
	{ "mytranwars_upload_frame", &Hook_mytranwars_upload_frame, 0, REPFLAG_HOOK, 0x128 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_a1_before, 0, REPFLAG_HOOK, 0x284 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_after, 0, REPFLAG_HOOK, 0x2bc },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_a1_before, 0, REPFLAG_HOOK, 0x2e8 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_after, 0, REPFLAG_HOOK, 0x320 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_a2_before, 0, REPFLAG_HOOK, 0x3b0 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_after, 0, REPFLAG_HOOK, 0x3e8 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_a2_before, 0, REPFLAG_HOOK, 0x410 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_after, 0, REPFLAG_HOOK, 0x448 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_a1_before, 0, REPFLAG_HOOK, 0x600 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_after, 0, REPFLAG_HOOK, 0x638 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_a1_before, 0, REPFLAG_HOOK, 0x664 },
	{ "marvelalliance1_copy", &Hook_marvelalliance1_copy_after, 0, REPFLAG_HOOK, 0x69c },
	{ "starocean_clear_framebuf", &Hook_starocean_clear_framebuf_before, 0, REPFLAG_HOOK, 0 },
	{ "starocean_clear_framebuf", &Hook_starocean_clear_framebuf_after, 0, REPFLAG_HOOKEXIT, 0 },
	{ "motorstorm_pixel_read", &Hook_motorstorm_pixel_read, 0, REPFLAG_HOOK, 0 },
	{ "worms_copy_normalize_alpha", &Hook_worms_copy_normalize_alpha, 0, REPFLAG_HOOK, 0x0CC },
	{ "openseason_data_decode", &Hook_openseason_data_decode, 0, REPFLAG_HOOK, 0x2F0 },
	{ "soltrigger_render_ucschar", &Hook_soltrigger_render_ucschar, 0, REPFLAG_HOOK, 0 },
	{ "gow_fps_hack", &Hook_gow_fps_hack, 0, REPFLAG_HOOK, 0 },
	{ "gow_vortex_hack", &Hook_gow_vortex_hack, 0, REPFLAG_HOOK, 0x60 },
	{ "ZZT3_select_hack", &Hook_ZZT3_select_hack, 0, REPFLAG_HOOK, 0xC4 },
	{ "blitz_fps_hack", &Hook_blitz_fps_hack, 0, REPFLAG_HOOKEXIT , 0 },
	{ "brian_lara_fps_hack", &Hook_brian_lara_fps_hack, 0, REPFLAG_HOOKEXIT , 0 },
	{ "persona1_download_frame", &Hook_persona_download_frame, 0, REPFLAG_HOOK, 0 },
	{ "persona2_download_frame", &Hook_persona_download_frame, 0, REPFLAG_HOOK, 0 },
	{ "steinsgate_download_frame", &Hook_steinsgate_download_frame, 0, REPFLAG_HOOK, 0 },
	{ "infinity_download_frame", &Hook_infinity_download_frame, 0, REPFLAG_HOOK, 0 },
	{ "koori_download_frame", &Hook_koori_download_frame, 0, REPFLAG_HOOK, 0 },
	{ "takuyo_1_download_frame", &Hook_takuyo_download_frame, 0, REPFLAG_HOOK, 0},
	{ "takuyo_2_download_frame", &Hook_takuyo_download_frame, 0, REPFLAG_HOOK, 0},
	{ "takuyo_3_download_frame", &Hook_takuyo_download_frame, 0, REPFLAG_HOOK, 0},
	{ "kingdomhearts_download_frame", &Hook_kingdomhearts_download_frame, 0, REPFLAG_HOOK, 0},
	{ "everybodysgolf2_copy_portrait", &Hook_everybodys_copy_portrait, 0, REPFLAG_HOOK, 0x50 },
	{ "everybodystennis_copy_portrait", &Hook_everybodys_copy_portrait, 0, REPFLAG_HOOK, 0x54 },
	{ "everybodysgolf_copy_portrait", &Hook_everybodysgolf_copy_portrait, 0, REPFLAG_HOOK, 0x50 },
	{ "everybodysgolf_spinner_background", &Hook_everybodysgolf_spinner_background, 0, REPFLAG_HOOK, 0x138 },
	{ "codedarms_stencil_check", &Hook_codedarms_stencil_check, 0, REPFLAG_HOOK, 0x8C },
	{ "resistance_draw_trail", &Hook_resistance_draw_trail, 0, REPFLAG_HOOK, 0x198 },
	{ "resistance_update_trail", &Hook_resistance_update_trail, 0, REPFLAG_HOOK, 0x438 },
	{ "resistance_muzzle_light", &Hook_resistance_muzzle_light, 0, REPFLAG_HOOK, 0xF0 },
	{ "bejeweled2_draw_dirty_stuff", &Hook_bejeweled2_draw_dirty_stuff, 0, REPFLAG_HOOK, 0 },
	{ "gtavcs_plane_control", &Hook_gtavcs_plane_control_1, 0, REPFLAG_HOOK, 0x620 },
	{ "gtavcs_plane_control", &Hook_gtavcs_plane_control_2, 0, REPFLAG_HOOK, 0x6AC },
	{ "medievil_projectile_update", &Hook_medievil_projectile_update, 0, REPFLAG_HOOK, 0x6BC },
	{ "activisionhits_frame_limit", &Hook_activisionhits_frame_limit, 0, REPFLAG_HOOKEXIT, 0 },
	{ "syphonfilterls_update_trail", &Hook_resistance_update_trail, 0, REPFLAG_HOOK, 0x434 },
	{ "syphonfilterls_draw_trail", &Hook_syphonfilterls_draw_trail, 0, REPFLAG_HOOK, 0x198 },
	{ "zuma_pad_analog", &Hook_zuma_pad_analog, 0, REPFLAG_HOOK, 0x234 },
	{ "zuma_aim_cursor", &Hook_zuma_aim_cursor, 0, REPFLAG_HOOK, 0x210 },
	{ "lumines_vs_accept_wait", &Hook_lumines_vs_accept_wait, 0, REPFLAG_HOOK, 0x7C },
	{ "syphonfilter_steer", &Hook_syphonfilter_steer_arrived, 0, REPFLAG_HOOK, 0x13E8 },
	{ "syphonfilter_steer", &Hook_syphonfilter_steer_turn_rate, 0, REPFLAG_HOOK, 0x1610 },
	{ "syphonfilterls_fade", &Hook_syphonfilterls_fade_hold, 0, REPFLAG_HOOK, 0x78 },
	{ "syphonfilterls_fade", &Hook_syphonfilterls_fade_hold, 0, REPFLAG_HOOK, 0x18C },
	{ "syphonfilterls_collide", &Hook_syphonfilterls_collide_push, 0, REPFLAG_HOOK, 0x1850 },
	{ "syphonfilter_update_actor", &Hook_syphonfilter_body_snap, 0, REPFLAG_HOOK, 0x309C },
	{ "socomftb3_read_luminance", &Hook_socomftb3_read_luminance, 0, REPFLAG_HOOK, 0x4C },
	{ "splitsecond_sun_visibility", &Hook_splitsecond_sun_visibility, 0, REPFLAG_HOOK, 0x744 },
	{ "kankabanchoutbr_bloom_threshold", &Hook_kankabanchoutbr_bloom_threshold, 0, REPFLAG_HOOK, 0x8 },
	{ "granturismo_lcd_jitter", &Hook_granturismo_lcd_jitter, 0, REPFLAG_HOOK, 0x22C },
	{ "jeannedarc_frame_limit", &Hook_jeannedarc_frame_limit, 0, REPFLAG_HOOK, 0x19C },
	{ "gow_anim_update", &Hook_gow_anim_update, 0, REPFLAG_HOOK, 0x2C },
	{ "gow_anim_sample", &Hook_gow_anim_sample, 0, REPFLAG_HOOK, 0x2C },
	{ "gow_anim_sample_2", &Hook_gow_anim_sample_2, 0, REPFLAG_HOOK, 0x40 },
	{ "pes_menu_text", &Hook_pes_menu_text, 0, REPFLAG_HOOK, 0xA8 },
	{}
};


struct InstalledReplacement {
	int index;
	// Unmasked, for invalidation. The native block cache doesn't fold mirrors when filtering ranges.
	u32 address;
	// What was in memory when it was installed. If the game overwrites it, the hook is dropped.
	u32 origOp;
	// The function the hook was found in. A HOOKEXIT hook sits on a jr ra, which new code loaded
	// over the function is likely to have too, so we also drop the hook when the function's
	// hash changes - checked whenever the game invalidates the icache over it.
	u32 funcStart;
	u32 funcSize;
	u64 funcHash;
};

// Keyed by address & BLOCK_SHADOW_MASK, so mirrors share a hook the way they share memory.
// Only the CPU thread changes it, holding the lock, so that thread can read it without.
static std::map<u32, InstalledReplacement> installedReplacements;
static std::mutex installedReplacementsLock;
static std::unordered_map<std::string, std::vector<int>> replacementNameLookup;

// What the block shadow holds at a hooked instruction without a compiled block. The JIT's value
// sends the dispatcher on to the compiler, which handles the hook.
static u32 shadowHookValue = Memory::BLOCK_SHADOW_HOOK_NO_JIT;

// An entry holding a block is left alone: invalidating the block destroys it, which writes the
// hook value then (see Memory::ClearBlockShadow).
static void MarkHook(u32 address) {
	if (Memory::ReadBlockShadow(address) == 0) {
		Memory::WriteBlockShadow(address, shadowHookValue);
	}
}

// Call after erasing the hook from the map, so destroying a block there clears its entry to 0.
static void UnmarkHook(u32 address) {
	Memory::ClearBlockShadow(address, shadowHookValue);
}

// Deferred, since hooks change in HLE calls (module loading) that can run inside the block.
static void InvalidateReplacedAddress(u32 address) {
	currentMIPS->InvalidateICacheRangeDeferred(address, 4);
}

// Immediates are masked out like in MIPSAnalyst::HashFunctions, which matched the function, so a
// relocation doesn't drop the hook.
static u64 HashReplacedFunc(u32 start, u32 size) {
	if (!Memory::IsValidRange(start, size)) {
		return 0;
	}
	std::vector<u32> buffer;
	buffer.reserve(size / 4);
	for (u32 addr = start; addr + 4 <= start + size; addr += 4) {
		const MIPSOpcode op = Memory::ReadUnchecked_Instruction(addr);
		const MIPSInfo flags = MIPSGetInfo(op);
		u32 validbits = 0xFFFFFFFF;
		if (flags & IN_IMM16) {
			validbits &= ~0xFFFF;
		}
		if (flags & IN_IMM26) {
			validbits &= ~0x03FFFFFF;
		}
		buffer.push_back(op.encoding & validbits);
	}
	return XXH3_64bits(buffer.data(), buffer.size() * sizeof(u32));
}

void Replacement_Init() {
	for (int i = 0; i < (int)ARRAY_SIZE(entries); i++) {
		const auto entry = &entries[i];
		if (!entry->name || (entry->flags & REPFLAG_DISABLED) != 0)
			continue;
		replacementNameLookup[entry->name].push_back(i);
	}

	skipGPUReplacements = 0;
}

void Replacement_Shutdown() {
	RemoveReplacements(0, 0xFFFFFFFF);
	replacementNameLookup.clear();
	syphonFilterArrivals.clear();
	syphonFilterFadeHolds.clear();
}

void Replacement_SetBlockShadowHook(u32 value) {
	const u32 oldValue = shadowHookValue;
	shadowHookValue = value;
	for (const auto &[key, repl] : installedReplacements) {
		const u32 entry = Memory::ReadBlockShadow(key);
		if (entry == 0 || entry == oldValue) {
			Memory::WriteBlockShadow(key, value);
		}
	}
}

u32 Replacement_GetBlockShadowHook() {
	return shadowHookValue;
}

bool Replacement_IsHooked(u32 address) {
	return installedReplacements.count(address & Memory::BLOCK_SHADOW_MASK) != 0;
}

int GetNumReplacementFuncs() {
	return ARRAY_SIZE(entries);
}

std::vector<int> GetReplacementFuncIndexes(u64 hash, int funcSize) {
	const char *name = MIPSAnalyst::LookupHash(hash, funcSize);
	std::vector<int> emptyResult;
	if (!name) {
		return emptyResult;
	}

	auto index = replacementNameLookup.find(name);
	if (index != replacementNameLookup.end()) {
		return index->second;
	}
	return emptyResult;
}

const ReplacementTableEntry *GetReplacementFunc(size_t i) {
	if (i >= ARRAY_SIZE(entries)) {
		return nullptr;
	}
	return &entries[i];
}

static bool InstallReplacement(u32 address, int index, u32 funcStart, u32 funcSize, u64 funcHash) {
	if (!Memory::IsValid4AlignedAddress(address)) {
		return false;
	}
	const u32 key = address & Memory::BLOCK_SHADOW_MASK;
	const u32 memOp = Memory::ReadUnchecked_U32(address);
	auto iter = installedReplacements.find(key);
	if (iter != installedReplacements.end() && iter->second.origOp == memOp) {
		if (iter->second.index == index) {
			return false;
		}
		WARN_LOG(Log::HLE, "Replacement func changed at %08x (%d -> %d)", address, iter->second.index, index);
	}
	{
		std::lock_guard<std::mutex> guard(installedReplacementsLock);
		installedReplacements[key] = { index, address, memOp, funcStart, funcSize, funcHash };
	}
	InvalidateReplacedAddress(address);
	MarkHook(address);
	return true;
}

void InstallReplacements(u32 address, u64 hash, int size) {
	std::vector<int> indexes = GetReplacementFuncIndexes(hash, size);
	const u64 funcHash = indexes.empty() ? 0 : HashReplacedFunc(address, size);
	for (int index : indexes) {
		bool didReplace = false;
		const ReplacementTableEntry *entry = GetReplacementFunc(index);
		if (entry->flags & REPFLAG_HOOKEXIT) {
			// When hooking func exit, we search for jr ra, and replace those.
			for (u32 offset = 0; offset < (u32)size; offset += 4) {
				const u32 op = Memory::Read_Instruction(address + offset).encoding;
				if (op == MIPS_MAKE_JR_RA()) {
					if (InstallReplacement(address + offset, index, address, size, funcHash)) {
						didReplace = true;
					}
				}
			}
		} else if (entry->flags & REPFLAG_HOOK) {
			if (InstallReplacement(address + entry->hookOffset, index, address, size, funcHash)) {
				didReplace = true;
			}
		} else {
			if (InstallReplacement(address, index, address, size, funcHash)) {
				didReplace = true;
			}
		}

		if (didReplace) {
			INFO_LOG(Log::HLE, "Replaced %s at %08x with hash %016llx", entries[index].name, address, hash);
		}
	}
}

void RemoveReplacement(u32 address) {
	const u32 key = address & Memory::BLOCK_SHADOW_MASK;
	auto iter = installedReplacements.find(key);
	if (iter != installedReplacements.end()) {
		const u32 hookAddress = iter->second.address;
		{
			std::lock_guard<std::mutex> guard(installedReplacementsLock);
			installedReplacements.erase(iter);
		}
		InvalidateReplacedAddress(hookAddress);
		UnmarkHook(hookAddress);
		NOTICE_LOG(Log::HLE, "Restored replaced func at %08x", address);
	}
}

std::vector<std::pair<u32, u32>> Replacement_GetHookedOps() {
	std::lock_guard<std::mutex> guard(installedReplacementsLock);
	std::vector<std::pair<u32, u32>> ops;
	ops.reserve(installedReplacements.size());
	for (const auto &[key, repl] : installedReplacements) {
		ops.emplace_back(repl.address, repl.origOp);
	}
	return ops;
}

void Replacement_RepairStaleHookOps(const std::vector<std::pair<u32, u32>> &hookedOps) {
	int repaired = 0;
	for (const auto &[address, origOp] : hookedOps) {
		if (!Memory::IsValid4AlignedAddress(address)) {
			continue;
		}
		// The Allegrex has no opcode 26, so this can only be a hook op, never the game's code.
		const u32 memOp = Memory::ReadUnchecked_U32(address);
		if ((memOp >> 26) == (MIPS_CALL_REPLACEMENT_OP >> 26) && memOp != origOp) {
			Memory::WriteUnchecked_U32(origOp, address);
			repaired++;
		}
	}
	if (repaired) {
		WARN_LOG(Log::SaveState, "Put back %d hooked instructions saved as hook ops", repaired);
	}
}

void RemoveReplacements(u32 startAddr, u32 endAddr) {
	if (endAddr == startAddr)
		return;
	// Need to be in order, or we'll hang.
	if (endAddr < startAddr)
		std::swap(endAddr, startAddr);
	const u32 maskedStart = startAddr & Memory::BLOCK_SHADOW_MASK;
	u32 maskedEnd = endAddr & Memory::BLOCK_SHADOW_MASK;
	if (maskedEnd < maskedStart || endAddr - startAddr >= Memory::BLOCK_SHADOW_MASK) {
		// Wraps under the mask.
		maskedEnd = Memory::BLOCK_SHADOW_MASK;
	}
	const auto start = installedReplacements.lower_bound(maskedStart);
	const auto end = installedReplacements.upper_bound(maskedEnd);
	std::vector<u32> restored;
	for (auto it = start; it != end; ++it) {
		restored.push_back(it->second.address);
	}
	// Erase first, so destroying blocks there doesn't put the hook back.
	{
		std::lock_guard<std::mutex> guard(installedReplacementsLock);
		installedReplacements.erase(start, end);
	}
	for (u32 hookAddress : restored) {
		InvalidateReplacedAddress(hookAddress);
		UnmarkHook(hookAddress);
	}
	INFO_LOG(Log::HLE, "Restored %d replaced funcs between %08x-%08x", (int)restored.size(), startAddr, endAddr);
}

void RemoveModifiedReplacementsInRange(u32 address, u32 length) {
	const u32 start = address & Memory::BLOCK_SHADOW_MASK;
	const u32 end = length >= Memory::BLOCK_SHADOW_MASK ? Memory::BLOCK_SHADOW_MASK : start + length;
	std::vector<u32> dropped;
	for (auto it = installedReplacements.begin(); it != installedReplacements.end(); ) {
		const InstalledReplacement &repl = it->second;
		const u32 funcStart = repl.funcStart & Memory::BLOCK_SHADOW_MASK;
		if (funcStart < end && funcStart + repl.funcSize > start && HashReplacedFunc(repl.funcStart, repl.funcSize) != repl.funcHash) {
			NOTICE_LOG(Log::HLE, "Replaced func changed at %08x, dropping its hook at %08x", repl.funcStart, repl.address);
			dropped.push_back(repl.address);
			std::lock_guard<std::mutex> guard(installedReplacementsLock);
			it = installedReplacements.erase(it);
		} else {
			++it;
		}
	}
	// The hook can be outside the range (a HOOKEXIT on a later jr ra), so its blocks need invalidating too.
	for (u32 hookAddress : dropped) {
		InvalidateReplacedAddress(hookAddress);
		UnmarkHook(hookAddress);
	}
}

MIPSOpcode GetReplacementOpAt(u32 address) {
	const u32 key = address & Memory::BLOCK_SHADOW_MASK;
	const u32 memOp = Memory::ReadUnchecked_U32(address);
	auto iter = installedReplacements.find(key);
	if (iter == installedReplacements.end()) {
		return MIPSOpcode(memOp);
	}
	if (iter->second.origOp != memOp) {
		// The game wrote over the hooked instruction, so the hook goes with it.
		NOTICE_LOG(Log::HLE, "Replaced func changed at %08x", address);
		{
			std::lock_guard<std::mutex> guard(installedReplacementsLock);
			installedReplacements.erase(iter);
		}
		UnmarkHook(address);
		return MIPSOpcode(memOp);
	}
	return MIPSOpcode(MIPS_CALL_REPLACEMENT_OP | iter->second.index);
}

MIPSOpcode Replacement_GetDisplayOp(u32 address) {
	const u32 memOp = Memory::ReadUnchecked_U32(address);
	std::lock_guard<std::mutex> guard(installedReplacementsLock);
	auto iter = installedReplacements.find(address & Memory::BLOCK_SHADOW_MASK);
	if (iter == installedReplacements.end() || iter->second.origOp != memOp) {
		return MIPSOpcode(memOp);
	}
	return MIPSOpcode(MIPS_CALL_REPLACEMENT_OP | iter->second.index);
}
