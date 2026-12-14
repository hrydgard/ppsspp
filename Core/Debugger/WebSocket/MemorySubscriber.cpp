// Copyright (c) 2018- PPSSPP Project.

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
#include <cstring>
#include <mutex>
#include "Common/Data/Encoding/Base64.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/StringUtils.h"
#include "Core/Core.h"
#include "Core/Debugger/WebSocket/MemorySubscriber.h"
#include "Core/Debugger/WebSocket/WebSocketUtils.h"
#include "Core/HLE/ReplaceTables.h"
#include "Core/HW/MMIO.h"
#include "Core/MemMap.h"
#include "Core/MIPS/MIPSDebugInterface.h"
#include "Core/Reporting.h"
#include "Core/System.h"

// A request waits in the CPU thread's queue, and the game can shut down meanwhile. The handlers
// check this before queueing, to fail fast, and again on the CPU thread before touching memory.
static bool MemoryGone() {
	return !currentDebugMIPS->isAlive() || !Memory::IsActive();
}

DebuggerSubscriber *WebSocketMemoryInit(DebuggerEventHandlerMap &map) {
	// No need to bind or alloc state, these are all global.
	map["memory.read_u8"] = &WebSocketMemoryReadU8;
	map["memory.read_u16"] = &WebSocketMemoryReadU16;
	map["memory.read_u32"] = &WebSocketMemoryReadU32;
	map["memory.read"] = &WebSocketMemoryRead;
	map["memory.readString"] = &WebSocketMemoryReadString;
	map["memory.write_u8"] = &WebSocketMemoryWriteU8;
	map["memory.write_u16"] = &WebSocketMemoryWriteU16;
	map["memory.write_u32"] = &WebSocketMemoryWriteU32;
	map["memory.write"] = &WebSocketMemoryWrite;
	map["memory.search"] = &WebSocketMemorySearch;

	return nullptr;
}

// Main memory can be checked before queueing to the CPU thread, which saves a round trip for a request
// we already know is invalid. The Media Engine's memory only exists on the CPU thread, so its requests
// are checked there. Fails the request if it's invalid.
static bool PrecheckMainRange(DebuggerRequest &req, bool mediaEngine, uint32_t addr, uint32_t size) {
	if (mediaEngine)
		return true;
	if (!Memory::IsValidAddress(addr)) {
		req.Fail("Invalid address");
		return false;
	}
	if (!Memory::IsValidRange(addr, size)) {
		req.Fail("Invalid size");
		return false;
	}
	return true;
}

static bool IsValidRangeIn(const Memory::AddressSpace &space, uint32_t addr, uint32_t size) {
	return space.IsValidAddress(addr) && space.ClampValidSizeAt(addr, size) == size;
}

// Hardware registers read with no side effects (MMIODevice::Peek), as the CPU would see them.
static bool PeekValue(MIPSDebugInterface *cpu, uint32_t addr, int size, uint32_t *value) {
	const Memory::AddressSpace &space = cpu->Space();
	if (IsValidRangeIn(space, addr, size)) {
		switch (size) {
		case 1: *value = space.ReadUnchecked_U8(addr); break;
		case 2: *value = space.ReadUnchecked_U16(addr); break;
		default: *value = space.ReadUnchecked_U32(addr); break;
		}
		return true;
	}
	return Memory::IsMMIOAccess(addr) && MMIO::Peek(cpu->GetCPU(), addr, size, value);
}

// After the debugger writes memory: drops compiled code from there. A Media Engine address may be
// shared RAM, which the main CPU invalidates at its physical address and passes on to the Media
// Engine. The block caches ignore the top two address bits, so that covers every mirror but the
// Media Engine's uncached one at 0xA0000000, which it invalidates itself.
static void InvalidateAfterWrite(MIPSDebugInterface *cpu, uint32_t addr, uint32_t size) {
	MIPSState *mips = cpu->GetCPU();
	if (mips->IsMediaEngine()) {
		addr &= 0x1FFFFFFF;
		mips->InvalidateICacheRangeDeferred(addr | 0xA0000000, size);
	}
	currentMIPS->InvalidateICacheRangeDeferred(addr, size);
}

