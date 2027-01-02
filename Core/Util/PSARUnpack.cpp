// Copyright (c) 2026- PPSSPP Project.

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
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

#include "zlib.h"

#include "Common/Data/Text/I18n.h"
#include "Common/File/DirListing.h"
#include "Common/File/FileUtil.h"
#include "Common/File/Path.h"
#include "Common/Log.h"
#include "Common/StringUtils.h"
#include "Common/System/OSD.h"
#include "Common/Thread/ThreadUtil.h"
#include "Core/Config.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/ELF/PBPReader.h"
#include "Core/ELF/PrxDecrypter.h"
#include "Core/FileSystems/BlockDevices.h"
#include "Core/FileSystems/ISOFileSystem.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/Loaders.h"
#include "Core/System.h"
#include "Core/Util/PSARUnpack.h"

#include "ext/libkirk/kirk_engine.h"

// A PSAR record is [header][entry], where the header is 0x150 bytes of PRX-style encryption
// metadata and the entry is 0x110 bytes describing one file. Pre-decrypted archives (rare, and
// only produced by other tools) have no header at all.
static const u32 PSAR_MAGIC = 0x52415350;  // "PSAR"
static const u32 PSAR_DECRYPTED_MARKER = 0x2C333333;
static const u32 PSAR_ENTRY_SIZE = 0x110;
static const u32 PSAR_HEADER_SIZE = 0x150;
// The KIRK CMD7 key the "demangle" step below uses. Same for every firmware.
static const int PSAR_DEMANGLE_KEYSEED = 0x55;
// Sanity bound on the sizes we take from the archive, so a corrupt one can't ask for a huge
// allocation. No file inside an updater comes close.
static const u32 PSAR_MAX_ENTRY_BYTES = 64 * 1024 * 1024;
// Same idea for the archive itself. The biggest official updater is a few tens of MB.
static const s64 PSAR_MAX_DISC_FILE_BYTES = 256 * 1024 * 1024;

const char *PSARCompressionToString(PSARCompression c) {
	switch (c) {
	case PSARCompression::None: return "none";
	case PSARCompression::Zlib: return "zlib";
	case PSARCompression::KL4E: return "KL4E";
	case PSARCompression::KL3E: return "KL3E";
	case PSARCompression::LZR: return "LZR";
	default: return "unknown";
	}
}

static u32 ReadU32(const u8 *p) {
	u32 value;
	memcpy(&value, p, sizeof(value));
	return value;
}

static u16 ReadU16(const u8 *p) {
	u16 value;
	memcpy(&value, p, sizeof(value));
	return value;
}

static PSARCompression DetectCompression(const u8 *data, size_t size) {
	if (size < 4) {
		return PSARCompression::Unknown;
	}
	// Standard zlib stream: CM=8, CINFO=7, then the check byte.
	if (data[0] == 0x78 && data[1] == 0x9C) {
		return PSARCompression::Zlib;
	}
	if (!memcmp(data, "KL4E", 4)) {
		return PSARCompression::KL4E;
	}
	if (!memcmp(data, "KL3E", 4)) {
		return PSARCompression::KL3E;
	}
	if (!memcmp(data, "2RLZ", 4)) {
		return PSARCompression::LZR;
	}
	return PSARCompression::Unknown;
}

// Turns a name out of the archive into a path relative to the output directory:
// "flash0:/font/ltn0.pgf" becomes "flash0/font/ltn0.pgf". Returns false for anything that could
// escape the output directory - these names come from a file we didn't write.
static bool RelativePathFromEntryName(std::string_view name, std::string *out) {
	std::string path(name);
	if (path.empty()) {
		return false;
	}
	for (size_t i = 0; i < path.size(); i++) {
		if (path[i] == ':' || path[i] == '\\') {
			path[i] = '/';
		}
	}
	// Collapse the "flash0:/" -> "flash0//" the above just produced, and any other doubles.
	std::string cleaned;
	cleaned.reserve(path.size());
	for (size_t i = 0; i < path.size(); i++) {
		if (path[i] == '/' && (cleaned.empty() || cleaned.back() == '/')) {
			continue;
		}
		cleaned.push_back(path[i]);
	}
	if (cleaned.empty()) {
		return false;
	}
	// No traversal, no absolute paths, no drive letters - all of which would land outside outputDir.
	if (cleaned.find("..") != std::string::npos) {
		return false;
	}
	*out = cleaned;
	return true;
}

// An entry name is either a real path or a short token that only the archive's own file lists can
// resolve. 1.x and 2.x archives skip the lists and name entries outright: "flash0:/...", but also
// "flash1:/..." and "ipl:/psp_nandipl.bin", so rather than keep a list of devices, take the "<dev>:/"
// shape as the tell. 3.x's grouped short names ("com:00123") have a colon but no slash after it,
// which is what keeps them out.
static bool EntryNameIsRealPath(std::string_view name) {
	return name.find(":/") != std::string_view::npos;
}

// 6.x file lists write "flash0:/font/x.pgf", 3.x writes "flash0/font/x.pgf" for the same thing.
// Settle on the first, so callers only have to know one form - a prefix filter of "flash0:/font/"
// has to work whatever the firmware.
static std::string CanonicalFlashPath(std::string_view name) {
	if (name.size() > 6 && startsWithNoCase(name, "flash") && name[5] >= '0' && name[5] <= '9' && name[6] == '/') {
		return std::string(name.substr(0, 6)) + ":" + std::string(name.substr(6));
	}
	return std::string(name);
}

// The name tables inside the archive are DES-CBC encrypted, with a PRX blob underneath. Nothing
// here is PSP-specific - it's plain DES with the standard tables - so it lives at file scope
// rather than pretending to be part of the PSAR format.
static const u8 kIP[64] = {
	58,50,42,34,26,18,10,2, 60,52,44,36,28,20,12,4, 62,54,46,38,30,22,14,6, 64,56,48,40,32,24,16,8,
	57,49,41,33,25,17, 9,1, 59,51,43,35,27,19,11,3, 61,53,45,37,29,21,13,5, 63,55,47,39,31,23,15,7 };
static const u8 kFP[64] = {
	40,8,48,16,56,24,64,32, 39,7,47,15,55,23,63,31, 38,6,46,14,54,22,62,30, 37,5,45,13,53,21,61,29,
	36,4,44,12,52,20,60,28, 35,3,43,11,51,19,59,27, 34,2,42,10,50,18,58,26, 33,1,41, 9,49,17,57,25 };
static const u8 kE[48] = {
	32,1,2,3,4,5, 4,5,6,7,8,9, 8,9,10,11,12,13, 12,13,14,15,16,17,
	16,17,18,19,20,21, 20,21,22,23,24,25, 24,25,26,27,28,29, 28,29,30,31,32,1 };
static const u8 kP[32] = {
	16,7,20,21, 29,12,28,17, 1,15,23,26, 5,18,31,10, 2,8,24,14, 32,27,3,9, 19,13,30,6, 22,11,4,25 };
static const u8 kPC1[56] = {
	57,49,41,33,25,17, 9, 1,58,50,42,34,26,18, 10, 2,59,51,43,35,27, 19,11, 3,60,52,44,36,
	63,55,47,39,31,23,15, 7,62,54,46,38,30,22, 14, 6,61,53,45,37,29, 21,13, 5,28,20,12, 4 };
static const u8 kPC2[48] = {
	14,17,11,24, 1, 5, 3,28,15, 6,21,10, 23,19,12, 4,26, 8, 16, 7,27,20,13, 2,
	41,52,31,37,47,55, 30,40,51,45,33,48, 44,49,39,56,34,53, 46,42,50,36,29,32 };
static const u8 kShifts[16] = { 1,1,2,2,2,2,2,2,1,2,2,2,2,2,2,1 };
static const u8 kSBox[8][64] = {
	{ 14,4,13,1,2,15,11,8,3,10,6,12,5,9,0,7,  0,15,7,4,14,2,13,1,10,6,12,11,9,5,3,8,
	   4,1,14,8,13,6,2,11,15,12,9,7,3,10,5,0, 15,12,8,2,4,9,1,7,5,11,3,14,10,0,6,13 },
	{ 15,1,8,14,6,11,3,4,9,7,2,13,12,0,5,10,  3,13,4,7,15,2,8,14,12,0,1,10,6,9,11,5,
	   0,14,7,11,10,4,13,1,5,8,12,6,9,3,2,15, 13,8,10,1,3,15,4,2,11,6,7,12,0,5,14,9 },
	{ 10,0,9,14,6,3,15,5,1,13,12,7,11,4,2,8, 13,7,0,9,3,4,6,10,2,8,5,14,12,11,15,1,
	  13,6,4,9,8,15,3,0,11,1,2,12,5,10,14,7,  1,10,13,0,6,9,8,7,4,15,14,3,11,5,2,12 },
	{  7,13,14,3,0,6,9,10,1,2,8,5,11,12,4,15, 13,8,11,5,6,15,0,3,4,7,2,12,1,10,14,9,
	  10,6,9,0,12,11,7,13,15,1,3,14,5,2,8,4,   3,15,0,6,10,1,13,8,9,4,5,11,12,7,2,14 },
	{  2,12,4,1,7,10,11,6,8,5,3,15,13,0,14,9, 14,11,2,12,4,7,13,1,5,0,15,10,3,9,8,6,
	   4,2,1,11,10,13,7,8,15,9,12,5,6,3,0,14, 11,8,12,7,1,14,2,13,6,15,0,9,10,4,5,3 },
	{ 12,1,10,15,9,2,6,8,0,13,3,4,14,7,5,11,  10,15,4,2,7,12,9,5,6,1,13,14,0,11,3,8,
	   9,14,15,5,2,8,12,3,7,0,4,10,1,13,11,6,  4,3,2,12,9,5,15,10,11,14,1,7,6,0,8,13 },
	{  4,11,2,14,15,0,8,13,3,12,9,7,5,10,6,1, 13,0,11,7,4,9,1,10,14,3,5,12,2,15,8,6,
	   1,4,11,13,12,3,7,14,10,15,6,8,0,5,9,2,  6,11,13,8,1,4,10,7,9,5,0,15,14,2,3,12 },
	{ 13,2,8,4,6,15,11,1,10,9,3,14,5,0,12,7,   1,15,13,8,10,3,7,4,12,5,6,11,0,14,9,2,
	   7,11,4,1,9,12,14,2,0,6,10,13,15,3,5,8,  2,1,14,7,4,10,8,13,15,12,9,0,3,5,6,11 } };

