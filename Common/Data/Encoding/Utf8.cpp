/*
  Basic UTF-8 manipulation routines
  by Jeff Bezanson
  placed in the public domain Fall 2005

  This code is designed to provide the utilities you need to manipulate
  UTF-8 as an internal string encoding. These functions do not perform the
  error checking normally needed when handling UTF-8 data, so if you happen
  to be from the Unicode Consortium you will want to flay me alive.
  I do this because error checking can be performed at the boundaries (I/O),
  with these routines reserved for higher performance on data known to be
  valid.
*/

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdint>
#include <algorithm>
#include <string>
#include <string_view>

#include "Common/Data/Encoding/Utf8.h"
#include "Common/Data/Encoding/Utf16.h"
#include "Common/Log.h"

// is start of UTF sequence
inline bool isutf(char c) {
	return (c & 0xC0) != 0x80;
}

static const uint32_t offsetsFromUTF8[6] = {
	0x00000000UL, 0x00003080UL, 0x000E2080UL,
	0x03C82080UL, 0xFA082080UL, 0x82082080UL
};

static const uint8_t trailingBytesForUTF8[256] = {
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2, 3,3,3,3,3,3,3,3,4,4,4,4,5,5,5,5,
};

int u8_wc_toutf8(char *dest, uint32_t ch)
{
  if (ch < 0x80) {
    dest[0] = (char)ch;
    return 1;
  }
  if (ch < 0x800) {
    dest[0] = (ch>>6) | 0xC0;
    dest[1] = (ch & 0x3F) | 0x80;
    return 2;
  }
  if (ch < 0x10000) {
    dest[0] = (ch>>12) | 0xE0;
    dest[1] = ((ch>>6) & 0x3F) | 0x80;
    dest[2] = (ch & 0x3F) | 0x80;
    return 3;
  }
  if (ch < 0x110000) {
    dest[0] = (ch>>18) | 0xF0;
    dest[1] = ((ch>>12) & 0x3F) | 0x80;
    dest[2] = ((ch>>6) & 0x3F) | 0x80;
    dest[3] = (ch & 0x3F) | 0x80;
    return 4;
  }
  return 0;
}

/* charnum => byte offset */
int u8_offset(const char *str, int charnum)
{
  int offs=0;

  while (charnum > 0 && str[offs]) {
    (void)(isutf(str[++offs]) || isutf(str[++offs]) ||
         isutf(str[++offs]) || ++offs);
    charnum--;
  }
  return offs;
}

/* byte offset => charnum */
int u8_charnum(const char *s, int offset)
{
  int charnum = 0, offs=0;

  while (offs < offset && s[offs]) {
    (void)(isutf(s[++offs]) || isutf(s[++offs]) ||
         isutf(s[++offs]) || ++offs);
    charnum++;
  }
  return charnum;
}

/* reads the next utf-8 sequence out of a string, updating an index */
uint32_t u8_nextchar(const char *s, int *index, size_t size) {
	uint32_t ch = 0;
	_dbg_assert_(*index >= 0 && *index < 100000000);
	// At (or past) the end, there's nothing to read. Leave the index at the end so loops waiting
	// for end() finish.
	if (*index < 0 || (size_t)*index >= size) {
		*index = (int)size;
		return 0;
	}
	int sz = 0;
	int i = *index;
	do {
		ch = (ch << 6) + (unsigned char)s[i++];
		sz++;
		// Prevent reading past the offsetsFromUTF8 array (max valid UTF-8 is 4 bytes, array has 6 elements)
		if (sz >= 6) {
			break;
		}
	} while (i < size && s[i] && ((s[i]) & 0xC0) == 0x80);
	*index = i;
	// Clamp sz to valid range
	if (sz > 6) sz = 6;
	return ch - offsetsFromUTF8[sz - 1];
}

void u8_inc(const char *s, int *i) {
	(void)(isutf(s[++(*i)]) || isutf(s[++(*i)]) ||
		isutf(s[++(*i)]) || ++(*i));
}

void u8_dec(const char *s, int *i) {
	(void)(isutf(s[--(*i)]) || isutf(s[--(*i)]) ||
		isutf(s[--(*i)]) || --(*i));
}