static void ReadScalar(DebuggerRequest &req, int size) {
	uint32_t addr;
	if (!req.ParamU32("address", &addr, false))
		return;
	bool mediaEngine;
	if (!req.ParamCPU(&mediaEngine))
		return;
	if (MemoryGone())
		return req.Fail("CPU not started");
	if (!mediaEngine && !Memory::IsValidRange(addr, size) && !Memory::IsMMIOAccess(addr))
		return req.Fail("Invalid address");

	// Route the actual memory read to the CPU thread instead of poking at it directly
	// from this WebSocket handler thread - see Core_RunOnCPUThread() in Core.h.
	bool gone = false;
	Core_RunOnCPUThread([&] {
		if (MemoryGone()) {
			gone = true;
			return;
		}
		MIPSDebugInterface *cpu = DebuggerCPUFromRequest(req);
		if (!cpu)
			return;
		uint32_t value;
		if (!PeekValue(cpu, addr, size, &value)) {
			req.Fail("Invalid address");
			return;
		}
		JsonWriter &json = req.Respond();
		json.writeUint("value", value);
		// Alias: cpu.getReg and cpu.getAllRegs call this uintValue. Same number, both names.
		json.writeUint("uintValue", value);
	});
	if (gone) {
		return req.Fail("CPU not started");
	}
}

static void WriteScalar(DebuggerRequest &req, int size) {
	uint32_t addr, val;
	if (!req.ParamU32("address", &addr, false))
		return;
	if (!req.ParamU32("value", &val, false))
		return;
	bool mediaEngine;
	if (!req.ParamCPU(&mediaEngine))
		return;
	if (MemoryGone())
		return req.Fail("CPU not started");
	if (!mediaEngine && !Memory::IsValidRange(addr, size))
		return req.Fail("Invalid address");

	// Route the actual memory write to the CPU thread instead of poking at it directly
	// from this WebSocket handler thread - see Core_RunOnCPUThread() in Core.h.
	bool gone = false;
	Core_RunOnCPUThread([&] {
		if (MemoryGone()) {
			gone = true;
			return;
		}
		MIPSDebugInterface *cpu = DebuggerCPUFromRequest(req);
		if (!cpu)
			return;
		// Not hardware registers: a write to one acts.
		const Memory::AddressSpace &space = cpu->Space();
		if (!IsValidRangeIn(space, addr, size)) {
			req.Fail("Invalid address");
			return;
		}
		switch (size) {
		case 1: space.WriteUnchecked_U8((u8)val, addr); break;
		case 2: space.WriteUnchecked_U16((u16)val, addr); break;
		default: space.WriteUnchecked_U32(val, addr); break;
		}
		InvalidateAfterWrite(cpu, addr, size);
		Reporting::NotifyDebugger();

		uint32_t value = 0;
		PeekValue(cpu, addr, size, &value);
		JsonWriter &json = req.Respond();
		json.writeUint("value", value);
		// Alias: cpu.getReg and cpu.getAllRegs call this uintValue. Same number, both names.
		json.writeUint("uintValue", value);
	});
	if (gone) {
		return req.Fail("CPU not started");
	}
}

// Read a byte from memory (memory.read_u8)
//
// Parameters:
//  - address: unsigned integer
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - value: unsigned integer
//  - uintValue: the same number under the name cpu.getReg/cpu.getAllRegs use, so a client can
//    read either without special-casing which event it came from
//
// Hardware registers that can be read without side effects can be read here too, as the CPU sees them.
void WebSocketMemoryReadU8(DebuggerRequest &req) {
	ReadScalar(req, 1);
}