// One bit per byte throughout - the tables are a few tens of KB in total, so this doesn't need
// to be a fast DES, and the permutations are much easier to read this way.
static void BytesToBits(const u8 *bytes, int byteCount, u8 *bits) {
	for (int i = 0; i < byteCount; i++) {
		for (int bit = 0; bit < 8; bit++) {
			bits[i * 8 + bit] = (bytes[i] >> (7 - bit)) & 1;
		}
	}
}

static void BitsToBytes(const u8 *bits, int byteCount, u8 *bytes) {
	for (int i = 0; i < byteCount; i++) {
		u8 value = 0;
		for (int bit = 0; bit < 8; bit++) {
			value = (u8)((value << 1) | bits[i * 8 + bit]);
		}
		bytes[i] = value;
	}
}

// The tables are 1-based, as they're always written.
static void Permute(const u8 *in, u8 *out, const u8 *table, int count) {
	for (int i = 0; i < count; i++) {
		out[i] = in[table[i] - 1];
	}
}

class DESContext {
public:
	explicit DESContext(const u8 key[8]) {
		u8 keyBits[64];
		BytesToBits(key, 8, keyBits);
		u8 cd[56];
		Permute(keyBits, cd, kPC1, 56);
		u8 *c = cd;
		u8 *d = cd + 28;
		for (int round = 0; round < 16; round++) {
			for (int shift = 0; shift < kShifts[round]; shift++) {
				const u8 cFirst = c[0];
				const u8 dFirst = d[0];
				memmove(c, c + 1, 27);
				memmove(d, d + 1, 27);
				c[27] = cFirst;
				d[27] = dFirst;
			}
			Permute(cd, subkeys_[round], kPC2, 48);
		}
	}

	void DecryptBlock(const u8 in[8], u8 out[8]) const {
		u8 bits[64];
		u8 permuted[64];
		BytesToBits(in, 8, bits);
		Permute(bits, permuted, kIP, 64);

		u8 left[32], right[32];
		memcpy(left, permuted, 32);
		memcpy(right, permuted + 32, 32);

		// Subkeys in reverse order is what makes this a decrypt.
		for (int round = 15; round >= 0; round--) {
			u8 expanded[48];
			Permute(right, expanded, kE, 48);
			for (int i = 0; i < 48; i++) {
				expanded[i] ^= subkeys_[round][i];
			}

			u8 substituted[32];
			for (int box = 0; box < 8; box++) {
				const u8 *six = expanded + box * 6;
				const int row = (six[0] << 1) | six[5];
				const int column = (six[1] << 3) | (six[2] << 2) | (six[3] << 1) | six[4];
				const u8 value = kSBox[box][row * 16 + column];
				for (int bit = 0; bit < 4; bit++) {
					substituted[box * 4 + bit] = (value >> (3 - bit)) & 1;
				}
			}

			u8 mixed[32];
			Permute(substituted, mixed, kP, 32);
			u8 next[32];
			for (int i = 0; i < 32; i++) {
				next[i] = left[i] ^ mixed[i];
			}
			memcpy(left, right, 32);
			memcpy(right, next, 32);
		}

		u8 combined[64];
		memcpy(combined, right, 32);
		memcpy(combined + 32, left, 32);
		Permute(combined, permuted, kFP, 64);
		BitsToBytes(permuted, 8, out);
	}

private:
	u8 subkeys_[16][48];
};

// One DES key and IV per firmware series.
struct PSARTableKey {
	u32 keyLow;
	u32 keyHigh;
	u8 iv[8];
};

static const PSARTableKey kTableKeys[] = {
	{ 0xB730E5C7, 0x95620B49, { 0x9E, 0xA4, 0x33, 0x81, 0x86, 0x0C, 0x52, 0x85 } },
	{ 0x45C9DC95, 0x5A7B3D9D, { 0xB2, 0xFE, 0xD9, 0x79, 0x8A, 0x02, 0xB1, 0x87 } },
	{ 0x6F20585A, 0x4CCE495B, { 0x81, 0x08, 0xC1, 0xF2, 0x35, 0x98, 0x69, 0xB0 } },
	{ 0x620BF15A, 0x73F45262, { 0x6D, 0x52, 0x1B, 0xA3, 0xC2, 0x36, 0xF9, 0x2B } },
	{ 0xFD9D4498, 0xA664C8F8, { 0xDB, 0x4E, 0x79, 0x41, 0xF5, 0x97, 0x30, 0xAD } },
	{ 0x3D6426E7, 0xD7BD7481, { 0xA6, 0x83, 0x0C, 0x2F, 0x63, 0x0B, 0x96, 0x29 } },
};

// Which of those a firmware uses, from the version string in the archive's first block.
static int TableKeyIndexForVersion(std::string_view version) {
	if (startsWith(version, "3.8") || startsWith(version, "3.9")) {
		return 1;
	} else if (startsWith(version, "4.")) {
		return 2;
	} else if (startsWith(version, "5.")) {
		return 3;
	} else if (startsWith(version, "6.")) {
		return 4;
	}
	return 0;
}

const char *PSPModelGenerationToString(PSPModelGeneration generation) {
	switch (generation) {
	case PSPModelGeneration::Any: return "any";
	case PSPModelGeneration::PSP_1000: return "01g";
	case PSPModelGeneration::PSP_2000: return "02g";
	case PSPModelGeneration::PSP_3000: return "03g";
	case PSPModelGeneration::PSP_4000: return "04g";
	case PSPModelGeneration::PSP_N1000: return "05g";
	case PSPModelGeneration::PSP_6000: return "06g";
	case PSPModelGeneration::PSP_7000: return "07g";
	case PSPModelGeneration::PSP_9000: return "09g";
	case PSPModelGeneration::PSP_11000: return "11g";
	default: return "unknown";
	}
}

PSPModelGeneration EmulatedModelGeneration() {
	return g_Config.iPSPModel == PSP_MODEL_FAT ? PSPModelGeneration::PSP_1000 : PSPModelGeneration::PSP_2000;
}

bool PSPModelGenerationFromString(std::string_view name, PSPModelGeneration *generation) {
	if (equalsNoCase(name, "any")) {
		*generation = PSPModelGeneration::Any;
		return true;
	}
	// "03g" and a bare "3" both work.
	std::string_view digits = name;
	if (digits.size() > 1 && (digits.back() == 'g' || digits.back() == 'G')) {
		digits.remove_suffix(1);
	}
	if (digits.empty() || digits.size() > 2) {
		return false;
	}
	int value = 0;
	for (char c : digits) {
		if (c < '0' || c > '9') {
			return false;
		}
		value = value * 10 + (c - '0');
	}
	if (value < 0 || value > (int)PSPModelGeneration::MAX) {
		return false;
	}
	*generation = (PSPModelGeneration)value;
	return true;
}

// Entries are named one of two ways, depending on the firmware's age.
//
// 6.x archives use a flat five-digit token: "00001".."00012" are the per-model file lists, and
// everything above that is a file which could be named by any of them.
//
// 3.x archives group by model instead - "com:00123", "01g:00005" - where the group is either
// "com" for files every model gets or "NNg" for one model's, and "<group>:00000" is that group's
// file list. Files there only ever need their own group's list.
//
// Returns the group's generation (0 for "com" and for the flat form) and the numeric index.
static bool SplitEntryName(std::string_view name, int *generation, int *index, bool *grouped) {
	std::string_view digits = name;
	*generation = 0;
	*grouped = false;

	const size_t colon = name.find(':');
	if (colon != std::string_view::npos) {
		const std::string_view group = name.substr(0, colon);
		digits = name.substr(colon + 1);
		*grouped = true;
		if (group != "com") {
			// "01g".."12g".
			if (group.size() != 3 || group[2] != 'g' || group[0] < '0' || group[0] > '9' || group[1] < '0' || group[1] > '9') {
				return false;
			}
			*generation = (group[0] - '0') * 10 + (group[1] - '0');
		}
	}

	if (digits.size() != 5) {
		return false;
	}
	int value = 0;
	for (char c : digits) {
		if (c < '0' || c > '9') {
			return false;
		}
		value = value * 10 + (c - '0');
	}
	*index = value;
	return true;
}

// True if this entry is a file list rather than a file, and if so which model's.
static bool IsNameTableEntry(std::string_view name, int *generation) {
	int index = 0;
	bool grouped = false;
	int group = 0;
	if (!SplitEntryName(name, &group, &index, &grouped)) {
		return false;
	}
	if (grouped) {
		// "<group>:00000" lists that group.
		*generation = group;
		return index == 0;
	}
	*generation = index;
	return index >= 1 && index <= (int)PSPModelGeneration::MAX;
}

// Decrypts a name table in place and returns the length of the text in it, or <= 0 on failure.
static int DecryptNameTable(std::vector<u8> &table, int keyIndex) {
	if (keyIndex < 0 || keyIndex >= (int)ARRAY_SIZE(kTableKeys) || table.size() < 8) {
		return -1;
	}
	const PSARTableKey &tableKey = kTableKeys[keyIndex];

	u8 key[8];
	const u64 combined = ((u64)tableKey.keyHigh << 32) | tableKey.keyLow;
	for (int i = 0; i < 8; i++) {
		key[i] = (u8)(combined >> (56 - i * 8));
	}
	const DESContext des(key);

	u8 previous[8];
	memcpy(previous, tableKey.iv, sizeof(previous));
	for (size_t offset = 0; offset + 8 <= table.size(); offset += 8) {
		u8 *at = table.data() + offset;
		u8 cipher[8], plain[8];
		memcpy(cipher, at, sizeof(cipher));
		des.DecryptBlock(cipher, plain);
		for (int i = 0; i < 8; i++) {
			at[i] = plain[i] ^ previous[i];
		}
		memcpy(previous, cipher, sizeof(previous));
	}

	// What's underneath is an ordinary PRX blob.
	return pspDecryptPRX(table.data(), table.data(), (u32)table.size());
}