bool CodepointIsProbablyEmoji(uint32_t c) {
	if (c >= 0x1F000) {
		// The emoji blocks. Not everything in them has emoji presentation by default (Emoji_Presentation in
		// Unicode's emoji-data.txt), but anything there is best drawn with an emoji font anyway.
		return c <= 0x1FAFF;
	}
	if (c < 0x231A || c > 0x2B55) {
		return false;
	}
	// The BMP characters with Emoji_Presentation, from Unicode 16's emoji-data.txt. Others, like U+2600 (sun),
	// are text unless followed by U+FE0F.
	static const uint16_t ranges[][2] = {
		{ 0x231A, 0x231B }, { 0x23E9, 0x23EC }, { 0x23F0, 0x23F0 }, { 0x23F3, 0x23F3 },
		{ 0x25FD, 0x25FE }, { 0x2614, 0x2615 }, { 0x2648, 0x2653 }, { 0x267F, 0x267F },
		{ 0x2693, 0x2693 }, { 0x26A1, 0x26A1 }, { 0x26AA, 0x26AB }, { 0x26BD, 0x26BE },
		{ 0x26C4, 0x26C5 }, { 0x26CE, 0x26CE }, { 0x26D4, 0x26D4 }, { 0x26EA, 0x26EA },
		{ 0x26F2, 0x26F3 }, { 0x26F5, 0x26F5 }, { 0x26FA, 0x26FA }, { 0x26FD, 0x26FD },
		{ 0x2705, 0x2705 }, { 0x270A, 0x270B }, { 0x2728, 0x2728 }, { 0x274C, 0x274C },
		{ 0x274E, 0x274E }, { 0x2753, 0x2755 }, { 0x2757, 0x2757 }, { 0x2795, 0x2797 },
		{ 0x27B0, 0x27B0 }, { 0x27BF, 0x27BF }, { 0x2B1B, 0x2B1C }, { 0x2B50, 0x2B50 },
		{ 0x2B55, 0x2B55 },
	};
	for (const auto &range : ranges) {
		if (c < range[0]) {
			return false;
		}
		if (c <= range[1]) {
			return true;
		}
	}
	return false;
}

bool AnyEmojiInString(std::string_view str, size_t byteCount) {
	int i = 0;
	byteCount = std::min(byteCount, str.size());
	while (i < byteCount) {
		uint32_t c = u8_nextchar(str.data(), &i, str.size());
		if (CodepointIsProbablyEmoji(c) || c == 0xFE0F) {
			return true;
		}
	}
	return false;
}

int UTF8StringNonASCIICount(std::string_view utf8string) {
	UTF8 utf(utf8string);
	int count = 0;
	while (!utf.end()) {
		int c = utf.next();
		if (c > 127)
			++count;
	}
	return count;
}

bool UTF8StringHasNonASCII(std::string_view utf8string) {
	return UTF8StringNonASCIICount(utf8string) > 0;
}

static bool CodepointIsRTL(uint32_t c) {
	return (c >= 0x0590 && c <= 0x08FF) ||  // Hebrew, Arabic, Syriac, Thaana, NKo, ...
		(c >= 0xFB1D && c <= 0xFDFF) ||  // Hebrew and Arabic presentation forms
		(c >= 0xFE70 && c <= 0xFEFF) ||
		(c >= 0x10800 && c <= 0x10FFF) ||
		(c >= 0x1E800 && c <= 0x1EFFF);
}

bool UTF8StringHasRTL(std::string_view utf8string) {
	UTF8 utf(utf8string);
	while (!utf.end()) {
		if (CodepointIsRTL(utf.next())) {
			return true;
		}
	}
	return false;
}

#ifdef _WIN32

std::string ConvertWStringToUTF8(const wchar_t *wstr) {
	int len = (int)wcslen(wstr);
	int size = (int)WideCharToMultiByte(CP_UTF8, 0, wstr, len, 0, 0, NULL, NULL);
	std::string s;
	s.resize(size);
	if (size > 0) {
		WideCharToMultiByte(CP_UTF8, 0, wstr, len, &s[0], size, NULL, NULL);
	}
	return s;
}

std::string ConvertWStringToUTF8(const std::wstring &wstr) {
	int len = (int)wstr.size();
	int size = (int)WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), len, 0, 0, NULL, NULL);
	std::string s;
	s.resize(size);
	if (size > 0) {
		WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), len, &s[0], size, NULL, NULL);
	}
	return s;
}

void ConvertUTF8ToWString(wchar_t *dest, size_t destSize, std::string_view source) {
	if (destSize == 0) return;
	int len = (int)source.size();
	destSize -= 1;  // account for the \0.
	int size = (int)MultiByteToWideChar(CP_UTF8, 0, source.data(), len, NULL, 0);
	int actualSize = std::min((int)destSize, size);
	MultiByteToWideChar(CP_UTF8, 0, source.data(), len, dest, actualSize);
	dest[actualSize] = 0;  // Write null terminator at the correct position
}