// Read two bytes from memory (memory.read_u16)
//
// Parameters:
//  - address: unsigned integer
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - value: unsigned integer
//  - uintValue: the same number under the name cpu.getReg/cpu.getAllRegs use, so a client can
//    read either without special-casing which event it came from
//
// Hardware registers that can be read without side effects can be read here too, as the CPU sees them.
void WebSocketMemoryReadU16(DebuggerRequest &req) {
	ReadScalar(req, 2);
}

// Read four bytes from memory (memory.read_u32)
//
// Parameters:
//  - address: unsigned integer
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - value: unsigned integer
//  - uintValue: the same number under the name cpu.getReg/cpu.getAllRegs use, so a client can
//    read either without special-casing which event it came from
//
// Hardware registers that can be read without side effects can be read here too, as the CPU sees them.
void WebSocketMemoryReadU32(DebuggerRequest &req) {
	ReadScalar(req, 4);
}

// Read bytes from memory (memory.read)
//
// Parameters:
//  - address: unsigned integer address for the start of the memory range.
//  - size: unsigned integer specifying size of memory range.
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - base64: base64 encode of binary data.
void WebSocketMemoryRead(DebuggerRequest &req) {
	uint32_t addr;
	if (!req.ParamU32("address", &addr))
		return;
	uint32_t size;
	if (!req.ParamU32("size", &size))
		return;
	bool mediaEngine;
	if (!req.ParamCPU(&mediaEngine))
		return;
	if (!currentDebugMIPS->isAlive() || !Memory::IsActive())
		return req.Fail("CPU not started");
	if (!PrecheckMainRange(req, mediaEngine, addr, size))
		return;

	// Route the actual memory read to the CPU thread instead of poking at it directly from this
	// WebSocket handler thread - see Core_RunOnCPUThread() in Core.h. Only the raw copy happens
	// on the CPU thread - the base64 encoding itself
	// happens back on this WebSocket thread afterward, so it doesn't block the CPU thread's frame
	// pump for a large 'size'.
	std::vector<uint8_t> raw(size);
	bool gone = false;
	bool failed = false;
	Core_RunOnCPUThread([&] {
		if (MemoryGone()) {
			gone = true;
			return;
		}
		MIPSDebugInterface *cpu = DebuggerCPUFromRequest(req);
		if (!cpu) {
			failed = true;
			return;
		}
		const Memory::AddressSpace &space = cpu->Space();
		if (!IsValidRangeIn(space, addr, size)) {
			req.Fail("Invalid address or size");
			failed = true;
			return;
		}
		if (size != 0)
			memcpy(raw.data(), space.GetPointerUnchecked(addr), size);
	});
	if (gone) {
		return req.Fail("CPU not started");
	}
	if (failed)
		return;

	JsonWriter &json = req.Respond();
	// Start a value without any actual data yet...
	json.writeRaw("base64", "");
	req.Flush();

	// Now we'll write it directly to the stream.
	req.ws->AddFragment(false, "\"");
	// 65535 is an "even" number of base64 characters.
	static const size_t CHUNK_SIZE = 65535;
	for (size_t i = 0; i < raw.size(); i += CHUNK_SIZE) {
		size_t left = std::min(raw.size() - i, CHUNK_SIZE);
		req.ws->AddFragment(false, Base64Encode(&raw[i], left));
	}
	req.ws->AddFragment(false, "\"");
}

