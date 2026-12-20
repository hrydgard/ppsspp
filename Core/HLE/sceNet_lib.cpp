// Copyright (c) 2025- PPSSPP Project.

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


#include "Core/HLE/sceNet_lib.h"

#include "Core/HLE/FunctionWrappers.h"
#include "Core/HLE/HLE.h"
#include "Core/Core.h"
#include "Core/Debugger/MemBlockInfo.h"
#include "Core/MemMap.h"

#include <cstdlib>
#include <cstring>
#include <string>


// This is one of the firmware modules (pspnet.prx), the official PSP games can't call these funcs
// Fortunately, because this is badly implemented currently. Need to go through all this and make
// it safe.

// Ugh, this is ugly.
u32 sceNetStrtoul(const char *str, u32 strEndAddrPtr, int base) {
	// Redirect that to libc
	char* str_end = nullptr;
	u32 res = std::strtoul(str, &str_end, base);

	// Remap the pointer
	u32 psp_str_end = Memory::GetAddressFromHostPointer(str_end);
	if (Memory::IsValid4AlignedAddress(psp_str_end)) {
		Memory::WriteUnchecked_U32(psp_str_end, strEndAddrPtr);
	}
	return hleLogDebug(Log::sceNet, res);
}

u32 sceNetMemmove(void* dest, u32 srcPtr, u32 count) {
	if (!Memory::IsValidAddress(srcPtr)) {
		return hleLogError(Log::sceNet, -1, "sceNetMemmove: Invalid source pointer 0x%08X", srcPtr);
	}
	// Redirect that to libc
	void* host_ptr = std::memmove(
		dest, Memory::GetPointerUnchecked(srcPtr), count
	);

	// Remap the pointer
	u32 res = Memory::GetAddressFromHostPointer(host_ptr);
	return hleLogDebug(Log::sceNet, res);
}

u32 sceNetStrcpy(void* dest, const char *src) {
	// Redirect that to libc
	char* host_ptr = std::strcpy(static_cast<char*>(dest), src);

	// Remap the pointer
	u32 res = Memory::GetAddressFromHostPointer(host_ptr);
	return hleLogDebug(Log::sceNet, res);
}

s32 sceNetStrncmp(const char *lhs, const char *rhs, u32 count) {
	// Redirect that to libc
	s32 res = std::strncmp(lhs, rhs, count);

	return hleLogDebug(Log::sceNet, res);
}

s32 sceNetStrcasecmp(const char *lhs, const char *rhs) {
	// Redirect that to eh... what is this, a libc extension?
	s32 res = strcasecmp(lhs, rhs);

	return hleLogDebug(Log::sceNet, res);
}

s32 sceNetStrcmp(const char *lhs, const char *rhs) {
	// Redirect that to libc
	s32 res = std::strcmp(lhs, rhs);

	return hleLogDebug(Log::sceNet, res);
}

u32 sceNetStrncpy(void *dest, const char *src, u32 count) {
	// Redirect that to libc
	char* host_ptr = std::strncpy(static_cast<char*>(dest), src, count);

	// Remap the pointer
	u32 res = Memory::GetAddressFromHostPointer(host_ptr);
	return hleLogDebug(Log::sceNet, res);
}

u32 sceNetStrchr(void *str, int ch) {
	// For some reason it doesn't build for me if I make 'str' a const char *
	// At the same time I can't make it char *, because then WrapU_CI won't work

	// Redirect that to libc
	char* host_ptr = std::strchr(static_cast<char*>(str), ch);

	// Remap the pointer
	u32 res = Memory::GetAddressFromHostPointer(host_ptr);
	return hleLogDebug(Log::sceNet, res);
}

u32 sceNetStrlen(const char* str) {
	// Redirect that to libc
	u32 res = (u32)std::strlen(str);

	return hleLogDebug(Log::sceNet, res);
}