std::wstring ConvertUTF8ToWString(const std::string_view source) {
	int len = (int)source.size();
	int size = (int)MultiByteToWideChar(CP_UTF8, 0, source.data(), len, NULL, 0);
	std::wstring str;
	str.resize(size);
	if (size > 0) {
		MultiByteToWideChar(CP_UTF8, 0, source.data(), (int)source.size(), &str[0], size);
	}
	return str;
}

#endif

std::string ConvertUCS2ToUTF8(const std::u16string &wstr) {
	std::string s;
	// Worst case.
	s.resize(wstr.size() * 4);

	size_t pos = 0;
	for (wchar_t c : wstr) {
		pos += UTF8::encode(&s[pos], c);
	}

	s.resize(pos);
	return s;
}

std::string SanitizeUTF8(std::string_view utf8string) {
	UTF8 utf(utf8string);
	std::string s;
	// Check for overflow
	if (utf8string.size() > SIZE_MAX / 4) {
		ERROR_LOG(Log::Common, "SanitizeUTF8: Input too large");
		return std::string();
	}
	// Worst case.
	s.resize(utf8string.size() * 4);

	// This stops at invalid start bytes.
	size_t pos = 0;
	while (!utf.end() && !utf.invalid()) {
		int c = utf.next();
		pos += UTF8::encode(&s[pos], c);
	}
	s.resize(pos);
	return s;
}

// Length of the well-formed UTF-8 sequence starting at s, or 0 if it isn't one. Strict per
// RFC 3629: rejects overlong encodings, surrogates (U+D800..U+DFFF) and anything above U+10FFFF,
// all of which some decoders accept but which aren't legal UTF-8 and get rejected downstream.
static int ValidUTF8SequenceLength(const unsigned char *s, size_t remaining) {
	const unsigned char c = s[0];
	int length;
	unsigned char min2, max2;  // Allowed range of the *second* byte, which is the constrained one.

	if (c < 0x80)
		return 1;
	else if (c >= 0xC2 && c <= 0xDF)
		length = 2, min2 = 0x80, max2 = 0xBF;
	else if (c == 0xE0)
		length = 3, min2 = 0xA0, max2 = 0xBF;  // Would be overlong below A0.
	else if (c >= 0xE1 && c <= 0xEC)
		length = 3, min2 = 0x80, max2 = 0xBF;
	else if (c == 0xED)
		length = 3, min2 = 0x80, max2 = 0x9F;  // Above 9F is a surrogate.
	else if (c >= 0xEE && c <= 0xEF)
		length = 3, min2 = 0x80, max2 = 0xBF;
	else if (c == 0xF0)
		length = 4, min2 = 0x90, max2 = 0xBF;  // Would be overlong below 90.
	else if (c >= 0xF1 && c <= 0xF3)
		length = 4, min2 = 0x80, max2 = 0xBF;
	else if (c == 0xF4)
		length = 4, min2 = 0x80, max2 = 0x8F;  // Above 8F is past U+10FFFF.
	else
		return 0;  // Continuation byte with nothing to continue, or C0/C1/F5..FF.

	if (remaining < (size_t)length)
		return 0;
	if (s[1] < min2 || s[1] > max2)
		return 0;
	for (int i = 2; i < length; ++i) {
		if ((s[i] & 0xC0) != 0x80)
			return 0;
	}
	return length;
}

std::string ReplaceInvalidUTF8(std::string_view utf8string) {
	static const char REPLACEMENT[] = "\xEF\xBF\xBD";  // U+FFFD

	const unsigned char *bytes = (const unsigned char *)utf8string.data();
	const size_t size = utf8string.size();

	// Overwhelmingly the common case - avoid the copy entirely when there's nothing to fix.
	size_t pos = 0;
	while (pos < size) {
		int length = ValidUTF8SequenceLength(bytes + pos, size - pos);
		if (length == 0)
			break;
		pos += length;
	}
	if (pos == size)
		return std::string(utf8string);

	std::string s;
	s.reserve(size);
	s.append(utf8string.substr(0, pos));
	while (pos < size) {
		int length = ValidUTF8SequenceLength(bytes + pos, size - pos);
		if (length == 0) {
			// Not the start of anything legal - swallow exactly one byte so we resynchronize on
			// the next one rather than skipping over a valid sequence that follows.
			s.append(REPLACEMENT, sizeof(REPLACEMENT) - 1);
			pos++;
		} else {
			s.append(utf8string.substr(pos, length));
			pos += length;
		}
	}
	return s;
}