// Read a NUL terminated string from memory (memory.readString)
//
// Parameters:
//  - address: unsigned integer address for the start of the memory range.
//  - type: optional, 'utf-8' (default) or 'base64'.
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name) for 'utf8':
//  - value: string value read.  Since this reads arbitrary emulated memory, which is under no
//    obligation to hold text at all, any byte sequence that isn't valid UTF-8 is replaced with
//    U+FFFD.  Use 'base64' if you need the bytes exactly as they are.
//
// Response (same event name) for 'base64':
//  - base64: base64 encode of binary data, not including NUL.
void WebSocketMemoryReadString(DebuggerRequest &req) {
	uint32_t addr;
	if (!req.ParamU32("address", &addr))
		return;
	bool mediaEngine;
	if (!req.ParamCPU(&mediaEngine))
		return;

	if (!currentDebugMIPS->isAlive() || !Memory::IsActive())
		return req.Fail("CPU not started");

	std::string type = "utf-8";
	if (!req.ParamString("type", &type, DebuggerParamType::OPTIONAL))
		return;
	if (type != "utf-8" && type != "base64")
		return req.Fail("Invalid type, must be either utf-8 or base64");

	if (!PrecheckMainRange(req, mediaEngine, addr, 0))
		return;

	// Route the actual memory read to the CPU thread instead of poking at it directly from this
	// WebSocket handler thread - see Core_RunOnCPUThread() in Core.h. Only the raw copy happens on
	// the CPU thread - the base64 encoding itself happens back on this WebSocket thread afterward.
	std::string raw;
	bool gone = false;
	bool failed = false;
	Core_RunOnCPUThread([&] {
		if (MemoryGone()) {
			gone = true;
			return;
		}
		MIPSDebugInterface *cpu = DebuggerCPUFromRequest(req);
		if (!cpu) {
			failed = true;
			return;
		}
		const Memory::AddressSpace &space = cpu->Space();
		if (!space.IsValidAddress(addr)) {
			req.Fail("Invalid address");
			failed = true;
			return;
		}
		// Let's try to avoid crashing and get a safe length.
		const uint8_t *p = space.GetPointerUnchecked(addr);
		size_t longest = space.ClampValidSizeAt(addr, Memory::g_MemorySize);
		size_t len = strnlen((const char *)p, longest);
		raw.assign((const char *)p, len);
	});
	if (gone) {
		return req.Fail("CPU not started");
	}
	if (failed)
		return;

	JsonWriter &json = req.Respond();
	if (type == "utf-8") {
		// Must not go out raw: WebSocket text frames are required to be valid UTF-8, so a stray
		// byte from some non-text address would make a conforming client (browsers included) drop
		// the connection - taking down the whole debugger session over one bad read.
		json.writeString("value", ReplaceInvalidUTF8(raw));
	} else if (type == "base64") {
		json.writeString("base64", Base64Encode((const uint8_t *)raw.data(), raw.size()));
	}
}

// Write a byte to memory (memory.write_u8)
//
// Parameters:
//  - address: unsigned integer
//  - value: unsigned integer
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - value: new value, unsigned integer
//  - uintValue: the same number, as for the reads
void WebSocketMemoryWriteU8(DebuggerRequest &req) {
	WriteScalar(req, 1);
}

// Write two bytes to memory (memory.write_u16)
//
// Parameters:
//  - address: unsigned integer (can be unaligned! But not recommended. Should maybe disallow).
//  - value: unsigned integer
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - value: new value, unsigned integer
//  - uintValue: the same number, as for the reads
void WebSocketMemoryWriteU16(DebuggerRequest &req) {
	WriteScalar(req, 2);
}

// Write four bytes to memory (memory.write_u32)
//
// Parameters:
//  - address: unsigned integer (can be unaligned! But not recommended. Should maybe disallow).
//  - value: unsigned integer
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - value: new value, unsigned integer
//  - uintValue: the same number, as for the reads
void WebSocketMemoryWriteU32(DebuggerRequest &req) {
	WriteScalar(req, 4);
}