// Table text is one "shortname<sep>realpath" per line. 6.x separates with a comma and writes the
// path as "flash0:/font/x.pgf"; 3.x separates with a bar and writes "flash0/font/x.pgf". The path
// difference doesn't matter - RelativePathFromEntryName normalizes both.
static void ParseNameTable(const char *text, size_t length, std::map<std::string, std::string> *names) {
	size_t start = 0;
	while (start < length) {
		size_t end = start;
		while (end < length && text[end] != '\r' && text[end] != '\n') {
			end++;
		}
		const std::string_view line(text + start, end - start);
		const size_t separator = line.find_first_of(",|");
		if (separator != std::string_view::npos && separator > 0) {
			names->emplace(std::string(line.substr(0, separator)), std::string(line.substr(separator + 1)));
		}
		while (end < length && (text[end] == '\r' || text[end] == '\n')) {
			end++;
		}
		start = end;
	}
}

class PSARReader {
public:
	PSARReader(const u8 *psar, size_t size) : psar_(psar), size_(size) {}

	// headerOnly: we were given just the front of the archive, to read its version.
	bool Init(std::string *error, bool headerOnly = false);

	// 1: got an entry. 0: no more entries. -1: failed.
	int NextEntry(std::string *error);

	const std::string &firmwareVersion() const { return firmwareVersion_; }
	// Set up without encryption, so nothing in it is hash-checked.
	bool decrypted() const { return decrypted_; }
	const std::string &entryName() const { return entryName_; }
	bool entryIsDirectory() const { return entryIsDirectory_; }
	// Decrypting an entry's contents is by far the most expensive thing here, and an archive holds
	// well over a thousand of them - so it doesn't happen until one of these two asks for it. An
	// entry a filter rejects never gets decrypted at all.
	PSARCompression entryCompression() { EnsureContents(); return entryCompression_; }
	// Empty for a directory, or for an entry we couldn't decompress.
	const std::vector<u8> &entryData() { EnsureContents(); return entryData_; }
	// How far into the archive the next record starts, and where the records stop - i.e. progress.
	u32 position() const { return pos_; }
	size_t limit() const { return limit_; }

private:
	// Decrypts one record into 'out'. Returns the decrypted size, or <= 0 on failure.
	// quiet: a failure is expected (we're guessing the size), so don't log it.
	int DecodeBlock(u32 offset, u32 cbIn, std::vector<u8> &out, bool quiet = false);
	// Decodes the current entry's contents, if that hasn't happened yet.
	void EnsureContents();

	const u8 *psar_;
	size_t size_;

	bool decrypted_ = false;
	bool oldschool_ = false;
	u32 overhead_ = PSAR_HEADER_SIZE;
	u32 pos_ = 0;
	// Where the records stop. The header says how long the archive really is, and both the ones
	// I've looked at have a few bytes of padding after that which don't decode as a record.
	size_t limit_ = 0;
	std::string firmwareVersion_;

	std::string entryName_;
	bool entryIsDirectory_ = false;
	PSARCompression entryCompression_ = PSARCompression::None;
	std::vector<u8> entryData_;

	// Where the current entry's contents live, for decoding them later. Records are decrypted
	// independently of each other, so it doesn't matter that we've moved past them by then.
	bool contentsDecoded_ = true;
	u32 contentPos_ = 0;
	u32 contentChunkSize_ = 0;
	u32 contentExpandedSize_ = 0;

	std::vector<u8> block_;
	std::vector<u8> block2_;
};

int PSARReader::DecodeBlock(u32 offset, u32 cbIn, std::vector<u8> &out, bool quiet) {
	if (cbIn == 0 || cbIn > PSAR_MAX_ENTRY_BYTES || offset >= size_) {
		return -1;
	}
	const u8 *in = psar_ + offset;
	const size_t avail = size_ - offset;

	if (decrypted_) {
		if (cbIn > avail) {
			return -1;
		}
		out.assign(in, in + cbIn);
		return (int)cbIn;
	}

	if (cbIn > avail) {
		return -1;
	}
	// The decrypter reads a little past the block and does use what it finds there, so hand it the
	// real bytes whenever the archive has them. It hasn't got them for the very last entry, which
	// ends flush with the last record - zero-fill only then, rather than refusing the entry, which
	// is what used to lose every 1.x and 2.x archive's final file.
	const size_t slack = std::min<size_t>(0x10, avail - cbIn);
	out.assign(in, in + cbIn + slack);
	out.resize((size_t)cbIn + 0x10, 0);

	if (!oldschool_) {
		// "Demangle": the 0x130 bytes at +0x20 are AES-128-CBC encrypted on top of everything
		// else, and hide the PRX tag at +0xD0 that says how to decrypt the rest.
		if (cbIn < 0x150) {
			return -1;
		}
		kirk7(out.data() + 0x20, in + 0x20, 0x130, PSAR_DEMANGLE_KEYSEED);
	}

	const int decrypted = pspDecryptPRX(out.data(), out.data(), cbIn);
	if (decrypted <= 0 && !quiet) {
		WARN_LOG(Log::Loader, "PSAR: block at %u (%u bytes) failed to decrypt: %d, tag %08x", offset, cbIn, decrypted, ReadU32(out.data() + 0xD0));
	}
	return decrypted;
}

bool PSARReader::Init(std::string *error, bool headerOnly) {
	if (size_ < 0x40 || ReadU32(psar_) != PSAR_MAGIC) {
		*error = "Not a PSAR archive";
		return false;
	}

	const u8 version = psar_[4];
	oldschool_ = version == 1;
	decrypted_ = ReadU32(psar_ + 0x20) == PSAR_DECRYPTED_MARKER;
	overhead_ = decrypted_ ? 0 : PSAR_HEADER_SIZE;

	// The header records how long the run of records is. Trusting it both stops us decoding
	// trailing padding as an entry and, more importantly, catches a short archive: without this
	// check a truncated one just looks like a smaller complete one, and unpacks to half a
	// firmware that every stat reports as a clean install.
	limit_ = size_;
	const u32 declaredSize = ReadU32(psar_ + 8);
	if (declaredSize > size_ && !headerOnly) {
		*error = StringFromFormat("Truncated archive: it declares %u bytes but only %u are here", declaredSize, (u32)size_);
		return false;
	}
	if (declaredSize >= 0x40 && declaredSize <= size_) {
		limit_ = declaredSize;
	}

	INFO_LOG(Log::Loader, "PSAR version %d, %s, %d bytes (%d of records)", version,
		decrypted_ ? "already decrypted" : "encrypted", (int)size_, (int)limit_);

	int decoded = DecodeBlock(0x10, overhead_ + PSAR_ENTRY_SIZE, block_);
	if (decoded != (int)PSAR_ENTRY_SIZE) {
		*error = StringFromFormat("Couldn't decrypt the PSAR's first block (got %d)", decoded);
		return false;
	}

	// The first block is a text record ending in the firmware version, e.g. "...,6.61". In a version
	// 1 archive it's only numbers (1.00's: the build, 106, and the record count, 214) and this finds
	// no text, so UnpackPSAR() takes the version from the firmware's version.txt instead.
	const char *text = (const char *)block_.data() + 0x10;
	const size_t textLen = strnlen(text, PSAR_ENTRY_SIZE - 0x10);
	const std::string_view firstLine(text, textLen);
	const size_t comma = firstLine.rfind(',');
	firmwareVersion_ = comma == std::string_view::npos ? std::string(firstLine) : std::string(firstLine.substr(comma + 1));

	pos_ = 0x10 + overhead_ + PSAR_ENTRY_SIZE;

	if (decrypted_) {
		decoded = DecodeBlock(pos_, ReadU32(block_.data() + 0x90), block2_);
		if (decoded <= 0) {
			*error = "Couldn't read the PSAR's second block";
			return false;
		}
		pos_ += overhead_ + decoded;
		return true;
	}

	if (!oldschool_) {
		// The second block's size isn't recorded anywhere, so try the ones real updaters use.
		// 100 covers most, 2.7x is bigger, and some store it in the first block. That one is the
		// unpadded size (408 in a 6.61 updater) and the block is padded to 16 bytes.
		const u32 candidates[] = { 100, 144, (ReadU16(block_.data() + 0x90) + 15u) & ~15u };
		decoded = -1;
		for (u32 candidate : candidates) {
			if (candidate == 0) {
				continue;
			}
			decoded = DecodeBlock(pos_, overhead_ + candidate, block2_, true);
			if (decoded > 0) {
				break;
			}
		}
		if (decoded <= 0) {
			*error = "Couldn't read the PSAR's second block";
			return false;
		}
		pos_ += overhead_ + ((decoded + 15) & ~15);
	}

	return true;
}

int PSARReader::NextEntry(std::string *error) {
	entryName_.clear();
	entryData_.clear();
	entryIsDirectory_ = false;
	entryCompression_ = PSARCompression::None;
	contentsDecoded_ = true;  // Nothing to decode until we find out there's a payload.

	// Stop when what's left can't hold another whole record. Both archives I've looked at end with
	// a few bytes of padding that would otherwise be decoded as a truncated entry and reported as
	// a failure right at the finish line.
	if ((size_t)pos_ + overhead_ + PSAR_ENTRY_SIZE > limit_) {
		return 0;
	}

	int decoded = DecodeBlock(pos_, overhead_ + PSAR_ENTRY_SIZE, block_);
	if (decoded != (int)PSAR_ENTRY_SIZE) {
		*error = StringFromFormat("Couldn't decrypt the entry at %u (got %d)", pos_, decoded);
		return -1;
	}

	// A well-formed entry has a zero here. If it doesn't, we've lost our place in the archive.
	if (ReadU32(block_.data() + 0x100) != 0) {
		*error = StringFromFormat("Malformed entry at %u", pos_);
		return -1;
	}

	const char *name = (const char *)block_.data() + 4;
	entryName_.assign(name, strnlen(name, PSAR_ENTRY_SIZE - 4));

	pos_ += overhead_ + PSAR_ENTRY_SIZE;

	const u32 chunkSize = ReadU32(block_.data() + 0x104);
	const u32 expandedSize = ReadU32(block_.data() + 0x108);
	// pos_ is a u32, so a huge chunk would wrap it back to an earlier entry and loop forever.
	// Check against the file, not limit_: the last entry's contents can run past the size the
	// header declares (1.x updaters, and the 3.60, 4.21 and 5.70 PSARs).
	if (chunkSize > size_ - std::min((size_t)pos_, size_)) {
		*error = StringFromFormat("Entry '%s' runs past the end of the archive (%u bytes)", entryName_.c_str(), chunkSize);
		return -1;
	}

	if (expandedSize == 0) {
		entryIsDirectory_ = true;
	} else if (expandedSize > PSAR_MAX_ENTRY_BYTES) {
		*error = StringFromFormat("Entry '%s' claims an unreasonable size (%u)", entryName_.c_str(), expandedSize);
		return -1;
	} else {
		contentPos_ = pos_;
		contentChunkSize_ = chunkSize;
		contentExpandedSize_ = expandedSize;
		contentsDecoded_ = false;
	}

	pos_ += chunkSize;
	return 1;
}