static size_t ConvertUTF8ToUCS2Internal(char16_t *dest, size_t destSize, std::string_view source) {
	const char16_t *const orig = dest;
	const char16_t *const destEnd = dest + destSize;

	UTF8 utf(source);

	char16_t *destw = (char16_t *)dest;
	const char16_t *const destwEnd = destw + destSize;

	// Ignores characters outside the BMP.
	while (uint32_t c = utf.next()) {
		if (destw + UTF16LE::encodeUnitsUCS2(c) >= destwEnd) {
			break;
		}
		destw += UTF16LE::encodeUCS2(destw, c);
	}

	// No ++ to not count the null-terminator in length.
	if (destw < destEnd) {
		*destw = 0;
	}

	return destw - orig;
}

std::u16string ConvertUTF8ToUCS2(std::string_view source) {
	std::u16string dst;
	dst.resize(source.size() + 1, 0);  // multiple UTF-8 chars will be one UCS2 char. But we need to leave space for a terminating null.
	size_t realLen = ConvertUTF8ToUCS2Internal(&dst[0], dst.size(), source);
	dst.resize(realLen);
	return dst;
}

std::string CodepointToUTF8(uint32_t codePoint) {
	char temp[16]{};
	UTF8::encode(temp, codePoint);
	return std::string(temp);
}

// Helper function to encode a Unicode code point into UTF-8, but doesn't support 4-byte output.
size_t encode_utf8_modified(uint32_t code_point, unsigned char* output) {
	if (code_point <= 0x7F) {
		output[0] = (unsigned char)code_point;
		return 1;
	} else if (code_point <= 0x7FF) {
		output[0] = (unsigned char)(0xC0 | (code_point >> 6));
		output[1] = (unsigned char)(0x80 | (code_point & 0x3F));
		return 2;
	} else if (code_point <= 0xFFFF) {
		output[0] = (unsigned char)(0xE0 | (code_point >> 12));
		output[1] = (unsigned char)(0x80 | ((code_point >> 6) & 0x3F));
		output[2] = (unsigned char)(0x80 | (code_point & 0x3F));
		return 3;
	}
	return 0;
}

// A function to convert regular UTF-8 to Java Modified UTF-8. Only used on Android.
// Invalid bytes become U+FFFD, since NewStringUTF aborts on them under CheckJNI.
void ConvertUTF8ToJavaModifiedUTF8(std::string *output, std::string_view input) {
	// The overflow can't really happen on 64-bit, but let's do the check anyway.
	if (input.length() > SIZE_MAX / 3) {
		output->clear();
		return;
	}
	// Worst case: every input byte is invalid and becomes a 3-byte U+FFFD.
	output->resize(input.length() * 3);
	const unsigned char *bytes = (const unsigned char *)input.data();
	size_t out_idx = 0;
	for (size_t i = 0; i < input.length(); ) {
		const int length = ValidUTF8SequenceLength(bytes + i, input.length() - i);
		if (length == 0) {
			out_idx += encode_utf8_modified(0xFFFD, (unsigned char *)(output->data() + out_idx));
			i++;
		} else if (bytes[i] == 0) {
			// Encode null character as 0xC0 0x80.
			(*output)[out_idx++] = (char)0xC0;
			(*output)[out_idx++] = (char)0x80;
			i++;
		} else if (length == 4) {
			// U+10000 to U+10FFFF become a surrogate pair, each encoded in 3 bytes.
			const uint32_t code_point = ((bytes[i] & 0x07) << 18) | ((bytes[i + 1] & 0x3F) << 12) | ((bytes[i + 2] & 0x3F) << 6) | (bytes[i + 3] & 0x3F);
			const uint16_t high_surrogate = ((code_point - 0x10000) / 0x400) + 0xD800;
			const uint16_t low_surrogate = ((code_point - 0x10000) % 0x400) + 0xDC00;
			out_idx += encode_utf8_modified(high_surrogate, (unsigned char *)(output->data() + out_idx));
			out_idx += encode_utf8_modified(low_surrogate, (unsigned char *)(output->data() + out_idx));
			i += 4;
		} else {
			memcpy(output->data() + out_idx, input.data() + i, length);
			out_idx += length;
			i += length;
		}
	}
	output->resize(out_idx);
}