// Write bytes to memory (memory.write)
//
// Parameters:
//  - address: unsigned integer address for the start of the memory range.
//  - base64: data to write, encoded as base64 string
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name) with no extra data.
void WebSocketMemoryWrite(DebuggerRequest &req) {
	uint32_t addr;
	if (!req.ParamU32("address", &addr))
		return;
	std::string encoded;
	if (!req.ParamString("base64", &encoded))
		return;
	bool mediaEngine;
	if (!req.ParamCPU(&mediaEngine))
		return;

	if (!currentDebugMIPS->isAlive() || !Memory::IsActive())
		return req.Fail("CPU not started");

	// Decoding doesn't touch anything CPU-thread-owned either, so do it - and the address/size
	// validation that depends on it - here, before we bother queuing to the CPU thread at all.
	std::vector<uint8_t> value = Base64Decode(&encoded[0], encoded.size());
	uint32_t size = (uint32_t)value.size();

	if (value.size() != (size_t)size)
		return req.Fail("Invalid size");
	if (!PrecheckMainRange(req, mediaEngine, addr, size))
		return;

	// Route the actual memory write to the CPU thread instead of poking at it directly
	// from this WebSocket handler thread - see Core_RunOnCPUThread() in Core.h.
	bool gone = false;
	Core_RunOnCPUThread([&] {
		if (MemoryGone()) {
			gone = true;
			return;
		}
		MIPSDebugInterface *cpu = DebuggerCPUFromRequest(req);
		if (!cpu)
			return;
		const Memory::AddressSpace &space = cpu->Space();
		if (!IsValidRangeIn(space, addr, size)) {
			req.Fail("Invalid address or size");
			return;
		}
		InvalidateAfterWrite(cpu, addr, size);
		if (size != 0) {
			memcpy(space.GetPointerUnchecked(addr), &value[0], size);
		}
		Reporting::NotifyDebugger();
		req.Respond();
	});
	if (gone) {
		return req.Fail("CPU not started");
	}
}