s32 sceNetMemcmp(u32 lhsPtr, u32 rhsPtr, u32 count) {
	// Redirect that to libc
	s32 res = std::memcmp(Memory::GetPointerOrException(lhsPtr), Memory::GetPointerOrException(rhsPtr), count);

	return hleLogDebug(Log::sceNet, res);
}

// The Internal names are ours.

// strcat. Returns NULL, without copying, when the two strings end at the same place.
static u32 sceNetStrcatInternal(u32 dst, u32 src) {
	if (!Memory::IsValidNullTerminatedString(dst) || !Memory::IsValidNullTerminatedString(src)) {
		return hleLogDebug(Log::sceNet, 0, "bad string");
	}
	const u32 dstLen = (u32)strlen(Memory::GetCharPointerUnchecked(dst));
	const u32 srcLen = (u32)strlen(Memory::GetCharPointerUnchecked(src));
	if (dst + dstLen == src + srcLen) {
		return hleLogDebug(Log::sceNet, 0, "same string");
	}
	if (!Memory::IsValidRange(dst, dstLen + srcLen + 1)) {
		return hleLogError(Log::sceNet, 0, "no room");
	}
	memmove(Memory::GetPointerWriteUnchecked(dst + dstLen), Memory::GetPointerUnchecked(src), srcLen + 1);
	NotifyMemInfo(MemBlockFlags::WRITE, dst + dstLen, srcLen + 1, "NetStrcat");
	return hleLogDebug(Log::sceNet, dst);
}

// pspnet.prx's ctype table: 0x01 upper, 0x02 lower, 0x04 digit, 0x08 space, 0x10 punctuation (and
// ' '), 0x20 control, 0x40 hex letter. Outside -1..127 the firmware reads past its table; we return 0.
static int NetCharClass(int c) {
	if (c < 0 || c > 0x7F) {
		return 0;
	}
	if (c >= 'A' && c <= 'Z') {
		return c <= 'F' ? 0x41 : 0x01;
	}
	if (c >= 'a' && c <= 'z') {
		return c <= 'f' ? 0x42 : 0x02;
	}
	if (c >= '0' && c <= '9') {
		return 0x04;
	}
	if (c >= 0x09 && c <= 0x0D) {
		return 0x08;
	}
	if (c == ' ') {
		return 0x18;
	}
	if (c < 0x20 || c == 0x7F) {
		return 0x20;
	}
	return 0x10;
}

static int sceNetCharClassInternal(int c) {
	return hleLogDebug(Log::sceNet, NetCharClass(c));
}

static int NetToLower(s8 c) {
	return (NetCharClass(c) & 0x01) ? c + 0x20 : c;
}

// With a NULL argument: 0 if both are, 1 if only rhs is, -1 if only lhs is.
static int sceNetStrncasecmpInternal(u32 lhs, u32 rhs, int count) {
	if (lhs == 0 || rhs == 0) {
		return hleLogDebug(Log::sceNet, lhs == rhs ? 0 : (lhs != 0 ? 1 : -1));
	}
	for (int i = 0; i < count; i++) {
		if (!Memory::IsValidAddress(lhs + i) || !Memory::IsValidAddress(rhs + i)) {
			return hleLogError(Log::sceNet, 0, "bad string");
		}
		const s8 a = (s8)Memory::ReadUnchecked_U8(lhs + i);
		const s8 b = (s8)Memory::ReadUnchecked_U8(rhs + i);
		if (NetToLower(a) != NetToLower(b)) {
			return hleLogDebug(Log::sceNet, NetToLower(a) - NetToLower(b));
		}
		if (a == 0) {
			break;
		}
	}
	return hleLogDebug(Log::sceNet, 0);
}

static u32 sceNetStrrchrInternal(u32 str, int c) {
	if (!Memory::IsValidNullTerminatedString(str)) {
		return hleLogDebug(Log::sceNet, 0, "bad string");
	}
	const char *start = Memory::GetCharPointerUnchecked(str);
	const s8 ch = (s8)c;
	for (u32 i = (u32)strlen(start) + 1; i-- > 0; ) {
		if ((s8)start[i] == ch) {
			return hleLogDebug(Log::sceNet, str + i);
		}
	}
	return hleLogDebug(Log::sceNet, 0);
}