void PSARReader::EnsureContents() {
	if (contentsDecoded_) {
		return;
	}
	contentsDecoded_ = true;

	const int decoded = DecodeBlock(contentPos_, contentChunkSize_, block2_);
	if (decoded <= 0) {
		WARN_LOG(Log::Loader, "PSAR: couldn't decrypt the contents of '%s'", entryName_.c_str());
		entryCompression_ = PSARCompression::Unknown;
		return;
	}

	entryCompression_ = DetectCompression(block2_.data(), decoded);
	if (entryCompression_ == PSARCompression::Zlib) {
		entryData_.resize(contentExpandedSize_);
		uLongf destLen = contentExpandedSize_;
		uLong sourceLen = decoded;
		int zResult = uncompress2(entryData_.data(), &destLen, block2_.data(), &sourceLen);
		// Handle zip streams missing their Adler-32 checksum (the pre-decrypted 3.60 archive's). The
		// input runs out with the output full, which zlib 1.4 reports as Z_DATA_ERROR, 1.3 as Z_BUF_ERROR.
		if ((zResult == Z_BUF_ERROR || zResult == Z_DATA_ERROR) && sourceLen == (uLong)decoded && destLen == contentExpandedSize_ && decrypted_) {
			zResult = Z_OK;
		}
		if (zResult != Z_OK || destLen != contentExpandedSize_) {
			WARN_LOG(Log::Loader, "PSAR: inflate failed for '%s' (%d)", entryName_.c_str(), zResult);
			entryData_.clear();
		}
	}
	// Anything else we leave empty - the caller reports it through the stats.
}

// Writes unpacked files into a directory that started out empty, on threads of its own while the
// caller goes on decoding. Each directory is created once, and files without checking whether
// they exist. Through Android's storage framework those checks and creates are round trips to
// another process, which is nearly all of an install's time, and doing several at once hides most
// of the wait. The threads are its own rather than the thread pool's: the UI's install already
// runs on a pool thread, and pool tasks can be dropped unrun at teardown, which would leave
// Finish() waiting forever.
class NewFileWriter {
public:
	explicit NewFileWriter(PSARUnpackStats *stats) : stats_(stats) {
		for (int i = 0; i < NUM_THREADS; i++) {
			threads_.emplace_back([this, i]() { ThreadFunc(i); });
		}
	}
	~NewFileWriter() {
		Finish();
		{
			std::lock_guard<std::mutex> lock(mutex_);
			quit_ = true;
		}
		cond_.notify_all();
		for (std::thread &thread : threads_) {
			thread.join();
		}
	}

	void Write(const Path &destination, const std::vector<u8> &data) {
		const Path dir = destination.NavigateUp();
		if (createdDirs_.insert(dir.ToString()).second && !File::CreateFullPath(dir)) {
			ERROR_LOG(Log::Loader, "PSAR: couldn't create a directory for '%s'", destination.c_str());
			createdDirs_.erase(dir.ToString());
			stats_->failed++;
			return;
		}

		// Case insensitive, since the storage usually is.
		std::string key = destination.ToString();
		std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return (char)tolower(c); });
		if (!files_.insert(key).second) {
			// The same name twice. The later one wins, as it always has, so let the first land
			// and then overwrite it the careful way - a blind create would make a renamed copy.
			Finish();
			if (File::WriteDataToFile(false, data.data(), data.size(), destination)) {
				stats_->written++;
			} else {
				ERROR_LOG(Log::Loader, "PSAR: couldn't write '%s'", destination.c_str());
				stats_->failed++;
			}
			return;
		}

		std::unique_lock<std::mutex> lock(mutex_);
		// Bounded, so memory doesn't fill up with decoded files waiting for a slow disk.
		cond_.wait(lock, [&] { return queue_.size() + busy_ < MAX_IN_FLIGHT; });
		queue_.push_back({ destination, data });
		cond_.notify_all();
	}

	// Waits for every write so far, and adds their results to the stats.
	void Finish() {
		std::unique_lock<std::mutex> lock(mutex_);
		cond_.wait(lock, [&] { return queue_.empty() && busy_ == 0; });
		stats_->written += written_;
		stats_->failed += failed_;
		written_ = 0;
		failed_ = 0;
	}

private:
	struct Job {
		Path destination;
		std::vector<u8> data;
	};

	void ThreadFunc(int index) {
		SetCurrentThreadName(StringFromFormat("PSARWrite %d", index).c_str());
		// Content URIs are JNI calls.
		AndroidJNIThreadContext jniContext;

		std::unique_lock<std::mutex> lock(mutex_);
		while (true) {
			cond_.wait(lock, [&] { return quit_ || !queue_.empty(); });
			if (queue_.empty()) {
				return;
			}
			Job job = std::move(queue_.front());
			queue_.pop_front();
			busy_++;
			lock.unlock();

			const bool ok = File::WriteDataToNewFile(job.data.data(), job.data.size(), job.destination);
			if (!ok) {
				ERROR_LOG(Log::Loader, "PSAR: couldn't write '%s'", job.destination.c_str());
			}

			lock.lock();
			busy_--;
			if (ok)
				written_++;
			else
				failed_++;
			cond_.notify_all();
		}
	}

	static constexpr int NUM_THREADS = 8;
	static constexpr size_t MAX_IN_FLIGHT = 8;

	PSARUnpackStats *stats_;
	std::set<std::string> createdDirs_;
	std::set<std::string> files_;
	std::vector<std::thread> threads_;
	// The rest are guarded by mutex_. One condition variable covers all the waits; they're short.
	std::mutex mutex_;
	std::condition_variable cond_;
	std::deque<Job> queue_;
	size_t busy_ = 0;
	int written_ = 0;
	int failed_ = 0;
	bool quit_ = false;
};

static void ParseVersionTxt(std::string_view contents, InstalledFirmwareInfo *info);