// Search memory for a value or byte pattern (memory.search)
//
// Useful for reverse engineering - e.g. narrowing down where a known value (health,
// ammo, a position) lives, or finding a byte signature.
//
// Parameters:
//  - address: unsigned integer address for the start of the range to search.
//  - size: unsigned integer size in bytes of the range to search.
//  - type: string, one of 'u8', 'u16', 'u32', 'float', or 'bytes'.
//  - value: for 'u8'/'u16'/'u32', an unsigned integer to match exactly.
//    For 'float', a JSON string (e.g. "1.5") - use a string so integers aren't confused
//    with floats, same convention as cpu.setReg.
//  - base64: for 'bytes', the byte pattern to match, base64 encoded.
//  - maskBase64: optional for 'bytes', base64 encoded, same length as 'base64'.  A 0x00
//    byte means "don't care" at that position, any other byte value means "must match
//    exactly" at that position.  Defaults to matching every byte of 'base64' exactly.
//  - align: optional unsigned integer, only check offsets from 'address' that are a
//    multiple of this many bytes.  Defaults to the size of 'type' in bytes (or 1 for
//    'bytes'.)
//  - maxResults: optional unsigned integer, stop after this many matches (default 1000,
//    hard cap 100000.)
//  - cpu: optional, 'main' (default) or 'me' to use the Media Engine's view of memory.
//
// Response (same event name):
//  - matches: array of unsigned integer addresses where a match was found.
//  - truncated: boolean, true if 'maxResults' was hit before the whole range was searched.
void WebSocketMemorySearch(DebuggerRequest &req) {
	uint32_t addr;
	if (!req.ParamU32("address", &addr))
		return;
	uint32_t size;
	if (!req.ParamU32("size", &size))
		return;
	std::string type;
	if (!req.ParamString("type", &type))
		return;
	bool mediaEngine;
	if (!req.ParamCPU(&mediaEngine))
		return;

	if (!currentDebugMIPS->isAlive() || !Memory::IsActive())
		return req.Fail("CPU not started");
	if (!PrecheckMainRange(req, mediaEngine, addr, size))
		return;

	// None of the rest of the parameter parsing/validation below touches anything CPU-thread-owned
	// either, so it all happens here too, before we bother queuing to the CPU thread at all.
	uint32_t align = 1;
	uint32_t needleSize = 0;
	uint32_t needleValue = 0;
	std::vector<uint8_t> needleBytes;
	std::vector<uint8_t> maskBytes;

	if (type == "u8" || type == "u16" || type == "u32") {
		needleSize = type == "u8" ? 1 : type == "u16" ? 2 : 4;
		align = needleSize;
		if (!req.ParamU32("value", &needleValue, false))
			return;
	} else if (type == "float") {
		needleSize = 4;
		align = 4;
		// allowFloatBits: accepts a string like "1.5" and gives us its raw bit pattern.
		if (!req.ParamU32("value", &needleValue, true))
			return;
	} else if (type == "bytes") {
		std::string encoded;
		if (!req.ParamString("base64", &encoded))
			return;
		needleBytes = Base64Decode(&encoded[0], encoded.size());
		if (needleBytes.empty())
			return req.Fail("'base64' must decode to at least one byte");
		needleSize = (uint32_t)needleBytes.size();
		align = 1;

		if (req.HasParam("maskBase64")) {
			std::string maskEncoded;
			if (!req.ParamString("maskBase64", &maskEncoded))
				return;
			maskBytes = Base64Decode(&maskEncoded[0], maskEncoded.size());
			if (maskBytes.size() != needleBytes.size())
				return req.Fail("'maskBase64' must decode to the same length as 'base64'");
		}
	} else {
		return req.Fail("Invalid 'type', must be u8, u16, u32, float, or bytes");
	}

	if (needleSize > size)
		return req.Fail("'size' is smaller than the pattern/value being searched for");

	if (!req.ParamU32("align", &align, false, DebuggerParamType::OPTIONAL))
		return;
	if (align == 0)
		return req.Fail("'align' must not be zero");

	uint32_t maxResults = 1000;
	if (!req.ParamU32("maxResults", &maxResults, false, DebuggerParamType::OPTIONAL))
		return;
	if (maxResults == 0)
		maxResults = 1000;
	else if (maxResults > 100000)
		maxResults = 100000;

	// Route the actual memory scan to the CPU thread instead of poking at it directly from this
	// WebSocket handler thread - see Core_RunOnCPUThread() in Core.h.
	// Note: 'size' has no cap beyond valid memory range, so a very large scan will still block the
	// CPU thread's own frame pump for its duration - at least the parameter validation above no
	// longer costs a round trip through the queue first.
	bool gone = false;
	Core_RunOnCPUThread([&] {
		if (MemoryGone()) {
			gone = true;
			return;
		}

		MIPSDebugInterface *cpu = DebuggerCPUFromRequest(req);
		if (!cpu)
			return;
		const Memory::AddressSpace &space = cpu->Space();
		if (!IsValidRangeIn(space, addr, size)) {
			req.Fail("Invalid address or size");
			return;
		}
		const uint8_t *base = space.GetPointerUnchecked(addr);
		std::vector<uint32_t> matches;
		bool truncated = false;
		for (uint32_t offset = 0; offset + needleSize <= size; offset += align) {
			bool match;
			if (!needleBytes.empty()) {
				match = true;
				for (uint32_t i = 0; i < needleSize; ++i) {
					uint8_t mask = maskBytes.empty() ? 0xFF : maskBytes[i];
					if ((base[offset + i] & mask) != (needleBytes[i] & mask)) {
						match = false;
						break;
					}
				}
			} else {
				uint32_t actual = base[offset];
				if (needleSize >= 2)
					actual |= base[offset + 1] << 8;
				if (needleSize >= 4)
					actual |= (base[offset + 2] << 16) | (base[offset + 3] << 24);
				match = actual == needleValue;
			}

			if (match) {
				if (matches.size() >= maxResults) {
					truncated = true;
					break;
				}
				matches.push_back(addr + offset);
			}
		}

		JsonWriter &json = req.Respond();
		json.pushArray("matches");
		for (uint32_t m : matches)
			json.writeUint(m);
		json.pop();
		json.writeBool("truncated", truncated);
	});
	if (gone) {
		return req.Fail("CPU not started");
	}
}