// Overflow isn't checked against the firmware.
static int sceNetAtoiInternal(u32 str) {
	if (!Memory::IsValidNullTerminatedString(str)) {
		return hleLogDebug(Log::sceNet, 0, "bad string");
	}
	return hleLogDebug(Log::sceNet, (int)strtoll(Memory::GetCharPointerUnchecked(str), nullptr, 10));
}

static int sceNetSprintf(MIPSState *mips, u32 dst, u32 fmt) {
	std::string result;
	if (!HLEFormatPrintf(mips, fmt, 2, &result)) {
		return hleLogError(Log::sceNet, 0, "bad format");
	}
	if (!Memory::IsValidRange(dst, (u32)result.size() + 1)) {
		return hleLogError(Log::sceNet, 0, "bad destination");
	}
	memcpy(Memory::GetPointerWriteUnchecked(dst), result.c_str(), result.size() + 1);
	NotifyMemInfo(MemBlockFlags::WRITE, dst, (u32)result.size() + 1, "NetSprintf");
	return hleLogDebug(Log::sceNet, (int)result.size());
}


const HLEFunction sceNet_lib[] = {
	{0X1858883D, nullptr,                        "sceNetRand",                  'i', ""       },
	{0X2A73ADDC, &WrapU_CUI<sceNetStrtoul>,      "sceNetStrtoul",               'i', "sxi"    },
	{0X4753D878, &WrapU_VUU<sceNetMemmove>,      "sceNetMemmove",               'i', "xxx"    },
	{0X80C9F02A, &WrapU_VC<sceNetStrcpy>,        "sceNetStrcpy",                'i', "xs"     },
	{0X94DCA9F0, &WrapI_CCU<sceNetStrncmp>,      "sceNetStrncmp",               'i', "ssx"    },
	{0X9CFBC7E3, &WrapI_CC<sceNetStrcasecmp>,    "sceNetStrcasecmp",            'i', "ss"     },
	{0XA0F16ABD, &WrapI_CC<sceNetStrcmp>,        "sceNetStrcmp",                'i', "ss"     },
	{0XB5CE388A, &WrapU_VCU<sceNetStrncpy>,      "sceNetStrncpy",               'i', "xsx"    },
	{0XBCBE14CF, &WrapU_VI<sceNetStrchr>,        "sceNetStrchr",                'i', "si"     },
	{0XCF705E46, &WrapI_UU<sceNetSprintf>,       "sceNetSprintf",               'i', "xs"     },
	{0XD8722983, &WrapU_C<sceNetStrlen>,         "sceNetStrlen",                'i', "s"      },
	{0XE0A81C7C, &WrapI_UUU<sceNetMemcmp>,       "sceNetMemcmp",                'i', "xxx"    },
	{0X5705F6F9, &WrapU_UU<sceNetStrcatInternal>, "sceNetStrcatInternal",       'x', "xx"     },
	{0X750F705D, &WrapI_I<sceNetCharClassInternal>, "sceNetCharClassInternal",  'i', "i"      },
	{0XB9085A96, &WrapI_UUI<sceNetStrncasecmpInternal>, "sceNetStrncasecmpInternal", 'i', "xxi" },
	{0XF48963C6, &WrapU_UI<sceNetStrrchrInternal>, "sceNetStrrchrInternal",     'x', "xi"     },
	{0X1FB2FDDD, &WrapI_U<sceNetAtoiInternal>,   "sceNetAtoiInternal",          'i', "x"      },
};


void Register_sceNet_lib() {
	RegisterHLEModule("sceNet_lib", ARRAY_SIZE(sceNet_lib), sceNet_lib);
}