bool UnpackPSAR(const u8 *psar, size_t psarSize, const Path &outputDir, const PSARUnpackOptions &options, PSARUnpackStats *stats, std::string *error) {
	PSARUnpackStats localStats;
	if (!stats) {
		stats = &localStats;
	}
	std::string localError;
	if (!error) {
		error = &localError;
	}

	PSARReader reader(psar, psarSize);
	if (!reader.Init(error)) {
		return false;
	}
	if (options.requireEncrypted && reader.decrypted()) {
		*error = "The updater's archive isn't encrypted, so it can't be checked";
		return false;
	}
	stats->firmwareVersion = reader.firmwareVersion();
	const int tableKeyIndex = TableKeyIndexForVersion(stats->firmwareVersion);
	INFO_LOG(Log::Loader, "Unpacking firmware %s (name table key %d)", stats->firmwareVersion.c_str(), tableKeyIndex);

	// One file list per model, filled in as we go - they come before the files they name.
	std::map<int, std::map<std::string, std::string>> namesByModel;

	std::unique_ptr<NewFileWriter> newFileWriter;
	if (options.outputDirIsEmpty && !options.listOnly) {
		newFileWriter.reset(new NewFileWriter(stats));
	}
	INFO_LOG(Log::Loader, "Resolving names against model %s", PSPModelGenerationToString(options.model));

	while (true) {
		const int result = reader.NextEntry(error);
		if (result < 0) {
			// Losing our place means the rest of the archive is unreadable, so stop rather than
			// spraying garbage - but keep whatever we already extracted.
			ERROR_LOG(Log::Loader, "PSAR: %s", error->c_str());
			stats->failed++;
			return false;
		}
		if (result == 0) {
			break;
		}

		stats->entries++;

		if (options.progress && reader.limit() > 0) {
			options.progress(std::min(1.0f, (float)reader.position() / (float)reader.limit()));
		}

		if (options.verbose) {
			INFO_LOG(Log::Loader, "PSAR entry '%s' (%s, %d bytes)", reader.entryName().c_str(),
				PSARCompressionToString(reader.entryCompression()), (int)reader.entryData().size());
		}

		if (reader.entryIsDirectory()) {
			stats->directories++;
			continue;
		}

		// The name tables have to be read before anything they name shows up, which the archive's
		// own ordering takes care of.
		int tableGeneration = 0;
		if (IsNameTableEntry(reader.entryName(), &tableGeneration)) {
			std::vector<u8> table = reader.entryData();
			const int textLength = DecryptNameTable(table, tableKeyIndex);
			if (textLength > 0 && (size_t)textLength <= table.size()) {
				stats->nameTables++;
				std::map<std::string, std::string> &names = namesByModel[tableGeneration];
				ParseNameTable((const char *)table.data(), textLength, &names);
				INFO_LOG(Log::Loader, "PSAR: file list '%s' names %d files", reader.entryName().c_str(), (int)names.size());
				continue;
			}
			// Which numbers are file lists varies between firmwares - 6.61 uses 1-11, 6.00 stops
			// earlier and has real files in that range. A list always decrypts (the PRX layer
			// underneath validates a hash), so failing here means this is just a file.
			DEBUG_LOG(Log::Loader, "PSAR: '%s' isn't a file list, treating it as a file", reader.entryName().c_str());
		}

		int entryGeneration = 0;
		int entryIndex = 0;
		bool entryGrouped = false;
		SplitEntryName(reader.entryName(), &entryGeneration, &entryIndex, &entryGrouped);

		std::string realName;
		bool wrongModel = false;
		if (EntryNameIsRealPath(reader.entryName())) {
			realName = reader.entryName();
		} else if (entryGrouped) {
			// The name says which list to look in, and the lists key on just the number - entry
			// "com:00004" is "00004" in the com list. "com" entries are common to every model, so
			// they're wanted whichever one was asked for.
			if (options.model != PSPModelGeneration::Any && entryGeneration != 0 && entryGeneration != (int)options.model) {
				wrongModel = true;
			} else {
				const auto model = namesByModel.find(entryGeneration);
				if (model != namesByModel.end()) {
					const std::string key = reader.entryName().substr(reader.entryName().find(':') + 1);
					const auto found = model->second.find(key);
					if (found != model->second.end()) {
						realName = found->second;
					}
				}
			}
		} else if (options.model != PSPModelGeneration::Any) {
			// Only this model's list counts. A file it doesn't name belongs to some other model.
			const auto model = namesByModel.find((int)options.model);
			if (model != namesByModel.end()) {
				const auto found = model->second.find(reader.entryName());
				if (found != model->second.end()) {
					realName = found->second;
				} else {
					wrongModel = true;
				}
			}
		} else {
			// A short name that several lists claim is the same file, so take the first name for it.
			for (const auto &[generation, names] : namesByModel) {
				const auto found = names.find(reader.entryName());
				if (found != names.end()) {
					realName = found->second;
					break;
				}
			}
		}

		if (wrongModel) {
			stats->otherModel++;
			continue;
		}

		realName = CanonicalFlashPath(realName);

		// A version 1 archive (1.00) has no version record, so take it from the firmware's own
		// version.txt, whether or not a filter wants that file.
		if (stats->firmwareVersion.empty() && equalsNoCase(realName, "flash0:/vsh/etc/version.txt")) {
			const std::vector<u8> &data = reader.entryData();
			InstalledFirmwareInfo info;
			ParseVersionTxt(std::string_view((const char *)data.data(), data.size()), &info);
			stats->firmwareVersion = info.version;
		}

		if (realName.empty()) {
			// No list claimed this one. Still worth writing out under its short name, but a
			// filter has nothing to match it against.
			stats->unnamed++;
			realName = reader.entryName();
			if (!options.prefixFilter.empty()) {
				stats->skippedByFilter++;
				continue;
			}
		} else if (!options.prefixFilter.empty() && !startsWithNoCase(realName, options.prefixFilter)) {
			stats->skippedByFilter++;
			continue;
		}

		// Past the filter, so this one's contents are worth decrypting. The compression counts
		// only cover the entries we got this far with, not everything in the archive.
		stats->compressionCounts[(int)reader.entryCompression()]++;

		if (reader.entryData().empty()) {
			ERROR_LOG(Log::Loader, "PSAR: no usable contents for '%s' (%s)", reader.entryName().c_str(),
				PSARCompressionToString(reader.entryCompression()));
			stats->failed++;
			continue;
		}

		if (options.listOnly) {
			stats->written++;
			continue;
		}

		std::string relative;
		if (!RelativePathFromEntryName(realName, &relative)) {
			ERROR_LOG(Log::Loader, "PSAR: refusing to write '%s'", realName.c_str());
			stats->failed++;
			continue;
		}

		const Path destination = outputDir / relative;
		if (newFileWriter) {
			newFileWriter->Write(destination, reader.entryData());
			continue;
		}
		if (!File::CreateFullPath(destination.NavigateUp())) {
			ERROR_LOG(Log::Loader, "PSAR: couldn't create a directory for '%s'", relative.c_str());
			stats->failed++;
			continue;
		}
		if (!File::WriteDataToFile(false, reader.entryData().data(), reader.entryData().size(), destination)) {
			ERROR_LOG(Log::Loader, "PSAR: couldn't write '%s'", destination.c_str());
			stats->failed++;
			continue;
		}
		stats->written++;
	}

	if (newFileWriter) {
		newFileWriter->Finish();
	}
	return true;
}

// Where a disc keeps its updater, relative to the root. Both files are unwrapped: DATA.BIN is the
// bare archive, with no PBP around it, and EBOOT.BIN next to it is the updater executable we have
// no use for. Reachable either by opening the image ourselves or, while a game is running, as
// disc0: - hence the prefixes rather than whole paths.
static const char *UPDATE_DIR_SUFFIX = "PSP_GAME/SYSDIR/UPDATE";
static const char *UPDATE_PSAR_SUFFIX = "PSP_GAME/SYSDIR/UPDATE/DATA.BIN";
static const char *UPDATE_SFO_SUFFIX = "PSP_GAME/SYSDIR/UPDATE/PARAM.SFO";

// A disc updater's PARAM.SFO titles itself "PSP(tm) Update ver 3.95"; we want the number.
std::string VersionFromUpdaterTitle(std::string_view title) {
	const size_t space = title.rfind(' ');
	if (space != std::string_view::npos) {
		return std::string(title.substr(space + 1));
	}
	return std::string(title);
}

static std::string TitleFromSFO(const std::vector<u8> &sfo) {
	ParamSFOData paramSFO;
	if (sfo.empty() || !paramSFO.ReadSFO(sfo)) {
		return std::string();
	}
	return paramSFO.GetValueString("TITLE");
}

static std::string VersionFromSFO(const std::vector<u8> &sfo) {
	const std::string title = TitleFromSFO(sfo);
	if (title.empty()) {
		return std::string();
	}
	return VersionFromUpdaterTitle(title);
}

// Opens filename as a disc image, if it is one. Returns null otherwise, which is the normal
// outcome for a PBP or a loose DATA.BIN.
static ISOFileSystem *OpenDisc(const Path &filename, FileLoader *loader, IHandleAllocator *hAlloc) {
	std::string blockError;
	std::shared_ptr<BlockDevice> device(ConstructBlockDevice(loader, &blockError));
	if (!device) {
		return nullptr;
	}
	ISOFileSystem *iso = new ISOFileSystem(hAlloc, device);
	if (!iso->GetFileInfo("/" + std::string(UPDATE_DIR_SUFFIX)).exists) {
		delete iso;
		return nullptr;
	}
	return iso;
}

static bool ReadWholeFile(IFileSystem *fs, const char *path, std::vector<u8> *out) {
	const PSPFileInfo info = fs->GetFileInfo(path);
	if (!info.exists || info.size == 0 || info.size > PSAR_MAX_DISC_FILE_BYTES) {
		return false;
	}
	const int handle = fs->OpenFile(path, FILEACCESS_READ);
	if (handle < 0) {
		return false;
	}
	out->resize((size_t)info.size);
	const size_t read = fs->ReadFile(handle, out->data(), info.size);
	fs->CloseFile(handle);
	if (read != (size_t)info.size) {
		out->clear();
		return false;
	}
	return true;
}

// Just the first few bytes, for a magic check. ReadWholeFile isn't an option when the file we're
// sniffing can be a hundred megabytes.
static bool ReadFileMagic(IFileSystem *fs, const std::string &path, u8 *out, size_t size) {
	const int handle = fs->OpenFile(path, FILEACCESS_READ);
	if (handle < 0) {
		return false;
	}
	const size_t read = fs->ReadFile(handle, out, size);
	fs->CloseFile(handle);
	return read == size;
}

// Pulls the archive out of whatever this is - see the header for the shapes we accept.
static bool ReadUpdaterPSAR(const Path &filename, std::vector<u8> *psar, std::string *sfoVersion, std::string *error) {
	FileLoader *loader = ConstructFileLoader(filename);
	if (!loader || !loader->Exists()) {
		*error = "Couldn't open " + filename.ToString();
		delete loader;
		return false;
	}

	SequentialHandleAllocator hAlloc;
	if (ISOFileSystem *disc = OpenDisc(filename, loader, &hAlloc)) {
		// A game disc with an updater on it.
		std::vector<u8> sfo;
		if (sfoVersion && ReadWholeFile(disc, ("/" + std::string(UPDATE_SFO_SUFFIX)).c_str(), &sfo)) {
			*sfoVersion = VersionFromSFO(sfo);
		}
		const bool ok = ReadWholeFile(disc, ("/" + std::string(UPDATE_PSAR_SUFFIX)).c_str(), psar);
		delete disc;
		delete loader;
		if (!ok) {
			*error = "No updater on the disc " + filename.ToString();
			return false;
		}
		INFO_LOG(Log::Loader, "Found a %d byte updater on the disc %s", (int)psar->size(), filename.c_str());
		return true;
	}

	u8 magic[4]{};
	loader->ReadAt(0, sizeof(magic), magic);

	if (!memcmp(magic, "\0PBP", 4)) {
		// A downloaded updater.
		PBPReader pbp(loader);
		std::vector<u8> sfo;
		if (sfoVersion && pbp.IsValid() && pbp.GetSubFile(PBP_PARAM_SFO, &sfo)) {
			*sfoVersion = VersionFromSFO(sfo);
		}
		const bool ok = pbp.IsValid() && pbp.GetSubFile(PBP_UNKNOWN_PSAR, psar);
		delete loader;
		if (!ok || psar->size() < 0x40) {
			*error = "No DATA.PSAR in " + filename.ToString();
			return false;
		}
		INFO_LOG(Log::Loader, "Found a %d byte DATA.PSAR in %s", (int)psar->size(), filename.c_str());
		return true;
	}

	if (ReadU32(magic) == PSAR_MAGIC) {
		// A disc updater's DATA.BIN, or an archive someone already pulled out.
		const s64 size = loader->FileSize();
		if (size < 0x40 || size > PSAR_MAX_DISC_FILE_BYTES) {
			*error = "Bad PSAR size in " + filename.ToString();
			delete loader;
			return false;
		}
		psar->resize((size_t)size);
		const size_t read = loader->ReadAt(0, psar->size(), psar->data());
		delete loader;
		if (read != psar->size()) {
			*error = "Couldn't read " + filename.ToString();
			return false;
		}
		INFO_LOG(Log::Loader, "Found a %d byte bare PSAR: %s", (int)psar->size(), filename.c_str());
		return true;
	}

	delete loader;
	*error = filename.ToString() + " isn't an updater, a PSAR or a disc with one on it";
	return false;
}