// Covers the languages we have translations for. towlower() only does ASCII, since we set the "C" locale.
static uint32_t LowercaseForSearch(uint32_t c) {
	if (c == 0x130 || c == 0x131) {
		return 'i';  // Turkish dotted I and dotless i. We don't know the language, so all four match.
	}
	// First and last capital, the step between them, and the distance to the small letter.
	static const uint16_t ranges[][4] = {
		{ 'A', 'Z', 1, 0x20 }, { 0xC0, 0xD6, 1, 0x20 }, { 0xD8, 0xDE, 1, 0x20 },  // ASCII, Latin-1
		{ 0x100, 0x136, 2, 1 }, { 0x139, 0x147, 2, 1 }, { 0x14A, 0x176, 2, 1 }, { 0x179, 0x17D, 2, 1 },  // Latin Extended-A
		{ 0x18F, 0x18F, 1, 0xCA }, { 0x218, 0x21A, 2, 1 },  // Azerbaijani, Romanian
		{ 0x1A0, 0x1A0, 1, 1 }, { 0x1AF, 0x1AF, 1, 1 }, { 0x1EA0, 0x1EFE, 2, 1 },  // Vietnamese
		{ 0x386, 0x386, 1, 0x26 }, { 0x388, 0x38A, 1, 0x25 }, { 0x38C, 0x38C, 1, 0x40 }, { 0x38E, 0x38F, 1, 0x3F },  // Greek with accents
		{ 0x391, 0x3AB, 1, 0x20 }, { 0x3C2, 0x3C2, 1, 1 },  // Greek, final sigma
		{ 0x400, 0x40F, 1, 0x50 }, { 0x410, 0x42F, 1, 0x20 }, { 0x490, 0x490, 1, 1 },  // Cyrillic
	};
	for (const auto &range : ranges) {
		if (c >= range[0] && c <= range[1]) {
			return (c - range[0]) % range[2] == 0 ? c + range[3] : c;
		}
	}
	return c;
}

std::string NormalizeForSearch(std::string_view input) {
	std::string result;
	// Pre-allocating input size is a good heuristic, though the
	// result could be slightly smaller after normalization.
	result.reserve(input.size());

	int index = 0;
	int size = static_cast<int>(input.size());
	char buffer[4]; // Temporary buffer for UTF-8 encoding

	while (index < size) {
		uint32_t codepoint = u8_nextchar(input.data(), &index, size);

		// Skip spaces and control characters.
		if (codepoint <= 0x20) {
			continue;
		}

		// 1. Convert Fullwidth Roman/Numbers to ASCII
		// These are common in Japanese game names.
		// Range: U+FF01 (！) to U+FF5E (～)
		if (codepoint >= 0xFF01 && codepoint <= 0xFF5E) {
			codepoint -= 0xFEE0;
		}
		// Convert Fullwidth Space (U+3000) to standard space
		else if (codepoint == 0x3000) {
			codepoint = 0x20;
		}

		// 2. Lowercase
		// We do this after the wide-to-ascii conversion to catch characters
		// that were originally wide uppercase (e.g., 'Ａ' -> 'A' -> 'a').
		codepoint = LowercaseForSearch(codepoint);

		// 3. Re-encode back to UTF-8
		int bytes_written = u8_wc_toutf8(buffer, codepoint);
		if (bytes_written > 0) {
			result.append(buffer, bytes_written);
		}
	}

	return result;
}

#ifndef _WIN32

// Replacements for the Win32 wstring functions. Not to be used from emulation code!

std::string ConvertWStringToUTF8(const std::wstring &wstr) {
	std::string s;
	// Worst case.
	s.resize(wstr.size() * 4);

	size_t pos = 0;
	for (wchar_t c : wstr) {
		pos += UTF8::encode(&s[pos], c);
	}

	s.resize(pos);
	return s;
}

static size_t ConvertUTF8ToWStringInternal(wchar_t *dest, size_t destSize, std::string_view source) {
	const wchar_t *const orig = dest;
	const wchar_t *const destEnd = dest + destSize;

	UTF8 utf(source);

	if (sizeof(wchar_t) == 2) {
		char16_t *destw = (char16_t *)dest;
		const char16_t *const destwEnd = destw + destSize;
		while (char32_t c = utf.next()) {
			if (destw + UTF16LE::encodeUnits(c) >= destwEnd) {
				break;
			}
			destw += UTF16LE::encode(destw, c);
		}
		dest = (wchar_t *)destw;
	} else {
		while (char32_t c = utf.next()) {
			if (dest + 1 >= destEnd) {
				break;
			}
			*dest++ = c;
		}
	}

	// No ++ to not count the terminal in length.
	if (dest < destEnd) {
		*dest = 0;
	}

	return dest - orig;
}

std::wstring ConvertUTF8ToWString(std::string_view source) {
	std::wstring dst;
	// conservative size estimate for wide characters from utf-8 bytes. Will always reserve too much space.
	dst.resize(source.size());
	size_t realLen = ConvertUTF8ToWStringInternal(&dst[0], source.size(), source);
	dst.resize(realLen);  // no need to write a NUL, it's done for us by resize.
	return dst;
}

#endif