// Adds up everything under a directory. Returns false if the directory isn't there at all, which
// is how the caller tells "no firmware" from "an empty one".
static bool ScanDirRecursive(const Path &dir, int *fileCount, u64 *totalSize) {
	std::vector<File::FileInfo> files;
	if (!File::GetFilesInDir(dir, &files)) {
		return false;
	}
	for (const File::FileInfo &file : files) {
		if (file.isDirectory) {
			ScanDirRecursive(file.fullName, fileCount, totalSize);
		} else {
			(*fileCount)++;
			*totalSize += file.size;
		}
	}
	return true;
}

// Whether a directory holds anything at all, without walking into it. flash0's contents are always
// in subdirectories (font/, kd/, vsh/, ...), so one listing settles "is anything installed".
static bool DirHasEntries(const Path &dir) {
	std::vector<File::FileInfo> files;
	return File::GetFilesInDir(dir, &files) && !files.empty();
}

static int CountFilesInDir(const Path &dir) {
	std::vector<File::FileInfo> files;
	if (!File::GetFilesInDir(dir, &files)) {
		return 0;
	}
	int count = 0;
	for (const File::FileInfo &file : files) {
		if (!file.isDirectory) {
			count++;
		}
	}
	return count;
}

// flash0:/vsh/etc/version.txt, as the firmware itself writes it:
//   release:6.60:
//   build:5455,0,3,1,0:builder@vsh-build6
//   system:57716@release_660,0x06060010:
//   vsh:p6616@release_660,v58533@release_660,20110727:
//   target:1:WorldWide
// The date at the end of the vsh line is the only date in there, and the target line's last
// field is the region the firmware was built for.
static void ParseVersionTxt(std::string_view contents, InstalledFirmwareInfo *info) {
	std::vector<std::string_view> lines;
	SplitString(contents, '\n', lines);
	for (std::string_view line : lines) {
		line = StripSpaces(line);
		if (startsWith(line, "release:")) {
			std::string_view rest = line.substr(strlen("release:"));
			const size_t colon = rest.find(':');
			info->version = std::string(colon == std::string_view::npos ? rest : rest.substr(0, colon));
		} else if (startsWith(line, "vsh:")) {
			// The build date is the last comma-separated field, e.g. "...,20110727:".
			std::string_view rest = line.substr(strlen("vsh:"));
			if (!rest.empty() && rest.back() == ':') {
				rest = rest.substr(0, rest.size() - 1);
			}
			const size_t comma = rest.rfind(',');
			if (comma != std::string_view::npos) {
				const std::string_view date = rest.substr(comma + 1);
				if (date.size() == 8 && std::all_of(date.begin(), date.end(), [](char c) { return c >= '0' && c <= '9'; })) {
					info->buildDate = StringFromFormat("%.*s-%.*s-%.*s",
						4, date.data(), 2, date.data() + 4, 2, date.data() + 6);
				}
			}
		} else if (startsWith(line, "target:")) {
			const size_t colon = line.rfind(':');
			if (colon != std::string_view::npos && colon + 1 < line.size()) {
				info->target = std::string(line.substr(colon + 1));
			}
		}
	}
}

void ReadInstalledFirmwareInfo(const Path &nandRoot, InstalledFirmwareInfo *info, bool countFiles) {
	*info = InstalledFirmwareInfo{};

	const Path flash0 = nandRoot / "flash0";
	if (countFiles) {
		for (const char *dir : { "flash0", "flash1", "ipl" }) {
			ScanDirRecursive(nandRoot / dir, &info->fileCount, &info->totalSize);
		}
		info->anythingInstalled = info->fileCount > 0;
	} else {
		// Cheap equivalent: an install always has files under flash0, so one listing settles it.
		info->anythingInstalled = DirHasEntries(flash0);
	}
	if (!info->anythingInstalled) {
		return;
	}

	info->fontCount = CountFilesInDir(flash0 / "font");
	info->kernelModuleCount = CountFilesInDir(flash0 / "kd");
	info->hasVsh = File::Exists(flash0 / "vsh/module/vshmain.prx");

	std::string versionTxt;
	if (File::ReadTextFileToString(flash0 / "vsh/etc/version.txt", &versionTxt)) {
		ParseVersionTxt(versionTxt, info);
	}

	// 3.x names them nandipl_psp1000.bin and nandipl_psp2000.ipl (psp02h in 4.x), 5.x on nandipl_01g.bin
	// and so on. Older firmwares have one psp_ipl.bin or psp_nandipl.bin for every model.
	std::vector<File::FileInfo> ipls;
	File::GetFilesInDir(nandRoot / "ipl", &ipls);
	bool anyModelTagged = false;
	for (const File::FileInfo &ipl : ipls) {
		const std::string name = ipl.name;
		const bool for1000 = name.find("psp1000") != std::string::npos || name.find("_01g") != std::string::npos;
		const bool for2000 = name.find("psp2000") != std::string::npos || name.find("psp02h") != std::string::npos || name.find("_02g") != std::string::npos;
		info->forPSP1000 |= for1000;
		info->forPSP2000 |= for2000;
		anyModelTagged |= for1000 || for2000 || name.find("g.") != std::string::npos;
	}
	if (!anyModelTagged) {
		info->forPSP1000 = true;
		info->forPSP2000 = true;
	}
}

bool InstalledFirmwareFitsModel(const InstalledFirmwareInfo &info, int pspModel) {
	if (!info.hasVsh) {
		return true;
	}
	return pspModel == PSP_MODEL_FAT ? info.forPSP1000 : info.forPSP2000;
}

bool EraseInstalledFirmware(const Path &nandRoot, std::string *error) {
	bool success = true;
	for (const char *dir : { "flash0", "flash1", "ipl" }) {
		const Path path = nandRoot / dir;
		if (File::Exists(path) && !File::DeleteDirRecursively(path)) {
			ERROR_LOG(Log::Loader, "Failed to erase %s", path.c_str());
			if (error) {
				*error = "Couldn't erase " + path.ToString();
			}
			success = false;
		}
	}

	// Also reset the category version.
	g_Config.iSceRegCategoryVersion = 1;
	return success;
}

int SceRegCategoryVersionForFirmware(std::string_view version) {
	// The default of /REGISTRY/category_version in each firmware's registry schema, a table of
	// { name, type, size, default } entries in vsh/module/vshmain.prx (common_util.prx before 2.00).
	// When the stored version is below this, the shell writes the default of every key added since
	// that version (from 1, that includes umd_autoboot). One above it means a corrupt registry.
	static const struct {
		int firmware;  // The first firmware with this version, as FirmwareVersionToInt() gives it.
		int categoryVersion;
	} versions[] = {
		{ 100, 0x00 }, { 150, 0x01 }, { 200, 0x06 }, { 250, 0x13 }, { 260, 0x14 }, { 270, 0x1b },
		{ 280, 0x20 }, { 300, 0x26 }, { 310, 0x2c }, { 330, 0x31 }, { 350, 0x35 }, { 360, 0x36 },
		{ 370, 0x3b }, { 380, 0x3e }, { 395, 0x40 }, { 405, 0x43 }, { 420, 0x46 }, { 500, 0x4c },
		{ 550, 0x58 }, { 570, 0x61 }, { 600, 0x63 }, { 620, 0x64 }, { 630, 0x66 },
	};
	const int fw = FirmwareVersionToInt(version);
	if (fw < versions[0].firmware) {
		return 1;
	}
	int categoryVersion = versions[0].categoryVersion;
	for (const auto &v : versions) {
		if (fw >= v.firmware) {
			categoryVersion = v.categoryVersion;
		}
	}
	return categoryVersion;
}

int SceRegCategoryVersionAfterInstall(int storedVersion, int schemaVersion) {
	// A shell upgrades the registry itself at its first boot: it writes the default of every key added
	// since the stored version and stores its own (seen booting 3.71 and 6.61 on older versions). So an
	// upgrade leaves the stored version alone. A PSP can't be downgraded, and an older shell takes a newer
	// version for a corrupt registry, so a downgrade goes back to 1. Its first boot then rewrites every
	// key added since 1.50, which includes the theme, colour, wallpaper and UMD autoboot settings; the
	// language, nickname, button assignment, date and time keys are older and stay. Keeping a newer
	// shell's values across a downgrade and back broke the theme settings and then 6.61's boot (#22909).
	if (storedVersion > schemaVersion) {
		return 1;
	}
	return storedVersion;
}

int FirmwareVersionToInt(std::string_view version) {
	const size_t dot = version.find('.');
	if (dot == std::string_view::npos || dot == 0 || dot + 1 >= version.size()) {
		return 0;
	}
	int numeric = 0;
	for (size_t i = 0; i < version.size(); i++) {
		if (i == dot) {
			continue;
		}
		if (version[i] < '0' || version[i] > '9') {
			return 0;
		}
		numeric = numeric * 10 + (version[i] - '0');
	}
	if (version.size() - dot == 2) {  // One digit after the dot.
		numeric *= 10;
	} else if (version.size() - dot != 3) {
		return 0;
	}
	return numeric;
}

bool FirmwareVersionSupportsVSH(std::string_view version) {
	// Every firmware boots to an interactive XMB, checked one release at a time against all 39
	// versions that ship on a disc - 1.50 through 6.60 - plus the download-only 6.61, and 1.00
	// reaches the XMB menu too. So the only question left is whether this is a firmware at all:
	// a fonts-only NAND has no version and nothing to boot.
	return FirmwareVersionToInt(version) > 0;
}

// Measured by booting Bourne Supremacy with auto-start on: 2.71 through 6.61 reach its disc menu.
// 1.50, 2.00 and 2.60 crash in video_plugin or paf as soon as the disc is in the drive, and 2.50
// says the system software (version ".") is too old for it.
const char *const UMD_VIDEO_MIN_FIRMWARE = "2.71";

bool FirmwareVersionPlaysUmdVideo(std::string_view version) {
	return FirmwareVersionSupportsVSH(version) && FirmwareVersionToInt(version) >= FirmwareVersionToInt(UMD_VIDEO_MIN_FIRMWARE);
}

Path InstalledFirmwareFile(std::string_view flash0Path) {
	if (g_Config.nandRootDirectory.empty()) {
		return Path();
	}
	return g_Config.nandRootDirectory / "flash0" / flash0Path;
}

bool InstalledFirmwareHasFile(std::string_view flash0Path) {
	const Path path = InstalledFirmwareFile(flash0Path);
	return !path.empty() && File::Exists(path);
}

std::string PS1FirmwareVersionError() {
	auto er = GetI18NCategory(I18NCat::ERRORS);
	return std::string(er->T("PS1FirmwareVersion", "So far, PS1 games only run with firmware 6.00 to 6.61 (converted ones also with 3.95 to 5.55), and a different version is installed. Install one of those from an official PSP update file in Settings > System > PSP firmware (XMB)."));
}

std::string PS1FirmwareProblem() {
	InstalledFirmwareInfo info;
	ReadInstalledFirmwareInfo(g_Config.nandRootDirectory, &info, false);
	const int version = FirmwareVersionToInt(info.version);
	const bool hasPopsman = InstalledFirmwareHasFile("kd/popsman.prx");
	if (version == 0 && !hasPopsman) {
		// Nothing, or only a partial install like the fonts.
		auto er = GetI18NCategory(I18NCat::ERRORS);
		return std::string(er->T("PS1NoFirmware", "PS1 games need the PS1 emulator in the PSP's firmware, and no firmware is installed. Install firmware 6.00 to 6.61 from an official PSP update file in Settings > System > PSP firmware (XMB). Starting a PSP game whose disc has an updater on it also installs its firmware."));
	}
	// Firmware before 3.00 has no POPS manager. 3.93's has the same code as 3.95's in the places PopsBoot
	// checks, but hangs. Without a version.txt, those checks decide.
	if (!hasPopsman || (version != 0 && (version < 395 || version > 661))) {
		return PS1FirmwareVersionError();
	}
	return std::string();
}

Path GetUmdVideoVSHPath() {
	InstalledFirmwareInfo info;
	ReadInstalledFirmwareInfo(g_Config.nandRootDirectory, &info, false);
	if (!info.hasVsh || !FirmwareVersionPlaysUmdVideo(info.version)) {
		return Path();
	}
	return InstalledFirmwareFile("vsh/module/vshmain.prx");
}

Path GetVSHBootPath() {
	InstalledFirmwareInfo info;
	ReadInstalledFirmwareInfo(g_Config.nandRootDirectory, &info, false);
	if (!info.hasVsh || !FirmwareVersionSupportsVSH(info.version)) {
		return Path();
	}
	return InstalledFirmwareFile("vsh/module/vshmain.prx");
}

Path GetUMDColdBootPath() {
	if (g_Config.nandRootDirectory.empty())
		return Path();

	InstalledFirmwareInfo info;
	ReadInstalledFirmwareInfo(g_Config.nandRootDirectory, &info, false);
	if (!info.hasVsh || !FirmwareVersionSupportsVSH(info.version) ||
		!InstalledFirmwareFitsModel(info, g_Config.iPSPModel))
		return Path();

	// The basic XMB check alone also accepts a partial firmware installation.
	// Check the essential files used by the opening animation and UMD launch.
	for (const char *file : {
		"vsh/module/vshmain.prx", "vsh/module/paf.prx",
		"vsh/module/common_gui.prx", "vsh/module/common_util.prx",
		"vsh/module/opening_plugin.prx", "vsh/module/game_plugin.prx",
		"vsh/module/impose_plugin.prx",
		"vsh/resource/opening_plugin.rco", "vsh/resource/gameboot.pmf",
		"vsh/resource/system_plugin.rco", "vsh/resource/system_plugin_bg.rco",
		"vsh/resource/system_plugin_fg.rco", "vsh/resource/topmenu_plugin.rco",
		"vsh/resource/topmenu_icon.rco", "vsh/resource/impose_plugin.rco",
		"font/ltn0.pgf",
	}) {
		File::FileInfo fileInfo;
		if (!File::GetFileInfo(InstalledFirmwareFile(file), &fileInfo) ||
			!fileInfo.exists || fileInfo.isDirectory || fileInfo.size == 0)
			return Path();
	}
	return InstalledFirmwareFile("vsh/module/vshmain.prx");
}

const char *const VSH_DISC_ID = "VSHM00000";

std::string GetVSHTitle(const Path &path, std::string *version) {
	if (!equalsNoCase(path.GetFilename(), "vshmain.prx")) {
		return std::string();
	}
	// The firmware it's from: flash0:/vsh/module/vshmain.prx has flash0:/vsh/etc/version.txt.
	InstalledFirmwareInfo info;
	std::string versionTxt;
	if (File::ReadTextFileToString(path.NavigateUp().NavigateUp() / "etc/version.txt", &versionTxt)) {
		ParseVersionTxt(versionTxt, &info);
	}
	if (version) {
		*version = info.version;
	}
	return info.version.empty() ? std::string("XMB") : "XMB " + info.version;
}

std::string BundledUpdateInfo::Describe() const {
	if (!present) {
		return std::string();
	}
	std::string desc = version.empty() ? "?" : version;
	if (mtime != 0) {
		const time_t t = (time_t)mtime;
		tm local{};
		localtime_r(&t, &local);
		desc += StringFromFormat(" (%04d-%02d-%02d)", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
	}
	return desc;
}

bool ReadBundledUpdateInfo(IFileSystem *fs, std::string_view pathPrefix, BundledUpdateInfo *info) {
	*info = BundledUpdateInfo{};

	const std::string psarPath = std::string(pathPrefix) + UPDATE_PSAR_SUFFIX;
	const PSPFileInfo psarFileInfo = fs->GetFileInfo(psarPath);
	if (!psarFileInfo.exists || psarFileInfo.size == 0) {
		return false;
	}

	// Check that the file is actually an updater.
	u8 magic[4]{};
	if (!ReadFileMagic(fs, psarPath, magic, sizeof(magic)) || ReadU32(magic) != PSAR_MAGIC) {
		DEBUG_LOG(Log::Loader, "Disc has a %lld byte %s, but it isn't a PSAR - ignoring it",
			(long long)psarFileInfo.size, UPDATE_PSAR_SUFFIX);
		return false;
	}

	info->present = true;
	info->archiveSize = psarFileInfo.size;
	// PSPFileInfo reports local time, since that's what the PSP wants. Back to UTC seconds -
	// mktime is the exact inverse of the localtime_r the file system used. Not every kind of
	// "disc" we can mount records a date at all, hence the check.
	if (psarFileInfo.mtime.tm_mday != 0) {
		tm local = psarFileInfo.mtime;
		const time_t t = mktime(&local);
		info->mtime = t == (time_t)-1 ? 0 : (s64)t;
	}

	std::vector<u8> sfo;
	if (ReadWholeFile(fs, (std::string(pathPrefix) + UPDATE_SFO_SUFFIX).c_str(), &sfo)) {
		info->title = TitleFromSFO(sfo);
		if (!info->title.empty()) {
			info->version = VersionFromUpdaterTitle(info->title);
		}
	}
	return true;
}

std::string ReadUpdaterVersion(const Path &filename) {
	std::vector<u8> psar;
	std::string version;
	std::string error;
	if (!ReadUpdaterPSAR(filename, &psar, &version, &error)) {
		return std::string();
	}
	return version;
}

// The mounted disc, i.e. the game that's running. Everything here goes through pspFileSystem
// rather than opening the image again - it's already open, and for a folder-based or otherwise
// unusual "disc" there may be no image to open.
static bool ReadFromMountedDisc(const char *suffix, std::vector<u8> *out) {
	if (pspFileSystem.ReadEntireFile(std::string("disc0:/") + suffix, *out, true) < 0) {
		out->clear();
		return false;
	}
	return !out->empty();
}

// Just the front of a file on the mounted disc. DATA.BIN is around a hundred MB, and the version
// we're after lives in its first record.
static bool ReadHeadFromMountedDisc(const char *suffix, size_t bytes, std::vector<u8> *out) {
	const int fd = pspFileSystem.OpenFile(std::string("disc0:/") + suffix, FILEACCESS_READ);
	if (fd < 0) {
		return false;
	}
	out->resize(bytes);
	const size_t read = pspFileSystem.ReadFile(fd, out->data(), (s64)bytes);
	pspFileSystem.CloseFile(fd);
	out->resize(std::min(read, bytes));
	return !out->empty();
}

// The version the archive declares about itself, which is in its first record - so this needs the
// front of DATA.BIN and nothing else. Worth having as a fallback because the PARAM.SFO sitting
// next to the updater is zero bytes long on a fair number of discs.
static std::string ReadUpdaterVersionFromArchiveHeader() {
	std::vector<u8> head;
	if (!ReadHeadFromMountedDisc(UPDATE_PSAR_SUFFIX, 64 * 1024, &head)) {
		return std::string();
	}
	if (head.size() < 0x40 || ReadU32(head.data()) != PSAR_MAGIC) {
		// Very common, and not a problem: a PSN release keeps the updater's directory entry but
		// zero-fills the file, so there's nothing on the disc to install in the first place.
		DEBUG_LOG(Log::Loader, "The disc's DATA.BIN isn't an archive - a placeholder, most likely");
		return std::string();
	}
	PSARReader reader(head.data(), head.size());
	std::string error;
	if (!reader.Init(&error, true)) {
		WARN_LOG(Log::Loader, "Couldn't read the disc updater's header: %s", error.c_str());
		return std::string();
	}
	return reader.firmwareVersion();
}

bool MountedDiscHasUpdater() {
	// Plenty of discs keep the updater's files with nothing in them: UMD Video discs ship a 0-byte
	// DATA.BIN next to a real PARAM.SFO, PSN releases zero-fill it. Only an actual archive counts.
	std::vector<u8> head;
	return ReadHeadFromMountedDisc(UPDATE_PSAR_SUFFIX, 4, &head) && head.size() == 4 && ReadU32(head.data()) == PSAR_MAGIC;
}

std::string ReadMountedDiscUpdaterVersion() {
	std::vector<u8> sfo;
	if (ReadFromMountedDisc(UPDATE_SFO_SUFFIX, &sfo)) {
		const std::string version = VersionFromSFO(sfo);
		if (!version.empty()) {
			return version;
		}
	}
	// No SFO, or an empty one - ask the archive itself.
	return ReadUpdaterVersionFromArchiveHeader();
}

// Keeps Android's media scanner out of the firmware.
static void CreateNoMediaFile(const Path &dir) {
#if PPSSPP_PLATFORM(ANDROID)
	const Path noMedia = dir / ".nomedia";
	if (!File::Exists(noMedia) && !File::CreateEmptyFile(noMedia)) {
		WARN_LOG(Log::Loader, "Couldn't create %s", noMedia.c_str());
	}
#endif
}

bool UnpackUpdaterFromMountedDisc(const Path &outputDir, const PSARUnpackOptions &options, PSARUnpackStats *stats, std::string *error) {
	std::string localError;
	if (!error) {
		error = &localError;
	}

	std::vector<u8> psar;
	if (!ReadFromMountedDisc(UPDATE_PSAR_SUFFIX, &psar) || psar.size() < 0x40) {
		*error = "The mounted disc has no updater on it";
		return false;
	}

	INFO_LOG(Log::Loader, "Found a %d byte updater on the mounted disc", (int)psar.size());
	if (!UnpackPSAR(psar.data(), psar.size(), outputDir, options, stats, error)) {
		return false;
	}
	// After the unpack, which creates outputDir.
	CreateNoMediaFile(outputDir);
	return true;
}

bool UnpackUpdater(const Path &filename, const Path &outputDir, const PSARUnpackOptions &options, PSARUnpackStats *stats, std::string *error) {
	std::string localError;
	if (!error) {
		error = &localError;
	}

	std::vector<u8> psar;
	if (!ReadUpdaterPSAR(filename, &psar, nullptr, error)) {
		return false;
	}
	return UnpackPSAR(psar.data(), psar.size(), outputDir, options, stats, error);
}

// An install is assembled here first and only swapped into place once it's known to be complete.
// A subdirectory of the NAND root rather than a temp dir elsewhere, so it's on the same volume and
// the swap at the end is a rename per top-level entry instead of a second copy of the firmware.
static const char *FIRMWARE_STAGING_DIR = "install-staging";

// Replaces what's in the NAND with what's in the staging directory. Everything the unpack produced
// moves, not just flash0/flash1/ipl: an entry no file list claimed is written out under its short
// name, which lands at the top level.
static bool SwapStagingIntoPlace(const Path &nandRoot, const Path &staging, std::string *error) {
	std::vector<File::FileInfo> entries;
	if (!File::GetFilesInDir(staging, &entries) || entries.empty()) {
		*error = "Nothing to install - the staging directory is empty";
		return false;
	}

	// Past this point the NAND is being rewritten. Everything that can fail has already been
	// done, so the window where an interruption leaves a half-built NAND is these few renames.
	if (!EraseInstalledFirmware(nandRoot, error)) {
		return false;
	}

	for (const File::FileInfo &entry : entries) {
		const Path destination = nandRoot / entry.name;
		// EraseInstalledFirmware covers the three directories a firmware normally has; a loose
		// top-level file wouldn't be one of them.
		if (File::Exists(destination)) {
			const bool removed = entry.isDirectory ? File::DeleteDirRecursively(destination) : File::Delete(destination);
			if (!removed) {
				*error = "Couldn't replace " + destination.ToString();
				return false;
			}
		}
		// MoveIfFast rather than Rename: the two are in different directories, which plain
		// Rename refuses for content URIs, and this is the same-name case MoveIfFast handles.
		if (!File::MoveIfFast(entry.fullName, destination)) {
			*error = "Couldn't move " + entry.fullName.ToString() + " into place";
			return false;
		}
	}
	return true;
}

bool InstallFirmware(const Path &updater, const Path &nandRoot, const PSARUnpackOptions &options, PSARUnpackStats *stats, std::string *error) {
	PSARUnpackStats localStats;
	if (!stats) {
		stats = &localStats;
	}
	std::string localError;
	if (!error) {
		error = &localError;
	}

	INFO_LOG(Log::Loader, "Installing the firmware from %s into %s (model %s)",
		updater.empty() ? "the mounted disc" : updater.c_str(), nandRoot.c_str(),
		PSPModelGenerationToString(options.model));

	// Unpack somewhere harmless first, so that everything below can refuse the install without
	// having touched the firmware that's already there. Anything left over from an install that
	// was interrupted has nothing to do with this one.
	const Path staging = nandRoot / FIRMWARE_STAGING_DIR;
	if (File::Exists(staging) && !File::DeleteDirRecursively(staging)) {
		*error = "Couldn't clear " + staging.ToString();
		return false;
	}

	// The staging directory was just cleared, so the unpack can skip checking for each file.
	PSARUnpackOptions stagingOptions = options;
	stagingOptions.outputDirIsEmpty = true;
	bool ok = updater.empty()
		? UnpackUpdaterFromMountedDisc(staging, stagingOptions, stats, error)
		: UnpackUpdater(updater, staging, stagingOptions, stats, error);

	if (ok && stats->written == 0) {
		// Nothing came out, so the archive had no file list for the model we asked for - old
		// firmwares predate the later models. Not something to call a success.
		if (error->empty()) {
			*error = "The updater has no firmware for this PSP model";
		}
		ok = false;
	}
	if (ok && stats->failed > 0) {
		// Some entry didn't survive - a bad dump or a failing disc (every record is hash-checked
		// on the way out, so corruption can't slip past), or the disk filled up. A firmware with
		// holes in it is worse than the one already installed: it boots far enough to be believed
		// and, since it looks like a complete install, nothing would ever replace it.
		if (error->empty()) {
			*error = StringFromFormat("%d of %d files couldn't be unpacked", stats->failed, stats->failed + stats->written);
		}
		ok = false;
	}

	if (ok && options.mustBeNewerThan != 0 && FirmwareVersionToInt(stats->firmwareVersion) <= options.mustBeNewerThan) {
		*error = StringFromFormat("The updater holds firmware '%s', which isn't newer than the installed one", stats->firmwareVersion.c_str());
		ok = false;
	}
	if (ok) {
		ok = SwapStagingIntoPlace(nandRoot, staging, error);
	}
	if (ok) {
		// Whichever way the firmware came, and also into a NAND that was set up without one.
		CreateNoMediaFile(nandRoot);

		// The shell refuses to install a theme without this directory, and the updater's archive
		// doesn't have it (6.61's has nothing under flash1), so the real updater must create it.
		const Path themeDir = nandRoot / "flash1/vsh/theme";
		if (!File::CreateFullPath(themeDir)) {
			WARN_LOG(Log::Loader, "Couldn't create %s", themeDir.c_str());
		}

		g_Config.iSceRegCategoryVersion = SceRegCategoryVersionAfterInstall(g_Config.iSceRegCategoryVersion, SceRegCategoryVersionForFirmware(stats->firmwareVersion));
	}

	// Whether it worked or not, don't leave the staging copy behind.
	if (File::Exists(staging) && !File::DeleteDirRecursively(staging)) {
		WARN_LOG(Log::Loader, "Couldn't clean up %s", staging.c_str());
	}
	return ok;
}

// The OSD id for the automatic install, so the progress bar updates in place.
static const char *AUTO_INSTALL_OSD_ID = "firmware_install";

bool AutoInstallFirmwareFromDisc() {
	if (!g_Config.bAutoUpgradeFirmware || !MountedDiscHasUpdater()) {
		return false;
	}

	const std::string discVersion = ReadMountedDiscUpdaterVersion();
	const int discVersionNumber = FirmwareVersionToInt(discVersion);
	if (discVersionNumber == 0) {
		// Neither the updater's PARAM.SFO nor the archive itself says which version this is -
		// usually because there's no real archive there, just a zero-filled placeholder. Without
		// a version there's no telling an upgrade from a downgrade, so leave the NAND alone.
		INFO_LOG(Log::Loader, "The disc has an updater, but no version to compare against ('%s')", discVersion.c_str());
		return false;
	}

	const Path nandRoot = GetSysDirectory(DIRECTORY_NAND);

	InstalledFirmwareInfo installed;
	ReadInstalledFirmwareInfo(nandRoot, &installed, false);

	const int installedVersion = FirmwareVersionToInt(installed.version);
	if (installedVersion != 0) {
		if (discVersionNumber <= installedVersion) {
			return false;
		}
	} else if (installed.kernelModuleCount > 0) {
		// A real firmware whose version.txt we couldn't read. Replacing it on every single boot,
		// on the off chance that the disc's is newer, isn't worth it.
		WARN_LOG(Log::Loader, "A firmware is installed but doesn't say which version it is. Leaving it alone.");
		return false;
	}
	// Otherwise there's either nothing installed or only a partial install like the fonts, and
	// the disc's firmware is an upgrade either way.

	INFO_LOG(Log::Loader, "Auto-installing firmware %s from the disc (installed: '%s')",
		discVersion.c_str(), installed.version.c_str());

	auto sy = GetI18NCategory(I18NCat::SYSTEM);
	const std::string message = std::string(sy->T("Installing firmware")) + " " + discVersion;
	g_OSD.SetProgressBar(AUTO_INSTALL_OSD_ID, message, 0.0f, 1.0f, 0.0f, 0.0f);

	PSARUnpackOptions options;
	options.model = EmulatedModelGeneration();
	// The version above comes from the disc's PARAM.SFO, which could say anything. Only a real,
	// encrypted updater that is itself newer replaces what's installed.
	options.requireEncrypted = true;
	options.mustBeNewerThan = installedVersion;
	options.progress = [&message](float progress) {
		g_OSD.SetProgressBar(AUTO_INSTALL_OSD_ID, message, 0.0f, 1.0f, progress, 0.0f);
	};

	PSARUnpackStats stats;
	std::string error;
	const bool success = InstallFirmware(Path(), nandRoot, options, &stats, &error);
	g_OSD.RemoveProgressBar(AUTO_INSTALL_OSD_ID, success, 0.0f);

	if (!success) {
		ERROR_LOG(Log::Loader, "Failed to install the firmware from the disc: %s", error.c_str());
		g_OSD.Show(OSDType::MESSAGE_ERROR, sy->T("Firmware installation failed"), error, 5.0f);
		return false;
	}

	INFO_LOG(Log::Loader, "Installed firmware %s from the disc: %d files, %d failed",
		stats.firmwareVersion.c_str(), stats.written, stats.failed);
	g_OSD.Show(OSDType::MESSAGE_SUCCESS, sy->T("Installed firmware"), stats.firmwareVersion, 3.0f);
	return true;
}
