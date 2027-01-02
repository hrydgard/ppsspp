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

// UnitTests
//
// This is a program to directly test various functions, without going
// through a PSP. Especially useful for things like opcode emitters,
// hashes, and various data conversion utility function.
//
// TODO: Make a test of nice unittest asserts and count successes etc.
// Or just integrate with an existing testing framework.
//
// To use, set command line parameter to one or more of the tests below, or "all".
// Search for "availableTests".
//
// Example of how to run with CMake:
//
// ./b.sh --unittest
// build/unittest EscapeMenuString

#include "ppsspp_config.h"
#include <typeinfo>

// To avoid warnings, this should go first.
#include "Common/Net/SocketCompat.h"

#include <atomic>
#include <cmath>
#include <algorithm>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>
#include <sstream>
#include <thread>

#include <map>
#include <unordered_map>
#include <set>
#include <list>


#if PPSSPP_PLATFORM(ANDROID)
#include <jni.h>
#endif

#include "Common/Data/Collections/TinySet.h"
#include "Common/Data/Collections/FastVec.h"
#include "Common/Data/Collections/CharQueue.h"
#include "Common/Data/Convert/SmallDataConvert.h"
#include "Common/Data/Text/Parsers.h"
#include "Common/Data/Text/WrapText.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/Data/Encoding/Utf16.h"
#include "Common/Data/Encoding/Shiftjis.h"
#include "Common/Buffer.h"
#include "Common/File/Path.h"
#include "Common/File/FileUtil.h"
#include "Common/Log/LogManager.h"
#include "Common/Math/SIMDHeaders.h"
#include "Common/Math/CrossSIMD.h"
// Get some more instructions for testing
#if PPSSPP_ARCH(SSE2)
#include <immintrin.h>
#endif

#include "Common/Input/InputState.h"
#include "Common/Math/math_util.h"
#include "Common/Render/DrawBuffer.h"
#include "Common/System/NativeApp.h"
#include "Common/System/System.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/Data/Format/IniFile.h"
#include "Common/Profiler/Profiler.h"
#include "Common/TimeUtil.h"

#include "Common/ArmEmitter.h"
#include "Common/BitScan.h"
#include "Common/CPUDetect.h"
#include "Common/ExceptionHandlerSetup.h"
#include "Common/Log.h"
#include "Common/StringUtils.h"
#include "Common/UI/ScreenManager.h"
#include "Core/Config.h"
#include "Core/ConfigSettings.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/HW/StereoResampler.h"
#include "Core/HW/SasReverb.h"
#include "Common/Data/Convert/ColorConv.h"
#include "Common/File/VFS/VFS.h"
#include "Common/File/VFS/DirectoryReader.h"
#include "Common/Math/fast/fast_matrix.h"
#include "Common/Serialize/Serializer.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/Serialize/SerializeMap.h"
#include "Common/Serialize/SerializeSet.h"
#include "Common/Serialize/SerializeList.h"

#include "Core/CmdLine.h"
#include "Core/System.h"
#include "Core/TiltEventProcessor.h"
#include "Common/Data/Collections/Hashmaps.h"
#include "Core/Util/BlockAllocator.h"
#include "Core/Debugger/Breakpoints.h"
#include "Core/Debugger/SymbolMap.h"
#include "Common/UI/Context.h"
#include "Common/UI/IconCache.h"
#include "Common/UI/Root.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "Core/Debugger/MemBlockInfo.h"
#include "Core/FileLoaders/CachingFileLoader.h"
#include "Core/FileSystems/FileSystem.h"
#include "Core/FileSystems/ISOFileSystem.h"
#include "Core/FileSystems/VirtualDiscFileSystem.h"
#include "Core/FileSystems/DirectoryFileSystem.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/SaveState.h"
#include "Core/HLE/sceUmd.h"
#include "Core/Loaders.h"
#include "Core/MemMap.h"
#include "Core/KeyMap.h"
#include "Core/ControlMapper.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceUsbMic.h"
#include "Core/Util/MemStick.h"
#include "Core/Util/StorageTest.h"
#include "Core/Util/PathUtil.h"
#include "Core/Util/PSARUnpack.h"
#include "Core/MIPS/MIPSVFPUUtils.h"
#include "Core/MIPS/MIPSStackWalk.h"
#include "GPU/Common/DepthSwizzle.h"
#include "GPU/Common/TextureDecoder.h"
#include "GPU/Common/GPUStateUtils.h"
#include "GPU/Common/Overlay.h"
#include "GPU/Math3D.h"

#include "Common/File/AndroidContentURI.h"
#include "Common/System/Request.h"
#include "Common/Render/Text/draw_text.h"
// On Mac and Windows, USE_SDL3_TTF can be defined but the platform's own drawer is used, and draw_text_sdl.cpp isn't built.
#if defined(USE_SDL3_TTF) && !PPSSPP_PLATFORM(MAC) && !PPSSPP_PLATFORM(IOS) && !defined(_WIN32)
#define HAVE_TEXT_DRAWER_SDL
#include "Common/Render/Text/draw_text_sdl.h"
#endif
#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
#include "Common/Render/Text/draw_text_win.h"
#include "Windows/Hid/DualSense.h"
#include "Windows/Hid/DualShock.h"
#include "Windows/Hid/HidCommon.h"
#endif
#include "Common/Net/HTTPClient.h"
#include "Common/Net/HTTPServer.h"
#include "Common/Net/Resolve.h"
#include "Common/Net/Sinks.h"

#include "unittest/JitHarness.h"
#include "unittest/TestVertexJit.h"
#include "unittest/UnitTest.h"

// Set to true for more verbose unit tests.
bool g_testLog = false;

Path UnitTestTempPath(const char *name) {
#if PPSSPP_PLATFORM(WINDOWS)
	const wchar_t *temp = _wgetenv(L"TEMP");
	if (temp && *temp) {
		return Path(ConvertWStringToUTF8(temp)) / name;
	}
#else
	const char *temp = getenv("TMPDIR");
	if (temp && *temp) {
		return Path(temp) / name;
	}
#if !PPSSPP_PLATFORM(ANDROID)
	return Path("/tmp") / name;
#endif
#endif
	return Path(name);
}

std::string System_GetProperty(SystemProperty prop) { return ""; }
std::vector<std::string> System_GetPropertyStringVec(SystemProperty prop) { return std::vector<std::string>(); }
int64_t System_GetPropertyInt(SystemProperty prop) {
	return -1;
}
float System_GetPropertyFloat(SystemProperty prop) {
	return -1;
}
bool System_GetPropertyBool(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_CAN_JIT:
		return true;
	case SYSPROP_IS_HEADLESS:
		// Log failed asserts instead of popping up a dialog box.
		return true;
	default:
		return false;
	}
}
void System_Notify(SystemNotification notification) {}
void System_PostUIMessage(UIMessage message, std::string_view param) {}
void System_RunOnMainThread(std::function<void()>) {}
void System_AudioGetDebugStats(char *buf, size_t bufSize) { if (buf) buf[0] = '\0'; }
void System_AudioClear() {}
void System_AudioPushSamples(const s32 *audio, int numSamples, float volume) {}
std::vector<std::string> System_GetCameraDeviceList() { return std::vector<std::string>(); }

// Temporary hacks around annoying linking errors.  Copied from Headless.
void NativeFrame(GraphicsContext *graphicsContext) {}
void NativeResized() {}

// TestRequestManager answers these itself.
static int g_lastInputBoxRequestId = -1;
bool System_MakeRequest(SystemRequestType type, int requestId, const std::string &param1, const std::string &param2, int64_t param3, int64_t param4) {
	if (type == SystemRequestType::INPUT_TEXT_MODAL) {
		g_lastInputBoxRequestId = requestId;
		return true;
	}
	return false;
}
// Pulled in via Core/WebServer.cpp's OpenWebDebugger(), which CmdLine.cpp now references.
void System_LaunchUrl(LaunchUrlType urlType, std::string_view url) {}
void System_InputBoxGetString(const std::string &title, const std::string &defaultValue, std::function<void(bool, const std::string &)> cb) { cb(false, ""); }
void System_AskForPermission(SystemPermission permission) {}
PermissionStatus System_GetPermissionStatus(SystemPermission permission) { return PERMISSION_STATUS_GRANTED; }

// TODO: To avoid having to define these here, these should probably be turned into system "requests".
// To clear the secret entirely, just save an empty string.
static std::map<std::string, std::string> g_testSecrets;
bool NativeSaveSecret(std::string_view nameOfSecret, std::string_view data) {
	g_testSecrets[std::string(nameOfSecret)] = data;
	return true;
}
std::string NativeLoadSecret(std::string_view nameOfSecret) { return g_testSecrets[std::string(nameOfSecret)]; }

#if PPSSPP_PLATFORM(ANDROID)
JNIEnv *getEnv() {
	return nullptr;
}

jclass findClass(const char *name) {
	return nullptr;
}

// Defined in app-android.cpp for the app itself, which this doesn't link.
jobject Android_GetActivity(JNIEnv *env) {
	return nullptr;
}

bool System_AudioRecordingIsAvailable() { return false; }
#endif

#ifndef M_PI_2
#define M_PI_2     1.57079632679489661923
#endif

bool TestMathUtil() {
	EXPECT_FALSE(my_isinf(1.0));
	volatile float zero = 0.0f;
	EXPECT_TRUE(my_isinf(1.0f/zero));
	EXPECT_FALSE(my_isnan(1.0f/zero));
	return true;
}

// A filesystem whose state is one number, under a section name of our choosing.
class SaveStateTestFileSystem : public EmptyFileSystem {
public:
	SaveStateTestFileSystem(const char *section, int value) : section_(section), value_(value) {}
	void DoState(PointerWrap &p) override {
		auto s = p.Section(section_, 1);
		if (!s)
			return;
		Do(p, value_);
	}
	int Value() const { return value_; }

private:
	const char *section_;
	int value_;
};

bool TestSaveStateMounts() {
	auto a = std::make_shared<SaveStateTestFileSystem>("TestFS", 1);
	auto b = std::make_shared<SaveStateTestFileSystem>("TestFS", 2);
	auto c = std::make_shared<SaveStateTestFileSystem>("TestFS", 3);
	MetaFileSystem saved;
	saved.Mount("a:", a);
	saved.Mount("b:", b);
	saved.Mount("c:", c);

	std::vector<u8> data;
	EXPECT_TRUE(CChunkFileReader::MeasureAndSavePtr(saved, &data) == CChunkFileReader::ERROR_NONE);

	// Reordered, without b: and with a d: the state doesn't have.
	auto a2 = std::make_shared<SaveStateTestFileSystem>("TestFS", 0);
	auto c2 = std::make_shared<SaveStateTestFileSystem>("TestFS", 0);
	auto d2 = std::make_shared<SaveStateTestFileSystem>("TestFS", 40);
	MetaFileSystem loaded;
	loaded.Mount("c:", c2);
	loaded.Mount("d:", d2);
	loaded.Mount("a:", a2);
	std::string error;
	EXPECT_TRUE(CChunkFileReader::LoadPtr(data.data(), data.size(), loaded, &error) == CChunkFileReader::ERROR_NONE);
	EXPECT_EQ_INT(a2->Value(), 1);
	EXPECT_EQ_INT(c2->Value(), 3);
	EXPECT_EQ_INT(d2->Value(), 40);

	// A mount whose filesystem doesn't match the state's fails the load.
	MetaFileSystem mismatched;
	mismatched.Mount("a:", std::make_shared<SaveStateTestFileSystem>("OtherFS", 0));
	EXPECT_TRUE(CChunkFileReader::LoadPtr(data.data(), data.size(), mismatched, &error) != CChunkFileReader::ERROR_NONE);

	return true;
}

// The start of a state as SaveStart writes it, and a little more.
struct PeekTestState {
	int version;
	void DoState(PointerWrap &p) {
		auto s = p.Section("SaveStart", 1, version);
		if (!s)
			return;
		if (s >= 6) {
			char discID[16] = "ULUS12345";
			char discVersion[8] = "1.01";
			u8 bootType = (u8)SaveState::BootType::PBP;
			p.DoVoid(discID, sizeof(discID));
			p.DoVoid(discVersion, sizeof(discVersion));
			Do(p, bootType);
		}
		std::vector<u8> rest(100000, 0x55);
		Do(p, rest);
	}
};

static bool SavePeekTestState(const Path &path, int version) {
	PeekTestState state{ version };
	u8 *data = nullptr;
	size_t size = 0;
	if (CChunkFileReader::MeasureAndSavePtr(state, &data, &size) != CChunkFileReader::ERROR_NONE) {
		return false;
	}
	return CChunkFileReader::SaveFile(path, "Test", "v1.0", data, size) == CChunkFileReader::ERROR_NONE;
}

bool TestSaveStatePeek() {
	const Path path = UnitTestTempPath("unittest_peek.ppst");
	SaveState::BootInfo info;
	std::string error;

	EXPECT_TRUE(SavePeekTestState(path, 6));
	EXPECT_TRUE(SaveState::PeekBootInfo(path, &info, &error));
	EXPECT_EQ_STR(info.discID, std::string("ULUS12345"));
	EXPECT_EQ_STR(info.discVersion, std::string("1.01"));
	EXPECT_TRUE(info.bootType == SaveState::BootType::PBP);

	EXPECT_TRUE(SavePeekTestState(path, 5));
	EXPECT_FALSE(SaveState::PeekBootInfo(path, &info, &error));

	File::Delete(path);
	return true;
}

bool TestInetPton() {
	uint8_t ip4[4];
	EXPECT_EQ_INT(net::inet_pton(AF_INET, "1.2.3.4", ip4), 1);
	EXPECT_TRUE(ip4[0] == 1 && ip4[1] == 2 && ip4[2] == 3 && ip4[3] == 4);
	EXPECT_EQ_INT(net::inet_pton(AF_INET, "1.2.3", ip4), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET, "1.2.3.4.5", ip4), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET, "256.1.1.1", ip4), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET, "1..2.3", ip4), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET, ".1.2.3", ip4), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET, "1.2.3.", ip4), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET, "", ip4), 0);
	EXPECT_EQ_INT(net::inet_pton(-1, "1.2.3.4", ip4), -1);

	// Bytes in network order.
	uint8_t ip6[16];
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "::1", ip6), 1);
	for (int i = 0; i < 15; i++) {
		EXPECT_EQ_INT(ip6[i], 0);
	}
	EXPECT_EQ_INT(ip6[15], 1);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "::", ip6), 1);
	EXPECT_EQ_INT(ip6[15], 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "fe80::1:2", ip6), 1);
	EXPECT_TRUE(ip6[0] == 0xFE && ip6[1] == 0x80 && ip6[2] == 0 && ip6[11] == 0);
	EXPECT_TRUE(ip6[12] == 0 && ip6[13] == 1 && ip6[14] == 0 && ip6[15] == 2);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1:2:3:4:5:6:7:8", ip6), 1);
	EXPECT_TRUE(ip6[1] == 1 && ip6[15] == 8);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "::2:3:4:5:6:7:8", ip6), 1);
	EXPECT_TRUE(ip6[0] == 0 && ip6[1] == 0 && ip6[3] == 2 && ip6[15] == 8);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1:2:3:4:5:6:7::", ip6), 1);
	EXPECT_TRUE(ip6[13] == 7 && ip6[14] == 0 && ip6[15] == 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1:2:3::4:5:6:7", ip6), 1);
	EXPECT_TRUE(ip6[5] == 3 && ip6[6] == 0 && ip6[7] == 0 && ip6[9] == 4 && ip6[15] == 7);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "FFFF::abcd", ip6), 1);
	EXPECT_TRUE(ip6[0] == 0xFF && ip6[1] == 0xFF && ip6[14] == 0xAB && ip6[15] == 0xCD);

	// These used to write outside the 16 bytes.
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1::2::3", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, ":::::::::", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1:2:3:4:5:6:7:8::", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1:2:3:4:5:6:7:8:9", ip6), 0);

	// Other malformed ones.
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1::2:3:4:5:6:7:8", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, ":::", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, ":1::", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1:", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "12345::", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "1:2:3:4:5:6:7", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "::ffff:1.2.3.4", ip6), 0);
	EXPECT_EQ_INT(net::inet_pton(AF_INET6, "", ip6), 0);
	return true;
}

bool TestFirmwareVersions() {
	EXPECT_EQ_INT(FirmwareVersionToInt("6.61"), 661);
	EXPECT_EQ_INT(FirmwareVersionToInt("5.5"), 550);
	EXPECT_EQ_INT(FirmwareVersionToInt("junk"), 0);
	EXPECT_EQ_INT(SceRegCategoryVersionForFirmware("1.50"), 0x01);
	EXPECT_EQ_INT(SceRegCategoryVersionForFirmware("2.82"), 0x20);
	EXPECT_EQ_INT(SceRegCategoryVersionForFirmware("3.71"), 0x3b);
	EXPECT_EQ_INT(SceRegCategoryVersionForFirmware("6.61"), 0x66);
	// An upgrade leaves the version for the new shell to migrate from, a downgrade goes back to 1.
	EXPECT_EQ_INT(SceRegCategoryVersionAfterInstall(1, 0x3b), 1);
	EXPECT_EQ_INT(SceRegCategoryVersionAfterInstall(0x20, 0x3b), 0x20);
	EXPECT_EQ_INT(SceRegCategoryVersionAfterInstall(0x3b, 0x3b), 0x3b);
	EXPECT_EQ_INT(SceRegCategoryVersionAfterInstall(0x3b, 0x20), 1);
	return true;
}

bool TestHomebrewFakeID() {
	ParamSFOData sfo;
	EXPECT_EQ_STR(sfo.GenerateFakeID(Path("C:/PSP/GAME/SuperHaxagon")), std::string("SUPE01237"));
	// Booted through the EBOOT.PBP, a homebrew gets its folder's ID.
	EXPECT_EQ_STR(sfo.GenerateFakeID(Path("C:/PSP/GAME/SuperHaxagon/EBOOT.PBP")), std::string("SUPE01237"));
	EXPECT_EQ_STR(sfo.GenerateFakeID(Path("C:/PSP/GAME/SuperHaxagon/eboot.pbp")), std::string("SUPE01237"));
	EXPECT_EQ_STR(sfo.GenerateFakeID(Path("C:/PSP/GAME/cavestory/EBOOT.PBP")), sfo.GenerateFakeID(Path("C:/PSP/GAME/cavestory")));
	return true;
}

bool TestParsers() {
	const char *macstr = "01:02:03:ff:fe:fd";
	uint8_t mac[6];
	ParseMacAddress(macstr, mac);
	EXPECT_TRUE(mac[0] == 1);
	EXPECT_TRUE(mac[1] == 2);
	EXPECT_TRUE(mac[2] == 3);
	EXPECT_TRUE(mac[3] == 255);
	EXPECT_TRUE(mac[4] == 254);
	EXPECT_TRUE(mac[5] == 253);

	// Group bit set (odd first byte): allowed, but gets a warning.
	EXPECT_TRUE(IsValidMAC(macstr));
	EXPECT_FALSE(IsUsableMAC(macstr));
	EXPECT_FALSE(IsValidMAC("ff:ff:ff:ff:ff:ff"));
	EXPECT_FALSE(IsValidMAC("00:00:00:00:00:00"));
	EXPECT_FALSE(IsValidMAC("00:1d:0d:12:34"));
	EXPECT_TRUE(IsValidMAC("ff:ff:ff:ff:ff:fe"));
	EXPECT_FALSE(IsUsableMAC("ff:ff:ff:ff:ff:ff"));
	EXPECT_FALSE(IsUsableMAC("00:00:00:00:00:00"));
	EXPECT_FALSE(IsUsableMAC("00:1d:0d:12:34"));
	EXPECT_TRUE(IsUsableMAC("00:1d:0d:12:34:56"));
	EXPECT_TRUE(IsUsableMAC("fe:1d:0d:12:34:56"));
	for (int i = 0; i < 1000; i++) {
		std::string rand = CreateRandMAC();
		EXPECT_TRUE(IsUsableMAC(rand));
		ParseMacAddress(rand, mac);
		EXPECT_EQ_INT(mac[0] & 3, 0);
	}
	EXPECT_TRUE(CreateRandMAC() != CreateRandMAC());
	return true;
}

bool TestTruncateCpy() {
	// Normal in-bounds copy.
	char buf[8];
	size_t len = truncate_cpy_len(buf, "abc", 3);
	EXPECT_EQ_INT((int)len, 3);
	EXPECT_TRUE(strcmp(buf, "abc") == 0);

	// Exact fit (source length is Count - 1).
	len = truncate_cpy_len(buf, "abcdefg", 7);
	EXPECT_EQ_INT((int)len, 7);
	EXPECT_TRUE(strcmp(buf, "abcdefg") == 0);

	// Overflow - truncated to Count - 1 chars.
	len = truncate_cpy_len(buf, "abcdefghij", 10);
	EXPECT_EQ_INT((int)len, 7);
	EXPECT_TRUE(strcmp(buf, "abcdefg") == 0);

	// Zero-length source used to underflow to out[-1].
	buf[0] = 'X';
	len = truncate_cpy_len(buf, "", 0);
	EXPECT_EQ_INT((int)len, 0);
	EXPECT_EQ_INT((int)buf[0], 0);

	// Simple concatenation.
	char catBuf[16];
	len = truncate_cat(catBuf, sizeof(catBuf), "abc", 3, "def", 3);
	EXPECT_EQ_INT((int)len, 6);
	EXPECT_TRUE(strcmp(catBuf, "abcdef") == 0);

	// Truncation when the combined length exceeds the buffer.
	len = truncate_cat(catBuf, 8, "abcd", 4, "efghij", 6);
	EXPECT_EQ_INT((int)len, 7);
	EXPECT_TRUE(strcmp(catBuf, "abcdefg") == 0);

	// src1 alone already fills/overflows the buffer.
	len = truncate_cat(catBuf, 4, "abcdefg", 7, "xyz", 3);
	EXPECT_EQ_INT((int)len, 3);
	EXPECT_TRUE(strcmp(catBuf, "abc") == 0);

	// Both empty used to underflow to out[-1].
	catBuf[0] = 'X';
	len = truncate_cat(catBuf, sizeof(catBuf), "", 0, "", 0);
	EXPECT_EQ_INT((int)len, 0);
	EXPECT_EQ_INT((int)catBuf[0], 0);
	return true;
}

bool TestUtf8() {
	// Valid multi-byte UTF-8 (ASCII + 2-byte 'é' + 3-byte '€') round-trips unchanged.
	const std::string valid = "abc \xC3\xA9 \xE2\x82\xAC";
	EXPECT_TRUE(SanitizeUTF8(valid) == valid);

	// u8_nextchar must stop at the end of the buffer instead of reading past a
	// truncated multi-byte sequence (a lead byte with no continuation bytes).
	{
		std::string s = "abc";
		s += (char)0xF4;
		int index = 3;
		int size = (int)s.size();
		uint32_t c = u8_nextchar(s.data(), &index, size);
		EXPECT_EQ_INT(index, size);
		EXPECT_EQ_INT((int)c, 0xF4);
	}

	// A long run of stray continuation bytes must not walk off the end of the
	// internal offsetsFromUTF8 table (used to read arbitrarily far out of bounds).
	{
		std::string s(32, (char)0x80);
		int index = 0;
		int size = (int)s.size();
		uint32_t c = u8_nextchar(s.data(), &index, size);
		EXPECT_TRUE(index > 0 && index <= size);
	}

	// SanitizeUTF8 on a string that ends mid-sequence must not read or write past
	// the buffer, and must preserve the well-formed leading portion.
	{
		std::string truncated = "abc";
		truncated += (char)0xF4;
		std::string sanitized = SanitizeUTF8(truncated);
		EXPECT_TRUE(sanitized.substr(0, 3) == "abc");
	}

	// ConvertUTF8ToJavaModifiedUTF8 must only output valid modified UTF-8, replacing bad bytes.
	{
		const std::string replacement = "\xEF\xBF\xBD";  // U+FFFD
		std::string output;

		// An incomplete trailing sequence.
		ConvertUTF8ToJavaModifiedUTF8(&output, std::string("abc\xF0"));
		EXPECT_TRUE(output == "abc" + replacement);

		// Bad bytes in the middle don't take the rest of the string with them.
		ConvertUTF8ToJavaModifiedUTF8(&output, std::string("a\x80" "b\xC3?\xF0" "cd"));
		EXPECT_TRUE(output == "a" + replacement + "b" + replacement + "?" + replacement + "cd");

		// Valid 2 and 3 byte sequences are copied, NUL becomes C0 80, and a 4 byte one a surrogate pair.
		ConvertUTF8ToJavaModifiedUTF8(&output, std::string("\xC3\xA9\xE2\x82\xAC", 5) + std::string(1, '\0') + "\xF0\x9F\x8E\xAE");
		EXPECT_TRUE(output == std::string("\xC3\xA9\xE2\x82\xAC\xC0\x80\xED\xA0\xBC\xED\xBE\xAE"));
	}

	// ReplaceInvalidUTF8 must always return well-formed UTF-8, keeping the good parts.  This one
	// guards a WebSocket text frame (memory.readString reads arbitrary emulated memory), where a
	// single bad byte getting through disconnects conforming clients.
	{
		const std::string replacement = "\xEF\xBF\xBD";  // U+FFFD

		// Valid input is returned untouched, including 1/2/3/4-byte sequences.
		const std::string allValid = "abc \xC3\xA9 \xE2\x82\xAC \xF0\x9F\x8E\xAE";
		EXPECT_TRUE(ReplaceInvalidUTF8(allValid) == allValid);
		EXPECT_TRUE(ReplaceInvalidUTF8("") == "");

		// Unlike SanitizeUTF8, it keeps going past the bad byte instead of truncating there.
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("ab\xFF" "cd")) == "ab" + replacement + "cd");

		// One replacement per bad byte, and resynchronization on the next valid sequence.
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\x80\x80")) == replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xC3")) == replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xC3?")) == replacement + "?");

		// Sequences that lenient decoders accept but that aren't legal UTF-8: overlong encodings,
		// surrogates, and anything past U+10FFFF.
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xC0\xAF")) == replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xE0\x80\xAF")) == replacement + replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xED\xA0\x80")) == replacement + replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xF4\x90\x80\x80")) == replacement + replacement + replacement + replacement);

		// Whatever the input, the output must itself survive a re-run unchanged - i.e. be valid.
		for (int b = 0; b < 256; ++b) {
			std::string input = "a";
			input += (char)b;
			input += "b";
			const std::string once = ReplaceInvalidUTF8(input);
			EXPECT_TRUE(ReplaceInvalidUTF8(once) == once);
		}
	}

	// Emoji detection, which picks color text rendering.
	EXPECT_TRUE(CodepointIsProbablyEmoji(0x1F41B));  // bug
	EXPECT_TRUE(CodepointIsProbablyEmoji(0x1F1EF));  // regional indicator J
	EXPECT_TRUE(CodepointIsProbablyEmoji(0x231A));  // watch, first BMP range
	EXPECT_TRUE(CodepointIsProbablyEmoji(0x2705));  // check mark button
	EXPECT_TRUE(CodepointIsProbablyEmoji(0x2B55));  // circle, last BMP range
	EXPECT_FALSE(CodepointIsProbablyEmoji('A'));
	EXPECT_FALSE(CodepointIsProbablyEmoji(0x2600));  // sun, text by default
	EXPECT_FALSE(CodepointIsProbablyEmoji(0x2713));  // check mark
	EXPECT_FALSE(CodepointIsProbablyEmoji(0x2B56));
	EXPECT_FALSE(CodepointIsProbablyEmoji(0x20000));  // CJK extension B
	EXPECT_FALSE(CodepointIsProbablyEmoji(0x1D400));  // mathematical bold A
	EXPECT_TRUE(AnyEmojiInString("Hi \xF0\x9F\x90\x9B", 7));
	EXPECT_TRUE(AnyEmojiInString("\xE2\x98\x80\xEF\xB8\x8F", 6));  // sun + U+FE0F
	EXPECT_FALSE(AnyEmojiInString("\xE2\x98\x80 sun", 7));
	EXPECT_FALSE(AnyEmojiInString("\xF0\xA0\x80\x80", 4));  // CJK extension B

	// Search ignores case in Latin, Greek and Cyrillic text.
	static const uint32_t casePairs[][2] = {
		{ 'A', 'a' }, { 0xFF21, 'a' }, { 0xC9, 0xE9 }, { 0x141, 0x142 }, { 0x17D, 0x17E }, { 0x1EC6, 0x1EC7 },
		{ 0x130, 'i' }, { 'I', 0x131 },  // Turkish dotted I and dotless i
		{ 0x388, 0x3AD }, { 0x3A3, 0x3C3 }, { 0x3A3, 0x3C2 },  // Greek, with both small sigmas
		{ 0x401, 0x451 }, { 0x42F, 0x44F },  // Cyrillic
	};
	for (const auto &pair : casePairs) {
		EXPECT_TRUE(NormalizeForSearch(CodepointToUTF8(pair[0])) == NormalizeForSearch(CodepointToUTF8(pair[1])));
	}
	EXPECT_FALSE(NormalizeForSearch("\xC3\x97") == NormalizeForSearch("\xC3\xB7"));  // multiplication and division signs

	return true;
}

bool TestTextDecoders() {
	{
		const char16_t pair[] = { 0xD83C, 0xDFAE, 0 };
		UTF16LE utf(pair);
		EXPECT_EQ_HEX((uint32_t)utf.next(), 0x1F3AEu);
		EXPECT_TRUE(utf.end());
	}

	// An unpaired surrogate is invalid on its own, and decoding carries on after it.
	{
		const char16_t highThenA[] = { 0xD800, 'A', 0 };
		UTF16LE utf(highThenA);
		EXPECT_TRUE(utf.next() == UTF16LE::INVALID);
		EXPECT_EQ_HEX((uint32_t)utf.next(), (uint32_t)'A');
		EXPECT_TRUE(utf.end());

		const char16_t lowThenA[] = { 0xDC00, 'A', 0 };
		UTF16LE utf2(lowThenA);
		EXPECT_TRUE(utf2.next() == UTF16LE::INVALID);
		EXPECT_EQ_HEX((uint32_t)utf2.next(), (uint32_t)'A');
	}

	// A high surrogate right before the terminator must not consume it.
	{
		const char16_t highAtEnd[] = { 0xD800, 0, 'A', 0 };
		UTF16LE utf(highAtEnd);
		EXPECT_TRUE(utf.next() == UTF16LE::INVALID);
		EXPECT_EQ_INT(utf.shortIndex(), 1);
		EXPECT_TRUE(utf.end());
	}

	{
		ShiftJIS sjis("A\xA1\x82\xA0");
		EXPECT_EQ_HEX(sjis.next(), 0x41u);
		EXPECT_EQ_HEX(sjis.next(), 0xA1u);
		EXPECT_EQ_HEX(sjis.next(), 0x2422u);
		EXPECT_TRUE(sjis.end());
	}

	// Lead bytes that encode nothing.
	for (const char *bad : { "\x80", "\xA0", "\xFD", "\xFE", "\xFF" }) {
		ShiftJIS sjis(bad);
		EXPECT_TRUE(sjis.next() == ShiftJIS::INVALID);
		EXPECT_EQ_INT(sjis.byteIndex(), 1);
	}

	return true;
}

// PointerWrap is the savestate serializer. The same DoState() code runs in MEASURE, WRITE and READ
// mode, so mistakes here don't show up as compile errors - they show up as savestates that don't
// load, or worse. Everything read back came off disk and is therefore attacker-controllable, so the
// corrupt-input cases below matter as much as the round trips.

struct SerializerPOD {
	u32 a;
	s16 b;
	u8 c;
	float d;
};

// Held by pointer in a map below, the way a lot of HLE state is (sceMpeg's contexts, sceFont's
// fonts, sceKernelThread's pending calls, ...).
struct SerializerTestObj {
	u32 value = 0;
	void DoState(PointerWrap &p) {
		Do(p, value);
	}
};

// Shaped like real DoState() code: a versioned section, a few fields, and one field that only
// exists from version 2 on. Set version to 1 before serializing to produce an old-format buffer.
struct SerializerTestState {
	int version = 2;
	u32 a = 0;
	std::string name;
	std::vector<u32> values;
	int addedInV2 = 0;

	void DoState(PointerWrap &p) {
		PointerWrapSection s = p.Section("TestState", 1, version);
		if (!s)
			return;
		Do(p, a);
		Do(p, name);
		Do(p, values);
		if (s >= 2)
			Do(p, addedInV2);
	}
};

// Measures, then rewinds into a buffer of exactly the measured size - the same sequence
// CChunkFileReader::MeasureAndSavePtr() uses, so the measure-vs-write checkpoint machinery gets
// exercised as well. Returns false if either pass reported an error or the two disagreed.
template <class Func>
static bool SerializerWrite(std::vector<u8> *out, Func f) {
	u8 *ptr = nullptr;
	PointerWrap p(&ptr, PointerWrap::MODE_MEASURE);
	f(p);
	if (p.Failed())
		return false;
	// Fill with junk so a field the write pass forgets shows up as garbage rather than zero.
	out->assign(p.Offset(), 0xCD);
	p.RewindForWrite(out->empty() ? nullptr : &(*out)[0]);
	f(p);
	return p.CheckAfterWrite() && !p.Failed();
}

// Reads out of a copy of the buffer with the read end set, which is what LoadPtr() does and what
// all the bounds checks depend on.
template <class Func>
static PointerWrap::Error SerializerRead(const std::vector<u8> &buf, Func f) {
	std::vector<u8> copy = buf;
	u8 *ptr = copy.empty() ? nullptr : &copy[0];
	PointerWrap p(&ptr, PointerWrap::MODE_READ);
	if (!copy.empty())
		p.SetReadEnd(&copy[0] + copy.size());
	f(p);
	return p.error;
}

// A buffer whose first four bytes are a length/count field, for feeding hand-corrupted values in.
static std::vector<u8> SerializerBufferWithCount(int count, size_t totalSize) {
	std::vector<u8> buf(totalSize < sizeof(int) ? sizeof(int) : totalSize, 0);
	memcpy(&buf[0], &count, sizeof(int));
	return buf;
}

// Two action types, for picking a pending action's type from a savestate by its section name.
struct SerializerTestActionA : public PSPAction {
	static PSPAction *Create() { return new SerializerTestActionA(); }
	void run(MipsCall &call) override {}
	void DoState(PointerWrap &p) override {
		auto s = p.Section("TestActionA", 1);
		if (!s)
			return;
		Do(p, value);
	}
	u32 value = 0;
};

struct SerializerTestActionB : public PSPAction {
	static PSPAction *Create() { return new SerializerTestActionB(); }
	void run(MipsCall &call) override {}
	void DoState(PointerWrap &p) override {
		auto s = p.Section("TestActionB", 1);
		if (!s)
			return;
		Do(p, value);
	}
	u32 value = 0;
};

static bool TestSavestateActionTypes() {
	const int typeA = __KernelRegisterActionType(&SerializerTestActionA::Create);
	const int typeB = __KernelRegisterActionType(&SerializerTestActionB::Create);

	SerializerTestActionB saved;
	saved.value = 1234;
	std::vector<u8> buf;
	EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { saved.DoState(p); }));

	// The saved type ID is the one this session numbers B with: nothing changes.
	PSPAction *action = __KernelCreateActionForState(typeB, buf.data());
	EXPECT_TRUE(action != nullptr && action->actionTypeID == typeB);
	delete action;

	// The saved ID is A's here, as when a version numbered the types differently: the section name picks B.
	action = __KernelCreateActionForState(typeA, buf.data());
	EXPECT_TRUE(action != nullptr && action->actionTypeID == typeB);
	if (action) {
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { action->DoState(p); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_INT((int)((SerializerTestActionB *)action)->value, 1234);
	}
	delete action;

	// No type has the section: the saved ID is used, as before.
	std::vector<u8> other;
	SerializerTestState unknown;
	EXPECT_TRUE(SerializerWrite(&other, [&](PointerWrap &p) { unknown.DoState(p); }));
	action = __KernelCreateActionForState(typeA, other.data());
	EXPECT_TRUE(action != nullptr && action->actionTypeID == typeA);
	delete action;
	return true;
}

bool TestSerializer() {
	if (!TestSavestateActionTypes()) {
		return false;
	}

	// Plain values and PODs survive a measure/write/read round trip, and the measure pass agrees
	// with the write pass about the size.
	{
		SerializerPOD pod{ 0x12345678, -1234, 0xAB, 1.5f };
		u32 plain = 0xDEADBEEF;
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, plain);
			Do(p, pod);
		}));
		EXPECT_EQ_INT((int)buf.size(), (int)(sizeof(u32) + sizeof(SerializerPOD)));

		u32 outPlain = 0;
		SerializerPOD outPod{};
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outPlain);
			Do(p, outPod);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_HEX(outPlain, plain);
		EXPECT_EQ_HEX(outPod.a, pod.a);
		EXPECT_EQ_INT(outPod.b, pod.b);
		EXPECT_EQ_INT(outPod.c, pod.c);
		EXPECT_EQ_FLOAT(outPod.d, pod.d);
	}

	// Strings, including the empty one and one with an embedded NUL - the length is serialized
	// separately, so the NUL shouldn't truncate anything.
	{
		std::string empty;
		std::string normal = "hello savestate";
		std::string embedded("a\0b", 3);
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, empty);
			Do(p, normal);
			Do(p, embedded);
		}));

		std::string outEmpty = "junk", outNormal, outEmbedded;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outEmpty);
			Do(p, outNormal);
			Do(p, outEmbedded);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_TRUE(outEmpty.empty());
		EXPECT_EQ_STR(outNormal, normal);
		EXPECT_EQ_INT((int)outEmbedded.size(), 3);
		EXPECT_TRUE(outEmbedded == embedded);
	}

	// The containers that DoState() code actually uses.
	{
		std::vector<u32> vec{ 1, 2, 3, 0xFFFFFFFF };
		std::vector<std::string> strs{ "one", "", "three" };
		std::map<u32, u32> map{ { 5, 50 }, { 1, 10 }, { 9, 90 } };
		std::set<u32> set{ 7, 3, 11 };
		std::list<u32> list{ 4, 5, 6 };
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, vec);
			Do(p, strs);
			Do(p, map);
			Do(p, set);
			Do(p, list);
		}));

		// Deliberately non-empty to start with, so a load that forgets to clear shows up.
		std::vector<u32> outVec{ 99, 99 };
		std::vector<std::string> outStrs{ "junk" };
		std::map<u32, u32> outMap{ { 123, 456 } };
		std::set<u32> outSet{ 123 };
		std::list<u32> outList{ 99 };
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outVec);
			Do(p, outStrs);
			Do(p, outMap);
			Do(p, outSet);
			Do(p, outList);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_TRUE(outVec == vec);
		EXPECT_TRUE(outStrs == strs);
		EXPECT_TRUE(outMap == map);
		EXPECT_TRUE(outSet == set);
		EXPECT_TRUE(outList == list);
	}

	// Sections: a matching title and an acceptable version give a usable section, and the marker
	// the section destructor writes lines up on read.
	{
		SerializerTestState state;
		state.a = 0x1234;
		state.name = "statename";
		state.values = { 10, 20 };
		state.addedInV2 = 77;
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { state.DoState(p); }));

		SerializerTestState out;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { out.DoState(p); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_HEX(out.a, state.a);
		EXPECT_EQ_STR(out.name, state.name);
		EXPECT_TRUE(out.values == state.values);
		EXPECT_EQ_INT(out.addedInV2, state.addedInV2);

		// A section written by a newer build than we understand must be refused, not
		// misinterpreted - this is what stops a future savestate from being read as garbage.
		bool sectionUsable = true;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			PointerWrapSection s = p.Section("TestState", 1, 1);
			sectionUsable = (bool)s;
		}), (int)PointerWrap::ERROR_FAILURE);
		EXPECT_FALSE(sectionUsable);

		// So must a different section title where we expected this one.
		sectionUsable = true;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			PointerWrapSection s = p.Section("SomethingElse", 1, 2);
			sectionUsable = (bool)s;
		}), (int)PointerWrap::ERROR_FAILURE);
		EXPECT_FALSE(sectionUsable);
	}

	// The backwards compatibility mechanism itself: a version 1 buffer read by version 2 code
	// yields a version 1 section, and the field that didn't exist yet keeps its default.
	{
		SerializerTestState old;
		old.version = 1;
		old.a = 0xAAAA;
		old.name = "old";
		old.values = { 1 };
		old.addedInV2 = 12345;  // Not written at version 1.
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { old.DoState(p); }));

		SerializerTestState out;  // version 2, addedInV2 defaults to 0
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { out.DoState(p); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_HEX(out.a, old.a);
		EXPECT_EQ_STR(out.name, old.name);
		EXPECT_EQ_INT(out.addedInV2, 0);
	}

	// A truncated savestate has to fail cleanly at every possible cut point rather than read past
	// the end of the buffer. This is the case a corrupt file on disk actually produces.
	{
		SerializerTestState state;
		state.a = 0x5555;
		state.name = "truncate me";
		state.values = { 1, 2, 3, 4, 5 };
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { state.DoState(p); }));

		for (size_t cut = 1; cut < buf.size(); ++cut) {
			std::vector<u8> truncated(buf.begin(), buf.begin() + cut);
			SerializerTestState out;
			const PointerWrap::Error err = SerializerRead(truncated, [&](PointerWrap &p) { out.DoState(p); });
			if (err != PointerWrap::ERROR_FAILURE) {
				printf("Truncating to %d of %d bytes was accepted\n", (int)cut, (int)buf.size());
				return false;
			}
		}
	}

	// Hand-corrupted counts and lengths. In each case there is nowhere near enough buffer left for
	// what the header claims, so the load must be refused before anything is allocated or copied.
	{
		// A vector claiming four billion elements.
		{
			std::vector<u8> buf = SerializerBufferWithCount((int)0xFFFFFFFF, 64);
			std::vector<u32> out;
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, out); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_TRUE(out.empty());
		}
		// A map, a set and a list claiming the same.
		{
			std::vector<u8> buf = SerializerBufferWithCount((int)0xFFFFFFFF, 64);
			std::map<u32, u32> outMap;
			std::set<u32> outSet;
			std::list<u32> outList;
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outMap); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outSet); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outList); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_TRUE(outMap.empty());
			EXPECT_TRUE(outSet.empty());
			EXPECT_TRUE(outList.empty());
		}
		// Strings: negative, absurd, zero (there is always at least a NUL byte), and merely longer
		// than what's left in the buffer.
		{
			const int lengths[] = { -1, 0x7FFFFFFF, 0, 1000 };
			for (size_t i = 0; i < ARRAY_SIZE(lengths); ++i) {
				std::vector<u8> buf = SerializerBufferWithCount(lengths[i], 64);
				std::string out = "untouched";
				const PointerWrap::Error err = SerializerRead(buf, [&](PointerWrap &p) { Do(p, out); });
				if (err != PointerWrap::ERROR_FAILURE) {
					printf("String length %d was accepted\n", lengths[i]);
					return false;
				}
			}
		}
		// u16strings are measured in bytes, so on top of the above they can also claim a length
		// that isn't a whole number of characters.
		{
			const int lengths[] = { -1, 0x7FFFFFFF, 0, 1, 3, 1000 };
			for (size_t i = 0; i < ARRAY_SIZE(lengths); ++i) {
				std::vector<u8> buf = SerializerBufferWithCount(lengths[i], 64);
				std::u16string out = u"untouched";
				const PointerWrap::Error err = SerializerRead(buf, [&](PointerWrap &p) { Do(p, out); });
				if (err != PointerWrap::ERROR_FAILURE) {
					printf("u16string byte length %d was accepted\n", lengths[i]);
					return false;
				}
			}
		}
	}

	// Maps of pointers, which is how most HLE contexts are savestated. Loading deletes whatever
	// was in the map before reading the new contents, so bailing out on a corrupt count must not
	// leave the freed pointers behind - the next access to them, or the destructor, would be a
	// use-after-free.
	{
		std::map<u32, SerializerTestObj *> ptrMap;
		ptrMap[1] = new SerializerTestObj();
		ptrMap[1]->value = 0x1111;
		ptrMap[7] = new SerializerTestObj();
		ptrMap[7]->value = 0x7777;
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { Do(p, ptrMap); }));

		std::map<u32, SerializerTestObj *> outMap;
		outMap[99] = new SerializerTestObj();
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outMap); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_INT((int)outMap.size(), 2);
		EXPECT_EQ_HEX(outMap[1]->value, (u32)0x1111);
		EXPECT_EQ_HEX(outMap[7]->value, (u32)0x7777);

		std::vector<u8> badBuf = SerializerBufferWithCount((int)0xFFFFFFFF, 64);
		EXPECT_EQ_INT((int)SerializerRead(badBuf, [&](PointerWrap &p) { Do(p, outMap); }), (int)PointerWrap::ERROR_FAILURE);
		const bool leftDangling = !outMap.empty();
		outMap.clear();  // Must not delete these - the loader already did.
		EXPECT_FALSE(leftDangling);

		for (const std::pair<const u32, SerializerTestObj *> &entry : ptrMap)
			delete entry.second;
	}

	// Valid u16strings still round trip, including the empty one.
	{
		std::u16string empty;
		std::u16string text = u"unicode";
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, empty);
			Do(p, text);
		}));
		std::u16string outEmpty = u"junk", outText;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outEmpty);
			Do(p, outText);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_TRUE(outEmpty.empty());
		EXPECT_TRUE(outText == text);
	}

	// Once a failure is latched the serializer drops to MODE_NOOP and stops touching the caller's
	// data, so the rest of a broken savestate can be walked without doing damage. A warning, on the
	// other hand, must not stop anything.
	{
		std::vector<u8> buf = SerializerBufferWithCount(-1, 64);
		u32 shouldBeUntouched = 0x11111111;
		std::string alsoUntouched = "keepme";
		bool wentNoop = false;
		const PointerWrap::Error err = SerializerRead(buf, [&](PointerWrap &p) {
			std::string bad;
			Do(p, bad);  // fails: negative length
			wentNoop = p.mode == PointerWrap::MODE_NOOP;
			Do(p, shouldBeUntouched);
			Do(p, alsoUntouched);
		});
		EXPECT_EQ_INT((int)err, (int)PointerWrap::ERROR_FAILURE);
		EXPECT_TRUE(wentNoop);
		EXPECT_EQ_HEX(shouldBeUntouched, (u32)0x11111111);
		EXPECT_EQ_STR(alsoUntouched, std::string("keepme"));

		u8 *ptr = &buf[0];
		PointerWrap p(&ptr, PointerWrap::MODE_READ);
		p.SetError(PointerWrap::ERROR_WARNING);
		EXPECT_FALSE(p.Failed());
		EXPECT_EQ_INT((int)p.mode, (int)PointerWrap::MODE_READ);
	}

	// A marker that doesn't match means the writer and reader disagree about the layout, which has
	// to be a hard failure - carrying on would read every following field from the wrong offset.
	{
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { p.DoMarker("Thing", 0x1234); }));
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { p.DoMarker("Thing", 0x1234); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { p.DoMarker("Thing", 0x4321); }), (int)PointerWrap::ERROR_FAILURE);
	}

	// The measure pass and the write pass have to visit the same sections at the same offsets;
	// CheckAfterWrite() exists to catch DoState() code whose behaviour depends on something that
	// changed in between. Fake exactly that and make sure it's noticed rather than silently
	// producing a savestate that can't be loaded.
	{
		int pass = 0;
		std::vector<u8> buf;
		EXPECT_FALSE(SerializerWrite(&buf, [&](PointerWrap &p) {
			u32 v = 0;
			PointerWrapSection s = p.Section(pass++ == 0 ? "SectionA" : "SectionB", 1);
			if (s)
				Do(p, v);
		}));
	}

	return true;
}

bool TestLogFileOpen() {
	// Creating the log file's folder logs, which used to deadlock on the log file lock.
	const Path dir = UnitTestTempPath("unittest_log_file");
	File::DeleteDirRecursively(dir);
	const Path logPath = dir / "sub" / "log.txt";

	const LogOutput outputs = g_logManager.GetOutputsEnabled();
	const LogLevel ioLevel = g_logManager.GetLogLevel(Log::IO);
	const bool ioEnabled = g_logManager.GetLogChannel(Log::IO)->enabled;
	g_logManager.SetLogLevel(Log::IO, LogLevel::LVERBOSE);
	g_logManager.SetEnabled(Log::IO, true);

	g_logManager.SetFileLogPath(logPath);
	g_logManager.EnableOutput(LogOutput::File);
	INFO_LOG(Log::IO, "Log file test");
	bool exists = File::Exists(logPath);

	g_logManager.SetOutputsEnabled(outputs);
	g_logManager.SetFileLogPath(Path());
	g_logManager.SetLogLevel(Log::IO, ioLevel);
	g_logManager.SetEnabled(Log::IO, ioEnabled);
	File::DeleteDirRecursively(dir);

	EXPECT_TRUE(exists);
	return true;
}

bool TestMemBlockInfoSaveState() {
	MemBlockInfoInit();
	MemBlockOverrideDetailed();

	// Split the single initial slab (which spans the whole address space) into several
	// pieces, so the savestate has more than just the first slab.
	NotifyMemInfo(MemBlockFlags::ALLOC, 0x08800000, 0x1000, "InitialTag", 10);
	NotifyMemInfo(MemBlockFlags::ALLOC, 0x08810000, 0x1000, "SecondTag", 9);
	// FindMemInfo flushes pending notifications into the actual slab maps.
	FindMemInfo(0x08800000, 0x20000);

	// Round-trip through the savestate serializer.  This used to leave every slab but
	// the first with an uninitialized tagLen, which MemSlabMap::Split() would later use
	// as an unbounded memcpy length into a fixed 128 byte buffer, corrupting the heap.
	uint8_t *measurePtr = nullptr;
	PointerWrap pm(&measurePtr, PointerWrap::MODE_MEASURE);
	MemBlockInfoDoState(pm);
	size_t stateSize = (size_t)measurePtr;
	EXPECT_TRUE(stateSize > 0);

	std::vector<uint8_t> buffer(stateSize);
	uint8_t *writePtr = &buffer[0];
	PointerWrap pw(&writePtr, PointerWrap::MODE_WRITE);
	MemBlockInfoDoState(pw);

	uint8_t *readPtr = &buffer[0];
	PointerWrap pr(&readPtr, PointerWrap::MODE_READ);
	MemBlockInfoDoState(pr);

	// Force a split on a slab that was just loaded from the savestate - this is what used
	// to corrupt the heap (or crash outright) before the fix.
	NotifyMemInfo(MemBlockFlags::ALLOC, 0x08800100, 0x10, "SplitTag", 8);
	auto results = FindMemInfo(0x08800000, 0x20000);
	EXPECT_TRUE(!results.empty());

	MemBlockReleaseDetailed();
	MemBlockInfoShutdown();
	return true;
}

bool TestMemBlockInfoRangeWrap() {
	MemBlockInfoInit();
	MemBlockOverrideDetailed();

	// Sizes come from the game. One that wraps around 32 bits used to leave a slab that ends
	// before it starts, hidden from lookups, and later marks crashed on it.
	NotifyMemInfo(MemBlockFlags::WRITE, 0x08800800, 0xFFFFF000, "Wrap", 4);
	NotifyMemInfo(MemBlockFlags::WRITE, 0x3FFFF000, 0x2000, "PastEnd", 7);

	auto findWrite = [](uint32_t addr, const char *tag) {
		std::vector<MemBlockInfo> results = FindMemInfoByFlag(MemBlockFlags::WRITE, addr, 1);
		return results.size() == 1 && results[0].tag == tag && results[0].start + results[0].size > results[0].start;
	};
	EXPECT_TRUE(findWrite(0x08800800, "Wrap"));
	EXPECT_TRUE(findWrite(0x20000000, "Wrap"));
	EXPECT_TRUE(findWrite(0x3FFFFFFF, "PastEnd"));

	// Splitting the clamped slab again works too.
	NotifyMemInfo(MemBlockFlags::WRITE, 0x08900000, 0x1000, "Inside", 6);
	EXPECT_TRUE(findWrite(0x08900000, "Inside"));
	EXPECT_TRUE(findWrite(0x08901000, "Wrap"));

	MemBlockReleaseDetailed();
	MemBlockInfoShutdown();
	return true;
}

// Covers BreakpointManager::ChangeBreakPointAddress(), which the ImDebugger uses to relocate a
// breakpoint the user is editing. Only the pure bookkeeping is exercised here - there's no JIT in
// this build, so the cache invalidation it also does is a no-op.
bool TestBreakpoints() {
	const u32 kAddrA = 0x08804000;
	const u32 kAddrB = 0x08804100;
	const u32 kAddrC = 0x08804200;

	g_breakpoints.AddBreakPoint(kAddrA);
	g_breakpoints.ChangeBreakPoint(kAddrA, BreakAction(BREAK_ACTION_PAUSE | BREAK_ACTION_LOG));
	// Pretend it tripped a few times, so the reset below is actually testing something.
	g_breakpoints.GetBreakpointRefs()[0].numHits = 7;

	// A plain move: gone from the old address, present at the new one, action carried over, and the
	// hit count (which belonged to the old address) reset.
	EXPECT_TRUE(g_breakpoints.ChangeBreakPointAddress(kAddrA, kAddrB));
	EXPECT_FALSE(g_breakpoints.IsAddressBreakPoint(kAddrA));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrB));
	{
		std::vector<BreakPoint> bps = g_breakpoints.GetBreakpoints();
		EXPECT_EQ_INT((int)bps.size(), 1);
		EXPECT_EQ_INT((int)bps[0].action, (int)(BREAK_ACTION_PAUSE | BREAK_ACTION_LOG));
		EXPECT_EQ_INT((int)bps[0].numHits, 0);
	}

	// Moving onto an address that already has a breakpoint must be refused rather than creating a
	// duplicate - FindBreakpoint() only ever returns one entry per address, so the other would be
	// silently dead. Neither breakpoint should move.
	g_breakpoints.AddBreakPoint(kAddrC);
	EXPECT_FALSE(g_breakpoints.ChangeBreakPointAddress(kAddrB, kAddrC));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrB));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrC));
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 2);

	// Nothing to move.
	EXPECT_FALSE(g_breakpoints.ChangeBreakPointAddress(kAddrA, 0x08804300));
	EXPECT_FALSE(g_breakpoints.IsAddressBreakPoint(0x08804300));

	// Moving somewhere it already is succeeds and does nothing.
	EXPECT_TRUE(g_breakpoints.ChangeBreakPointAddress(kAddrB, kAddrB));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrB));
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 2);

	g_breakpoints.RemoveBreakPoint(kAddrB);
	g_breakpoints.RemoveBreakPoint(kAddrC);
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 0);
	return true;
}

// The one-shot breakpoint behind step-over/step-out/run-until. It deliberately lives outside the
// user's breakpoint list, so the two must not be able to see or clobber each other.
bool TestTempBreakpoints() {
	const u32 kAddrA = 0x08804000;
	const u32 kAddrB = 0x08804100;

	// ExecBreakPoint's log path asks the symbol map to describe the address, and the unit test
	// build leaves g_symbolMap null (the emulator always creates one at boot).
	SymbolMap symbolMap;
	g_symbolMap = &symbolMap;

	g_breakpoints.SetTempBreakPoint(kAddrA);
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	// Invisible to the user's list, but the interpreter and JIT still have to check the address.
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 0);
	EXPECT_FALSE(g_breakpoints.IsAddressBreakPoint(kAddrA));
	EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(kAddrA));
	EXPECT_TRUE(g_breakpoints.RangeContainsBreakPoint(kAddrA - 4, 16));
	// This one is the trap: with no user breakpoints at all, the run loops and the JIT skip
	// breakpoint checking entirely unless HasBreakPoints() accounts for the temporary one.
	EXPECT_TRUE(g_breakpoints.HasBreakPoints());

	// Only one at a time - a second request replaces rather than accumulating.
	g_breakpoints.SetTempBreakPoint(kAddrB);
	EXPECT_FALSE(g_breakpoints.NeedsBreakCheckAt(kAddrA));
	EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(kAddrB));

	// A log-only user breakpoint at the same address is the case that used to break stepping: the
	// user breakpoint must log without stopping, and the pending step must still complete.
	g_breakpoints.AddBreakPoint(kAddrB);
	g_breakpoints.ChangeBreakPoint(kAddrB, BREAK_ACTION_LOG);
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	{
		std::vector<BreakPoint> bps = g_breakpoints.GetBreakpoints();
		EXPECT_EQ_INT((int)bps.size(), 1);
		EXPECT_EQ_INT((int)bps[0].action, (int)BREAK_ACTION_LOG);
	}
	{
		// Both fire: the log from the user breakpoint, the pause from the temporary one.
		BreakAction action = g_breakpoints.ExecBreakPoint(kAddrB);
		EXPECT_TRUE((action & BREAK_ACTION_LOG) != 0);
		EXPECT_TRUE((action & BREAK_ACTION_PAUSE) != 0);
		EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints()[0].numHits, 1);
	}

	// Removing the user breakpoint must not take the temporary one with it, and vice versa.
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	g_breakpoints.RemoveBreakPoint(kAddrB);
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 0);
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(kAddrB));

	g_breakpoints.ClearTempBreakPoint();
	EXPECT_FALSE(g_breakpoints.HasTempBreakPoint());
	EXPECT_FALSE(g_breakpoints.NeedsBreakCheckAt(kAddrB));
	EXPECT_FALSE(g_breakpoints.HasBreakPoints());

	// A user breakpoint alone still behaves normally after all that.
	g_breakpoints.AddBreakPoint(kAddrA);
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrA));
	EXPECT_TRUE((g_breakpoints.ExecBreakPoint(kAddrA) & BREAK_ACTION_PAUSE) != 0);
	g_breakpoints.RemoveBreakPoint(kAddrA);
	EXPECT_FALSE(g_breakpoints.HasBreakPoints());

	// Resuming from a breakpoint must not pause there again, and must not report it again if it's
	// the one that stopped us. A breakpoint we merely stepped onto still has to log and count.
	// Nothing retires an instruction here unless we move downcount, so the ticks stay put.
	{
		auto hitsAt = [](u32 addr) -> int {
			for (const BreakPoint &bp : g_breakpoints.GetBreakpoints()) {
				if (bp.addr == addr)
					return (int)bp.numHits;
			}
			return -1;
		};

		g_breakpoints.ClearSkipFirst();
		g_breakpoints.AddBreakPoint(kAddrA);
		g_breakpoints.AddBreakPoint(kAddrB);

		EXPECT_TRUE((g_breakpoints.ExecBreakPoint(kAddrA) & BREAK_ACTION_PAUSE) != 0);
		EXPECT_EQ_INT(hitsAt(kAddrA), 1);

		// Resuming off it. A step-over sets the skip twice for one resume, and that must not lose it.
		g_breakpoints.SetSkipFirst(kAddrA);
		g_breakpoints.SetSkipFirst(kAddrA);
		EXPECT_EQ_INT((int)g_breakpoints.ExecBreakPoint(kAddrA), (int)BREAK_ACTION_NONE);
		EXPECT_EQ_INT(hitsAt(kAddrA), 1);

		// Stepped onto B, never reported there: it logs and counts, only the pause is dropped.
		g_breakpoints.SetSkipFirst(kAddrB);
		EXPECT_EQ_INT((int)(g_breakpoints.ExecBreakPoint(kAddrB) & BREAK_ACTION_PAUSE), 0);
		EXPECT_EQ_INT(hitsAt(kAddrB), 1);

		// An unrelated address still pauses and reports.
		EXPECT_TRUE((g_breakpoints.ExecBreakPoint(kAddrA) & BREAK_ACTION_PAUSE) != 0);
		EXPECT_EQ_INT(hitsAt(kAddrA), 2);

		// Step off A, which runs it, and land on A again (a one-instruction loop). That's a new
		// execution, which nothing has reported yet.
		g_breakpoints.SetSkipFirst(kAddrA);
		EXPECT_EQ_INT((int)g_breakpoints.ExecBreakPoint(kAddrA), (int)BREAK_ACTION_NONE);
		currentMIPS->downcount -= 1;
		g_breakpoints.SetSkipFirst(kAddrA);
		EXPECT_EQ_INT((int)(g_breakpoints.ExecBreakPoint(kAddrA) & BREAK_ACTION_PAUSE), 0);
		EXPECT_EQ_INT(hitsAt(kAddrA), 3);
		currentMIPS->downcount += 1;

		g_breakpoints.ClearSkipFirst();
		g_breakpoints.RemoveBreakPoint(kAddrA);
		g_breakpoints.RemoveBreakPoint(kAddrB);
	}

	g_symbolMap = nullptr;
	return true;
}

// BlockAllocator backs sceKernelAllocPartitionMemory and friends. It's pure address bookkeeping -
// no real memory involved - which makes it cheap to check hard: after any sequence of operations
// the blocks must still tile the range exactly, and the free-space accessors must match reality.

// Rebuilds the block list through the public accessors and checks it tiles [start, start+size)
// with no gaps, overlaps or strays, then cross-checks GetTotalFreeBytes/GetLargestFreeBlockSize
// against what is actually in the list.
static bool ValidateAllocator(BlockAllocator &a, u32 rangeStart, u32 rangeSize) {
	u32 addr = rangeStart;
	u32 totalFree = 0;
	u32 largestFree = 0;
	int guard = 0;
	while (addr < rangeStart + rangeSize) {
		const u32 blockStart = a.GetBlockStartFromAddress(addr);
		const u32 blockSize = a.GetBlockSizeFromAddress(addr);
		if (blockStart != addr)
			return false;  // a gap, or the block misreports where it starts
		if (blockSize == 0 || blockSize == (u32)-1)
			return false;
		if ((u64)blockStart + blockSize > (u64)rangeStart + rangeSize)
			return false;  // runs off the end of the range
		if (a.IsBlockFree(addr)) {
			totalFree += blockSize;
			if (blockSize > largestFree)
				largestFree = blockSize;
		}
		addr += blockSize;
		if (++guard > 200000)
			return false;  // cycle in the list
	}
	if (addr != rangeStart + rangeSize)
		return false;  // last block overshot the end
	if (a.GetTotalFreeBytes() != totalFree)
		return false;
	if (a.GetLargestFreeBlockSize() != largestFree)
		return false;
	return true;
}

// Writes one allocator's state and reads it back into another, the way a savestate does.
// Returns false if either direction reported an error.
static bool SaveLoadAllocator(BlockAllocator &from, BlockAllocator &to) {
	std::vector<u8> buffer(64 * 1024);
	u8 *writePtr = buffer.data();
	PointerWrap pw(&writePtr, PointerWrap::MODE_WRITE);
	from.DoState(pw);
	if (pw.Failed())
		return false;
	const size_t written = (size_t)(writePtr - buffer.data());

	u8 *readPtr = buffer.data();
	PointerWrap pr(&readPtr, PointerWrap::MODE_READ);
	pr.SetReadEnd(buffer.data() + written);
	to.DoState(pr);
	if (pr.Failed())
		return false;
	// Both sides must have walked exactly the same number of bytes.
	return (size_t)(readPtr - buffer.data()) == written;
}

bool TestBlockAllocator() {
	const u32 kStart = 0x08800000;
	const u32 kSize = 0x00100000;  // 1MB
	const u32 kGrain = 256;

	// A fresh allocator is one free block covering everything.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(a.IsBlockFree(kStart));
	}

	// Bottom-up allocation starts at the bottom; top-down ends at the top.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);

		u32 sizeA = 0x1000;
		const u32 addrA = a.Alloc(sizeA, false, "bottom");
		EXPECT_EQ_INT((int)addrA, (int)kStart);
		EXPECT_FALSE(a.IsBlockFree(addrA));

		u32 sizeB = 0x1000;
		const u32 addrB = a.Alloc(sizeB, true, "top");
		EXPECT_EQ_INT((int)(addrB + sizeB), (int)(kStart + kSize));
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)(kSize - sizeA - sizeB));

		EXPECT_TRUE(a.Free(addrA));
		EXPECT_TRUE(a.Free(addrB));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Sizes are rounded up to the grain, and the caller is told about it.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 size = 1;
		const u32 addr = a.Alloc(size, false, "tiny");
		EXPECT_FALSE(addr == (u32)-1);
		EXPECT_EQ_INT((int)size, (int)kGrain);
		EXPECT_EQ_INT((int)a.GetBlockSizeFromAddress(addr), (int)kGrain);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Nonsense sizes are refused rather than wrapping into something huge.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 zero = 0;
		EXPECT_EQ_INT((int)a.Alloc(zero, false, "zero"), -1);
		u32 huge = kSize + 1;
		EXPECT_EQ_INT((int)a.Alloc(huge, false, "huge"), -1);
		// A failed allocation must not have disturbed anything.
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Freeing the middle of three leaves a hole; freeing its neighbours merges it all back.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 s1 = 0x10000, s2 = 0x10000, s3 = 0x10000;
		const u32 a1 = a.Alloc(s1, false, "1");
		const u32 a2 = a.Alloc(s2, false, "2");
		const u32 a3 = a.Alloc(s3, false, "3");
		EXPECT_TRUE(a1 < a2 && a2 < a3);

		EXPECT_TRUE(a.Free(a2));
		EXPECT_TRUE(a.IsBlockFree(a2));
		EXPECT_EQ_INT((int)a.GetBlockSizeFromAddress(a2), (int)s2);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_TRUE(a.Free(a1));
		// a1 and a2 are adjacent and both free now, so they must have become one block.
		EXPECT_EQ_INT((int)a.GetBlockStartFromAddress(a2), (int)a1);
		EXPECT_EQ_INT((int)a.GetBlockSizeFromAddress(a1), (int)(s1 + s2));
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_TRUE(a.Free(a3));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Double free, and freeing an address that was never allocated, must fail rather than corrupt.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 size = 0x1000;
		const u32 addr = a.Alloc(size, false, "once");
		EXPECT_TRUE(a.Free(addr));
		EXPECT_FALSE(a.Free(addr));
		EXPECT_FALSE(a.Free(kStart + kSize + 0x1000));  // outside the range entirely
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// AllocAt places a block exactly, and refuses if it is already taken.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		const u32 target = kStart + 0x20000;
		const u32 got = a.AllocAt(target, 0x1000, "at");
		EXPECT_EQ_INT((int)got, (int)target);
		EXPECT_FALSE(a.IsBlockFree(target));
		EXPECT_TRUE(a.IsBlockFree(kStart));  // the space below it stays free
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_EQ_INT((int)a.AllocAt(target, 0x1000, "again"), -1);
		EXPECT_EQ_INT((int)a.AllocAt(target + 0x800, 0x100, "overlap"), -1);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_TRUE(a.Free(target));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
	}

	// AllocAligned honours a coarser alignment than the allocator's own grain.
	{
		BlockAllocator a(16);
		a.Init(kStart + 16, kSize, false);  // deliberately not 4K-aligned to start with
		u32 skew = 0x30;
		EXPECT_FALSE(a.Alloc(skew, false, "skew") == (u32)-1);

		u32 size = 0x1000;
		const u32 addr = a.AllocAligned(size, 0x1000, 0x1000, false, "aligned");
		EXPECT_FALSE(addr == (u32)-1);
		EXPECT_EQ_INT((int)(addr & 0xFFF), 0);
		EXPECT_TRUE(ValidateAllocator(a, kStart + 16, kSize));

		u32 topSize = 0x1000;
		const u32 topAddr = a.AllocAligned(topSize, 0x1000, 0x1000, true, "aligned-top");
		EXPECT_FALSE(topAddr == (u32)-1);
		EXPECT_EQ_INT((int)(topAddr & 0xFFF), 0);
		EXPECT_TRUE(ValidateAllocator(a, kStart + 16, kSize));
	}

	// Fill the range completely, then drain it - nothing should leak or go missing.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		std::vector<u32> addrs;
		for (;;) {
			u32 size = 0x4000;
			const u32 addr = a.Alloc(size, false, "fill");
			if (addr == (u32)-1)
				break;
			addrs.push_back(addr);
		}
		EXPECT_EQ_INT((int)addrs.size(), (int)(kSize / 0x4000));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), 0);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		for (u32 addr : addrs)
			EXPECT_TRUE(a.Free(addr));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// AllocAt with a position that is not on the grain: it must still round down to a whole block
	// and keep the range tiled, and it reports back how much the caller actually got from their
	// requested position (which is less than a whole block, since the block starts lower).
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		const u32 unaligned = kStart + 0x2010;
		u32 size = 0x100;
		const u32 got = a.AllocAt(unaligned, size, "unaligned");
		EXPECT_EQ_INT((int)got, (int)unaligned);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
		// The block it landed in starts at the grain boundary below.
		EXPECT_EQ_INT((int)a.GetBlockStartFromAddress(unaligned), (int)(kStart + 0x2000));
		EXPECT_FALSE(a.IsBlockFree(unaligned));
		// Free() takes any address inside the block, so the address AllocAt handed back works.
		EXPECT_TRUE(a.Free(got));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// FreeExact only accepts the true start of a block, so an unaligned AllocAt address is
	// rejected - worth pinning down, since Free() and FreeExact() differ here.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		const u32 unaligned = kStart + 0x2010;
		u32 size = 0x100;
		EXPECT_EQ_INT((int)a.AllocAt(unaligned, size, "unaligned"), (int)unaligned);
		EXPECT_FALSE(a.FreeExact(unaligned));
		EXPECT_TRUE(a.FreeExact(kStart + 0x2000));
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// A range whose size is not a multiple of the grain. The leftover tail can never be handed
	// out, but it must not break the tiling or the accounting.
	{
		BlockAllocator a(kGrain);
		const u32 oddSize = 0x10000 + 0x10;
		a.Init(kStart, oddSize, false);
		EXPECT_TRUE(ValidateAllocator(a, kStart, oddSize));
		std::vector<u32> addrs;
		for (;;) {
			u32 size = 0x1000;
			const u32 addr = a.Alloc(size, false, "odd");
			if (addr == (u32)-1)
				break;
			addrs.push_back(addr);
			EXPECT_TRUE(ValidateAllocator(a, kStart, oddSize));
		}
		for (size_t j = 0; j < addrs.size(); ++j)
			EXPECT_TRUE(a.Free(addrs[j]));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)oddSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, oddSize));
	}

	// Validating is quadratic in the block count, so the churn loops below only do it periodically.
	// A broken tiling or free count doesn't repair itself, so it's still caught, just a few steps late.
	auto validateEvery = [](int i, int count) {
		return (i & 63) == 63 || i == count - 1;
	};

	// Churn again, this time mixing in aligned allocations and AllocAt so the block list gets into
	// shapes the plain alloc/free loop never produces.
	{
		BlockAllocator a(16);
		a.Init(kStart, kSize, false);
		std::vector<u32> live;
		u32 rng = 987654321;
		auto next = [&rng]() { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7FFF; };

		const int kIterations = 3000;
		for (int i = 0; i < kIterations; ++i) {
			const int op = next() % 100;
			if (op < 30 && !live.empty()) {
				const size_t idx = next() % live.size();
				EXPECT_TRUE(a.Free(live[idx]));
				live.erase(live.begin() + idx);
			} else if (op < 60) {
				u32 size = ((next() % 32) + 1) * 16;
				const u32 addr = a.Alloc(size, (next() % 2) != 0, "churn2");
				if (addr != (u32)-1)
					live.push_back(addr);
			} else if (op < 90) {
				// Alignments of 16, 64, 256, 1024, 4096.
				const u32 align = 16u << ((next() % 5) * 2);
				u32 size = ((next() % 32) + 1) * 16;
				const u32 addr = a.AllocAligned(size, align, align, (next() % 2) != 0, "aligned2");
				if (addr != (u32)-1) {
					if ((addr & (align - 1)) != 0) {
						printf("AllocAligned returned %08x for alignment %08x at iteration %d\n", addr, align, i);
						return false;
					}
					live.push_back(addr);
				}
			} else {
				const u32 pos = kStart + ((next() % (kSize / 0x1000)) * 0x1000);
				const u32 addr = a.AllocAt(pos, 0x800, "at2");
				if (addr != (u32)-1)
					live.push_back(addr);
			}
			if (validateEvery(i, kIterations) && !ValidateAllocator(a, kStart, kSize)) {
				printf("BlockAllocator invariant broken by iteration %d\n", i);
				return false;
			}
		}

		for (size_t j = 0; j < live.size(); ++j)
			EXPECT_TRUE(a.Free(live[j]));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Randomised churn. Fixed seed so a failure is reproducible; the point is to reach block
	// layouts hand-written cases would not, while checking the invariants after every step.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		std::vector<std::pair<u32, u32> > live;  // address, size
		u32 rng = 12345;
		auto next = [&rng]() { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7FFF; };

		const int kIterations = 2000;
		for (int i = 0; i < kIterations; ++i) {
			const bool doAlloc = live.empty() || (next() % 100) < 55;
			if (doAlloc) {
				u32 size = ((next() % 64) + 1) * kGrain;
				const bool fromTop = (next() % 2) != 0;
				const u32 addr = a.Alloc(size, fromTop, "churn");
				if (addr != (u32)-1) {
					// It must not overlap anything already handed out.
					for (size_t j = 0; j < live.size(); ++j) {
						const bool overlaps = addr < live[j].first + live[j].second && live[j].first < addr + size;
						EXPECT_FALSE(overlaps);
					}
					live.push_back(std::make_pair(addr, size));
				}
			} else {
				const size_t idx = next() % live.size();
				EXPECT_TRUE(a.Free(live[idx].first));
				live.erase(live.begin() + idx);
			}
			if (validateEvery(i, kIterations) && !ValidateAllocator(a, kStart, kSize)) {
				printf("BlockAllocator invariant broken by iteration %d\n", i);
				return false;
			}
		}

		for (size_t j = 0; j < live.size(); ++j)
			EXPECT_TRUE(a.Free(live[j].first));
		// Everything given back means one free block again - if merging ever misses a case, this
		// is where it shows up.
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Savestates. An allocator that nothing has Init'd yet has no blocks at all, and that has to
	// survive a round trip as readily as a populated one - sceVideocodec saves an allocator for
	// memory no game has asked for until it plays a video.
	{
		BlockAllocator empty(kGrain);
		BlockAllocator loaded(kGrain);
		loaded.Init(kStart, kSize, false);  // starts populated, to prove the load clears it
		EXPECT_TRUE(SaveLoadAllocator(empty, loaded));
		EXPECT_EQ_INT((int)loaded.GetTotalFreeBytes(), 0);
		EXPECT_EQ_INT((int)loaded.GetLargestFreeBlockSize(), 0);
		EXPECT_FALSE(loaded.IsBlockFree(kStart));

		// And an empty one can be Init'd afterwards and behave normally.
		loaded.Init(kStart, kSize, false);
		EXPECT_TRUE(ValidateAllocator(loaded, kStart, kSize));
	}

	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 size1 = 0x1000, size2 = 0x2000;
		const u32 a1 = a.Alloc(size1, false, "saved1");
		const u32 a2 = a.Alloc(size2, true, "saved2");

		BlockAllocator b(kGrain);
		EXPECT_TRUE(SaveLoadAllocator(a, b));
		EXPECT_TRUE(ValidateAllocator(b, kStart, kSize));
		EXPECT_EQ_INT((int)b.GetTotalFreeBytes(), (int)a.GetTotalFreeBytes());
		EXPECT_EQ_INT((int)b.GetLargestFreeBlockSize(), (int)a.GetLargestFreeBlockSize());
		EXPECT_FALSE(b.IsBlockFree(a1));
		EXPECT_FALSE(b.IsBlockFree(a2));
		EXPECT_EQ_STR(std::string(b.GetBlockTag(a1)), std::string("saved1"));
		EXPECT_EQ_STR(std::string(b.GetBlockTag(a2)), std::string("saved2"));
		// The loaded copy is a working allocator, not just a readable snapshot.
		EXPECT_TRUE(b.Free(a1));
		EXPECT_TRUE(b.Free(a2));
		EXPECT_EQ_INT((int)b.GetLargestFreeBlockSize(), (int)kSize);
	}

	return true;
}

// SymbolMap holds the function/data/label tables the debugger and disassembler read. Symbols are
// stored relative to a module so they survive that module being unloaded and reloaded elsewhere,
// and only symbols belonging to a currently-loaded module count as "active". That indirection is
// where the surprises live, so most of this is about module lifetime and the shared label table.
bool TestSymbolMap() {
	const u32 kModStart = 0x08804000;
	const u32 kModSize = 0x00010000;

	// Functions are found by containing address, not just by their start.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func_a", kModStart + 0x100, 0x40);
		map.AddFunction("func_b", kModStart + 0x200, 0x80);
		map.SortSymbols();

		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)(kModStart + 0x100));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x120), (int)(kModStart + 0x100));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x13C), (int)(kModStart + 0x100));
		// One past the end belongs to nobody.
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x140), (int)SymbolMap::INVALID_ADDRESS);
		EXPECT_EQ_INT((int)map.GetFunctionSize(kModStart + 0x100), 0x40);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x27F), (int)(kModStart + 0x200));

		// AddFunction doubles as a label, so the name is reachable both ways.
		EXPECT_EQ_STR(map.GetLabelString(kModStart + 0x100), std::string("func_a"));
		u32 value = 0;
		EXPECT_TRUE(map.GetLabelValue("func_b", value));
		EXPECT_EQ_INT((int)value, (int)(kModStart + 0x200));
	}

	// SetFunctionSize and RemoveFunction.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		map.SortSymbols();

		EXPECT_TRUE(map.SetFunctionSize(kModStart + 0x100, 0x80));
		EXPECT_EQ_INT((int)map.GetFunctionSize(kModStart + 0x100), 0x80);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x170), (int)(kModStart + 0x100));

		EXPECT_TRUE(map.RemoveFunction(kModStart + 0x100, true));
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);
		// Removing something that isn't there fails rather than doing damage.
		EXPECT_FALSE(map.RemoveFunction(kModStart + 0x100, true));
	}

	// Data symbols work the same way, and carry a type.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddData(kModStart + 0x400, 0x20, DATATYPE_WORD);
		map.SortSymbols();

		EXPECT_EQ_INT((int)map.GetDataStart(kModStart + 0x400), (int)(kModStart + 0x400));
		EXPECT_EQ_INT((int)map.GetDataStart(kModStart + 0x41F), (int)(kModStart + 0x400));
		EXPECT_EQ_INT((int)map.GetDataStart(kModStart + 0x420), (int)SymbolMap::INVALID_ADDRESS);
		EXPECT_EQ_INT((int)map.GetDataSize(kModStart + 0x400), 0x20);
		EXPECT_EQ_INT((int)map.GetDataType(kModStart + 0x400), (int)DATATYPE_WORD);
	}

	// Symbols only count as active while their module is loaded, and they come back - at the new
	// address - when it is loaded somewhere else. This is the whole point of storing them
	// module-relative.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 1);

		map.UnloadModule(kModStart, kModSize);
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 0);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);

		// Same module, different load address - the symbol should follow it.
		const u32 newStart = kModStart + 0x100000;
		map.AddModule("TEST", newStart, kModSize);
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 1);
		EXPECT_EQ_INT((int)map.GetFunctionStart(newStart + 0x100), (int)(newStart + 0x100));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);
	}

	// Symbols outside any module are stored against module index 0 ("absolute"), which is always
	// considered loaded - that's what makes labelling a heap or stack address work.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		const u32 outside = 0x0BFBF800;  // stack, well outside the module
		EXPECT_EQ_INT(map.GetModuleIndex(outside), -1);
		map.AddData(outside, 0x10, DATATYPE_BYTE, 0);
		map.AddLabel("stackthing", outside, 0);
		map.SortSymbols();

		EXPECT_EQ_INT((int)map.GetDataStart(outside), (int)outside);
		EXPECT_EQ_STR(map.GetLabelString(outside), std::string("stackthing"));
		// Unloading the module must not take an unrelated absolute symbol with it.
		map.UnloadModule(kModStart, kModSize);
		EXPECT_EQ_INT((int)map.GetDataStart(outside), (int)outside);
	}

	// Labels are one table shared by functions and data, and AddLabel deliberately leaves an
	// existing one alone. Pinning this down because it surprises people: hle.data.add reports the
	// name you asked for while the map keeps the old one, unless the caller forces it.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		const u32 addr = kModStart + 0x100;
		map.AddFunction("original", addr, 0x40);
		map.SortSymbols();
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("original"));

		map.AddLabel("replacement", addr);
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("original"));

		// SetLabelName is the way to actually change it...
		map.SetLabelName("replacement", addr);
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("replacement"));
		// ...and because the table is shared, that renamed the function too.
		std::vector<SymbolEntry> funcs = map.GetAllActiveSymbols(ST_FUNCTION);
		EXPECT_EQ_INT((int)funcs.size(), 1);
		EXPECT_EQ_STR(funcs[0].name, std::string("replacement"));
	}

	// Likewise, removing a data symbol with removeName drops the shared label, which is why
	// hle.data.remove has to check whether a function is using it first.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		const u32 addr = kModStart + 0x100;
		map.AddFunction("shared", addr, 0x40);
		map.AddData(addr, 0x10, DATATYPE_BYTE);
		map.SortSymbols();
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("shared"));

		EXPECT_TRUE(map.RemoveData(addr, true));
		map.SortSymbols();
		// The function is still there, but its name is gone with the label.
		EXPECT_EQ_INT((int)map.GetFunctionStart(addr), (int)addr);
		EXPECT_TRUE(map.GetLabelString(addr).empty());

		// Whereas removeName=false leaves the label for the function that still needs it.
		SymbolMap map2;
		map2.AddModule("TEST", kModStart, kModSize);
		map2.AddFunction("kept", addr, 0x40);
		map2.AddData(addr, 0x10, DATATYPE_BYTE);
		map2.SortSymbols();
		EXPECT_TRUE(map2.RemoveData(addr, false));
		map2.SortSymbols();
		EXPECT_EQ_STR(map2.GetLabelString(addr), std::string("kept"));
	}

	// GetSymbolInfo / GetDescription round out what the disassembler asks for.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("described", kModStart + 0x100, 0x40);
		map.SortSymbols();

		SymbolInfo info{};
		EXPECT_TRUE(map.GetSymbolInfo(&info, kModStart + 0x110, ST_FUNCTION));
		EXPECT_EQ_INT((int)info.address, (int)(kModStart + 0x100));
		EXPECT_EQ_INT((int)info.size, 0x40);
		EXPECT_FALSE(map.GetSymbolInfo(&info, kModStart + 0x900, ST_FUNCTION));
		EXPECT_EQ_STR(map.GetDescription(kModStart + 0x100), std::string("described"));
	}

	// Clear really clears, including the module table.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		map.AddData(kModStart + 0x400, 0x20, DATATYPE_WORD);
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 1);

		map.Clear();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 0);
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_DATA).size(), 0);
		EXPECT_EQ_INT((int)map.getAllModules().size(), 0);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);
	}

	// Version() is what the ImDebugger's symbol list uses to notice its cached copy went stale.
	{
		SymbolMap map;
		const uint32_t v0 = map.Version();
		map.AddModule("TEST", kModStart, kModSize);
		const uint32_t v1 = map.Version();
		EXPECT_TRUE(v0 != v1);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		const uint32_t v2 = map.Version();
		EXPECT_TRUE(v1 != v2);
		map.SetLabelName("renamed", kModStart + 0x100);
		const uint32_t v3 = map.Version();
		EXPECT_TRUE(v2 != v3);
		// Reads don't count as changes.
		map.SortSymbols();
		map.GetAllActiveSymbols(ST_FUNCTION);
		EXPECT_EQ_INT((int)map.Version(), (int)v3);
		map.UnloadModule(kModStart, kModSize);
		EXPECT_TRUE(v3 != map.Version());
		map.Clear();
		EXPECT_TRUE(v3 != map.Version());

		// The emulator throws the whole map away and builds a new one on every boot, so a fresh
		// map must never hand out a version a previous one already used - otherwise a cache built
		// from the last game's symbols looks current for the next game.
		SymbolMap map2;
		EXPECT_TRUE(map.Version() != map2.Version());
		map2.AddModule("TEST", kModStart, kModSize);
		map2.AddFunction("func", kModStart + 0x100, 0x40);
		EXPECT_TRUE(map.Version() != map2.Version());
	}

	return true;
}

// Saving a symbol map and loading it back, as the debugger does while a game is running: its modules
// are loaded then, possibly at other addresses than when the map was saved.
// The frame profiler: per-frame totals from nested scopes, and threads coming and going (more of them
// than there are lanes) while frames are being totalled. Only does anything with USE_PROFILER.
bool TestProfiler() {
#ifdef USE_PROFILER
	// Busy, not sleeping: sleeps have a scope of their own.
	auto spin = [](int ms) {
		const double end = time_now_d() + ms * 0.001;
		while (time_now_d() < end) {
		}
	};
	PROFILE_INIT();

	// What a scope costs while the profiler is off, against the same loop without one. For information:
	// it's compiled into every build.
	{
		Profiler_SetEnabled(false);
		volatile int sink = 0;
		const int n = 20000000;
		const double t0 = time_now_d();
		for (int i = 0; i < n; i++) {
			sink = sink + 1;
		}
		const double t1 = time_now_d();
		for (int i = 0; i < n; i++) {
			PROFILE_THIS_SCOPE("test_off");
			sink = sink + 1;
		}
		const double t2 = time_now_d();
		printf("Profiler off: %0.2f ns per scope (the loop alone takes %0.2f ns)\n", ((t2 - t1) - (t1 - t0)) / n * 1e9, (t1 - t0) / n * 1e9);
		// And while on, for information: two clock reads, which some kernels trap (0.28 us each on a Galaxy S8).
		Profiler_SetEnabled(true);
		const int m = 2000000;
		const double t3 = time_now_d();
		for (int i = 0; i < m; i++) {
			PROFILE_THIS_SCOPE("test_on");
			sink = sink + 1;
		}
		const double t4 = time_now_d();
		uint64_t ticks = 0;
		for (int i = 0; i < m; i++) {
			ticks += time_now_fast_ticks();
		}
		const double t5 = time_now_d();
		printf("Profiler on: %0.2f ns per scope. Reading the clock: %0.2f ns (%d)\n", (t4 - t3) / m * 1e9, (t5 - t4) / m * 1e9, (int)(ticks & 1));
		Profiler_SetEnabled(false);
	}

	Profiler_SetEnabled(true);
	PROFILE_END_FRAME();

	// The upper limits come from the clock, since a busy machine can stretch the spins by any amount.
	const double slack = 0.001;
	const double outerStart = time_now_d();
	double innerStart;
	double innerEnd;
	{
		PROFILE_THIS_SCOPE("test_outer");
		spin(20);
		innerStart = time_now_d();
		{
			PROFILE_THIS_SCOPE("test_inner");
			spin(30);
		}
		innerEnd = time_now_d();
	}
	const double outerEnd = time_now_d();
	PROFILE_END_FRAME();

	int outerCat = -1, innerCat = -1;
	for (int i = 0; i < Profiler_GetNumCategories(); i++) {
		if (!strcmp(Profiler_GetCategoryName(i), "test_outer"))
			outerCat = i;
		if (!strcmp(Profiler_GetCategoryName(i), "test_inner"))
			innerCat = i;
	}
	EXPECT_TRUE(outerCat >= 0 && innerCat >= 0);
	const int len = Profiler_GetHistoryLength();
	std::vector<float> outer(len), inner(len);
	std::vector<int> counts(len);
	// This thread's lane is the one with test_inner time in it.
	int lane = -1;
	for (int t = 0; t < Profiler_GetNumThreads(); t++) {
		Profiler_GetHistory(innerCat, t, inner.data(), len);
		if (inner[len - 1] > 0.0f)
			lane = t;
	}
	EXPECT_TRUE(lane >= 0);
	Profiler_GetHistory(outerCat, lane, outer.data(), len);
	Profiler_GetHistory(innerCat, lane, inner.data(), len);
	Profiler_GetHistoryCounts(innerCat, lane, counts.data(), len);
	// Outer gets only its own time, not the inner scope's.
	EXPECT_TRUE(outer[len - 1] >= 0.019f && outer[len - 1] < outerEnd - outerStart - 0.030 + slack);
	EXPECT_TRUE(inner[len - 1] >= 0.029f && inner[len - 1] < innerEnd - innerStart + slack);
	EXPECT_EQ_INT(counts[len - 1], 1);

	// A scope open across a frame end is split between the frames.
	const double splitStart = time_now_d();
	double beforeFrameEnd;
	double afterFrameEnd;
	{
		PROFILE_THIS_SCOPE("test_outer");
		spin(10);
		beforeFrameEnd = time_now_d();
		PROFILE_END_FRAME();
		afterFrameEnd = time_now_d();
		spin(10);
	}
	const double splitEnd = time_now_d();
	PROFILE_END_FRAME();
	Profiler_GetHistory(outerCat, lane, outer.data(), len);
	EXPECT_TRUE(outer[len - 2] >= 0.009f && outer[len - 2] < afterFrameEnd - splitStart + slack);
	EXPECT_TRUE(outer[len - 1] >= 0.009f && outer[len - 1] < splitEnd - beforeFrameEnd + slack);

	// Short-lived threads, more at once than there are lanes, while another thread ends frames and
	// reads the events.
	std::atomic<bool> stop{};
	std::thread reader([&] {
		std::vector<ProfilerEvent> events;
		while (!stop) {
			PROFILE_END_FRAME();
			for (int t = 0; t < Profiler_GetNumThreads(); t++) {
				events.clear();
				Profiler_GetEvents(t, 0, Profiler_Now(), &events);
			}
			std::this_thread::yield();
		}
	});
	for (int round = 0; round < 4; round++) {
		std::vector<std::thread> threads;
		for (int i = 0; i < 40; i++) {
			threads.emplace_back([] {
				for (int j = 0; j < 2000; j++) {
					PROFILE_THIS_SCOPE("test_a");
					PROFILE_THIS_SCOPE("test_b");
					for (int k = 0; k < 40; k++) {
						PROFILE_THIS_SCOPE("test_c");
						PROFILE_LABEL((k & 1) ? "odd" : "even");
					}
				}
			});
		}
		for (auto &t : threads) {
			t.join();
		}
	}
	stop = true;
	reader.join();
	EXPECT_TRUE(Profiler_GetNumThreads() <= 32);
	Profiler_SetEnabled(false);
#endif
	return true;
}

bool TestSymbolMapFiles() {
	const u32 kModStart = 0x08804000;
	const u32 kModSize = 0x00010000;
	const u32 kMovedStart = 0x08900000;
	const Path ppmap = UnitTestTempPath("unittest_symbols.ppmap");
	const Path sym = UnitTestTempPath("unittest_symbols.sym");

	SymbolMap saved;
	saved.AddModule("TEST", kModStart, kModSize);
	saved.AddFunction("func", kModStart + 0x100, 0x40);
	saved.AddData(kModStart + 0x400, 0x20, DATATYPE_WORD);
	saved.AddData(kModStart + 0x500, 0x10, DATATYPE_BYTE);
	saved.AddLabel("named_data", kModStart + 0x500);
	// Absolute: outside any module.
	saved.AddFunction("absolute", 0x08A00000, 0x20, 0);
	// A module that isn't loaded any more.
	saved.AddModule("GONE", 0x08B00000, 0x1000);
	saved.AddFunction("gone_func", 0x08B00100, 0x40);
	saved.UnloadModule(0x08B00000, 0x1000);
	saved.SortSymbols();
	EXPECT_TRUE(saved.SaveSymbolMap(ppmap));
	EXPECT_TRUE(saved.SaveNocashSym(sym));

	// Loaded into a map where the module is loaded at another address now.
	{
		SymbolMap map;
		map.AddModule("TEST", kMovedStart, kModSize);
		EXPECT_TRUE(map.LoadSymbolMap(ppmap));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kMovedStart + 0x110), (int)(kMovedStart + 0x100));
		EXPECT_EQ_STR(map.GetLabelString(kMovedStart + 0x100), std::string("func"));
		EXPECT_EQ_INT((int)map.GetDataStart(kMovedStart + 0x404), (int)(kMovedStart + 0x400));
		// Data without a name stays without one.
		EXPECT_TRUE(map.GetLabelString(kMovedStart + 0x400).empty());
		EXPECT_EQ_STR(map.GetLabelString(kMovedStart + 0x500), std::string("named_data"));
		EXPECT_EQ_INT((int)map.GetFunctionStart(0x08A00000), 0x08A00000);
		// Still loaded after loading the map, and unloading it takes its symbols along.
		EXPECT_EQ_INT((int)map.getAllModules().size(), 2);
		map.UnloadModule(kMovedStart, kModSize);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kMovedStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);
		// The module that wasn't loaded comes back when it is.
		map.AddModule("GONE", 0x08C00000, 0x1000);
		EXPECT_EQ_INT((int)map.GetFunctionStart(0x08C00100), 0x08C00100);
	}

	// Loaded at boot, before any module, as System.cpp does.
	{
		SymbolMap map;
		EXPECT_TRUE(map.LoadSymbolMap(ppmap));
		map.AddModule("TEST", kMovedStart, kModSize);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kMovedStart + 0x100), (int)(kMovedStart + 0x100));
		EXPECT_EQ_INT((int)map.GetDataStart(kMovedStart + 0x400), (int)(kMovedStart + 0x400));
	}

	// Saved again, it's the same file.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		EXPECT_TRUE(map.LoadSymbolMap(ppmap));
		const Path again = UnitTestTempPath("unittest_symbols2.ppmap");
		EXPECT_TRUE(map.SaveSymbolMap(again));
		std::string a, b;
		EXPECT_TRUE(File::ReadBinaryFileToString(ppmap, &a));
		EXPECT_TRUE(File::ReadBinaryFileToString(again, &b));
		File::Delete(again);
		EXPECT_TRUE(a == b);
	}

	// no$ files have no modules, only absolute addresses, so only loaded modules' functions are written.
	{
		std::string text;
		EXPECT_TRUE(File::ReadTextFileToString(sym, &text));
		EXPECT_TRUE(text.find("gone_func") == std::string::npos);

		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		EXPECT_TRUE(map.LoadNocashSym(sym));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x110), (int)(kModStart + 0x100));
		EXPECT_EQ_STR(map.GetLabelString(kModStart + 0x100), std::string("func"));
		EXPECT_EQ_INT((int)map.GetFunctionStart(0x08A00000), 0x08A00000);
		// Attached to the module they're in, so they move with it.
		map.UnloadModule(kModStart, kModSize);
		map.AddModule("TEST", kMovedStart, kModSize);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kMovedStart + 0x100), (int)(kMovedStart + 0x100));
	}

	File::Delete(ppmap);
	File::Delete(sym);
	return true;
}

// DenseHashMap/PrehashMap are open-addressed, linear-probing maps used in hot GPU paths - the
// texture cache, the shader managers, the software renderer's sampler/drawpixel caches. They use
// tombstones for removal, which is where the interesting failure modes live.
static void *HashValue(int i) {
	return (void *)(uintptr_t)(i + 1);  // never null, so GetOrNull can tell "missing" apart
}

bool TestHashmaps() {
	// The basics: insert, find, miss, remove, size.
	{
		DenseHashMap<uint32_t, void *> m(16);
		EXPECT_EQ_INT((int)m.size(), 0);
		EXPECT_TRUE(m.Insert(100, HashValue(1)));
		EXPECT_TRUE(m.Insert(200, HashValue(2)));
		EXPECT_EQ_INT((int)m.size(), 2);

		void *v = nullptr;
		EXPECT_TRUE(m.Get(100, &v));
		EXPECT_TRUE(v == HashValue(1));
		EXPECT_TRUE(m.Get(200, &v));
		EXPECT_TRUE(v == HashValue(2));
		EXPECT_FALSE(m.Get(300, &v));
		EXPECT_TRUE(m.ContainsKey(100));
		EXPECT_FALSE(m.ContainsKey(300));
		EXPECT_TRUE(m.GetOrNull(300) == nullptr);

		EXPECT_TRUE(m.Remove(100));
		EXPECT_EQ_INT((int)m.size(), 1);
		EXPECT_FALSE(m.Get(100, &v));
		// Removing what isn't there says so rather than corrupting the map.
		EXPECT_FALSE(m.Remove(100));
		EXPECT_FALSE(m.Remove(999));
		// The other entry must still be reachable - a tombstone can't cut the probe chain.
		EXPECT_TRUE(m.Get(200, &v));
	}

	// Iterate visits exactly the live entries, and Clear empties it.
	{
		DenseHashMap<uint32_t, void *> m(16);
		for (int i = 0; i < 6; i++)
			EXPECT_TRUE(m.Insert(i, HashValue(i)));
		EXPECT_TRUE(m.Remove(2));
		EXPECT_TRUE(m.Remove(4));

		int seen = 0;
		uint32_t keyMask = 0;
		bool valuesOk = true;
		m.Iterate([&](const uint32_t &key, void *value) {
			seen++;
			keyMask |= 1u << key;
			// The value must still be the one that went in with this key.
			if (value != HashValue((int)key))
				valuesOk = false;
		});
		EXPECT_TRUE(valuesOk);
		EXPECT_EQ_INT(seen, 4);
		EXPECT_EQ_INT((int)keyMask, (int)((1u << 0) | (1u << 1) | (1u << 3) | (1u << 5)));

		m.Clear();
		EXPECT_EQ_INT((int)m.size(), 0);
		void *v = nullptr;
		EXPECT_FALSE(m.Get(0, &v));
		// Still usable after Clear.
		EXPECT_TRUE(m.Insert(0, HashValue(42)));
		EXPECT_TRUE(m.Get(0, &v));
	}

	// Growing past the initial capacity must not lose or corrupt anything.
	{
		DenseHashMap<uint32_t, void *> m(8);
		const int kCount = 500;
		for (int i = 0; i < kCount; i++)
			EXPECT_TRUE(m.Insert(i * 7 + 1, HashValue(i)));
		EXPECT_EQ_INT((int)m.size(), kCount);
		for (int i = 0; i < kCount; i++) {
			void *v = nullptr;
			EXPECT_TRUE(m.Get(i * 7 + 1, &v));
			EXPECT_TRUE(v == HashValue(i));
		}
		// And nothing that was never inserted has appeared.
		for (int i = 0; i < kCount; i++) {
			void *v = nullptr;
			EXPECT_FALSE(m.Get(i * 7 + 2, &v));
		}
	}

	// Rebuild() compacts away tombstones without changing what's in the map.
	{
		DenseHashMap<uint32_t, void *> m(64);
		for (int i = 0; i < 20; i++)
			EXPECT_TRUE(m.Insert(i, HashValue(i)));
		for (int i = 0; i < 20; i += 2)
			EXPECT_TRUE(m.Remove(i));
		m.Rebuild();
		EXPECT_EQ_INT((int)m.size(), 10);
		for (int i = 1; i < 20; i += 2) {
			void *v = nullptr;
			EXPECT_TRUE(m.Get(i, &v));
			EXPECT_TRUE(v == HashValue(i));
		}
		for (int i = 0; i < 20; i += 2) {
			void *v = nullptr;
			EXPECT_FALSE(m.Get(i, &v));
		}
	}

	// Differential test against std::unordered_map. Fixed seed so a failure reproduces.
	{
		DenseHashMap<uint32_t, void *> m(16);
		std::unordered_map<uint32_t, void *> ref;
		uint32_t rng = 24680;
		auto next = [&rng]() { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7FFF; };

		for (int i = 0; i < 20000; i++) {
			const uint32_t key = next() % 500;
			if ((next() % 100) < 55) {
				if (ref.find(key) == ref.end()) {
					void *value = HashValue((int)key);
					EXPECT_TRUE(m.Insert(key, value));
					ref[key] = value;
				}
			} else {
				const bool had = ref.find(key) != ref.end();
				EXPECT_EQ_INT((int)m.Remove(key), (int)had);
				ref.erase(key);
			}
			if ((int)m.size() != (int)ref.size()) {
				printf("Hashmap size diverged at iteration %d: %d vs %d\n", i, (int)m.size(), (int)ref.size());
				return false;
			}
		}

		// Every key the reference has, the map must have - with the same value - and nothing else.
		for (const auto &pair : ref) {
			void *v = nullptr;
			if (!m.Get(pair.first, &v) || v != pair.second) {
				printf("Hashmap lost key %u\n", pair.first);
				return false;
			}
		}
		int seen = 0;
		m.Iterate([&](const uint32_t &key, void *value) {
			seen++;
			if (ref.find(key) == ref.end())
				printf("Hashmap has phantom key %u\n", key);
		});
		EXPECT_EQ_INT(seen, (int)ref.size());
	}

	// Insert/remove churn with fresh keys every round leaves tombstones behind. They take up
	// probe slots exactly like real entries do, so if they aren't counted towards the load factor
	// the table fills up with them - and then a lookup for a missing key never finds a FREE bucket
	// to stop at. The map stays small the whole time, so nothing here should be slow or fail.
	{
		DenseHashMap<uint32_t, void *> m(16);
		for (int round = 0; round < 200; round++) {
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Insert(round * 4 + i, HashValue(i)));
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Remove(round * 4 + i));
			EXPECT_EQ_INT((int)m.size(), 0);
			// A miss has to terminate. If tombstones have eaten every bucket, this is where a
			// linear-probing map spins forever.
			void *v = nullptr;
			EXPECT_FALSE(m.Get(0xD1A6, &v));
		}
	}

	// PrehashMap is the same structure keyed directly on a precomputed hash.
	{
		PrehashMap<void *> m(16);
		EXPECT_TRUE(m.Insert(0x1000, HashValue(1)));
		EXPECT_TRUE(m.Insert(0x2000, HashValue(2)));
		// It reports a duplicate rather than asserting, unlike DenseHashMap.
		EXPECT_FALSE(m.Insert(0x1000, HashValue(3)));

		void *v = nullptr;
		EXPECT_TRUE(m.Get(0x1000, &v));
		EXPECT_TRUE(v == HashValue(1));
		EXPECT_FALSE(m.Get(0x3000, &v));
		EXPECT_TRUE(m.Remove(0x1000));
		EXPECT_FALSE(m.Get(0x1000, &v));
		EXPECT_TRUE(m.Get(0x2000, &v));

		// Same tombstone churn as above.
		for (int round = 0; round < 200; round++) {
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Insert(0x10000 + round * 4 + i, HashValue(i)));
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Remove(0x10000 + round * 4 + i));
			EXPECT_FALSE(m.Get(0xD1A6, &v));
		}
	}

	return true;
}

bool TestTinySet() {
	TinySet<int, 4> a;
	EXPECT_EQ_INT((int)a.size(), 0);
	a.push_back(1);
	EXPECT_EQ_INT((int)a.size(), 1);
	a.push_back(2);
	EXPECT_EQ_INT((int)a.size(), 2);
	TinySet<int, 4> b;
	b.push_back(8);
	b.push_back(9);
	b.push_back(10);
	EXPECT_EQ_INT((int)b.size(), 3);

	a.append(b);
	EXPECT_EQ_INT((int)a.size(), 5);
	EXPECT_EQ_INT((int)b.size(), 3);

	b.append(b);
	EXPECT_EQ_INT((int)b.size(), 6);

	EXPECT_EQ_INT(a[0], 1);
	EXPECT_EQ_INT(a[1], 2);
	EXPECT_EQ_INT(a[2], 8);
	EXPECT_EQ_INT(a[3], 9);
	EXPECT_EQ_INT(a[4], 10);
	a.append(a);
	EXPECT_EQ_INT(a.size(), 10);
	EXPECT_EQ_INT(a[9], 10);

	b.push_back(11);
	EXPECT_EQ_INT((int)b.size(), 7);
	b.push_back(12);
	EXPECT_EQ_INT((int)b.size(), 8);
	b.push_back(13);
	EXPECT_EQ_INT(b.size(), 9);
	return true;
}

bool TestFastVec() {
	FastVec<int> a;
	EXPECT_EQ_INT((int)a.size(), 0);
	a.push_back(1);
	EXPECT_EQ_INT((int)a.size(), 1);
	a.push_back(2);
	EXPECT_EQ_INT((int)a.size(), 2);
	FastVec<int> b;
	b.push_back(8);
	b.push_back(9);
	b.push_back(10);
	EXPECT_EQ_INT((int)b.size(), 3);
	for (int i = 0; i < 100; i++) {
		b.push_back(33);
	}
	EXPECT_EQ_INT((int)b.size(), 103);

	int items[4] = { 50, 60, 70, 80 };
	b.insert(b.begin() + 1, items, items + 4);
	EXPECT_EQ_INT(b[0], 8);
	EXPECT_EQ_INT(b[1], 50);
	EXPECT_EQ_INT(b[2], 60);
	EXPECT_EQ_INT(b[3], 70);
	EXPECT_EQ_INT(b[4], 80);
	EXPECT_EQ_INT(b[5], 9);

	b.resize(2);
	b.insert(b.end(), items, items + 4);
	EXPECT_EQ_INT(b[0], 8);
	EXPECT_EQ_INT(b[1], 50);
	EXPECT_EQ_INT(b[2], 50);
	EXPECT_EQ_INT(b[3], 60);
	EXPECT_EQ_INT(b[4], 70);
	EXPECT_EQ_INT(b[5], 80);


	return true;
}

// Calls check on inputs chosen to make trouble for a VFPU dot product: close exponents, cancelling
// products, ties, zeroes and subnormals, the overflow and underflow edges, inf and NaN, and sums whose
// rounding carries into the next power of two. Stops at the first false.
bool ForEachVFPUDotTestCase(const std::function<bool(const float a[4], const float b[4])> &check) {
	uint64_t state = 0x9E3779B97F4A7C15ULL;
	auto rnd = [&]() {
		state ^= state << 13;
		state ^= state >> 7;
		state ^= state << 17;
		return state;
	};
	auto fromBits = [](uint32_t bits) {
		float f;
		memcpy(&f, &bits, sizeof(f));
		return f;
	};
	auto toBits = [](float f) {
		uint32_t bits;
		memcpy(&bits, &f, sizeof(bits));
		return bits;
	};
	for (int n = 0; n < 4000000; n++) {
		float a[4], b[4];
		const int mode = (int)(rnd() & 15);
		const int base = 1 + (int)(rnd() % 254);
		const int spread = mode < 8 ? 3 : 40;
		for (int i = 0; i < 4; i++) {
			if (mode == 15) {
				a[i] = fromBits((uint32_t)rnd());
				b[i] = fromBits((uint32_t)rnd());
				continue;
			}
			int ea = base + (int)(rnd() % (2 * spread + 1)) - spread;
			int eb = 127 + (int)(rnd() % (2 * spread + 1)) - spread;
			ea = std::max(0, std::min(254, ea));
			eb = std::max(0, std::min(254, eb));
			uint32_t xa = ((uint32_t)rnd() & 0x80000000) | (ea << 23) | ((uint32_t)rnd() & 0x7FFFFF);
			uint32_t xb = ((uint32_t)rnd() & 0x80000000) | (eb << 23) | ((uint32_t)rnd() & 0x7FFFFF);
			switch (rnd() & 63) {
			case 0: xa &= 0x80000000; break;
			case 1: xb &= 0x807FFFFF; break;
			case 2: xa |= 0x7F800000; xa &= 0xFF800000; break;
			case 3: xb |= 0x7FC00000; break;
			case 4: xa &= 0xFFFF0000; break;
			default: break;
			}
			a[i] = fromBits(xa);
			b[i] = fromBits(xb);
		}
		if (mode == 5) {
			// Nearly cancelling products.
			a[1] = -a[0];
			b[1] = fromBits(toBits(b[0]) ^ ((uint32_t)rnd() & 7));
		}
		if (!check(a, b))
			return false;
	}

	// Cases that went wrong somewhere.
	static const uint32_t fixed[][8] = {
		{ 0x8055f97b, 0xcaa86851, 0, 0, 0x44282000, 0x3f800000, 0, 0 },
	};
	for (const auto &f : fixed) {
		float a[4], b[4];
		for (int i = 0; i < 4; i++) {
			a[i] = fromBits(f[i]);
			b[i] = fromBits(f[i + 4]);
		}
		if (!check(a, b))
			return false;
	}

	// Sums just below and above a power of two, whose rounding carries into the next exponent:
	// 1.0 from just under it, and inf at the top of the range.
	for (int e = 1; e <= 254; e++) {
		for (int s = 0; s < 2; s++) {
			const uint32_t sign = (uint32_t)s << 31;
			for (int k = 1; k <= 40; k++) {
				const uint32_t small = e - k >= 1 ? ((uint32_t)(e - k) << 23) | ((uint32_t)k * 0x2AAAA) : 0;
				float a[4] = { fromBits(sign | (e << 23)), fromBits((sign ^ 0x80000000u) | small), 0.0f, 0.0f };
				float b[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
				if (!check(a, b))
					return false;
				a[0] = fromBits(sign | (e << 23) | 0x7FFFFF);
				a[1] = fromBits(sign | small);
				if (!check(a, b))
					return false;
				a[2] = a[1];
				if (!check(a, b))
					return false;
			}
		}
	}
	return true;
}


// vfpu_dot's fast versions and vfpu_multi_dot against the reference.
bool TestVFPUDot() {
	auto toBits = [](float f) {
		uint32_t bits;
		memcpy(&bits, &f, sizeof(bits));
		return bits;
	};
	float lastA[4][4];
	int n = 0;
	auto checkMulti = [&](const float v[4], int terms, bool transposed) {
		float block[16], out[4];
		for (int k = 0; k < 4; k++) {
			for (int i = 0; i < 4; i++)
				block[transposed ? 4 * k + i : 4 * i + k] = lastA[k][i];
		}
		vfpu_multi_dot(out, block, v, terms, transposed);
		for (int k = 0; k < 4; k++) {
			float a[4]{}, b[4]{};
			for (int i = 0; i < terms; i++) {
				a[i] = lastA[k][i];
				b[i] = v[i];
			}
			const uint32_t expected = toBits(vfpu_dot_reference(a, b));
			if (toBits(out[k]) != expected) {
				printf("vfpu_multi_dot output %d, %d terms%s: %08x, expected %08x\n", k, terms, transposed ? " transposed" : "", toBits(out[k]), expected);
				return false;
			}
		}
		return true;
	};
	auto check = [&](const float a[4], const float b[4]) {
		const uint32_t expected = toBits(vfpu_dot_reference(a, b));
		const uint32_t actual = toBits(vfpu_dot(a, b));
		const uint32_t scalar = toBits(vfpu_dot_scalar(a, b));
		if (expected != actual || expected != scalar) {
			printf("vfpu_dot(%08x %08x %08x %08x, %08x %08x %08x %08x) = %08x (scalar %08x), expected %08x\n",
				toBits(a[0]), toBits(a[1]), toBits(a[2]), toBits(a[3]), toBits(b[0]), toBits(b[1]), toBits(b[2]), toBits(b[3]), actual, scalar, expected);
			return false;
		}
		// vfpu_multi_dot on the last four a's as the matrix, each output against the reference, at
		// every term count.
		memcpy(lastA[n & 3], a, sizeof(lastA[0]));
		const bool transposed = (n++ & 1) != 0;
		for (int terms = 1; terms <= 4; terms++) {
			if (!checkMulti(b, terms, transposed))
				return false;
		}
		return true;
	};
	return ForEachVFPUDotTestCase(check);
}

bool TestVFPUSinCos() {
	float sine, cosine;
	vfpu_sincos(0.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, 0.0f);
	EXPECT_EQ_FLOAT(cosine, 1.0f);
	vfpu_sincos(1.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, 1.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, 0.0f);
	vfpu_sincos(2.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, 0.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, -1.0f);
	vfpu_sincos(3.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, -1.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, 0.0f);
	vfpu_sincos(4.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, 0.0f);
	EXPECT_EQ_FLOAT(cosine, 1.0f);
	vfpu_sincos(5.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, 1.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, 0.0f);

	vfpu_sincos(-1.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, -1.0f);
	EXPECT_EQ_FLOAT(cosine, 0.0f);
	vfpu_sincos(-2.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, 0.0f);
	EXPECT_EQ_FLOAT(cosine, -1.0f);

	for (float angle = -10.0f; angle < 10.0f; angle += 0.1f) {
		vfpu_sincos(angle, sine, cosine);
		EXPECT_APPROX_EQ_FLOAT(sine, sinf(angle * M_PI_2));
		EXPECT_APPROX_EQ_FLOAT(cosine, cosf(angle * M_PI_2));

		if (g_testLog) {
			printf("sine: %f==%f cosine: %f==%f\n", sine, sinf(angle * M_PI_2), cosine, cosf(angle * M_PI_2));
		}
	}
	return true;
}

bool TestVFPUMatrixTranspose() {
	MatrixSize sz = M_4x4;
	int matrix = 0;  // M000
	u8 cols[4];
	u8 rows[4];

	GetMatrixColumns(matrix, sz, cols);
	GetMatrixRows(matrix, sz, rows);

	int transposed = Xpose(matrix);
	u8 x_cols[4];
	u8 x_rows[4];

	GetMatrixColumns(transposed, sz, x_cols);
	GetMatrixRows(transposed, sz, x_rows);

	for (int i = 0; i < GetMatrixSide(sz); i++) {
		EXPECT_EQ_INT(cols[i], x_rows[i]);
		EXPECT_EQ_INT(x_cols[i], rows[i]);
	}
	return true;
}

// TODO: Hook this up again!
void TestGetMatrix(int matrix, MatrixSize sz) {
	INFO_LOG(Log::System, "Testing matrix %s", GetMatrixNotation(matrix, sz).c_str());
	u8 fullMatrix[16];

	u8 cols[4];
	u8 rows[4];

	GetMatrixColumns(matrix, sz, cols);
	GetMatrixRows(matrix, sz, rows);

	GetMatrixRegs(fullMatrix, sz, matrix);

	int n = GetMatrixSide(sz);
	VectorSize vsz = GetVectorSize(sz);
	for (int i = 0; i < n; i++) {
		// int colName = GetColumnName(matrix, sz, i, 0);
		// int rowName = GetRowName(matrix, sz, i, 0);
		int colName = cols[i];
		int rowName = rows[i];
		INFO_LOG(Log::System, "Column %i: %s", i, GetVectorNotation(colName, vsz).c_str());
		INFO_LOG(Log::System, "Row %i: %s", i, GetVectorNotation(rowName, vsz).c_str());

		u8 colRegs[4];
		u8 rowRegs[4];
		GetVectorRegs(colRegs, vsz, colName);
		GetVectorRegs(rowRegs, vsz, rowName);

		// Check that the individual regs are the expected ones.
		std::stringstream a, b, c, d;
		for (int j = 0; j < n; j++) {
			a.clear();
			b.clear();
			a << (int)fullMatrix[i * 4 + j] << " ";
			b << (int)colRegs[j] << " ";

			c.clear();
			d.clear();

			c << (int)fullMatrix[j * 4 + i] << " ";
			d << (int)rowRegs[j] << " ";
		}
		INFO_LOG(Log::System, "Col: %s vs %s", a.str().c_str(), b.str().c_str());
		if (a.str() != b.str())
			INFO_LOG(Log::System, "WRONG!");
		INFO_LOG(Log::System, "Row: %s vs %s", c.str().c_str(), d.str().c_str());
		if (c.str() != d.str())
			INFO_LOG(Log::System, "WRONG!");
	}
}

bool TestVersionStrings() {
	const Version release("v1.12.3");
	EXPECT_TRUE(release.IsValid());
	EXPECT_EQ_INT(release.major, 1);
	EXPECT_EQ_INT(release.minor, 12);
	EXPECT_EQ_INT(release.sub, 3);
	EXPECT_EQ_INT(release.commits, 0);

	const Version gitBuild("v1.12.3-456-gabcdef01");
	EXPECT_TRUE(gitBuild == release);
	EXPECT_EQ_INT(gitBuild.commits, 456);

	const Version twoPart("v2.0");
	EXPECT_EQ_INT(twoPart.sub, 0);
	EXPECT_TRUE(release < twoPart);
	EXPECT_TRUE(Version("v1.9.4") < release);

	// Not octal.
	EXPECT_EQ_INT(Version("1.08.09").minor, 8);
	EXPECT_EQ_INT(Version("v1.2.3-gabcdef").commits, 0);
	EXPECT_FALSE(Version("").IsValid());
	EXPECT_FALSE(Version("unknown").IsValid());
	return true;
}

bool TestParseLBN() {
	const char *validStrings[] = {
		"/sce_lbn0x5fa0_size0x1428",
		"/sce_lbn7050_sizeee850",
		"/sce_lbn0x5eeeh_size0x234x",  // Check for trailing chars. See #7960.
		"/sce_lbneee__size434.",  // Check for trailing chars. See #7960.
	};
	int expectedResults[][2] = {
		{0x5fa0, 0x1428},
		{0x7050, 0xee850},
		{0x5eee, 0x234},
		{0xeee,  0x434},
	};
	const char *invalidStrings[] = {
		"/sce_lbn0x5fa0_sze0x1428",
		"",
		"//",
	};
	for (int i = 0; i < ARRAY_SIZE(validStrings); i++) {
		u32 startSector = 0, readSize = 0;
		// printf("testing %s\n", validStrings[i]);
		EXPECT_TRUE(parseLBN(validStrings[i], &startSector, &readSize));
		EXPECT_EQ_INT(startSector, expectedResults[i][0]);
		EXPECT_EQ_INT(readSize, expectedResults[i][1]);
	}
	for (int i = 0; i < ARRAY_SIZE(invalidStrings); i++) {
		u32 startSector, readSize;
		EXPECT_FALSE(parseLBN(invalidStrings[i], &startSector, &readSize));
	}
	return true;
}

// Serves byte i as (u8)(i * 31 + 7), clamped to the file size like HTTPFileLoader.
// The read counter lives outside, since CachingFileLoader deletes its backend.
class PatternFileLoader : public FileLoader {
public:
	PatternFileLoader(s64 size, std::atomic<int> *reads) : size_(size), reads_(reads) {}
	bool Exists() override { return true; }
	bool IsDirectory() override { return false; }
	s64 FileSize() override { return size_; }
	Path GetPath() const override { return Path(); }
	size_t ReadAt(s64 pos, size_t bytes, size_t count, void *data, Flags flags) override {
		(*reads_)++;
		s64 end = std::min(pos + (s64)(bytes * count), size_);
		for (s64 i = pos; i < end; i++) {
			((u8 *)data)[i - pos] = (u8)(i * 31 + 7);
		}
		return pos < end ? (size_t)(end - pos) / bytes : 0;
	}

private:
	s64 size_;
	std::atomic<int> *reads_;
};

static bool MatchesPattern(const u8 *data, s64 pos, size_t bytes) {
	for (size_t i = 0; i < bytes; i++) {
		if (data[i] != (u8)((pos + i) * 31 + 7)) {
			return false;
		}
	}
	return true;
}

static bool TestCachingFileLoader() {
	// The last 64 KB block of the file is short.
	const s64 size = 3 * 65536 + 1234;
	std::atomic<int> reads{};
	std::unique_ptr<CachingFileLoader> loader(new CachingFileLoader(new PatternFileLoader(size, &reads)));
	std::vector<u8> buf(65536 * 2);

	s64 pos = 3 * 65536 + 100;
	EXPECT_EQ_INT(loader->ReadAt(pos, 100, buf.data()), 100);
	EXPECT_TRUE(MatchesPattern(buf.data(), pos, 100));
	pos = 2 * 65536 + 10;
	EXPECT_EQ_INT(loader->ReadAt(pos, (size_t)(size - pos), buf.data()), (int)(size - pos));
	EXPECT_TRUE(MatchesPattern(buf.data(), pos, (size_t)(size - pos)));

	// Both reads ended in the last block, so everything they touched is cached and there's
	// nothing left to read ahead. Nothing further should reach the backend, even past EOF.
	int readsBefore = reads;
	pos = 3 * 65536 + 100;
	for (int i = 0; i < 100; i++) {
		EXPECT_EQ_INT(loader->ReadAt(pos, 100, buf.data()), 100);
	}
	// Waits for any read-ahead.
	loader.reset();
	EXPECT_EQ_INT(reads, readsBefore);
	return true;
}

// So we can use EXPECT_TRUE, etc.
struct AlignedMem {
	AlignedMem(size_t sz, size_t alignment = 16) {
		p_ = AllocateAlignedMemory(sz, alignment);
	}
	~AlignedMem() {
		FreeAlignedMemory(p_);
	}

	operator void *() {
		return p_;
	}

	operator char *() {
		return (char *)p_;
	}

private:
	void *p_;
};

bool TestQuickTexHash() {
	static const int BUF_SIZE = 1024;
	AlignedMem buf(BUF_SIZE, 16);

	memset(buf, 0, BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0xaa756edc);

	memset(buf, 1, BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0x66f81b1c);

	strncpy(buf, "hello", BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0xf6028131);

	strncpy(buf, "goodbye", BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0xef81b54f);

	// Simple patterns.
	for (int i = 0; i < BUF_SIZE; ++i) {
		char *p = buf;
		p[i] = i & 0xFF;
	}
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0x0d64531c);

	int j = 573;
	for (int i = 0; i < BUF_SIZE; ++i) {
		char *p = buf;
		j += ((i * 7) + (i & 3)) * 11;
		p[i] = j & 0xFF;
	}
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0x58de8dbc);

	return true;
}

bool TestCLZ() {
	static const uint32_t input[] = {
		0xFFFFFFFF,
		0x00FFFFF0,
		0x00101000,
		0x00003000,
		0x00000001,
		0x00000000,
	};
	static const uint32_t expected[] = {
		0,
		8,
		11,
		18,
		31,
		32,
	};
	for (int i = 0; i < ARRAY_SIZE(input); i++) {
		EXPECT_EQ_INT(clz32(input[i]), expected[i]);
	}
	return true;
}

static bool TestMemMap() {
	Memory::g_MemorySize = Memory::RAM_DOUBLE_SIZE;

	enum class Flags {
		NO_KERNEL = 0,
		ALLOW_KERNEL = 1,
	};
	struct Range {
		uint32_t base;
		uint32_t size;
		Flags flags;
	};
	static const Range ranges[] = {
		{ 0x08000000, Memory::RAM_DOUBLE_SIZE, Flags::ALLOW_KERNEL },
		{ 0x00010000, Memory::SCRATCHPAD_SIZE, Flags::NO_KERNEL },
		{ 0x04000000, 0x00800000, Flags::NO_KERNEL },  // VRAM (although we don't take wrapping into account here...)
	};
	static const uint32_t extraBits[] = {
		0x00000000,
		0x40000000,
		0x80000000,
	};

	for (const auto &range : ranges) {
		size_t testBits = range.flags == Flags::ALLOW_KERNEL ? 3 : 2;
		for (size_t i = 0; i < testBits; ++i) {
			uint32_t base = range.base | extraBits[i];

			EXPECT_TRUE(Memory::IsValidAddress(base));
			EXPECT_TRUE(Memory::IsValidAddress(base + range.size - 1));
			EXPECT_FALSE(Memory::IsValidAddress(base + range.size));
			EXPECT_FALSE(Memory::IsValidAddress(base - 1));

			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, range.size), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, range.size + 1), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, range.size - 1), range.size - 1);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0), 0);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x80000001), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x40000001), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x20000001), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x10000001), range.size);

			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base + range.size - 0x10, 0x20000001), 0x10);
		}
	}

	EXPECT_FALSE(Memory::IsValidAddress(0x00015000));
	EXPECT_FALSE(Memory::IsValidAddress(0x04900000));
	EXPECT_EQ_HEX(Memory::ClampValidSizeAt(0x00015000, 4), 0);
	EXPECT_EQ_HEX(Memory::ClampValidSizeAt(0x04900000, 4), 0);

	// Test the regular kernel check
	EXPECT_TRUE(Memory::IsKernelAddress(0x08002000));
	EXPECT_TRUE(Memory::IsKernelAddress(0x08000000));  // to avoid our patches at the start of kernel ram
	EXPECT_TRUE(Memory::IsKernelAddress(0x08300000));  // to avoid our patches at the start of kernel ram
	EXPECT_FALSE(Memory::IsKernelAddress(0x08800000));  // to avoid our patches at the start of kernel ram

	// Test the code kernel space hack.
	EXPECT_TRUE(Memory::IsKernelCodeAddress(0x08002000));
	EXPECT_FALSE(Memory::IsKernelCodeAddress(0x08000000));  // to avoid our patches at the start of kernel ram
	EXPECT_TRUE(Memory::IsKernelCodeAddress(0x08300000));  // to avoid our patches at the start of kernel ram
	EXPECT_FALSE(Memory::IsKernelCodeAddress(0x08800000));  // to avoid our patches at the start of kernel ram

	return true;
}

static bool CheckBlockShadow() {
	// Every valid address has an entry, starting out empty. The ends of each view would fault otherwise.
	static const u32 validAddresses[] = {
		0x00010000, 0x00013FFC, 0x40010000,  // Scratchpad, and its uncached mirror.
		0x04000000, 0x047FFFFC,  // VRAM and its mirrors.
		0x08000000, 0x09F00000, 0x0BE00000, 0x0BFFFFFC,  // RAM, across the views it's mapped in.
		0x48000000, 0x88000000, 0xC8000000,  // RAM mirrors.
	};
	for (u32 addr : validAddresses) {
		EXPECT_EQ_HEX(Memory::ReadBlockShadow(addr), 0);
	}

	// The kernel and uncached mirrors share an entry, like they share memory.
	Memory::WriteBlockShadow(0x08804000, 0x1234);
	EXPECT_EQ_HEX(Memory::ReadBlockShadow(0x88804000), 0x1234);
	EXPECT_EQ_HEX(Memory::ReadBlockShadow(0x48804000), 0x1234);

	// Invalid addresses read as empty, and ignore writes.
	Memory::WriteBlockShadow(0x0C000000, 0x1234);
	EXPECT_EQ_HEX(Memory::ReadBlockShadow(0x0C000000), 0);

	// Clearing leaves an entry that holds something else alone.
	EXPECT_FALSE(Memory::ClearBlockShadow(0x08804000, 0x5678));
	EXPECT_TRUE(Memory::ClearBlockShadow(0x88804000, 0x1234));
	EXPECT_EQ_HEX(Memory::ReadBlockShadow(0x08804000), 0);
	return true;
}

// A leaf with no symbol, right after a function with a stack frame (#17664).
static bool CheckStackWalk() {
	const u32 caller = 0x08804000;
	const u32 leaf = caller + 0x20;
	const u32 code[] = {
		0x27BDFFF0,  // caller: addiu sp, sp, -16
		0xAFBF000C,  // sw ra, 12(sp)
		0x0C000000 | ((leaf >> 2) & 0x03FFFFFF),  // jal leaf
		0x00000000,  // nop
		0x8FBF000C,  // lw ra, 12(sp)
		0x27BD0010,  // addiu sp, sp, 16
		0x03E00008,  // jr ra
		0x00000000,  // nop
		0x24820001,  // leaf: addiu v0, a0, 1
		0x24420001,  // addiu v0, v0, 1
		0x03E00008,  // jr ra
		0x00000000,  // nop
	};
	for (size_t i = 0; i < ARRAY_SIZE(code); i++) {
		Memory::WriteUnchecked_U32(code[i], caller + (u32)i * 4);
	}
	const u32 sp = 0x09F00000 - 16;
	// The caller's own return address, which the leaf's frame must not pick up.
	Memory::WriteUnchecked_U32(0x08900000, sp + 12);

	SymbolMap symbolMap;
	g_symbolMap = &symbolMap;
	std::vector<MIPSStackWalk::StackFrame> frames = MIPSStackWalk::Walk(leaf + 4, caller + 0x10, sp, caller, 0x09F00000);
	g_symbolMap = nullptr;

	EXPECT_EQ_INT((int)frames.size(), 2);
	EXPECT_EQ_HEX(frames[0].entry, leaf);
	EXPECT_EQ_INT(frames[0].stackSize, 0);
	EXPECT_EQ_HEX(frames[1].pc, caller + 0x10);
	EXPECT_EQ_HEX(frames[1].entry, caller);
	EXPECT_EQ_INT(frames[1].stackSize, 16);

	// With a symbol, the entry is where it starts, even when the prologue isn't first.
	const u32 func = 0x08805000;
	const u32 funcCode[] = {
		0x3C080000,  // func: lui t0, 0
		0x27BDFFF0,  // addiu sp, sp, -16
		0xAFBF000C,  // sw ra, 12(sp)
		0x00000000,  // nop
	};
	for (size_t i = 0; i < ARRAY_SIZE(funcCode); i++) {
		Memory::WriteUnchecked_U32(funcCode[i], func + (u32)i * 4);
	}
	Memory::WriteUnchecked_U32(caller + 0x10, sp + 12);
	symbolMap.AddFunction("func", func, sizeof(funcCode));
	symbolMap.SortSymbols();
	g_symbolMap = &symbolMap;
	frames = MIPSStackWalk::Walk(func + 0xC, caller + 0x10, sp, caller, 0x09F00000);
	g_symbolMap = nullptr;

	EXPECT_EQ_INT((int)frames.size(), 2);
	EXPECT_EQ_HEX(frames[0].entry, func);
	EXPECT_EQ_INT(frames[0].stackSize, 16);
	EXPECT_EQ_HEX(frames[1].pc, caller + 0x10);

	// No symbol, and an early return between the prologue and pc. After the call below, ra points
	// back into this function, so that jr ra can't be the end of the function before.
	const u32 early = 0x08806000;
	const u32 earlyCode[] = {
		0x27BDFFF0,  // early: addiu sp, sp, -16
		0xAFBF000C,  // sw ra, 12(sp)
		0x10800003,  // beqz a0, +3
		0x00000000,  // nop
		0x8FBF000C,  // lw ra, 12(sp)
		0x03E00008,  // jr ra
		0x27BD0010,  // addiu sp, sp, 16
		0x0C000000 | ((leaf >> 2) & 0x03FFFFFF),  // jal leaf
		0x00000000,  // nop
		0x00000000,  // nop (pc)
	};
	for (size_t i = 0; i < ARRAY_SIZE(earlyCode); i++) {
		Memory::WriteUnchecked_U32(earlyCode[i], early + (u32)i * 4);
	}
	g_symbolMap = &symbolMap;
	frames = MIPSStackWalk::Walk(early + 0x24, early + 0x24, sp, caller, 0x09F00000);
	g_symbolMap = nullptr;

	EXPECT_EQ_INT((int)frames.size(), 2);
	EXPECT_EQ_HEX(frames[0].entry, early);
	EXPECT_EQ_INT(frames[0].stackSize, 16);
	EXPECT_EQ_HEX(frames[1].pc, caller + 0x10);
	return true;
}

static bool TestStackWalk() {
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	if (!Memory::Init(Memory::MemMapSetupFlags::Default)) {
		printf("Memory::Init failed\n");
		return false;
	}
	const bool success = CheckStackWalk();
	Memory::Shutdown();
	return success;
}

static bool TestBlockShadow() {
	Memory::g_MemorySize = Memory::RAM_DOUBLE_SIZE;
	if (!Memory::Init(Memory::MemMapSetupFlags::Default)) {
		printf("Memory::Init failed\n");
		return false;
	}
	const bool success = CheckBlockShadow();
	Memory::Shutdown();
	return success;
}

static bool TestPath() {
	// Also test the Path class while we're at it.
	Path path("/asdf/jkl/");
	EXPECT_EQ_STR(path.ToString(), std::string("/asdf/jkl"));

	Path path2("/asdf/jkl");
	EXPECT_EQ_STR(path2.NavigateUp().ToString(), std::string("/asdf"));

	// Relative to the current directory. This used to create nothing and still report success.
	const Path relDir("unittest_createfullpath");
	File::DeleteDirRecursively(relDir);
	EXPECT_TRUE(File::CreateFullPath(relDir / "a/b"));
	EXPECT_TRUE(File::IsDirectory(File::GetCurDirectory() / "unittest_createfullpath/a/b"));
	File::DeleteDirRecursively(relDir);

	Path path3 = path2 / "foo/bar";
	EXPECT_EQ_STR(path3.WithExtraExtension(".txt").ToString(), std::string("/asdf/jkl/foo/bar.txt"));

	// An empty base does NOT anchor anything - the component is simply taken as-is. Anything
	// joining a user-configured directory with a request-supplied component has to check the base
	// itself (see LocalFromRemotePath in Core/WebServer.cpp, where this was a filesystem-wide leak).
	EXPECT_EQ_STR((Path("") / "/etc/passwd").ToString(), std::string("/etc/passwd"));
	EXPECT_EQ_INT((Path("") / "/etc/passwd").empty(), false);

	EXPECT_EQ_STR(Path("foo.bar/hello").GetFileExtension(), std::string());
	Path replaced("unset");
	EXPECT_EQ_INT(Path("foo.bar/hello.txt").WithReplacedExtension(".txt", ".html", &replaced), true);
	EXPECT_EQ_STR(replaced.ToString(), std::string("foo.bar/hello.html"));
	// The extension has to actually be there. This used to hand back "foo.bar/hello.txt", so a
	// caller asking for the .html next to it would have been pointed at the .txt itself.
	EXPECT_EQ_INT(Path("foo.bar/hello.txt").WithReplacedExtension(".png", ".html", &replaced), false);
	EXPECT_EQ_STR(replaced.ToString(), std::string("foo.bar/hello.html"));  // Untouched by the failure.
	// Only the trailing extension counts - a dot earlier in the name isn't one.
	EXPECT_EQ_INT(Path("foo.txt/hello").WithReplacedExtension(".txt", ".html", &replaced), false);

	EXPECT_EQ_STR(Path("C:\\Yo").NavigateUp().ToString(), std::string("C:"));
#if PPSSPP_PLATFORM(WINDOWS)
	EXPECT_EQ_STR(Path("C:").NavigateUp().ToString(), std::string("/"));

	EXPECT_EQ_STR(Path("C:\\Yo").GetDirectory(), std::string("C:"));
	EXPECT_EQ_STR(Path("C:\\Yo").GetFilename(), std::string("Yo"));
	EXPECT_EQ_STR(Path("C:\\Yo\\Lo").GetDirectory(), std::string("C:/Yo"));
	EXPECT_EQ_STR(Path("C:\\Yo\\Lo").GetFilename(), std::string("Lo"));

	EXPECT_EQ_STR(Path(R"(\\host\share\filename)").GetRootVolume().ToString(), std::string("//host"));
	EXPECT_EQ_STR(Path(R"(\\?\UNC\share\filename)").GetRootVolume().ToString(), std::string("//?/UNC"));
	EXPECT_EQ_STR(Path(R"(\\?\C:\share\filename)").GetRootVolume().ToString(), std::string("//?/C:"));

	// The network folder, and navigating through it.
	EXPECT_TRUE(Path(R"(\\)").IsNetworkRoot());
	EXPECT_EQ_STR(Path(R"(\\host\share)").NavigateUp().ToString(), std::string("//host"));
	EXPECT_EQ_STR(Path(R"(\\host)").NavigateUp().ToString(), std::string("//"));
	EXPECT_TRUE(Path("//").CanNavigateUp());
	EXPECT_EQ_STR(Path("//").NavigateUp().ToString(), std::string("/"));
	EXPECT_EQ_STR((Path("//") / "host").ToString(), std::string("//host"));
	EXPECT_EQ_STR(Path("//").GetRootVolume().ToString(), std::string("/"));
#endif

	std::string computedPath;

	EXPECT_TRUE(Path("/a/b").ComputePathTo(Path("/a/b/c/d/e"), computedPath));

	EXPECT_EQ_STR(computedPath, std::string("c/d/e"));

	EXPECT_TRUE(Path("/").ComputePathTo(Path("/home/foo/bar"), computedPath));
	EXPECT_EQ_STR(computedPath, std::string("home/foo/bar"));

	EXPECT_TRUE(Path("/a/b").ComputePathTo(Path("/a/b"), computedPath));
	EXPECT_EQ_STR(computedPath, std::string());

	return true;
}

static bool TestAndroidContentURI() {
	static const char *treeURIString = "content://com.android.externalstorage.documents/tree/primary%3APSP%20ISO";
	static const char *directoryURIString = "content://com.android.externalstorage.documents/tree/primary%3APSP%20ISO/document/primary%3APSP%20ISO";
	static const char *fileTreeURIString = "content://com.android.externalstorage.documents/tree/primary%3APSP%20ISO/document/primary%3APSP%20ISO%2FTekken%206.iso";
	static const char *fileNonTreeString = "content://com.android.externalstorage.documents/document/primary%3APSP%2Fcrash_bad_execaddr.prx";
	static const char *downloadURIString = "content://com.android.providers.downloads.documents/document/msf%3A10000000006";

	AndroidContentURI treeURI;
	EXPECT_TRUE(treeURI.Parse(treeURIString));
	AndroidContentURI dirURI;
	EXPECT_TRUE(dirURI.Parse(directoryURIString));
	AndroidContentURI fileTreeURI;
	EXPECT_TRUE(fileTreeURI.Parse(fileTreeURIString));
	AndroidContentURI fileTreeURICopy;
	EXPECT_TRUE(fileTreeURICopy.Parse(fileTreeURIString));
	AndroidContentURI fileURI;
	EXPECT_TRUE(fileURI.Parse(fileNonTreeString));

	EXPECT_EQ_STR(fileTreeURI.GetLastPart(), std::string("Tekken 6.iso"));

	EXPECT_TRUE(treeURI.TreeContains(fileTreeURI));

	EXPECT_TRUE(fileTreeURI.CanNavigateUp());
	fileTreeURI.NavigateUp();
	EXPECT_FALSE(fileTreeURI.CanNavigateUp());

	EXPECT_EQ_STR(fileTreeURI.FilePath(), fileTreeURI.RootPath());

	EXPECT_EQ_STR(fileTreeURI.ToString(), std::string(directoryURIString));

	std::string diff;
	EXPECT_TRUE(dirURI.ComputePathTo(fileTreeURICopy, diff));
	EXPECT_EQ_STR(diff, std::string("Tekken 6.iso"));

	EXPECT_EQ_STR(fileURI.GetFileExtension(), std::string(".prx"));
	EXPECT_TRUE(fileURI.CanNavigateUp());  // Can now virtually navigate up one step from these.

	// These are annoying because they hide the actual filename, and we can't get at a parent folder.
	// Decided to handle the ':' as a directory separator for navigation purposes, which fixes the problem (though not the extension thing).
	AndroidContentURI downloadURI;
	EXPECT_TRUE(downloadURI.Parse(std::string(downloadURIString)));
	EXPECT_EQ_STR(downloadURI.GetLastPart(), std::string("10000000006"));
	EXPECT_TRUE(downloadURI.CanNavigateUp());
	EXPECT_TRUE(downloadURI.NavigateUp());
	// While this is not an openable valid content URI, we can still get something that we can concatenate a filename on top of.
	EXPECT_EQ_STR(downloadURI.ToString(), std::string("content://com.android.providers.downloads.documents/document/msf%3A"));
	EXPECT_EQ_STR(downloadURI.GetLastPart(), std::string("msf:"));
	downloadURI = downloadURI.WithComponent("myfile");
	EXPECT_EQ_STR(downloadURI.ToString(), std::string("content://com.android.providers.downloads.documents/document/msf%3Amyfile"));
	return true;
}

// The tests the storage test screen runs on a picked folder, here on a native one.
static bool TestStorage() {
	const Path root = UnitTestTempPath("unittest_storage");
	File::DeleteDirRecursively(root);
	EXPECT_TRUE(File::CreateFullPath(root));
	const int failures = RunStorageTests(root, [](const StorageTestResult &result) {
		if (!result.passed) {
			printf("%s: %s\n", result.name.c_str(), result.detail.c_str());
		}
	});
	File::DeleteDirRecursively(root);
	EXPECT_EQ_INT(failures, 0);
	return true;
}

static bool TestAndroidContentURIMore() {
	static const char *provider = "content://com.android.externalstorage.documents";
	// Not content URIs, or the wrong number of parts.
	AndroidContentURI bad;
	EXPECT_FALSE(bad.Parse("file:///sdcard/PSP"));
	EXPECT_FALSE(bad.Parse("content://com.android.externalstorage.documents"));
	EXPECT_FALSE(bad.Parse("content://com.android.externalstorage.documents/whatever/primary%3APSP"));
	EXPECT_FALSE(bad.Parse("content://com.android.externalstorage.documents/tree/primary%3APSP/notdocument/primary%3APSP"));
	// The file has to be in the tree.
	EXPECT_FALSE(bad.Parse("content://com.android.externalstorage.documents/tree/primary%3APSP/document/primary%3AOther"));

	// A bare tree URI, as the folder picker returns it.
	AndroidContentURI tree(std::string(provider) + "/tree/primary%3AGames%2FPSP");
	EXPECT_TRUE(tree.IsTreeURI());
	EXPECT_EQ_STR(tree.Provider(), std::string("com.android.externalstorage.documents"));
	EXPECT_EQ_STR(tree.RootPath(), std::string("primary:Games/PSP"));
	EXPECT_EQ_STR(tree.FilePath(), std::string());
	EXPECT_EQ_STR(tree.ToString(), std::string(provider) + "/tree/primary%3AGames%2FPSP");
	EXPECT_FALSE(tree.CanNavigateUp());

	// Into the tree, and back.
	AndroidContentURI root = tree.WithRootFilePath("");
	EXPECT_EQ_STR(root.FilePath(), std::string("primary:Games/PSP"));
	EXPECT_FALSE(root.CanNavigateUp());
	// The whole tree path after the volume, not the last folder. GetSysDirectory()'s PSP folder rule
	// sees this, which is why picking Games/PSP gets Games/PSP/PSP.
	EXPECT_EQ_STR(root.GetLastPart(), std::string("Games/PSP"));
	AndroidContentURI save = tree.WithRootFilePath("SAVEDATA/ULUS10000");
	EXPECT_EQ_STR(save.FilePath(), std::string("primary:Games/PSP/SAVEDATA/ULUS10000"));
	EXPECT_EQ_STR(save.GetLastPart(), std::string("ULUS10000"));
	EXPECT_TRUE(tree.TreeContains(save));
	EXPECT_EQ_STR(root.WithComponent("SAVEDATA").WithComponent("ULUS10000").ToString(), save.ToString());
	EXPECT_TRUE(save.NavigateUp());
	EXPECT_TRUE(save.NavigateUp());
	EXPECT_FALSE(save.NavigateUp());
	EXPECT_EQ_STR(save.ToString(), root.ToString());

	// Path computation stops at whole folder names.
	std::string diff;
	EXPECT_TRUE(root.ComputePathTo(tree.WithRootFilePath("SAVEDATA/x.bin"), diff));
	EXPECT_EQ_STR(diff, std::string("SAVEDATA/x.bin"));
	AndroidContentURI games(std::string(provider) + "/tree/primary%3AGames/document/primary%3AGames");
	AndroidContentURI games2(std::string(provider) + "/tree/primary%3AGames/document/primary%3AGames2%2Fx");
	EXPECT_FALSE(games.ComputePathTo(games2, diff));
	// The root of a volume ends in the colon, there's no separator to skip.
	AndroidContentURI volume(std::string(provider) + "/tree/primary%3A/document/primary%3A");
	EXPECT_EQ_STR(volume.GetLastPart(), std::string("primary:"));
	AndroidContentURI inVolume = volume.WithComponent("PSP");
	EXPECT_EQ_STR(inVolume.FilePath(), std::string("primary:PSP"));
	EXPECT_TRUE(volume.ComputePathTo(inVolume.WithComponent("SYSTEM"), diff));
	EXPECT_EQ_STR(diff, std::string("PSP/SYSTEM"));

	// Extensions.
	AndroidContentURI iso = tree.WithRootFilePath("ISO/Game.v1.ISO");
	EXPECT_EQ_STR(iso.GetFileExtension(), std::string(".iso"));
	EXPECT_EQ_STR(tree.WithRootFilePath("v1.2/Game").GetFileExtension(), std::string());
	EXPECT_EQ_STR(iso.WithExtraExtension(".bak").GetLastPart(), std::string("Game.v1.ISO.bak"));
	EXPECT_EQ_STR(iso.WithReplacedExtension(".cso").GetLastPart(), std::string("Game.v1.cso"));
	AndroidContentURI replaced;
	EXPECT_TRUE(iso.WithReplacedExtension(".iso", ".chd", &replaced));
	EXPECT_EQ_STR(replaced.GetLastPart(), std::string("Game.v1.chd"));
	EXPECT_FALSE(iso.WithReplacedExtension(".cso", ".chd", &replaced));

	// Characters that need escaping survive a round trip.
	AndroidContentURI odd = tree.WithRootFilePath("100% #1 & ä");
	AndroidContentURI reparsed(odd.ToString());
	EXPECT_EQ_STR(reparsed.FilePath(), std::string("primary:Games/PSP/100% #1 & ä"));
	EXPECT_EQ_STR(reparsed.GetLastPart(), std::string("100% #1 & ä"));
	EXPECT_EQ_STR(reparsed.ToVisualString(), reparsed.FilePath());
	return true;
}

static bool TestPathMore() {
	// Components of a POSIX-style path.
	const Path p("/storage/emulated/0/PSP/GAME/game.ISO");
	EXPECT_EQ_INT((int)p.Type(), (int)PathType::NATIVE);
	EXPECT_TRUE(p.IsAbsolute());
	EXPECT_EQ_STR(p.GetFilename(), std::string("game.ISO"));
	EXPECT_EQ_STR(p.GetFileExtension(), std::string(".iso"));
	EXPECT_EQ_STR(p.GetDirectory(), std::string("/storage/emulated/0/PSP/GAME"));
	EXPECT_EQ_STR(p.WithReplacedExtension(".cso").ToString(), std::string("/storage/emulated/0/PSP/GAME/game.cso"));
	EXPECT_EQ_STR(Path("/file").GetDirectory(), std::string("/"));
	EXPECT_EQ_STR(Path("relative").GetDirectory(), std::string("relative"));
	EXPECT_FALSE(Path("relative/dir").IsAbsolute());
	EXPECT_EQ_STR(Path(".hidden").GetFileExtension(), std::string(".hidden"));

	// The root, and navigating up to it.
	EXPECT_TRUE(Path("/").IsRoot());
	EXPECT_FALSE(Path("/").CanNavigateUp());
	EXPECT_FALSE(Path().CanNavigateUp());
	EXPECT_EQ_STR(Path("/a").NavigateUp().ToString(), std::string("/"));
	EXPECT_EQ_STR((Path("/") / "a").ToString(), std::string("/a"));
	EXPECT_EQ_STR(Path("/a/b").GetRootVolume().ToString(), std::string("/"));

	// Joining.
	Path joined("/a");
	joined /= "b";
	joined /= "c/";
	EXPECT_EQ_STR(joined.ToString(), std::string("/a/b/c"));
	EXPECT_EQ_STR((Path("/a") / "").ToString(), std::string("/a"));

	// Empty.
	EXPECT_TRUE(Path().empty());
	EXPECT_TRUE(Path("").empty());
	EXPECT_EQ_INT((int)Path("").Type(), (int)PathType::UNDEFINED);
	Path cleared("/a");
	cleared.clear();
	EXPECT_TRUE(cleared.empty());
	EXPECT_TRUE(cleared == Path());

	// Prefixes. StartsWith is a plain string prefix, ComputePathTo stops at whole folder names.
	EXPECT_TRUE(Path("/a/b/c").StartsWith(Path("/a/b")));
	EXPECT_TRUE(Path("/a/b").StartsWith(Path()));
	EXPECT_TRUE(Path("/a/bc").StartsWith(Path("/a/b")));
	// An SD card folder as Android hands it over ('-' unescaped), and a file in it built with operator/ ('-' escaped).
	const Path sdFolder("content://com.android.externalstorage.documents/tree/1234-ABCD%3AGames/document/1234-ABCD%3AGames");
	EXPECT_TRUE((sdFolder / "/Game.iso").StartsWith(sdFolder));
	EXPECT_FALSE(Path("content://com.android.externalstorage.documents/tree/1234-ABCD%3AOther/document/1234-ABCD%3AOther").StartsWith(sdFolder));
	EXPECT_TRUE(Path("/a/b/c").StartsWithGlobalAndNotEqual(Path("/a/b")));
	EXPECT_FALSE(Path("/a/b").StartsWithGlobalAndNotEqual(Path("/a/b")));
	std::string diff;
	EXPECT_FALSE(Path("/a/b").ComputePathTo(Path("/a/bcd"), diff));
	EXPECT_FALSE(Path("/a/b").ComputePathTo(Path("/x/y"), diff));
	EXPECT_FALSE(Path("/a/b/c").ComputePathTo(Path("/a/b"), diff));
	EXPECT_FALSE(Path().ComputePathTo(Path("/a/b"), diff));

	EXPECT_TRUE(Path("/Games/PSP").FilePathContainsNoCase("games/psp"));
	EXPECT_FALSE(Path("/Games/PSP").FilePathContainsNoCase("xbox"));

	// Shown relative to a root, which on Windows also flips the slashes.
#if PPSSPP_PLATFORM(WINDOWS)
	EXPECT_EQ_STR(Path("C:/ms/PSP/GAME").ToVisualString("C:/ms/"), std::string("PSP\\GAME"));
	EXPECT_EQ_STR(Path("C:/ms/PSP").ToVisualString(), std::string("C:\\ms\\PSP"));
#else
	EXPECT_EQ_STR(Path("/ms/PSP/GAME").ToVisualString("/ms/"), std::string("PSP/GAME"));
	EXPECT_EQ_STR(Path("/other/PSP").ToVisualString("/ms/"), std::string("/other/PSP"));
#endif

	// HTTP paths (Remote ISO).
	const Path http("http://192.168.1.2:8080/games/a.iso");
	EXPECT_EQ_INT((int)http.Type(), (int)PathType::HTTP);
	EXPECT_EQ_STR(http.GetFilename(), std::string("a.iso"));
	EXPECT_EQ_STR(http.GetFileExtension(), std::string(".iso"));
	EXPECT_TRUE(http.CanNavigateUp());
	EXPECT_FALSE(Path("http://192.168.1.2:8080/").CanNavigateUp());
	EXPECT_FALSE(Path("http://192.168.1.2:8080").CanNavigateUp());

	// Ordering is by string, so a sorted list keeps folders together.
	EXPECT_TRUE(Path("/a/b") < Path("/a/c"));
	EXPECT_TRUE(Path("/b") > Path("/a/z"));
	return true;
}

// A picked folder, the way the folder browser hands it back. docPath is like "primary:Games/PSP".
static Path PickedTreeURI(std::string_view docPath) {
	const std::string enc = UriEncode(docPath);
	return Path("content://com.android.externalstorage.documents/tree/" + enc + "/document/" + enc);
}

static bool TestMemstickFolderCheck() {
	using C = MemstickFolderCheck;
	const Path none;

	// Inside the current memory stick's PSP folder, case-insensitively.
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:Games/PSP/SAVEDATA"), PickedTreeURI("primary:Games")), (int)C::INSIDE_CURRENT);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:games/psp/stuff"), PickedTreeURI("primary:Games")), (int)C::INSIDE_CURRENT);
	// A folder named PSP is the PSP folder itself.
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:PSP/stuff"), PickedTreeURI("primary:PSP")), (int)C::INSIDE_CURRENT);
	// Next to the PSP folder, or a name that only starts the same, is fine.
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:Games/ISOs"), PickedTreeURI("primary:Games")), (int)C::OK);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:GamesX"), PickedTreeURI("primary:Games")), (int)C::OK);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("1234-ABCD:PSP"), PickedTreeURI("primary:PSP")), (int)C::OK);

	// Inside some other memory stick, with no current one (a reinstall).
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:Stuff/PSP/SAVEDATA"), none), (int)C::INSIDE_OTHER);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("1234-ABCD:PSP/GAME/x"), none), (int)C::INSIDE_OTHER);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:Stuff/PSP/Mine"), none), (int)C::OK);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:PSP"), none), (int)C::OK);
	// Folders only PSP data is called, below a PSP folder by any name.
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:MyPSP/SAVEDATA"), none), (int)C::INSIDE_OTHER);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:MyPSP/ppsspp_state/x"), none), (int)C::INSIDE_OTHER);

	// Native storage paths and content URIs are compared by location.
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:PSP/GAME"), Path("/storage/emulated/0")), (int)C::INSIDE_CURRENT);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(Path("/storage/emulated/0"), PickedTreeURI("primary:PSP")), (int)C::SAME_PSP_FOLDER);
	// Other names for internal storage, typed in on old versions.
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:"), Path("/mnt/sdcard")), (int)C::SAME_PSP_FOLDER);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:PSP"), Path("/storage/self/primary/PSP")), (int)C::SAME_PSP_FOLDER);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("1234-ABCD:Mine/PSP/TEXTURES"), Path("/storage/1234-ABCD/Mine")), (int)C::INSIDE_CURRENT);

	// The current memory stick is inside the new one's PSP folder: switching is fine, moving isn't.
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(PickedTreeURI("primary:Games"), PickedTreeURI("primary:Games/PSP/Weird")), (int)C::CONTAINS_CURRENT);

	// Native paths: a memory stick in use among the parents is found on disk, whatever the folder names.
	const Path root = UnitTestTempPath("unittest_memstick_check");
	File::DeleteDirRecursively(root);
	EXPECT_TRUE(File::CreateFullPath(root / "ms/PSP/SAVEDATA"));
	EXPECT_TRUE(File::CreateFullPath(root / "ms/PSP/Mine/deeper"));
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "ms/PSP/Mine/deeper", none), (int)C::INSIDE_OTHER);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "ms/PSP", none), (int)C::OK);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "ms", none), (int)C::OK);
	EXPECT_TRUE(FolderSeemsToBeUsed(root / "ms"));
	EXPECT_TRUE(FolderSeemsToBeUsed(root / "ms/PSP"));
	EXPECT_FALSE(FolderSeemsToBeUsed(root / "ms/PSP/Mine"));

	// A PSP folder by another name: refused itself (the data would go into a new PSP folder inside), and so
	// is anything in it.
	EXPECT_TRUE(File::CreateFullPath(root / "renamed/SAVEDATA"));
	EXPECT_TRUE(File::CreateFullPath(root / "renamed/SYSTEM"));
	EXPECT_TRUE(File::CreateFullPath(root / "renamed/Mine"));
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "renamed", none), (int)C::LOOKS_LIKE_PSP_FOLDER);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "renamed/Mine", none), (int)C::INSIDE_OTHER);
	// Its parent is fine, if it's named PSP.
	EXPECT_TRUE(File::Rename(root / "renamed", root / "PSP"));
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "PSP", none), (int)C::OK);
	// A SAVEDATA alone doesn't make a PSP folder.
	EXPECT_TRUE(File::CreateFullPath(root / "other/SAVEDATA"));
	EXPECT_TRUE(File::CreateFullPath(root / "other/Mine"));
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "other", none), (int)C::OK);
	EXPECT_EQ_INT((int)CheckNewMemstickFolder(root / "other/Mine", none), (int)C::OK);
	File::DeleteDirRecursively(root);
	return true;
}

static bool TestMemstickMove() {
	const Path root = UnitTestTempPath("unittest_memstick_move");
	File::DeleteDirRecursively(root);
	const Path src = root / "old";
	const Path dest = root / "new";
	EXPECT_TRUE(File::CreateFullPath(src / "PSP/SAVEDATA/GAME1"));
	EXPECT_TRUE(File::CreateFullPath(src / "PSP/SYSTEM"));
	EXPECT_TRUE(File::WriteStringToFile(true, "save", src / "PSP/SAVEDATA/GAME1/DATA.BIN"));
	EXPECT_TRUE(File::WriteStringToFile(true, "ini", src / "PSP/SYSTEM/ppsspp.ini"));
	// A non-empty SAVEDATA already there can't be renamed over, which forces the copy path.
	EXPECT_TRUE(File::CreateFullPath(dest / "PSP/SAVEDATA/GAME2"));
	EXPECT_TRUE(File::WriteStringToFile(true, "other", dest / "PSP/SAVEDATA/GAME2/DATA.BIN"));

	MoveProgressReporter progress;
	bool committed = false;
	MoveResult *result = MoveDirectoryContentsSafe(src, dest, progress, [&]() {
		// The originals are still there when the new folder gets saved.
		committed = File::Exists(src / "PSP/SAVEDATA/GAME1/DATA.BIN");
		return true;
	});
	const bool success = result && result->success;
	delete result;
	EXPECT_TRUE(success);
	EXPECT_TRUE(committed);
	EXPECT_TRUE(File::Exists(dest / "PSP/SAVEDATA/GAME1/DATA.BIN"));
	EXPECT_TRUE(File::Exists(dest / "PSP/SAVEDATA/GAME2/DATA.BIN"));
	EXPECT_TRUE(File::Exists(dest / "PSP/SYSTEM/ppsspp.ini"));
	// Moved, not copied.
	EXPECT_FALSE(File::Exists(src / "PSP/SAVEDATA/GAME1/DATA.BIN"));
	EXPECT_FALSE(File::Exists(src / "PSP/SAVEDATA"));
	EXPECT_FALSE(File::Exists(src / "PSP/SYSTEM"));

	// Into its own PSP folder: refused, and nothing touched.
	result = MoveDirectoryContentsSafe(dest, dest / "PSP/SAVEDATA", progress);
	const bool refused = result && !result->success;
	delete result;
	EXPECT_TRUE(refused);
	EXPECT_TRUE(File::Exists(dest / "PSP/SAVEDATA/GAME1/DATA.BIN"));

	// A move that fails after part of it was renamed, and part copied, puts everything back.
	File::DeleteDirRecursively(root);
	EXPECT_TRUE(File::CreateFullPath(src / "PSP/AAA"));
	EXPECT_TRUE(File::CreateFullPath(src / "PSP/SAVEDATA/GAME1"));
	EXPECT_TRUE(File::WriteStringToFile(true, "a", src / "PSP/AAA/A.BIN"));
	EXPECT_TRUE(File::WriteStringToFile(true, "save", src / "PSP/SAVEDATA/GAME1/DATA.BIN"));
	EXPECT_TRUE(File::CreateFullPath(dest / "PSP/SAVEDATA/GAME2"));
	EXPECT_TRUE(File::WriteStringToFile(true, "other", dest / "PSP/SAVEDATA/GAME2/DATA.BIN"));
	result = MoveDirectoryContentsSafe(src, dest, progress, []() { return false; });
	const bool undone = result && !result->success && !result->partlyMoved;
	delete result;
	EXPECT_TRUE(undone);
	EXPECT_TRUE(File::Exists(src / "PSP/AAA/A.BIN"));
	EXPECT_TRUE(File::Exists(src / "PSP/SAVEDATA/GAME1/DATA.BIN"));
	EXPECT_FALSE(File::Exists(dest / "PSP/AAA"));
	EXPECT_FALSE(File::Exists(dest / "PSP/SAVEDATA/GAME1"));
	EXPECT_TRUE(File::Exists(dest / "PSP/SAVEDATA/GAME2/DATA.BIN"));

	File::DeleteDirRecursively(root);

	// memstick_dir.txt is replaced, with nothing left beside it.
	const Path oldInternal = g_Config.internalDataDirectory;
	g_Config.internalDataDirectory = UnitTestTempPath("unittest_memstick_dirfile");
	File::DeleteDirRecursively(g_Config.internalDataDirectory);
	EXPECT_TRUE(File::CreateFullPath(g_Config.internalDataDirectory));
	const Path dirFile = g_Config.internalDataDirectory / "memstick_dir.txt";
	std::string contents;
	bool dirFileOK = WriteMemstickDirFile(Path("/first/folder")) && WriteMemstickDirFile(Path("/second")) && File::ReadTextFileToString(dirFile, &contents);
	const bool tempLeft = File::Exists(g_Config.internalDataDirectory / "memstick_dir.txt.tmp");
	File::DeleteDirRecursively(g_Config.internalDataDirectory);
	g_Config.internalDataDirectory = oldInternal;
	EXPECT_TRUE(dirFileOK);
	EXPECT_EQ_STR(contents, std::string("/second"));
	EXPECT_FALSE(tempLeft);
	return true;
}

class UnitTestWordWrapper : public WordWrapper {
public:
	UnitTestWordWrapper(std::string_view str, float maxW, int flags)
		: WordWrapper(str, maxW, flags) {
	}

protected:
	float MeasureWidth(std::string_view str) override {
		// Simple case for unit testing.
		int w = 0;
		for (UTF8 utf(str); !utf.end(); ) {
			uint32_t c = utf.next();
			switch (c) {
			case ' ':
			case '.':
				w += 1;
				break;
			case 0x00AD:
				// No width for soft hyphens.
				break;
			default:
				w += 2;
				break;
			}
		}

		return w;
	}
};

// Leaves trailing spaces out of the width, like DirectWrite.
class TrimmingUnitTestWordWrapper : public UnitTestWordWrapper {
public:
	using UnitTestWordWrapper::UnitTestWordWrapper;

protected:
	float MeasureWidth(std::string_view str) override {
		while (!str.empty() && str.back() == ' ') {
			str.remove_suffix(1);
		}
		return UnitTestWordWrapper::MeasureWidth(str);
	}
};

#define EXPECT_WORDWRAP_EQ_STR(a, l, f, b) if (UnitTestWordWrapper(a, l, f).Wrapped() != b) { printf("%s: Test Fail (%d, %s)\n%s\nvs\n%s\n", __FUNCTION__, l, #f, UnitTestWordWrapper(a, l, f).Wrapped().c_str(), std::string(b).c_str()); return false; }

static bool TestWrapText() {
	// The space before "cde" must count even if the measurer drops trailing spaces, and the
	// hard newline must not add an empty line.
	{
		const std::string wrapped = TrimmingUnitTestWordWrapper("ab cde\nf", 10, FLAG_WRAP_TEXT).Wrapped();
		if (wrapped != "ab \ncde\nf") {
			printf("%s: Test Fail (trimming measurer)\n%s\n", __FUNCTION__, wrapped.c_str());
			return false;
		}
	}

	// If there's enough space, it shouldn't wrap.  This is exactly enough.
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, 0, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, FLAG_WRAP_TEXT, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, FLAG_ELLIPSIZE_TEXT, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello");

	// Try a single word that doesn't fit in the space.
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, 0, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, FLAG_WRAP_TEXT, "Hel\nlo");
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, FLAG_ELLIPSIZE_TEXT, "H...");
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "H...");

	// Now, multiple words.
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, 0, "Hello goodbye");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, FLAG_WRAP_TEXT, "Hello \ngoodbye");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, FLAG_ELLIPSIZE_TEXT, "Hello...");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello \ngoodbye");

	// Multiple words with something short after...
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, 0, "Hello goodbye ");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, FLAG_WRAP_TEXT, "Hello \ngoodbye \nyes");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, FLAG_ELLIPSIZE_TEXT, "Hello...");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello \ngoodbye \nyes");

	// Now, multiple words, but only the first fits.
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, 0, "Hello ");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, FLAG_WRAP_TEXT, "Hello \ngoodb\nye");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, FLAG_ELLIPSIZE_TEXT, "Hel...");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello \ngoo...");

	// How about the shy character?
	const std::string shyTestString = StringFromFormat("Very%c%clong", 0xC2, 0xAD);
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, 0, shyTestString);
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, FLAG_WRAP_TEXT, "Very-\nlong");
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, FLAG_ELLIPSIZE_TEXT, "Very...");
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Very-\nlong");

	// Newlines should not be removed and should influence wrapping.
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, 0, "Hello\ngoodbye ");
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, FLAG_WRAP_TEXT, "Hello\ngoodbye \nyes\nno");
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, FLAG_ELLIPSIZE_TEXT, "Hello\ngoodb...\nno");
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello\ngoodbye \nyes\nno");

	return true;
}

// Against ppsspp-re geprobe's swz.py, the layout that fits exp8-exp10.
static bool TestDepthSwizzle() {
	static const struct {
		uint32_t translation;
		bool color32;
		uint32_t linear;
		uint32_t stored;
	} cases[] = {
		{ 0x0, false, 0x088000, 0x088600 },
		{ 0x0, false, 0x08a0e2, 0x08a6e2 },
		{ 0x0, false, 0x1ffffe, 0x1ff9fe },
		{ 0x0, false, 0x14b9ac, 0x14bfac },
		{ 0x0, false, 0x09a782, 0x09a182 },
		{ 0x0, true, 0x088000, 0x088600 },
		{ 0x0, true, 0x08a0e2, 0x08a6e2 },
		{ 0x0, true, 0x1ffffe, 0x1ff9fe },
		{ 0x0, true, 0x1944c8, 0x1944c8 },
		{ 0x0, true, 0x03171e, 0x03111e },
		{ 0x200, false, 0x088000, 0x089040 },
		{ 0x200, false, 0x08a0e2, 0x08b0a2 },
		{ 0x200, false, 0x1ffffe, 0x1fefbe },
		{ 0x200, false, 0x04a2ca, 0x04b28a },
		{ 0x200, false, 0x06063a, 0x06167a },
		{ 0x200, true, 0x088000, 0x089040 },
		{ 0x200, true, 0x08a0e2, 0x08b182 },
		{ 0x200, true, 0x1ffffe, 0x1fefbe },
		{ 0x200, true, 0x176772, 0x1776b2 },
		{ 0x200, true, 0x03b640, 0x03a6c0 },
		{ 0x400, false, 0x088000, 0x08a040 },
		{ 0x400, false, 0x08a0e2, 0x0880a2 },
		{ 0x400, false, 0x1ffffe, 0x1fdfbe },
		{ 0x400, false, 0x0dbd9c, 0x0d9ddc },
		{ 0x400, false, 0x026654, 0x024614 },
		{ 0x400, true, 0x088000, 0x08a040 },
		{ 0x400, true, 0x08a0e2, 0x088182 },
		{ 0x400, true, 0x1ffffe, 0x1fdfbe },
		{ 0x400, true, 0x058028, 0x05a008 },
		{ 0x400, true, 0x1bc0d8, 0x1be1d8 },
		{ 0x800, false, 0x088000, 0x08c040 },
		{ 0x800, false, 0x08a0e2, 0x08e0a2 },
		{ 0x800, false, 0x1ffffe, 0x1fbfbe },
		{ 0x800, false, 0x1ac354, 0x1a8314 },
		{ 0x800, false, 0x047882, 0x0438c2 },
		{ 0x800, true, 0x088000, 0x08c040 },
		{ 0x800, true, 0x08a0e2, 0x08e182 },
		{ 0x800, true, 0x1ffffe, 0x1fbfbe },
		{ 0x800, true, 0x0f6704, 0x0f2664 },
		{ 0x800, true, 0x05ce3c, 0x058c3c },
		{ 0x1000, false, 0x088000, 0x080040 },
		{ 0x1000, false, 0x08a0e2, 0x0820a2 },
		{ 0x1000, false, 0x1ffffe, 0x1f7fbe },
		{ 0x1000, false, 0x1b2b52, 0x1bab12 },
		{ 0x1000, false, 0x03c876, 0x034836 },
		{ 0x1000, true, 0x088000, 0x080040 },
		{ 0x1000, true, 0x08a0e2, 0x082182 },
		{ 0x1000, true, 0x1ffffe, 0x1f7fbe },
		{ 0x1000, true, 0x07ec5e, 0x0768fe },
		{ 0x1000, true, 0x0e498c, 0x0ec36c },
	};
	for (const auto &c : cases) {
		EXPECT_EQ_HEX(GetDepthLayout(c.translation, c.color32).Stored(c.linear), c.stored);
	}
	return true;
}

static bool TestSmallDataConvert() {
	float f[4] = { 1.0f / 255.0f, 2.0f / 255.0f, 3.0f / 255.0f, 4.0f / 255.f };
	uint32_t result = Float4ToUint8x4_NoClamp(f);
	EXPECT_EQ_HEX(result, 0x04030201);
	result = Float4ToUint8x4(f);
	EXPECT_EQ_HEX(result, 0x04030201);
	return true;
}

bool TestInputMapping() {
	InputMapping mapping;
	mapping.deviceId = DEVICE_ID_PAD_0;
	mapping.keyCode = 20;
	InputMapping mapping2;
	mapping2.deviceId = DEVICE_ID_PAD_8;
	mapping2.keyCode = 38;
	std::string cfg = mapping.ToConfigString();

	InputMapping parsedMapping = InputMapping::FromConfigString(cfg);
	EXPECT_EQ_INT(parsedMapping.deviceId, mapping.deviceId);
	EXPECT_EQ_INT(parsedMapping.keyCode, mapping.keyCode);

	using KeyMap::MultiInputMapping;
	MultiInputMapping multi(mapping);

	EXPECT_EQ_STR(multi.ToConfigString(), mapping.ToConfigString());

	multi.mappings.push_back(mapping2);
	EXPECT_FALSE(multi.EqualsSingleMapping(mapping));
	EXPECT_TRUE(multi.mappings.contains(mapping2));
	EXPECT_TRUE(multi.mappings.contains(mapping));

	std::string cfgMulti = multi.ToConfigString();

	EXPECT_EQ_STR(cfgMulti, std::string("10-20:18-38"));

	MultiInputMapping parsedMulti = MultiInputMapping::FromConfigString(cfgMulti);

	EXPECT_EQ_INT((int)parsedMulti.mappings.size(), 2);

	// OK, both single and multiple mappings parse. Let's now see if the old parsing can handle a multimapping.
	// This is a requirement for the new format.

	InputMapping parsedMultiSingle = InputMapping::FromConfigString(cfgMulti);  // yes this is an intentional mismatch
	// We should get the first mapping.
	EXPECT_TRUE(parsedMultiSingle == mapping);
	return true;
}

// Records what the ControlMapper tells us, so a test can check it.
class TestControlListener : public ControlListener {
public:
	void OnVKey(VirtKey vkey, bool down) override {
		vkeyDown[vkey] = down;
	}
	void UpdatePSPButtons(uint32_t buttonMask, uint32_t changedMask) override {
		buttons = (buttons & ~changedMask) | buttonMask;
	}
	uint32_t buttons = 0;
	std::map<VirtKey, bool> vkeyDown;
};

static bool SendKey(ControlMapper *mapper, int keyCode, bool down) {
	KeyInput key{};
	key.deviceId = DEVICE_ID_PAD_0;
	key.keyCode = (InputKeyCode)keyCode;
	key.flags = down ? KeyInputFlags::DOWN : KeyInputFlags::UP;
	return mapper->Key(key);
}

// A mapping shouldn't fire when a longer mapping sharing an input with it is held. See #20621.
bool TestComboSuppression() {
	using KeyMap::MultiInputMapping;

	InputMapping a(DEVICE_ID_PAD_0, NKCODE_BUTTON_1);
	InputMapping b(DEVICE_ID_PAD_0, NKCODE_BUTTON_2);

	KeyMap::ClearAllMappings();
	KeyMap::SetInputMapping(CTRL_CIRCLE, MultiInputMapping(a), true);
	KeyMap::SetInputMapping(CTRL_SQUARE, MultiInputMapping(b), true);
	MultiInputMapping combo(a);
	combo.mappings.push_back(b);
	KeyMap::SetInputMapping(VIRTKEY_PAUSE, combo, true);

	TestControlListener listener;
	ControlMapper mapper;
	mapper.AddListener(&listener);

	// A on its own presses Circle.
	SendKey(&mapper, NKCODE_BUTTON_1, true);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_CIRCLE), (int)CTRL_CIRCLE);
	EXPECT_FALSE(listener.vkeyDown[VIRTKEY_PAUSE]);

	// Adding B completes the combo, so Circle lets go and Square never presses.
	SendKey(&mapper, NKCODE_BUTTON_2, true);
	EXPECT_TRUE(listener.vkeyDown[VIRTKEY_PAUSE]);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_CIRCLE), 0);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_SQUARE), 0);

	// Letting go of B ends the combo, and since A is still held, Circle comes back.
	SendKey(&mapper, NKCODE_BUTTON_2, false);
	EXPECT_FALSE(listener.vkeyDown[VIRTKEY_PAUSE]);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_CIRCLE), (int)CTRL_CIRCLE);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_SQUARE), 0);

	// And releasing A leaves nothing pressed.
	SendKey(&mapper, NKCODE_BUTTON_1, false);
	EXPECT_EQ_INT((int)(listener.buttons & (CTRL_CIRCLE | CTRL_SQUARE)), 0);

	// B on its own still presses Square - suppression only applies while the combo is held.
	SendKey(&mapper, NKCODE_BUTTON_2, true);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_SQUARE), (int)CTRL_SQUARE);
	EXPECT_FALSE(listener.vkeyDown[VIRTKEY_PAUSE]);
	SendKey(&mapper, NKCODE_BUTTON_2, false);

	mapper.RemoveListener(&listener);
	KeyMap::ClearAllMappings();
	return true;
}

// Saved mappings to axes a platform used to send by mistake load as the right ones. See #21871.
bool TestLegacyAxisRemap() {
	using KeyMap::MultiInputMapping;

	const InputMapping oldRightX(DEVICE_ID_PAD_0, JOYSTICK_AXIS_PRESSURE, -1);
	const InputMapping oldTrigger(DEVICE_ID_PAD_0, JOYSTICK_AXIS_TOUCH_MINOR, +1);
	const InputMapping otherDevice(DEVICE_ID_PAD_1, JOYSTICK_AXIS_PRESSURE, -1);
	const InputMapping button(DEVICE_ID_PAD_0, NKCODE_BUTTON_1);

	IniFile ini;
	std::istringstream stream("[ControlMapping]\n"
		"RightAn.Left = " + oldRightX.ToConfigString() + "," + otherDevice.ToConfigString() + "\n"
		"Pause = " + button.ToConfigString() + ":" + oldTrigger.ToConfigString() + "\n");
	EXPECT_TRUE(ini.Load(stream));

	static const KeyMap::AxisRemap remaps[] = {
		{ JOYSTICK_AXIS_PRESSURE, JOYSTICK_AXIS_Z },
		{ JOYSTICK_AXIS_TOUCH_MINOR, JOYSTICK_AXIS_RTRIGGER },
	};
	KeyMap::SetLegacyAxisRemap(DEVICE_ID_PAD_0, remaps, ARRAY_SIZE(remaps));
	KeyMap::LoadFromIni(ini);
	KeyMap::SetLegacyAxisRemap(DEVICE_ID_DEFAULT, nullptr, 0);

	std::vector<MultiInputMapping> mappings;
	KeyMap::InputMappingsFromPspButton(VIRTKEY_AXIS_RIGHT_X_MIN, &mappings, false);
	EXPECT_EQ_INT((int)mappings.size(), 2);
	EXPECT_TRUE(mappings[0] == MultiInputMapping(InputMapping(DEVICE_ID_PAD_0, JOYSTICK_AXIS_Z, -1)));
	// Only the given device is remapped.
	EXPECT_TRUE(mappings[1] == MultiInputMapping(otherDevice));

	// Each part of a combo is remapped, and buttons are left alone.
	MultiInputMapping combo(button);
	combo.mappings.push_back(InputMapping(DEVICE_ID_PAD_0, JOYSTICK_AXIS_RTRIGGER, +1));
	mappings.clear();
	KeyMap::InputMappingsFromPspButton(VIRTKEY_PAUSE, &mappings, false);
	EXPECT_EQ_INT((int)mappings.size(), 1);
	EXPECT_TRUE(mappings[0] == combo);

	KeyMap::ClearAllMappings();
	return true;
}

bool TestEscapeMenuString() {
	char c;
	std::string temp = UnescapeMenuString("&File", &c);
	EXPECT_EQ_INT((int)c, (int)'F');
	EXPECT_EQ_STR(temp, std::string("File"));
	temp = UnescapeMenuString("U&til", &c);
	EXPECT_EQ_INT((int)c, (int)'t');
	EXPECT_EQ_STR(temp, std::string("Util"));
	temp = UnescapeMenuString("Ed&it", nullptr);
	EXPECT_EQ_STR(temp, std::string("Edit"));
	temp = UnescapeMenuString("Cut && Paste", nullptr);
	EXPECT_EQ_STR(temp, std::string("Cut & Paste"));
	temp = UnescapeMenuString("&A&B", &c);
	EXPECT_EQ_STR(temp, std::string("AB"));
	EXPECT_EQ_INT((int)c, (int)'A');
	return true;
}

bool TestSubstitutions() {
	std::string output = ApplySafeSubstitutions("%3 %2 %1", "a", "b", "c");
	EXPECT_EQ_STR(output, std::string("c b a"));
	return true;
}

bool TestIniFile() {
	const std::string testLine = "adsf\\#asdf = jkl\\# # comment";
	const std::string testLine2 = "# Just a comment";

	std::string temp;
	ParsedIniLine line(testLine);
	line.Reconstruct(&temp);
	EXPECT_EQ_STR(testLine, temp);

	temp.clear();
	ParsedIniLine line2(testLine2);
	line2.Reconstruct(&temp);

	EXPECT_EQ_STR(testLine2, temp);
	return true;
}

inline u32 ReferenceRGBA5551ToRGBA8888(u16 src) {
	u8 r = Convert5To8((src >> 0) & 0x1F);
	u8 g = Convert5To8((src >> 5) & 0x1F);
	u8 b = Convert5To8((src >> 10) & 0x1F);
	u8 a = (src >> 15) & 0x1;
	a = (a) ? 0xff : 0;
	return (a << 24) | (b << 16) | (g << 8) | r;
}

inline u32 ReferenceRGB565ToRGBA8888(u16 src) {
	u8 r = Convert5To8((src >> 0) & 0x1F);
	u8 g = Convert6To8((src >> 5) & 0x3F);
	u8 b = Convert5To8((src >> 11) & 0x1F);
	u8 a = 0xFF;
	return (a << 24) | (b << 16) | (g << 8) | r;
}

bool TestColorConv() {
	// Can exhaustively test the 16->32 conversions.
	for (int i = 0; i < 65536; i++) {
		u16 col16 = i;

		u32 reference = ReferenceRGBA5551ToRGBA8888(col16);
		u32 value = RGBA5551ToRGBA8888(col16);
		EXPECT_EQ_INT(reference, value);

		reference = ReferenceRGB565ToRGBA8888(col16);
		value = RGB565ToRGBA8888(col16);
		EXPECT_EQ_INT(reference, value);
	}

	return true;
}

CharQueue GetQueue() {
	CharQueue queue(5);
	return queue;
}

bool TestCharQueue() {
	// We use a tiny block size for testing.
	CharQueue queue = GetQueue();

	// Add 16 chars.
	queue.push_back("abcdefghijkl");
	queue.push_back("mnop");

	std::string testStr;
	queue.iterate_blocks([&](const char *buf, size_t sz) {
		testStr.append(buf, sz);
		return true;
	});
	EXPECT_EQ_STR(testStr, std::string("abcdefghijklmnop"));

	EXPECT_EQ_CHAR(queue.peek(11), 'l');
	EXPECT_EQ_CHAR(queue.peek(12), 'm');
	EXPECT_EQ_CHAR(queue.peek(15), 'p');
	EXPECT_EQ_INT(queue.block_count(), 3);  // Didn't fit in the first block, so the two pushes above should have each created one additional block.
	EXPECT_EQ_INT(queue.size(), 16);
	char dest[15];
	EXPECT_EQ_INT(queue.pop_front_bulk(dest, 4), 4);
	EXPECT_EQ_INT(queue.size(), 12);
	EXPECT_EQ_MEM(dest, "abcd", 4);
	EXPECT_EQ_INT(queue.pop_front_bulk(dest, 6), 6);
	EXPECT_EQ_INT(queue.size(), 6);
	EXPECT_EQ_MEM(dest, "efghij", 6);
	queue.push_back("qr");
	EXPECT_EQ_INT(queue.pop_front_bulk(dest, 4), 4);  // should pop off klmn
	EXPECT_EQ_MEM(dest, "klmn", 4);
	EXPECT_EQ_INT(queue.size(), 4);
	EXPECT_EQ_CHAR(queue.peek(3), 'r');
	queue.pop_front_bulk(dest, 4);
	EXPECT_EQ_MEM(dest, "opqr", 4);
	EXPECT_TRUE(queue.empty());
	queue.push_back("asdf");
	EXPECT_EQ_INT(queue.next_crlf_offset(), -1);
	queue.push_back("\r\r\n");
	EXPECT_EQ_INT(queue.next_crlf_offset(), 5);
	return true;
}

bool TestBuffer() {
	Buffer b = Buffer::Void();
	b.Append("hello");
	b.Append("world");
	std::string temp;
	b.Take(10, &temp);
	EXPECT_EQ_STR(temp, std::string("helloworld"));
	return true;
}

#if PPSSPP_ARCH(SSE2) && (defined(__GNUC__) || defined(__clang__) || defined(__INTEL_COMPILER))
[[gnu::target("sse4.1")]]
#endif
bool TestSIMD() {
#if PPSSPP_ARCH(SSE2)
	__m128i x = _mm_set_epi16(0, 0x4444, 0, 0x3333, 0, 0x2222, 0, 0x1111);
	__m128i y = _mm_packu_epi32_SSE2(x);

	uint64_t testdata[2];
	_mm_store_si128((__m128i *)testdata, y);
	EXPECT_EQ_INT(testdata[0], 0x4444333322221111);
	EXPECT_EQ_INT(testdata[1], 0);

	__m128i a = _mm_set_epi16(0, 0x4444, 0, 0x3333, 0, 0x2222, 0, 0x1111);
	__m128i b = _mm_set_epi16(0, (int16_t)0x8888, 0, 0x7777, 0, 0x6666, 0, 0x5555);
	__m128i c = _mm_packu2_epi32_SSE2(a, b);
	__m128i d = _mm_packu1_epi32_SSE2(b);

	uint64_t testdata2[4];
	_mm_store_si128((__m128i *)testdata2, c);
	_mm_store_si128((__m128i *)testdata2 + 1, d);
	EXPECT_EQ_INT(testdata2[0], 0x4444333322221111);
	EXPECT_EQ_INT(testdata2[1], 0x8888777766665555);
	EXPECT_EQ_INT(testdata2[2], 0x8888777766665555);
	EXPECT_EQ_INT(testdata2[2], 0x8888777766665555);
#endif

	const int testval[2][4] = {
		{ 0x1000, 0x2000, 0x3000, 0x7000 },
		{ -0x1000, -0x2000, -0x3000, -0x7000 }
	};

	for (int i = 0; i < 2; i++) {
		Vec4S32 s = Vec4S32::Load(testval[i]);
		Vec4S32 square = s * s;
		Vec4S32 square16 = s.Mul16(s);
		EXPECT_EQ_INT(square[0], square16[0]);
		EXPECT_EQ_INT(square[1], square16[1]);
		EXPECT_EQ_INT(square[2], square16[2]);
		EXPECT_EQ_INT(square[3], square16[3]);
	}
	return true;
}

bool TestVolumeFunc() {
	for (int i = 0; i <= 20; i++) {
		float mul = Volume10ToMultiplier(i);

		int vol100 = MultiplierToVolume100(mul);
		float mul2 = Volume100ToMultiplier(vol100);

		bool smaller = (fabsf(mul2 - mul) < 0.02f);
		EXPECT_TRUE(smaller);
		// printf("%d -> %f -> %d -> %f\n", i, mul, vol100, mul2);
	}
	return true;
}

// The info setters have to work in constant expressions, since the config tables are constexpr.
static constexpr const char *testChoices[] = { "Off", "On", "Auto" };
static constexpr ConfigSetting testSliderSetting = ConfigSetting("TestSlider", ConfigSettingOffset<int>{ 0 }, 50, CfgFlag::DEFAULT)
	.Label(I18NCat::AUDIO, "Test slider").Range(0, 100, 5).Units("%").ZeroLabel("Off").NegativeLabel("Disabled");
static_assert(testSliderSetting.Info().HasRange() && !testSliderSetting.Info().HasChoices());
static_assert(testSliderSetting.Info().zeroLabel && testSliderSetting.Info().negativeLabel);
static constexpr ConfigSetting testChoiceSetting = ConfigSetting("TestChoice", ConfigSettingOffset<int>{ 0 }, 1, CfgFlag::DEFAULT)
	.Label(I18NCat::AUDIO, "Test choice").Choices(testChoices, 1);
static_assert(testChoiceSetting.Info().choiceCount == 3 && testChoiceSetting.Info().choiceMin == 1 && !testChoiceSetting.Info().HasRange());

bool TestConfigSettings() {
	g_Config.Init();

	const ConfigSettingRef *ref = Config::FindSetting(&g_Config.iUIVolume);
	EXPECT_TRUE(ref && ref->setting->IniKey() == "UIVolume");
	EXPECT_EQ_INT(Config::GetDefaultValueInt(&g_Config.iUIVolume), 75);

	// Blocks that reset as a whole, where the default can depend on which block it is.
	EXPECT_EQ_FLOAT(Config::GetDefaultValueFloat(&g_Config.displayLayoutLandscape.fDisplayOffsetY), 0.5f);
	EXPECT_EQ_FLOAT(Config::GetDefaultValueFloat(&g_Config.displayLayoutPortrait.fDisplayOffsetY), 0.25f);
	EXPECT_EQ_INT(Config::GetDefaultValueInt(&g_Config.gestureControls[1].iSwipeUp), 0);

	int oldVolume = g_Config.iUIVolume;
	g_Config.iUIVolume = 10;
	EXPECT_TRUE(Config::RestoreSettingToDefault(&g_Config.iUIVolume));
	EXPECT_EQ_INT(g_Config.iUIVolume, 75);
	EXPECT_FALSE(Config::RestoreSettingToDefault(&g_Config.iUIVolume));
	g_Config.iUIVolume = oldVolume;

	float oldOffsetY = g_Config.displayLayoutPortrait.fDisplayOffsetY;
	g_Config.displayLayoutPortrait.fDisplayOffsetY = 0.9f;
	EXPECT_TRUE(Config::RestoreSettingToDefault(&g_Config.displayLayoutPortrait.fDisplayOffsetY));
	EXPECT_EQ_FLOAT(g_Config.displayLayoutPortrait.fDisplayOffsetY, 0.25f);
	g_Config.displayLayoutPortrait.fDisplayOffsetY = oldOffsetY;

	// AnalogGesture used to be a bool, enabling the left stick.
	GestureControlConfig &zone = g_Config.gestureControls[1];
	const int oldAnalogGesture = zone.iAnalogGesture;
	const ConfigSettingRef *gestureRef = Config::FindSetting(&zone.iAnalogGesture);
	EXPECT_TRUE(gestureRef != nullptr);
	Section section("GestureControls.Right");
	section.Set("AnalogGesture", "True");
	EXPECT_TRUE(gestureRef->setting->ReadFromIniSection(&zone, &section, true));
	EXPECT_EQ_INT(zone.iAnalogGesture, (int)AnalogGestureStick::LEFT);
	section.Set("AnalogGesture", "False");
	EXPECT_TRUE(gestureRef->setting->ReadFromIniSection(&zone, &section, true));
	EXPECT_EQ_INT(zone.iAnalogGesture, (int)AnalogGestureStick::OFF);
	section.Set("AnalogGesture", "2");
	EXPECT_TRUE(gestureRef->setting->ReadFromIniSection(&zone, &section, true));
	EXPECT_EQ_INT(zone.iAnalogGesture, (int)AnalogGestureStick::RIGHT);
	gestureRef->setting->WriteToIniSection(&zone, &section);
	std::string written;
	EXPECT_TRUE(section.Get("AnalogGesture", &written));
	EXPECT_EQ_STR(written, std::string("2"));
	zone.iAnalogGesture = oldAnalogGesture;
	return true;
}

bool TestLinAlg() {
	static const float m1[16] = {
		1, 2, 3, 4,
		5, 6, 7, 8,
		9, 10, 11, 12,
		13, 14, 15, 16
	};
	static const float m2[16] = {
		56, 0, 24, 2,
		0.5f, 35, 2, 4,
		1, 6, 1, 2,
		4, 0, -1, -4
	};
	static const float correct[16] = {
		298.f, 380.f, 462.f, 544.f,
		245.5f, 287.f, 328.5f, 370.f,
		66.f, 76.f, 86.f, 96.f,
		-57.f, -58.f, -59.f, -60.f,
	};

	float d[16]{};

	fast_matrix_mul_4x4(d, m1, m2);

	for (int i = 0; i < 16; i += 4) {
		// printf("%0.2f, %0.2f, %0.2f, %0.2f,\n", d[i], d[i + 1], d[i + 2], d[i + 3]);
	}

	for (int i = 0; i < 16; i++) {
		EXPECT_EQ_FLOAT(d[i], correct[i]);
	}


	// OK, now test 4x3 multiplication.
	float a4x4[16];
	float b4x4[16];

	ConvertMatrix4x3To4x4(a4x4, m1);
	ConvertMatrix4x3To4x4(b4x4, m1);
	Matrix4ByMatrix4(d, a4x4, b4x4);

	for (int i = 0; i < 16; i += 4) {
		// printf("%0.2f, %0.2f, %0.2f, %0.2f,\n", d[i], d[i + 1], d[i + 2], d[i + 3]);
	}

	static const float correct4x4[16] = {
		30.00, 36.00, 42.00, 0.00,
		66.00, 81.00, 96.00, 0.00,
		102.00, 126.00, 150.00, 0.00,
		148.00, 182.00, 216.00, 1.00,
	};

	for (int i = 0; i < 16; i++) {
		EXPECT_EQ_FLOAT(d[i], correct4x4[i]);
	}

	ConvertMatrix4x3To4x4Transposed(b4x4, m1);
	Matrix4ByMatrix4(d, a4x4, b4x4);

	static const float correct4x4transposed[16] = {
		14.00, 32.00, 50.00, 68.00,
		32.00, 77.00, 122.00, 167.00,
		50.00, 122.00, 194.00, 266.00,
		68.00, 167.00, 266.00, 366.00,
	};

	for (int i = 0; i < 16; i++) {
		EXPECT_EQ_FLOAT(d[i], correct4x4transposed[i]);
	}
	// TODO: Add direct 4x3 x 4x3 multiplication
	return true;
}

bool TestSplitSearch() {
	std::string part1 = "The quick brown fox jumps";
	std::string part2 = " over the lazy dog.";

	size_t offset = SplitSearch("jumps over", part1, part2);
	EXPECT_EQ_INT(offset, 20);
	offset = SplitSearch("quick", part1, part2);
	EXPECT_EQ_INT(offset, 4);
	offset = SplitSearch(" over", part1, part2);
	EXPECT_EQ_INT(offset, 25);
	offset = SplitSearch("fox jumps", part1, part2);
	EXPECT_EQ_INT(offset, 16);
	offset = SplitSearch("dog.", part1, part2);
	EXPECT_EQ_INT(offset, 40);
	return true;
}

bool TestFriendlyPath() {
	Path path("/home/user/PPSSPP/games/My Game (USA)/EBOOT.PBP");
	Path baseDir("/home/user/PPSSPP/games/");
	std::string friendlyPath = GetFriendlyPath(path, baseDir, "ms:/");
	EXPECT_EQ_STR(friendlyPath, std::string("ms:/My Game (USA)/EBOOT.PBP"));
	return true;
}

bool TestUmdDiscType() {
	const Path root = UnitTestTempPath("unittest_umd_disc_type");
	// Builds a disc out of the given files (a trailing slash makes a directory) and detects its type.
	auto detect = [&](const std::vector<std::pair<std::string, std::string>> &files) {
		File::DeleteDirRecursively(root);
		File::CreateDir(root);
		for (const auto &[name, contents] : files) {
			if (endsWith(name, "/")) {
				File::CreateFullPath(root / name.substr(0, name.size() - 1));
			} else {
				File::CreateFullPath((root / name).NavigateUp());
				File::WriteStringToFile(false, contents, root / name);
			}
		}
		SequentialHandleAllocator handles;
		DirectoryFileSystem fs(&handles, root);
		return DetectUmdDiscType(&fs, "");
	};

	const u32 G = PSP_UMD_TYPE_GAME, V = PSP_UMD_TYPE_VIDEO, A = PSP_UMD_TYPE_AUDIO;
	// UMD_DATA.BIN says what's there, as on the EUR Video Demo Disc.
	EXPECT_EQ_INT(detect({ { "UMD_DATA.BIN", "UCJB-98302|4BCA8BE1C6F3904D|0002|GVA" }, { "PSP_GAME/SYSDIR/EBOOT.BIN", "x" }, { "UMD_VIDEO/", "" }, { "UMD_AUDIO/", "" } }), G | V | A);
	EXPECT_EQ_INT(detect({ { "UMD_DATA.BIN", "THE_BOURNE_SUPREMACY_SKU1|6|0002|V" }, { "UMD_VIDEO/", "" } }), V);
	// Scene releases append text after the type.
	EXPECT_EQ_INT(detect({ { "UMD_DATA.BIN", "NPUH-10123|420B60F2BB73D289|0001|G             |\r\nPatched" }, { "PSP_GAME/SYSDIR/EBOOT.BIN", "x" } }), G);
	// A video disc whose PSP_GAME is only a firmware update is no game (#22737), with or without UMD_DATA.BIN.
	EXPECT_EQ_INT(detect({ { "PSP_GAME/SYSDIR/UPDATE/EBOOT.PBP", "x" }, { "UMD_VIDEO/", "" } }), V);
	EXPECT_EQ_INT(detect({ { "UMD_DATA.BIN", "UMDV-12345|0000000000000000|0001|GV" }, { "PSP_GAME/SYSDIR/UPDATE/EBOOT.PBP", "x" }, { "UMD_VIDEO/", "" } }), V);
	// Without UMD_DATA.BIN, the directories decide, and a lone PSP_GAME is a game whatever's in it.
	EXPECT_EQ_INT(detect({ { "PSP_GAME/SYSDIR/EBOOT.BIN", "x" } }), G);
	EXPECT_EQ_INT(detect({ { "PSP_GAME/SYSDIR/BOOT.BIN", "x" } }), G);
	EXPECT_EQ_INT(detect({ { "README.TXT", "x" } }), 0);

	File::DeleteDirRecursively(root);
	return true;
}

static void WriteBothEndian32(u8 *dst, u32 v) {
	dst[0] = v & 0xFF;
	dst[1] = (v >> 8) & 0xFF;
	dst[2] = (v >> 16) & 0xFF;
	dst[3] = (v >> 24) & 0xFF;
	dst[4] = (v >> 24) & 0xFF;
	dst[5] = (v >> 16) & 0xFF;
	dst[6] = (v >> 8) & 0xFF;
	dst[7] = v & 0xFF;
}

static void WriteBothEndian16(u8 *dst, u16 v) {
	dst[0] = v & 0xFF;
	dst[1] = (v >> 8) & 0xFF;
	dst[2] = (v >> 8) & 0xFF;
	dst[3] = v & 0xFF;
}

class SyntheticISOBlockDevice : public BlockDevice {
public:
	SyntheticISOBlockDevice(u32 numBlocks) : BlockDevice(nullptr), sectors_(numBlocks * 2048, 0), numBlocks_(numBlocks) {
		// Suppress OSD notification on simulated read errors (no FileLoader attached).
		reportedError_ = true;

		// Primary Volume Descriptor at sector 16.
		u8 *pvd = &sectors_[16 * 2048];
		pvd[0] = 1;
		memcpy(pvd + 1, "CD001", 5);
		pvd[6] = 1;
		memcpy(pvd + 8, "PSP GAME", 8);
		WriteBothEndian32(pvd + 80, numBlocks);
		WriteBothEndian16(pvd + 120, 1);
		WriteBothEndian16(pvd + 124, 1);
		WriteBothEndian16(pvd + 128, 2048);

		// Root directory record at PVD offset 156: sector 17, 2048 bytes.
		u8 *rootRec = pvd + 156;
		rootRec[0] = 34;
		WriteBothEndian32(rootRec + 2, 17);
		WriteBothEndian32(rootRec + 10, 2048);
		rootRec[25] = 2;  // directory
		WriteBothEndian16(rootRec + 28, 1);
		rootRec[32] = 1;
		rootRec[33] = 0;

		// Root directory sector 17: single file UMD_DATA.BIN at sector 18, 16 bytes.
		u8 *dir = &sectors_[17 * 2048];
		const char *name = "UMD_DATA.BIN";
		const u8 nameLen = (u8)strlen(name);
		const u8 recLen = (u8)((33 + nameLen + 1) & ~1);
		dir[0] = recLen;
		WriteBothEndian32(dir + 2, 18);
		WriteBothEndian32(dir + 10, 16);
		dir[25] = 0;  // file
		WriteBothEndian16(dir + 28, 1);
		dir[32] = nameLen;
		memcpy(dir + 33, name, nameLen);

		// Payload at sector 18.
		memcpy(&sectors_[18 * 2048], "TEST-00001|0001\0", 16);
	}

	bool ReadBlock(int blockNumber, u8 *outPtr, bool uncached = false) override {
		if (failBlock16 && blockNumber == 16) {
			return false;
		}
		if (blockNumber < 0 || (u32)blockNumber >= numBlocks_) {
			return false;
		}
		memcpy(outPtr, &sectors_[(size_t)blockNumber * 2048], 2048);
		return true;
	}
	u32 GetNumBlocks() const override { return numBlocks_; }
	bool IsDisc() const override { return true; }

	const u8 *SectorData(u32 sector) const { return &sectors_[(size_t)sector * 2048]; }
	bool failBlock16 = false;

private:
	std::vector<u8> sectors_;
	u32 numBlocks_;
};

static bool CheckISOIoctl() {
	const u32 inAddr = 0x08900000;
	const u32 outAddr = 0x08901000;
	int usec = 0;

	// ISOFileSystem tests.
	{
		auto bd = std::make_shared<SyntheticISOBlockDevice>(20);
		SequentialHandleAllocator handles;
		ISOFileSystem iso(&handles, bd);
		EXPECT_TRUE(iso.Error().empty());

		const int fd = iso.OpenFile("/UMD_DATA.BIN", FILEACCESS_READ, "disc0:");
		EXPECT_TRUE(fd > 0);

		// Invalid handle returns BADF.
		EXPECT_EQ_INT(iso.Ioctl(999999, 0x01010009, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_BADF);

		// 0x01010009 and 0x0101000A: valid sizes (inlen 4 and inlen 8 as seen in Disgaea 2).
		for (u32 cmd : { 0x01010009u, 0x0101000Au }) {
			Memory::WriteUnchecked_U32(0x10000, inAddr);
			EXPECT_EQ_INT(iso.Ioctl(fd, cmd, inAddr, 4, 0, 0, usec), 0);
			EXPECT_EQ_INT(iso.Ioctl(fd, cmd, inAddr, 8, 0, 0, usec), 0);
			Memory::WriteUnchecked_U32(1, inAddr);
			EXPECT_EQ_INT(iso.Ioctl(fd, cmd, inAddr, 4, 0, 0, usec), 0);

			// Invalid input pointer, short inlen, and non-positive cache sizes.
			EXPECT_EQ_INT(iso.Ioctl(fd, cmd, 0, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			EXPECT_EQ_INT(iso.Ioctl(fd, cmd, inAddr, 3, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			Memory::WriteUnchecked_U32(0, inAddr);
			EXPECT_EQ_INT(iso.Ioctl(fd, cmd, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			Memory::WriteUnchecked_U32((u32)-1, inAddr);
			EXPECT_EQ_INT(iso.Ioctl(fd, cmd, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
		}

		// 0x01020001: reads ISO9660 primary volume descriptor (sector 16).
		memset(Memory::GetPointerWriteUnchecked(outAddr), 0xCC, 0x800);
		EXPECT_EQ_INT(iso.Ioctl(fd, 0x01020001, 0, 0, outAddr, 0x800, usec), 0);
		EXPECT_TRUE(memcmp(Memory::GetPointerUnchecked(outAddr), bd->SectorData(16), 0x800) == 0);
		EXPECT_EQ_INT(iso.Ioctl(fd, 0x01020001, 0, 0, outAddr, 0x7FF, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
		EXPECT_EQ_INT(iso.Ioctl(fd, 0x01020001, 0, 0, 0, 0x800, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);

		bd->failBlock16 = true;
		EXPECT_EQ_INT(iso.Ioctl(fd, 0x01020001, 0, 0, outAddr, 0x800, usec), (int)SCE_KERNEL_ERROR_ERRNO_IO_ERROR);
		bd->failBlock16 = false;

		iso.CloseFile(fd);

		// Raw LBN open on disc0: (as used by Ys / Trails for 0x0101000A) is not block sector mode.
		const int lbnFd = iso.OpenFile("/sce_lbn0x12_size0x10", FILEACCESS_READ, "disc0:");
		EXPECT_TRUE(lbnFd > 0);
		Memory::WriteUnchecked_U32(0x800, inAddr);
		EXPECT_EQ_INT(iso.Ioctl(lbnFd, 0x0101000A, inAddr, 4, 0, 0, usec), 0);
		EXPECT_EQ_INT(iso.Ioctl(lbnFd, 0x01010009, inAddr, 4, 0, 0, usec), 0);
		iso.CloseFile(lbnFd);

		// Block sector mode handle (umd0:) rejects ISOFS ioctls with FUNCTION_NOT_SUPPORTED.
		const int blockFd = iso.OpenFile("", FILEACCESS_READ, "umd0:");
		EXPECT_TRUE(blockFd > 0);
		Memory::WriteUnchecked_U32(0x800, inAddr);
		EXPECT_EQ_INT(iso.Ioctl(blockFd, 0x01010009, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED);
		EXPECT_EQ_INT(iso.Ioctl(blockFd, 0x0101000A, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED);
		EXPECT_EQ_INT(iso.Ioctl(blockFd, 0x01020001, 0, 0, outAddr, 0x800, usec), (int)SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED);
		iso.CloseFile(blockFd);
	}

	// VirtualDiscFileSystem tests (loose extracted disc directory).
	{
		const Path root = UnitTestTempPath("unittest_vdisc_ioctl");
		File::DeleteDirRecursively(root);
		EXPECT_TRUE(File::CreateFullPath(root));
		EXPECT_TRUE(File::WriteStringToFile(false, "TEST-00001|0001", root / "UMD_DATA.BIN"));

		SequentialHandleAllocator handles;
		VirtualDiscFileSystem vdisc(&handles, root);

		const int fd = vdisc.OpenFile("/UMD_DATA.BIN", FILEACCESS_READ, "disc0:");
		EXPECT_TRUE(fd > 0);
		EXPECT_EQ_INT(vdisc.Ioctl(999999, 0x01010009, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_BADF);

		for (u32 cmd : { 0x01010009u, 0x0101000Au }) {
			Memory::WriteUnchecked_U32(0x2000, inAddr);
			EXPECT_EQ_INT(vdisc.Ioctl(fd, cmd, inAddr, 4, 0, 0, usec), 0);
			EXPECT_EQ_INT(vdisc.Ioctl(fd, cmd, 0, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			EXPECT_EQ_INT(vdisc.Ioctl(fd, cmd, inAddr, 2, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
			Memory::WriteUnchecked_U32(0, inAddr);
			EXPECT_EQ_INT(vdisc.Ioctl(fd, cmd, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_INVALID_ARGUMENT);
		}

		// No ISO9660 volume descriptor on a loose directory.
		EXPECT_EQ_INT(vdisc.Ioctl(fd, 0x01020001, 0, 0, outAddr, 0x800, usec), (int)SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED);
		vdisc.CloseFile(fd);

		const int blockFd = vdisc.OpenFile("", FILEACCESS_READ, "umd0:");
		EXPECT_TRUE(blockFd > 0);
		Memory::WriteUnchecked_U32(0x800, inAddr);
		EXPECT_EQ_INT(vdisc.Ioctl(blockFd, 0x01010009, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED);
		EXPECT_EQ_INT(vdisc.Ioctl(blockFd, 0x0101000A, inAddr, 4, 0, 0, usec), (int)SCE_KERNEL_ERROR_ERRNO_FUNCTION_NOT_SUPPORTED);
		vdisc.CloseFile(blockFd);

		File::DeleteDirRecursively(root);
	}

	return true;
}

static bool TestISOIoctl() {
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	if (!Memory::Init(Memory::MemMapSetupFlags::Default)) {
		printf("Memory::Init failed\n");
		return false;
	}
	const bool success = CheckISOIoctl();
	Memory::Shutdown();
	return success;
}

bool TestDirectoryFileSystemRemove() {
	const Path root = UnitTestTempPath("unittest_dirfs_remove");
	File::DeleteDirRecursively(root);
	File::CreateFullPath(root / "Dir");
	File::WriteStringToFile(false, "x", root / "Dir/File.bin");

	EXPECT_FALSE(File::Delete(root / "Dir/missing.bin", true));

	SequentialHandleAllocator handles;
	DirectoryFileSystem fs(&handles, root);
	EXPECT_FALSE(fs.RemoveFile("/Dir/missing.bin"));
	// The PSP's file systems ignore case, so on a case-sensitive host this has to find the file.
	EXPECT_TRUE(fs.RemoveFile("/dir/FILE.BIN"));
	EXPECT_FALSE(File::Exists(root / "Dir/File.bin"));
	EXPECT_FALSE(fs.RemoveFile("/dir/FILE.BIN"));

	File::DeleteDirRecursively(root);
	return true;
}

bool TestGEDumpGameID() {
	std::string id;
	// PPSSPP's own dump names.
	EXPECT_TRUE(DiscIDFromGEDumpFilename("ULUS10064_0001.ppdmp", &id));
	EXPECT_EQ_STR(id, std::string("ULUS10064"));
	// ppsspp-framedumps: a GitHub issue number in front, a description after.
	EXPECT_TRUE(DiscIDFromGEDumpFilename("11928 ULES00262_0003 OutRun water.ppdmp", &id));
	EXPECT_EQ_STR(id, std::string("ULES00262"));
	EXPECT_TRUE(DiscIDFromGEDumpFilename("21127 WPCE02025_0001 WipEout Pure.ppdmp", &id));
	EXPECT_EQ_STR(id, std::string("WPCE02025"));
	EXPECT_TRUE(DiscIDFromGEDumpFilename("ULUS10064.ppdmp", &id));
	EXPECT_EQ_STR(id, std::string("ULUS10064"));
	EXPECT_TRUE(DiscIDFromGEDumpFilename("11928 ULUS10064.ppdmp", &id));
	EXPECT_EQ_STR(id, std::string("ULUS10064"));
	// No ID in PPSSPP's form, even if one appears later in the name.
	EXPECT_FALSE(DiscIDFromGEDumpFilename("11928 OutRun water ULUS10064.ppdmp", &id));
	EXPECT_FALSE(DiscIDFromGEDumpFilename("11928 Harvest Moon Graphic Issue on Adreno.ppdmp", &id));
	EXPECT_FALSE(DiscIDFromGEDumpFilename("ULUS1006A_0001.ppdmp", &id));
	EXPECT_FALSE(DiscIDFromGEDumpFilename("ULUS100641_0001.ppdmp", &id));
	EXPECT_FALSE(DiscIDFromGEDumpFilename("11928ULUS10064_0001.ppdmp", &id));
	return true;
}

bool TestCmdLine() {
	{
		const char *argv[] = {
			"ppsspp",
			"--fullscreen",
			"--graphics=d3d11",
			"--pause-menu-exit",
			"My_Game.iso"
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv, CmdLineMode::Application);
		EXPECT_TRUE(options.fullscreen.value_or(false));
		if (options.bootFilenames.empty()) {
			EXPECT_TRUE(false);
			return false;
		}
		EXPECT_EQ_STR(options.bootFilenames[0], std::string("My_Game.iso"));
		EXPECT_TRUE(options.gpuBackend.has_value());
		EXPECT_EQ_INT((int)options.gpuBackend.value_or((GPUBackend)-1), (int)GPUBackend::DIRECT3D11);
		EXPECT_TRUE(options.pauseMenuExit.value_or(false));
	}
	// The timeouts are headless-only (only headless/Headless.cpp reads them), so they must be
	// parsed in Headless mode. --timeout is the old name for --timeout-wall and sets the same
	// field; --timeout-wall must not be swallowed by it, which is the interesting case since one
	// name is a prefix of the other.
	{
		const char *argv[] = {
			"ppsspp",
			"--timeout=3",
			"My_Game.iso"
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv, CmdLineMode::Headless);
		EXPECT_EQ_INT(options.timeoutWall.value_or(0), 3);
		EXPECT_FALSE(options.timeoutEmulated.has_value());
	}
	{
		const char *argv[] = {
			"ppsspp",
			"--timeout-wall=4",
			"--timeout-emulated=5",
			"My_Game.iso"
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv, CmdLineMode::Headless);
		EXPECT_EQ_INT(options.timeoutWall.value_or(0), 4);
		EXPECT_EQ_INT(options.timeoutEmulated.value_or(0), 5);
	}
	// Inverse booleans: --windowed turns fullscreen off, and --no-memstick removes the stick.
	{
		const char *argv[] = {
			"ppsspp",
			"--windowed",
			"--no-memstick",
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv, CmdLineMode::Application);
		EXPECT_TRUE(options.fullscreen.has_value());
		EXPECT_FALSE(options.fullscreen.value_or(true));
		EXPECT_TRUE(options.memStickInserted.has_value());
		EXPECT_FALSE(options.memStickInserted.value_or(true));
	}
	// Integers take decimal or 0x hex. A leading 0 is still decimal, and a full 32-bit mask wraps
	// into the int rather than being refused.
	{
		const char *argv[] = {
			"ppsspp",
			"--disable-hle=0x110",
			"--force-hle=0xFFFFFFFF",
			"--cpu-mhz=0333",
			"--resolution-scale=-2",
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		EXPECT_EQ_INT((int)options.Parse(argc, argv, CmdLineMode::Headless), (int)CommandLineParseResult::Continue);
		EXPECT_EQ_INT(options.disableHLE.value_or(0), 0x110);
		EXPECT_EQ_INT(options.forceHLE.value_or(0), -1);
		EXPECT_EQ_INT(options.lockedCPUSpeed.value_or(0), 333);
		EXPECT_EQ_INT(options.resolutionScale.value_or(0), -2);
	}
	// Trailing junk used to be ignored, so 0x110 quietly meant 0.
	{
		const char *bad[] = { "--disable-hle=0x110junk", "--disable-hle=12abc", "--disable-hle=0x", "--disable-hle= 5", "--disable-hle=0x100000000", "--disable-hle=--1" };
		for (const char *arg : bad) {
			const char *argv[] = { "ppsspp", arg };
			CommandLineOptions options;
			EXPECT_EQ_INT((int)options.Parse(ARRAY_SIZE(argv), argv, CmdLineMode::Headless), (int)CommandLineParseResult::Error);
		}
	}
	// Test GL version override
	{
		const char *argv[] = {
			"ppsspp",
			"--graphics=gles3.3",
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv);
		EXPECT_EQ_INT(options.force_gl_version, 33);
	}
	return true;
}

// Check that RTTI is working.
bool TestLang() {
	struct Base { virtual ~Base() = default; };
	struct Derived : Base {};

	Base* b = new Derived;
	bool equals = typeid(*b) == typeid(Derived);
	EXPECT_TRUE(equals);
	return true;
}

static bool TestOverlayHole() {
	const int W = 64, H = 48;
	std::vector<uint8_t> img(W * H * 4);
	auto fill = [&](int x0, int y0, int x1, int y1, uint8_t a) {
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++)
				img[(y * W + x) * 4 + 3] = a;
	};
	int x, y, w, h;

	// Opaque frame with a transparent hole at 8,4 size 40x30 (contains the center 32,24).
	fill(0, 0, W, H, 255);
	fill(8, 4, 48, 34, 0);
	EXPECT_TRUE(DetectOverlayHole(img.data(), W, H, &x, &y, &w, &h));
	EXPECT_EQ_INT(x, 8);
	EXPECT_EQ_INT(y, 4);
	EXPECT_EQ_INT(w, 40);
	EXPECT_EQ_INT(h, 30);

	// A semi-transparent glare over the screen area and soft edges still count as the hole.
	fill(20, 10, 40, 30, 200);
	fill(7, 4, 8, 34, 128);
	EXPECT_TRUE(DetectOverlayHole(img.data(), W, H, &x, &y, &w, &h));
	EXPECT_EQ_INT(x, 7);
	EXPECT_EQ_INT(w, 41);

	// Fully transparent image: the hole is the whole image.
	fill(0, 0, W, H, 0);
	EXPECT_TRUE(DetectOverlayHole(img.data(), W, H, &x, &y, &w, &h));
	EXPECT_EQ_INT(x, 0);
	EXPECT_EQ_INT(y, 0);
	EXPECT_EQ_INT(w, W);
	EXPECT_EQ_INT(h, H);

	// Hole not covering the center: no valid start point.
	fill(0, 0, W, H, 255);
	fill(0, 0, 30, 20, 0);
	EXPECT_FALSE(DetectOverlayHole(img.data(), W, H, &x, &y, &w, &h));

	// Tiny hole is rejected.
	fill(0, 0, W, H, 255);
	fill(30, 22, 36, 28, 0);
	EXPECT_FALSE(DetectOverlayHole(img.data(), W, H, &x, &y, &w, &h));
	return true;
}

typedef bool (*TestFunc)();
struct TestItem {
	const char *name;
	TestFunc func;
};

#define TEST_ITEM(name) { #name, &Test ##name, }

bool TestArmEmitter();
bool TestArmDisasm();
bool TestArm64Emitter();
bool TestArm64Disasm();
bool TestCrossSIMD();
bool TestX64Emitter();
bool TestRiscVEmitter();
bool TestLoongArch64Emitter();
bool TestShaderGenerators();
bool TestIRPassSimplify();
bool TestThreadManager();
bool TestVFS();
bool TestZipSlip();
bool TestPS1Eboot();
bool TestAchievementsLogin();
bool TestLzrc();
bool TestKirkEcdsa();
bool TestKirkEcdsaBench();
bool TestCwCheat();
bool TestMpegCsc();
bool TestSplineTessellation();
bool TestGEMath();
bool TestBoundingBoxFast();
bool TestDepthRaster();
bool TestDemangle();

// The 8.3 short names games read out of d_private. These aren't verified against hardware yet (no
// pspautotest covers d_private), so this pins down the behavior we chose - notably that the counter
// keeps going past ~4 rather than switching to a hash the way Windows does.
bool TestFatShortNames() {
	auto shortNamesFor = [](const std::vector<std::string> &names) {
		std::vector<PSPFileInfo> listing;
		for (const std::string &name : names) {
			PSPFileInfo info;
			info.name = name;
			listing.push_back(info);
		}
		std::vector<std::string> shortNames;
		GenerateFatShortNames(listing, &shortNames);
		return shortNames;
	};

	// A name that is already valid uppercase 8.3 is kept as-is, and the navigation entries are
	// left alone. "readme.md" is not: its extension is lowercase, which a PSP can't record, so it
	// gets a counter - see the case block below.
	std::vector<std::string> plain = shortNamesFor({".", "..", "TEST.TXT", "readme.md", "WIPEOUT"});
	EXPECT_EQ_STR(plain[0], std::string("."));
	EXPECT_EQ_STR(plain[1], std::string(".."));
	EXPECT_EQ_STR(plain[2], std::string("TEST.TXT"));
	EXPECT_EQ_STR(plain[3], std::string("README~1.MD"));
	EXPECT_EQ_STR(plain[4], std::string("WIPEOUT"));

	// Capitalisation, as recorded off a real PSP by pspautotests io/shortname. FAT keeps a
	// lowercase flag for the base and another for the extension, but the PSP only honours the
	// base one - so a lowercase base survives on its own and a lowercase extension never does.
	std::vector<std::string> cased = shortNamesFor({"shrt", "readme.txt", "UPPER.TXT", "MiXeD.txt"});
	// All lowercase, no extension: representable, so no counter.
	EXPECT_EQ_STR(cased[0], std::string("SHRT"));
	// Lowercase extension: not representable.
	EXPECT_EQ_STR(cased[1], std::string("README~1.TXT"));
	// Already uppercase throughout.
	EXPECT_EQ_STR(cased[2], std::string("UPPER.TXT"));
	// Mixed case in the base.
	EXPECT_EQ_STR(cased[3], std::string("MIXED~1.TXT"));

	// Long names get truncated to six characters plus a counter, which keeps counting past ~4.
	std::vector<std::string> many = shortNamesFor({
		"sample-12s.mp3",
		"sample-15s-cbr-128kbps.mp3",
		"sample-15s-cbr-192kbps.mp3",
		"sample-15s-cbr-320kbps.mp3",
		"sample-15s-cbr-64kbps.mp3",
		"sample-15s-vbr-v0.mp3",
		"music-sample-320kbps.mp3",
	});
	EXPECT_EQ_STR(many[0], std::string("SAMPLE~1.MP3"));
	EXPECT_EQ_STR(many[1], std::string("SAMPLE~2.MP3"));
	EXPECT_EQ_STR(many[2], std::string("SAMPLE~3.MP3"));
	EXPECT_EQ_STR(many[3], std::string("SAMPLE~4.MP3"));
	EXPECT_EQ_STR(many[4], std::string("SAMPLE~5.MP3"));
	EXPECT_EQ_STR(many[5], std::string("SAMPLE~6.MP3"));
	// A different stem numbers independently.
	EXPECT_EQ_STR(many[6], std::string("MUSIC-~1.MP3"));

	// Spaces and characters FAT won't take force a counter even when the name is short enough.
	std::vector<std::string> odd = shortNamesFor({"my song.mp3", "a+b.mp3", "no_ext", ".hidden"});
	EXPECT_EQ_STR(odd[0], std::string("MYSONG~1.MP3"));
	EXPECT_EQ_STR(odd[1], std::string("A_B~1.MP3"));
	// All lowercase with no extension, so this one keeps its name.
	EXPECT_EQ_STR(odd[2], std::string("NO_EXT"));
	EXPECT_EQ_STR(odd[3], std::string("HIDDEN~1"));

	// The rest of what io/shortname records, so the whole recorded set is pinned here and not
	// only in a test that needs a PSP to re-run.
	std::vector<std::string> hw = shortNamesFor({
		"a.b.c.txt", "noextensionhere", "sp ace.txt", "+plus[brack].txt",
		"toolongextension.mpeg", "LongDirectoryName",
	});
	EXPECT_EQ_STR(hw[0], std::string("ABC~1.TXT"));
	EXPECT_EQ_STR(hw[1], std::string("NOEXTE~1"));
	EXPECT_EQ_STR(hw[2], std::string("SPACE~1.TXT"));
	EXPECT_EQ_STR(hw[3], std::string("_PLUS_~1.TXT"));
	EXPECT_EQ_STR(hw[4], std::string("TOOLON~1.MPE"));
	EXPECT_EQ_STR(hw[5], std::string("LONGDI~1"));

	// Two long names sharing a six character stem must not collide.
	std::vector<std::string> collide = shortNamesFor({"longname-one.txt", "longname-two.txt"});
	EXPECT_EQ_STR(collide[0], std::string("LONGNA~1.TXT"));
	EXPECT_EQ_STR(collide[1], std::string("LONGNA~2.TXT"));

	return true;
}

// A TextDrawer whose "font" is ten units per byte and twenty per line, so we can test the
// shared caching and wrapping logic without a platform font backend.
class FakeTextDrawer : public TextDrawer {
public:
	FakeTextDrawer() : TextDrawer(nullptr) {}

	void TestDropShadow(std::vector<uint8_t> &bitmapData, TextStringEntry &entry, Draw::DataFormat srcFormat) {
		AddDropShadow(bitmapData, entry, srcFormat);
	}

	int measureCalls = 0;

protected:
	void EnsureFont(const FontStyle &style) override {}
	bool DrawStringBitmap(const FontStyle &style, std::vector<uint8_t> &bitmapData, TextStringEntry &entry, Draw::DataFormat texFormat, std::string_view str, int align, bool fullColor) override { return false; }
	void MeasureStringInternal(const FontStyle &style, std::string_view str, float *w, float *h) override {
		measureCalls++;
		std::vector<std::string_view> lines;
		SplitString(str, '\n', lines);
		int maxLen = 0;
		for (auto line : lines) {
			maxLen = std::max(maxLen, (int)line.size());
		}
		*w = maxLen * 10.0f;
		*h = lines.size() * 20.0f;
	}
	bool SupportsColorEmoji() const override { return false; }
	void ClearFonts() override {}
};

bool TestTextDrawerCache() {
	FakeTextDrawer drawer;
	drawer.SetForcedDPIScale(1.0f);
	const FontStyle font20(FontFamily::SansSerif, 20, FontStyleFlags::Default);
	const FontStyle font30(FontFamily::SansSerif, 30, FontStyleFlags::Default);

	float w, h;
	drawer.MeasureString(font20, 1.0f, 1.0f, "hello", &w, &h);
	EXPECT_EQ_FLOAT(w, 50.0f);
	EXPECT_EQ_FLOAT(h, 20.0f);
	drawer.MeasureString(font20, 1.0f, 1.0f, "hello", &w, &h);
	EXPECT_EQ_INT(drawer.measureCalls, 1);

	// A different style is a different cache entry, but a different scale isn't.
	drawer.MeasureString(font30, 1.0f, 1.0f, "hello", &w, &h);
	EXPECT_EQ_INT(drawer.measureCalls, 2);
	drawer.MeasureString(font30, 2.0f, 2.0f, "hello", &w, &h);
	EXPECT_EQ_FLOAT(w, 100.0f);
	EXPECT_EQ_INT(drawer.measureCalls, 2);

	const std::string_view para = "The quick brown fox jumps over the lazy dog, and then it does it again, and again, until the dog finally gets up and leaves.";
	drawer.MeasureStringRect(font30, 1.0f, 1.0f, para, 200.0f, &w, &h, FLAG_WRAP_TEXT);
	// The trailing space of a wrapped line is measured too.
	EXPECT_TRUE(w <= 210.0f);
	EXPECT_TRUE(h > 20.0f);
	float w2, h2;
	int callsBefore = drawer.measureCalls;
	drawer.MeasureStringRect(font30, 1.0f, 1.0f, para, 200.0f, &w2, &h2, FLAG_WRAP_TEXT);
	EXPECT_EQ_FLOAT(w, w2);
	EXPECT_EQ_FLOAT(h, h2);
	EXPECT_EQ_INT(drawer.measureCalls, callsBefore);

	// Scaling the font changes where the text wraps.
	drawer.MeasureStringRect(font30, 0.5f, 0.5f, para, 200.0f, &w2, &h2, FLAG_WRAP_TEXT);
	EXPECT_TRUE(h2 < h * 0.5f);

	drawer.MeasureStringRect(font30, 1.0f, 1.0f, para, 200.0f, &w, &h, FLAG_ELLIPSIZE_TEXT);
	EXPECT_EQ_FLOAT(h, 20.0f);
	EXPECT_TRUE(w <= 200.0f);

	// An 8x8 square of coverage in a 16x16 bitmap.
	auto shadowTest = [&](float dpiScale, TextStringEntry &entry, std::vector<uint8_t> &bitmap) {
		drawer.SetForcedDPIScale(dpiScale);
		entry.width = entry.height = entry.bmWidth = entry.bmHeight = 16;
		bitmap.assign(16 * 16, 0);
		for (int y = 4; y < 12; y++) {
			memset(&bitmap[y * 16 + 4], 0xFF, 8);
		}
		drawer.TestDropShadow(bitmap, entry, Draw::DataFormat::R8_UNORM);
	};
	TextStringEntry entry1(0), entry2(0);
	std::vector<uint8_t> bitmap;
	shadowTest(1.0f, entry1, bitmap);
	const int pad = entry1.shadowPad;
	EXPECT_TRUE(pad > 0);
	EXPECT_EQ_INT(entry1.width, 16);
	EXPECT_TRUE(entry1.bmWidth >= 16 + pad * 2 && (entry1.bmWidth & 3) == 0);
	EXPECT_EQ_INT((int)bitmap.size(), entry1.bmWidth * entry1.bmHeight * 4);
	const uint32_t *pixels = (const uint32_t *)bitmap.data();
	auto pixel = [&](int x, int y) { return pixels[(y + pad) * entry1.bmWidth + x + pad]; };
	// The text stays opaque white, the shadow around it is black and partly transparent, and the far corner is empty.
	EXPECT_EQ_INT(pixel(8, 8), 0xFFFFFFFF);
	EXPECT_EQ_INT(pixel(12, 12) & 0x00FFFFFF, 0);
	EXPECT_TRUE((pixel(12, 12) >> 24) > 0);
	EXPECT_EQ_INT(pixel(-pad, -pad), 0);
	// Higher DPI means more pixels per UI unit, so a bigger blur in pixels.
	shadowTest(0.5f, entry2, bitmap);
	EXPECT_TRUE(entry2.shadowPad > pad);
	return true;
}

// Makes our fonts readable through g_VFS, which the drawers load them from. Returns true if it registered
// something, to undo with g_VFS.Clear().
static bool RegisterFontAssets() {
	if (g_VFS.Exists("Roboto_Condensed-Regular.ttf")) {
		return false;
	}
	Path candidates[] = {
		Path("assets"),
		Path("../assets"),
		File::GetExeDirectory() / "assets",
		File::GetExeDirectory() / "../assets",
	};
	for (const auto &cand : candidates) {
		if (File::Exists(cand / "Roboto_Condensed-Regular.ttf")) {
			g_VFS.Register("", new DirectoryReader(cand));
			return true;
		}
	}
	return false;
}

bool TestTextDrawerSDL() {
#if defined(HAVE_TEXT_DRAWER_SDL)
	const bool registeredAssets = RegisterFontAssets();

	TextDrawerSDL drawer(nullptr);
	EXPECT_TRUE(drawer.SupportsColorEmoji());

	const FontStyle font(FontFamily::SansSerif, 20, FontStyleFlags::Default);
	float w = 0, h = 0;
	std::string testStr = "Test \xF0\x9F\x90\x9B\xF0\x9F\x90\x9C\xF0\x9F\xA4\x94"; // 🐛🐜🤔
	float textW = 0, textH = 0;
	drawer.MeasureString(font, 1.0f, 1.0f, "Test", &textW, &textH);
	drawer.MeasureString(font, 1.0f, 1.0f, testStr, &w, &h);
	EXPECT_TRUE(w > 0.0f);
	EXPECT_TRUE(h > 0.0f);
	// Height of string with emoji must match the font character height, not inflated by oversized fallback font.
	EXPECT_TRUE(h <= textH * 1.5f);

	std::vector<uint8_t> bitmapData;
	TextStringEntry entry(0);
	bool success = drawer.DrawStringBitmapRect(font, 1.0f, bitmapData, entry, Draw::DataFormat::R8G8B8A8_UNORM, testStr, Bounds(0, 0, w, h), 0, true);
	EXPECT_TRUE(success);
	EXPECT_TRUE(!bitmapData.empty());
	EXPECT_TRUE(entry.bmWidth > 0);
	EXPECT_TRUE(entry.bmHeight > 0);
	EXPECT_TRUE((float)entry.bmHeight <= textH * 1.5f);

	if (registeredAssets) {
		g_VFS.Clear();
	}
#endif
	return true;
}

// Draws a two-line string whose first line is much shorter than its second, and checks where the first
// line starts.
static bool CheckTextDrawerAlignment(TextDrawer &drawer) {
	drawer.SetForcedDPIScale(1.0f);
	const FontStyle font(FontFamily::SansSerif, 20, FontStyleFlags::Default);

	// Where the first line's leftmost coverage is, as a fraction of the text width.
	auto firstLineStart = [&](std::string_view str, int align, float *start) {
		std::vector<uint8_t> bitmap;
		TextStringEntry entry(0);
		if (!drawer.DrawStringBitmapRect(font, 1.0f, bitmap, entry, Draw::DataFormat::R8_UNORM, str, Bounds(0, 0, 1000.0f, 1000.0f), align, false)) {
			return false;
		}
		if (entry.width <= 0 || (int)bitmap.size() < entry.bmWidth * entry.bmHeight) {
			return false;
		}
		int minX = entry.bmWidth;
		for (int y = 0; y < entry.height / 2; y++) {
			for (int x = 0; x < minX; x++) {
				if (bitmap[y * entry.bmWidth + x] > 0x40) {
					minX = x;
					break;
				}
			}
		}
		*start = (float)minX / (float)entry.width;
		return true;
	};

	float start = 0.0f;
	// Right-aligned first: DirectWrite used to keep that alignment for the next left-aligned string.
	EXPECT_TRUE(firstLineStart("i\nWWWWWWWWWW", ALIGN_RIGHT, &start));
	EXPECT_TRUE(start > 0.7f);
	EXPECT_TRUE(firstLineStart("l\nWWWWWWWWWW", ALIGN_LEFT, &start));
	EXPECT_TRUE(start < 0.2f);
	EXPECT_TRUE(firstLineStart("i\nWWWWWWWWWW", ALIGN_HCENTER, &start));
	EXPECT_TRUE(start > 0.3f && start < 0.6f);
	return true;
}

bool TestTextDrawerAlignment() {
	const bool registeredAssets = RegisterFontAssets();
	bool success = true;
#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
	{
		TextDrawerWin32 gdi(nullptr);
		if (!CheckTextDrawerAlignment(gdi)) {
			printf("GDI text drawer failed\n");
			success = false;
		}
		// Create() picks DirectWrite on Windows 10 and later. Its header doesn't compile after the
		// lean Windows headers this file has already included.
		std::unique_ptr<TextDrawer> directWrite(TextDrawer::Create(nullptr));
		if (directWrite && !CheckTextDrawerAlignment(*directWrite)) {
			printf("DirectWrite text drawer failed\n");
			success = false;
		}
	}
#endif
#if defined(HAVE_TEXT_DRAWER_SDL)
	{
		TextDrawerSDL sdl(nullptr);
		if (!CheckTextDrawerAlignment(sdl)) {
			printf("SDL text drawer failed\n");
			success = false;
		}
	}
#endif
	if (registeredAssets) {
		g_VFS.Clear();
	}
	return success;
}

// Tab/Shift+Tab focus navigation walks the view hierarchy in declaration order rather than by
// geometry, so what it does is entirely determined by CollectTabOrder - which is worth pinning
// down, since the interesting cases (nesting, hidden tabs, disabled items) are all structural.
bool TestUITabOrder() {
	using namespace UI;

	LinearLayout root(ORIENT_VERTICAL);

	// A label is not a tab stop, but the item after it is.
	root.Add(new TextView("label"));
	Choice *a = root.Add(new Choice("a"));

	// Nested groups are flattened in place, in order.
	LinearLayout *inner = root.Add(new LinearLayout(ORIENT_HORIZONTAL));
	Choice *b = inner->Add(new Choice("b"));
	// Disabled items are stops too, they just can't be activated.
	Choice *disabled = inner->Add(new Choice("disabled"));
	disabled->SetEnabled(false);

	// A hidden subtree is skipped whole - this is how the inactive tabs of a TabHolder,
	// which are V_GONE rather than removed, stay out of the way.
	LinearLayout *hidden = root.Add(new LinearLayout(ORIENT_VERTICAL));
	hidden->SetVisibility(V_GONE);
	hidden->Add(new Choice("hidden"));

	root.Add(new Spacer());
	Choice *c = root.Add(new Choice("c"));
	Choice *invisible = root.Add(new Choice("invisible"));
	invisible->SetVisibility(V_INVISIBLE);

	std::vector<View *> order;
	root.CollectTabOrder(&order);
	EXPECT_EQ_INT((int)order.size(), 4);
	EXPECT_TRUE(order[0] == a);
	EXPECT_TRUE(order[1] == b);
	EXPECT_TRUE(order[2] == disabled);
	EXPECT_TRUE(order[3] == c);

	// Tab walks forwards and wraps at the end, Shift+Tab does the reverse.
	EXPECT_TRUE(FindTabOrderNeighbor(&root, a, FocusMove::NEXT) == b);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, b, FocusMove::NEXT) == disabled);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, disabled, FocusMove::NEXT) == c);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, c, FocusMove::NEXT) == a);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, c, FocusMove::PREV) == disabled);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, disabled, FocusMove::PREV) == b);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, b, FocusMove::PREV) == a);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, a, FocusMove::PREV) == c);

	// A view that has gone away (or was never a stop) doesn't stall navigation - it starts
	// from whichever end we're heading towards.
	EXPECT_TRUE(FindTabOrderNeighbor(&root, invisible, FocusMove::NEXT) == a);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, invisible, FocusMove::PREV) == c);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, nullptr, FocusMove::NEXT) == a);

	// With a single stop, both directions land back on it, and with none there's nothing to do.
	LinearLayout one(ORIENT_VERTICAL);
	Choice *only = one.Add(new Choice("only"));
	EXPECT_TRUE(FindTabOrderNeighbor(&one, only, FocusMove::NEXT) == only);
	EXPECT_TRUE(FindTabOrderNeighbor(&one, only, FocusMove::PREV) == only);

	LinearLayout empty(ORIENT_VERTICAL);
	empty.Add(new TextView("just a label"));
	EXPECT_TRUE(FindTabOrderNeighbor(&empty, nullptr, FocusMove::NEXT) == nullptr);

	// A focused disabled item ignores the accept key, an enabled one clicks.
	{
		const std::vector<InputMapping> oldConfirm = confirmKeys;
		const std::vector<InputMapping> oldCancel = cancelKeys;
		SetConfirmCancelKeys({ InputMapping(DEVICE_ID_KEYBOARD, NKCODE_ENTER) }, { InputMapping(DEVICE_ID_KEYBOARD, NKCODE_ESCAPE) });

		LinearLayout keyRoot(ORIENT_VERTICAL);
		Choice *enabledChoice = keyRoot.Add(new Choice("enabled"));
		Choice *disabledChoice = keyRoot.Add(new Choice("disabled"));
		disabledChoice->SetEnabled(false);
		int enabledClicks = 0;
		int disabledClicks = 0;
		enabledChoice->OnClick.Add([&](EventParams &) { enabledClicks++; });
		disabledChoice->OnClick.Add([&](EventParams &) { disabledClicks++; });

		auto press = [&](View *focus) {
			SetFocusedView(focus, FocusFlags::CAUSE_OTHER);
			KeyInput key{};
			key.deviceId = DEVICE_ID_KEYBOARD;
			key.keyCode = NKCODE_ENTER;
			key.flags = KeyInputFlags::DOWN;
			keyRoot.Key(key);
			key.flags = KeyInputFlags::UP;
			keyRoot.Key(key);
		};
		press(disabledChoice);
		press(enabledChoice);
		// Clicks are queued.
		DispatchEvents();
		SetFocusedView(nullptr, FocusFlags::CAUSE_OTHER);
		SetConfirmCancelKeys(oldConfirm, oldCancel);

		EXPECT_EQ_INT(disabledClicks, 0);
		EXPECT_EQ_INT(enabledClicks, 1);
	}

	return true;
}

// Arrow key focus moves go by geometry, so these place views by hand rather than running layout.
bool TestUIFocusNavigation() {
	using namespace UI;

	auto add = [](LinearLayout *parent, float x, float y, float w, float h) {
		Choice *choice = parent->Add(new Choice(""));
		choice->SetBounds(Bounds(x, y, w, h));
		return choice;
	};
	auto move = [](ViewGroup *root, View *from, FocusMove dir) {
		return root->FindNeighbor(from, dir, NeighborResult()).view;
	};

	{
		// A wide button between rows of narrow ones. Its center is far from the narrow ones at the
		// ends, but its edge is right there, so it mustn't be skipped.
		LinearLayout root(ORIENT_VERTICAL);
		Choice *topLeft = add(&root, 0, 0, 100, 50);
		Choice *topRight = add(&root, 500, 0, 100, 50);
		Choice *wide = add(&root, 0, 60, 600, 50);
		Choice *bottomLeft = add(&root, 0, 120, 100, 50);
		Choice *bottomRight = add(&root, 500, 120, 100, 50);
		EXPECT_TRUE(move(&root, topRight, FocusMove::DOWN) == wide);
		EXPECT_TRUE(move(&root, topLeft, FocusMove::DOWN) == wide);
		EXPECT_TRUE(move(&root, bottomRight, FocusMove::UP) == wide);
		EXPECT_TRUE(move(&root, bottomLeft, FocusMove::UP) == wide);
		// From the wide one, the one nearest its center across the move.
		EXPECT_TRUE(move(&root, bottomLeft, FocusMove::RIGHT) == bottomRight);
		EXPECT_TRUE(move(&root, wide, FocusMove::LEFT) == nullptr);
	}

	{
		// A row: left and right go to the neighbors, and nothing is up or down.
		LinearLayout root(ORIENT_HORIZONTAL);
		Choice *a = add(&root, 0, 0, 100, 50);
		Choice *b = add(&root, 110, 0, 100, 50);
		Choice *c = add(&root, 220, 0, 100, 50);
		EXPECT_TRUE(move(&root, b, FocusMove::RIGHT) == c);
		EXPECT_TRUE(move(&root, b, FocusMove::LEFT) == a);
		EXPECT_TRUE(move(&root, a, FocusMove::LEFT) == nullptr);
		EXPECT_TRUE(move(&root, b, FocusMove::UP) == nullptr);
		EXPECT_TRUE(move(&root, b, FocusMove::DOWN) == nullptr);
	}

	{
		// Going down, the next row wins even off to the side, over something in line much further on.
		LinearLayout root(ORIENT_VERTICAL);
		Choice *origin = add(&root, 0, 0, 100, 50);
		Choice *nextRowAside = add(&root, 150, 60, 100, 50);
		add(&root, 0, 500, 100, 50);
		EXPECT_TRUE(move(&root, origin, FocusMove::DOWN) == nextRowAside);
	}

	{
		// Sideways, things in line win however far away they are.
		LinearLayout root(ORIENT_HORIZONTAL);
		Choice *origin = add(&root, 0, 0, 50, 100);
		add(&root, 60, 150, 50, 100);
		Choice *inLine = add(&root, 500, 0, 50, 100);
		EXPECT_TRUE(move(&root, origin, FocusMove::RIGHT) == inLine);
	}

	{
		// Rows shifted against each other: down goes to the one below the origin's center.
		LinearLayout root(ORIENT_VERTICAL);
		Choice *origin = add(&root, 100, 0, 100, 50);
		add(&root, 20, 60, 100, 50);
		Choice *underCenter = add(&root, 130, 60, 100, 50);
		EXPECT_TRUE(move(&root, origin, FocusMove::DOWN) == underCenter);
	}

	{
		// Things that can't take focus are passed over, also inside nested groups.
		LinearLayout root(ORIENT_VERTICAL);
		Choice *origin = add(&root, 0, 0, 100, 50);
		LinearLayout *inner = root.Add(new LinearLayout(ORIENT_VERTICAL));
		Choice *hidden = add(inner, 0, 60, 100, 50);
		hidden->SetVisibility(V_INVISIBLE);
		Choice *last = add(inner, 0, 120, 100, 50);
		EXPECT_TRUE(move(&root, origin, FocusMove::DOWN) == last);
		EXPECT_TRUE(move(&root, last, FocusMove::UP) == origin);
	}

	{
		// Disabled items can take focus (they ignore activation instead).
		LinearLayout root(ORIENT_VERTICAL);
		Choice *origin = add(&root, 0, 0, 100, 50);
		Choice *disabled = add(&root, 0, 60, 100, 50);
		disabled->SetEnabled(false);
		EXPECT_TRUE(move(&root, origin, FocusMove::DOWN) == disabled);
		EXPECT_TRUE(move(&root, disabled, FocusMove::UP) == origin);
	}

	return true;
}

// Spacers with fixed sizes, so measuring needs nothing from the context.
bool TestUIFlowLayout() {
	using namespace UI;

	UIContext dc;
	auto add = [](FlowLayout *parent, float w, float h, LinearLayoutParams *lp = nullptr) {
		if (!lp) {
			lp = new LinearLayoutParams(w, h);
		}
		return parent->Add(new Spacer(lp));
	};
	auto expectBounds = [](const View *view, float x, float y, float w, float h) {
		const Bounds &b = view->GetBounds();
		return b.x == x && b.y == y && b.w == w && b.h == h;
	};

	{
		// Wraps at the width left inside the padding, and the padding goes around the rows.
		FlowLayout root(new LayoutParams(WRAP_CONTENT, WRAP_CONTENT));
		root.SetPadding(Margins(10, 5, 20, 15));
		root.SetSpacing(10.0f);
		root.SetRowSpacing(4.0f);
		Spacer *a = add(&root, 80, 30);
		Spacer *b = add(&root, 80, 30);
		Spacer *c = add(&root, 80, 30);
		root.Measure(dc, MeasureSpec(AT_MOST, 200.0f), MeasureSpec(UNSPECIFIED, 0.0f));
		EXPECT_EQ_FLOAT(root.GetMeasuredWidth(), 200.0f);
		EXPECT_EQ_FLOAT(root.GetMeasuredHeight(), 84.0f);
		root.SetBounds(Bounds(0, 0, 200, 84));
		root.Layout();
		EXPECT_TRUE(expectBounds(a, 10, 5, 80, 30));
		EXPECT_TRUE(expectBounds(b, 100, 5, 80, 30));
		EXPECT_TRUE(expectBounds(c, 10, 39, 80, 30));
	}

	{
		// A weighted child takes what's left of its row, and children's margins count.
		FlowLayout root(new LayoutParams(FILL_PARENT, WRAP_CONTENT));
		root.SetSpacing(0.0f);
		Spacer *a = add(&root, 0, 0, new LinearLayoutParams(100, 20, Margins(5)));
		Spacer *b = add(&root, 0, 0, new LinearLayoutParams(50, 20, 1.0f));
		root.Measure(dc, MeasureSpec(EXACTLY, 300.0f), MeasureSpec(UNSPECIFIED, 0.0f));
		EXPECT_EQ_FLOAT(root.GetMeasuredHeight(), 30.0f);
		root.SetBounds(Bounds(0, 0, 300, 30));
		root.Layout();
		EXPECT_TRUE(expectBounds(a, 5, 5, 100, 20));
		EXPECT_TRUE(expectBounds(b, 110, 0, 190, 20));
	}

	{
		// Row gravity places a row with space left over, inside the padding.
		FlowLayout root(new LayoutParams(FILL_PARENT, WRAP_CONTENT));
		root.SetPadding(Margins(10, 0));
		root.SetSpacing(10.0f);
		root.SetRowGravity(Gravity::G_RIGHT);
		Spacer *a = add(&root, 100, 20);
		Spacer *b = add(&root, 100, 20);
		root.Measure(dc, MeasureSpec(EXACTLY, 300.0f), MeasureSpec(UNSPECIFIED, 0.0f));
		root.SetBounds(Bounds(0, 0, 300, 20));
		root.Layout();
		EXPECT_TRUE(expectBounds(a, 80, 0, 100, 20));
		EXPECT_TRUE(expectBounds(b, 190, 0, 100, 20));
	}

	{
		// Without a width limit everything is on one row, and a child too wide for any row is
		// squeezed to fit inside the padding.
		FlowLayout root(new LayoutParams(WRAP_CONTENT, WRAP_CONTENT));
		root.SetPadding(Margins(10));
		add(&root, 100, 20);
		add(&root, 100, 20);
		root.Measure(dc, MeasureSpec(UNSPECIFIED, 0.0f), MeasureSpec(UNSPECIFIED, 0.0f));
		EXPECT_EQ_FLOAT(root.GetMeasuredWidth(), 225.0f);
		EXPECT_EQ_FLOAT(root.GetMeasuredHeight(), 40.0f);

		FlowLayout narrow(new LayoutParams(WRAP_CONTENT, WRAP_CONTENT));
		narrow.SetPadding(Margins(10));
		Spacer *wide = narrow.Add(new Spacer(150.0f, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
		narrow.Measure(dc, MeasureSpec(AT_MOST, 100.0f), MeasureSpec(UNSPECIFIED, 0.0f));
		EXPECT_EQ_FLOAT(wide->GetMeasuredWidth(), 80.0f);
		EXPECT_EQ_FLOAT(narrow.GetMeasuredWidth(), 100.0f);
	}

	return true;
}

bool TestUITextEdit() {
	using namespace UI;

#if PPSSPP_PLATFORM(MAC) || PPSSPP_PLATFORM(IOS)
	const KeyInputFlags wordMod = KeyInputFlags::ModAlt;
#else
	const KeyInputFlags wordMod = KeyInputFlags::ModCtrl;
#endif

	TextEdit edit("", "", "");
	SetFocusedView(&edit, FocusFlags::GOT_FOCUS, true);
	auto backspace = [&](KeyInputFlags mods) {
		edit.Key(KeyInput(DEVICE_ID_KEYBOARD, NKCODE_DEL, KeyInputFlags::DOWN | mods));
	};
	auto type = [&](int c) {
		edit.Key(KeyInput(DEVICE_ID_KEYBOARD, c));
	};

	// Backspacing over a multi-byte character must leave the caret at a character boundary.
	edit.SetText("a\xC3\xA5\xE6\x97\xA5");  // "aå日"
	backspace((KeyInputFlags)0);
	EXPECT_EQ_STR(edit.GetText(), std::string("a\xC3\xA5"));
	backspace((KeyInputFlags)0);
	EXPECT_EQ_STR(edit.GetText(), std::string("a"));
	type('x');
	EXPECT_EQ_STR(edit.GetText(), std::string("ax"));

	// Same in the middle of the text, where the caret can't be clamped back into place.
	edit.SetText("\xC3\xA5\xE6\x97\xA5x");  // "å日x"
	edit.Key(KeyInput(DEVICE_ID_KEYBOARD, NKCODE_DPAD_LEFT, KeyInputFlags::DOWN));
	backspace((KeyInputFlags)0);
	type('y');
	EXPECT_EQ_STR(edit.GetText(), std::string("\xC3\xA5yx"));

	edit.SetText("foo b\xC3\xA5r  ");
	backspace(wordMod);
	EXPECT_EQ_STR(edit.GetText(), std::string("foo "));
	backspace(wordMod);
	EXPECT_EQ_STR(edit.GetText(), std::string(""));
	backspace(wordMod);
	EXPECT_EQ_STR(edit.GetText(), std::string(""));

	SetFocusedView(nullptr, FocusFlags::LOST_FOCUS, true);
	return true;
}

bool TestTextureReplacer();

static bool TestQueueBuf() {
	const u8 data[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
	u8 out[16]{};

	QueueBuf q(8);
	q.push(data, 6);
	EXPECT_EQ_INT(q.pop(out, 4), 4);
	// Wraps around the end, holding 5 6 1 2 3 4 5.
	q.push(data, 5);
	// Growing has to keep what's buffered, in order.
	q.resize(16);
	EXPECT_EQ_INT(q.getCapacity(), 16);
	EXPECT_EQ_INT(q.pop(out, 16), 7);
	const u8 expected[7] = { 5, 6, 1, 2, 3, 4, 5 };
	EXPECT_EQ_MEM(out, expected, sizeof(expected));

	// Pushing more than the capacity grows it.
	QueueBuf small(4);
	small.push(data, 8);
	EXPECT_EQ_INT(small.pop(out, 16), 8);
	EXPECT_EQ_MEM(out, data, sizeof(data));
	return true;
}

static bool TestRequestManager() {
	RequestManager rm;
	std::vector<std::string> results;
	auto ask = [&](RequesterToken token, std::string name) {
		rm.MakeSystemRequest(SystemRequestType::INPUT_TEXT_MODAL, token, [&results, name](std::string_view value, int) {
			results.push_back(name + "=" + std::string(value));
		}, nullptr, "", "", 0);
		return g_lastInputBoxRequestId;
	};

	RequesterToken tokenA = rm.GenerateRequesterToken();
	RequesterToken tokenB = rm.GenerateRequesterToken();

	// Forgotten before the answer arrives.
	int a1 = ask(tokenA, "a1");
	rm.ForgetRequestsWithToken(tokenA);
	rm.PostSystemSuccess(a1, "x");
	// Forgotten after the answer arrived, but before it was processed.
	int a2 = ask(tokenA, "a2");
	int b1 = ask(tokenB, "b1");
	rm.PostSystemSuccess(a2, "y");
	rm.PostSystemSuccess(b1, "z");
	rm.ForgetRequestsWithToken(tokenA);
	rm.ProcessRequests();
	EXPECT_EQ_INT((int)results.size(), 1);
	EXPECT_TRUE(results[0] == "b1=z");

	// A callback that forgets its requester drops the rest of its responses in the same batch.
	results.clear();
	int b2 = rm.MakeSystemRequest(SystemRequestType::INPUT_TEXT_MODAL, tokenB, [&](std::string_view, int) {
		results.push_back("b2");
		rm.ForgetRequestsWithToken(tokenB);
	}, nullptr, "", "", 0) ? g_lastInputBoxRequestId : -1;
	int b3 = ask(tokenB, "b3");
	rm.PostSystemSuccess(b2, "");
	rm.PostSystemSuccess(b3, "");
	rm.ProcessRequests();
	EXPECT_EQ_INT((int)results.size(), 1);
	EXPECT_TRUE(results[0] == "b2");
	return true;
}

// The icon cache is loaded from disk while it's already in use, so entries and downloads may have arrived
// first.
static bool TestIconCacheLoad() {
	const Path path = UnitTestTempPath("unittest_icon.cache");
	{
		IconCache saved;
		EXPECT_TRUE(saved.InsertIcon("a", IconFormat::PNG, std::string("saved a")));
		EXPECT_TRUE(saved.InsertIcon("b", IconFormat::PNG, std::string("saved b")));
		EXPECT_TRUE(saved.InsertIcon("c", IconFormat::PNG, std::string("saved c")));
		FILE *f = File::OpenCFile(path, "wb");
		EXPECT_TRUE(f);
		saved.SaveToFile(f);
		fclose(f);
	}

	IconCache cache;
	EXPECT_TRUE(cache.InsertIcon("a", IconFormat::PNG, std::string("newer a, longer")));
	EXPECT_TRUE(cache.MarkPending("b"));
	FILE *f = File::OpenCFile(path, "rb");
	EXPECT_TRUE(f);
	const bool loaded = cache.LoadFromFile(f);
	fclose(f);
	File::Delete(path);
	EXPECT_TRUE(loaded);

	const IconCacheStats stats = cache.GetStats();
	EXPECT_EQ_INT(stats.cachedCount, 3);
	// "a" kept the newer entry.
	EXPECT_EQ_INT(stats.dataSize, strlen("newer a, longer") + strlen("saved b") + strlen("saved c"));
	// The download of "b" is no longer waited for, its result is turned away.
	EXPECT_EQ_INT(stats.pending, 0);
	EXPECT_TRUE(!cache.InsertIcon("b", IconFormat::PNG, std::string("downloaded b")));
	return true;
}

// When the resampler drops a lasting excess of buffered audio, the waveform has to carry on
// smoothly across the skip: jumping straight ahead was a click.
// The reverb's resampling filters, fed sines a grain at a time. Each output frame has to be the
// sine at the time it stands for, within the filters' ripple.
static bool TestSasReverbFilters() {
	const int history = SasReverb::UPSAMPLE_HISTORY;
	const int grain = 128;
	const int calls = 6;
	const double amplitude = 10000.0;
	const double twoPi = 2.0 * 3.14159265358979;
	for (double freq : { 1000.0, 5000.0, 8000.0 }) {
		// Upsampling 22khz to 44khz. Output frame g is centered on input frame g - (history - halfTaps + 1).
		std::vector<int32_t> wet((history + grain) * 2);
		const int upDelay = history - SasReverb::UPSAMPLE_HALF_TAPS + 1;
		int worst = 0;
		for (int c = 0; c < calls; c++) {
			for (int i = 0; i < grain; i++) {
				const int32_t v = (int32_t)lround(amplitude * sin(twoPi * freq * (c * grain + i) / 22050.0));
				wet[(history + i) * 2] = v;
				wet[(history + i) * 2 + 1] = -v;
			}
			int16_t out[grain * 4];
			SasReverb::Upsample(out, wet.data(), grain);
			for (int i = 0; i < grain * 2; i++) {
				const double t = (c * grain * 2 + i) / 2.0 - upDelay;
				if (t < history) {
					continue;
				}
				const int expected = (int)lround(amplitude * sin(twoPi * freq * t / 22050.0));
				worst = std::max(worst, abs(out[i * 2] - expected));
				worst = std::max(worst, abs(out[i * 2 + 1] + expected));
			}
		}
		if (worst > 16) {
			printf("Upsample at %d Hz: off by up to %d\n", (int)freq, worst);
			return false;
		}

		// Downsampling 44khz to 22khz. Output frame n is centered on input pair n - halfTaps, at its even frame.
		std::vector<int32_t> even((history + grain) * 2), odd((history + grain) * 2);
		worst = 0;
		for (int c = 0; c < calls; c++) {
			int32_t in[grain * 4];
			for (int i = 0; i < grain * 2; i++) {
				const int32_t v = (int32_t)lround(amplitude * sin(twoPi * freq * (c * grain * 2 + i) / 44100.0));
				in[i * 2] = v;
				in[i * 2 + 1] = -v;
			}
			int16_t out[grain * 2];
			SasReverb::Downsample(out, in, grain, even.data(), odd.data());
			for (int n = 0; n < grain; n++) {
				const int t = (c * grain + n - SasReverb::UPSAMPLE_HALF_TAPS) * 2;
				if (t < history * 2) {
					continue;
				}
				const int expected = (int)lround(amplitude * sin(twoPi * freq * t / 44100.0));
				worst = std::max(worst, abs(out[n * 2] - expected));
				worst = std::max(worst, abs(out[n * 2 + 1] + expected));
			}
		}
		if (worst > 16) {
			printf("Downsample at %d Hz: off by up to %d\n", (int)freq, worst);
			return false;
		}
	}
	return true;
}

static bool TestStereoResamplerExcessDrop() {
	// Fast-forward caps the buffer at the target, and extra buffering raises the target. Other
	// tests (the JIT harness) leave fast-forward on.
	struct Restore {
		bool fastForward = PSP_CoreParameter().fastForward;
		bool extraBuffering = g_Config.bExtraAudioBuffering;
		~Restore() {
			PSP_CoreParameter().fastForward = fastForward;
			g_Config.bExtraAudioBuffering = extraBuffering;
		}
	} restore;
	PSP_CoreParameter().fastForward = false;
	g_Config.bExtraAudioBuffering = false;

	StereoResampler resampler;
	const int rate = 44100;
	const double step = 2.0 * 3.14159265358979 * 440.0 / rate;
	int64_t phase = 0;
	auto push = [&](int frames) {
		std::vector<s32> block(frames * 2);
		for (int i = 0; i < frames; i++) {
			const s32 v = (s32)(10000.0 * sin(step * (double)phase++));
			block[i * 2] = v;
			block[i * 2 + 1] = v;
		}
		resampler.PushSamples(block.data(), frames, 1.0f);
	};

	// Well over the 40 ms target, and kept there for longer than the quarter second the resampler
	// watches the level over, so it drops the excess.
	push(3500);
	std::vector<s16> out;
	const int pull = 441;
	for (int i = 0; i < 40; i++) {
		std::vector<s16> chunk(pull * 2);
		EXPECT_EQ_INT(resampler.Mix(chunk.data(), pull, false, rate), pull);
		out.insert(out.end(), chunk.begin(), chunk.end());
		push(pull);
	}
	EXPECT_TRUE(resampler.DroppedExcess() > 0);

	// A 440 Hz sine at this level changes its slope by about 40 per sample. A skip is a step of
	// up to twice the amplitude.
	int worst = 0;
	for (size_t i = 4; i + 2 < out.size(); i += 2) {
		const int d2 = abs(out[i + 2] - 2 * out[i] + out[i - 2]);
		worst = std::max(worst, d2);
	}
	if (worst > 200) {
		printf("Worst second difference %d, a discontinuity\n", worst);
		return false;
	}
	return true;
}

namespace {
class FakeScreen : public Screen {
public:
	FakeScreen(int *alive, bool popup) : alive_(alive), popup_(popup) { ++*alive_; }
	~FakeScreen() { --*alive_; }
	ScreenRenderFlags render(ScreenRenderMode mode) override { return ScreenRenderFlags::NONE; }
	bool touch(const TouchInput &touch) override { return false; }
	bool key(const KeyInput &key) override { return false; }
	void axis(const AxisInput &axis) override {}
	const char *tag() const override { return "Fake"; }
	bool isTransparent() const override { return popup_; }
private:
	int *alive_;
	bool popup_;
};
}

static bool TestScreenSwitch() {
	int screens = 0;
	int popups = 0;
	{
		ScreenManager sm;
		// At startup, what's pushed after the switch goes on top of the new screen, even a popup.
		sm.switchScreen(new FakeScreen(&screens, false));
		sm.push(new FakeScreen(&popups, true));
		sm.ProcessScreenSwitches();
		EXPECT_EQ_INT(screens, 1);
		EXPECT_EQ_INT(popups, 1);

		// A popup opened after the switch belongs to a screen that's about to be deleted.
		Screen *next = new FakeScreen(&screens, false);
		sm.switchScreen(next);
		sm.push(new FakeScreen(&popups, true));
		sm.ProcessScreenSwitches();
		EXPECT_EQ_INT(screens, 1);
		EXPECT_EQ_INT(popups, 0);
		EXPECT_TRUE(sm.topScreen() == next);
	}
	EXPECT_EQ_INT(screens, 0);
	return true;
}

// Sends the headers in two packets, split in the middle of a line.
static void HandleSplitHeaders(const http::ServerRequest &request) {
	request.Out()->Push("HTTP/1.1 200 OK\r\nServer: test\r\nContent-Le");
	request.Out()->Flush();
	sleep_ms(50, "test-http-split");
	request.Out()->Push("ngth: 5\r\nConnection: close\r\n\r\nhello");
	request.Out()->Flush();
}

static bool TestHTTPSplitHeaders() {
	// Sockets don't work on Windows without this.
	net::Init();

	http::Server server(new NewThreadExecutor());
	server.SetFallbackHandler(&HandleSplitHeaders);
	EXPECT_TRUE(server.ListenLoopback(0, "http test"));
	std::atomic<bool> stop{false};
	std::thread serverThread([&] {
		while (!stop) {
			server.RunSlice(0.05);
		}
	});

	http::Client client(nullptr);
	client.SetDataTimeout(5.0);
	bool cancelled = false;
	net::RequestProgress progress(&cancelled);
	std::vector<std::string> headers;
	Buffer output;
	int code = -1;
	if (client.Resolve("127.0.0.1", server.Port()) && client.Connect()) {
		code = client.GET(http::RequestParams("/split"), &output, headers, &progress);
	}

	stop = true;
	serverThread.join();
	server.Stop();

	EXPECT_EQ_INT(code, 200);
	EXPECT_EQ_INT((int)headers.size(), 3);
	std::string body;
	output.TakeAll(&body);
	EXPECT_EQ_STR(body, std::string("hello"));
	return true;
}

#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
static void SetSonyBTInputCRC(u8 *data) {
	const u32 crc = ComputeSonyBTCRC(SONY_BT_INPUT_HEADER, data, SONY_BT_REPORT_SIZE - 4);
	memcpy(data + SONY_BT_REPORT_SIZE - 4, &crc, 4);
}

static bool TestDualShockReports() {
	// Left stick right, right stick up, DPAD right + cross, L1 + options, PS button and a frame
	// counter, L2 half and R2 full.
	static const u8 input[9] = {0xFF, 0x80, 0x80, 0x00, 0x22, 0x21, 0xFD, 0x80, 0xFF};
	const u32 expectedButtons = PS_DPAD_RIGHT | PS_BTN_CROSS | PS_BTN_L1 | PS_BTN_OPTIONS | PS_BTN_PS_BUTTON;

	struct Layout {
		u8 header[3];
		int headerSize;
		int reportSize;
	};
	// USB, basic Bluetooth (as is, and padded to the longest report), and extended Bluetooth.
	static const Layout layouts[] = {
		{{0x01}, 1, 64},
		{{0x01}, 1, 10},
		{{0x01}, 1, 547},
		{{0x11, 0xC0, 0x00}, 3, 547},
	};
	for (const Layout &layout : layouts) {
		u8 data[547]{};
		memcpy(data, layout.header, layout.headerSize);
		memcpy(data + layout.headerSize, input, sizeof(input));
		HIDControllerState state{};
		EXPECT_TRUE(ParseDualShockReport(data, layout.reportSize, &state));
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_LX], 127);
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_LY], 0);
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_RX], 0);
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_RY], -128);
		EXPECT_EQ_INT(state.triggerAxes[HID_TRIGGER_L2], 0x80);
		EXPECT_EQ_INT(state.triggerAxes[HID_TRIGGER_R2], 0xFF);
		EXPECT_EQ_HEX(state.buttons, expectedButtons);
	}

	// Reports without input data, unknown ones and short ones must leave the state alone.
	u8 data[547]{};
	HIDControllerState state{};
	state.buttons = PS_BTN_CROSS;
	data[0] = 0x11;
	data[1] = 0x40;
	EXPECT_FALSE(ParseDualShockReport(data, sizeof(data), &state));
	data[1] = 0xC0;
	EXPECT_FALSE(ParseDualShockReport(data, 11, &state));
	data[0] = 0x05;
	EXPECT_FALSE(ParseDualShockReport(data, sizeof(data), &state));
	data[0] = 0x01;
	EXPECT_FALSE(ParseDualShockReport(data, 3, &state));
	EXPECT_FALSE(ParseDualShockReport(data, 0, &state));
	EXPECT_EQ_HEX(state.buttons, (u32)PS_BTN_CROSS);

	// Once we've seen good CRCs, corrupt reports are ignored. But if they keep coming, give up on the CRC.
	data[0] = 0x11;
	data[1] = 0xC0;
	memcpy(data + 3, input, sizeof(input));
	SetSonyBTInputCRC(data);
	for (int i = 0; i < 4; i++) {
		EXPECT_TRUE(ParseDualShockReport(data, sizeof(data), &state));
	}
	data[3] = 0;
	EXPECT_FALSE(ParseDualShockReport(data, sizeof(data), &state));
	EXPECT_EQ_INT(state.stickAxes[HID_STICK_LX], 127);
	EXPECT_TRUE(ParseDualShockReport(data, sizeof(data), &state));
	EXPECT_EQ_INT(state.stickAxes[HID_STICK_LX], -128);
	return true;
}

static bool TestDualSenseReports() {
	// The standard check value for CRC32.
	EXPECT_EQ_HEX(~UpdateCRC32(0xFFFFFFFF, (const u8 *)"123456789", 9), 0xCBF43926);

	const u32 expectedButtons = PS_DPAD_RIGHT | PS_BTN_CROSS | PS_BTN_L1 | PS_BTN_OPTIONS | PS_BTN_PS_BUTTON;
	// Same inputs as in TestDualShockReports.
	static const u8 basicInput[9] = {0xFF, 0x80, 0x80, 0x00, 0x22, 0x21, 0xFD, 0x80, 0xFF};
	// Sticks, triggers, frame counter, buttons. The accelerometer is at 21, with 1G on the Y axis.
	static const u8 fullInput[27] = {0xFF, 0x80, 0x80, 0x00, 0x80, 0xFF, 0x55, 0x22, 0x21, 0x01,
		0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00};

	struct Layout {
		u8 reportId;
		int headerSize;
		int reportSize;
		bool full;
	};
	// USB, basic Bluetooth (as is, and padded), and extended Bluetooth.
	static const Layout layouts[] = {
		{0x01, 1, 64, true},
		{0x01, 1, 10, false},
		{0x01, 1, 78, false},
		{0x31, 2, 78, true},
	};
	for (const Layout &layout : layouts) {
		u8 data[78]{};
		data[0] = layout.reportId;
		if (layout.full) {
			memcpy(data + layout.headerSize, fullInput, sizeof(fullInput));
		} else {
			memcpy(data + layout.headerSize, basicInput, sizeof(basicInput));
		}
		HIDControllerState state{};
		if (layout.reportId == 0x31) {
			// Corrupt until we set the CRC.
			EXPECT_FALSE(ParseDualSenseReport(data, layout.reportSize, &state));
			EXPECT_EQ_HEX(state.buttons, 0);
			SetSonyBTInputCRC(data);
		}
		EXPECT_TRUE(ParseDualSenseReport(data, layout.reportSize, &state));
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_LX], 127);
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_LY], 0);
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_RX], 0);
		EXPECT_EQ_INT(state.stickAxes[HID_STICK_RY], -128);
		EXPECT_EQ_INT(state.triggerAxes[HID_TRIGGER_L2], 0x80);
		EXPECT_EQ_INT(state.triggerAxes[HID_TRIGGER_R2], 0xFF);
		EXPECT_EQ_HEX(state.buttons, expectedButtons);
		EXPECT_EQ_INT(state.accValid, layout.full);
		if (layout.full) {
			EXPECT_EQ_FLOAT(state.accelerometer[2], 9.81f);

			// Mute, and the extra buttons on the DualSense Edge.
			static const u32 extraButtons[] = {PS_BTN_MUTE, PS_BTN_FN_LEFT, PS_BTN_FN_RIGHT, PS_BTN_BACK_LEFT, PS_BTN_BACK_RIGHT};
			static const u8 extraBits[] = {0x04, 0x10, 0x20, 0x40, 0x80};
			for (int i = 0; i < 5; i++) {
				data[layout.headerSize + 9] = 0x01 | extraBits[i];
				if (layout.reportId == 0x31) {
					SetSonyBTInputCRC(data);
				}
				EXPECT_TRUE(ParseDualSenseReport(data, layout.reportSize, &state));
				EXPECT_EQ_HEX(state.buttons, expectedButtons | extraButtons[i]);
			}
		}
	}

	// Unknown and short reports.
	u8 data[78]{};
	HIDControllerState state{};
	data[0] = 0x31;
	EXPECT_FALSE(ParseDualSenseReport(data, 14, &state));
	data[0] = 0x05;
	EXPECT_FALSE(ParseDualSenseReport(data, 64, &state));
	data[0] = 0x01;
	EXPECT_FALSE(ParseDualSenseReport(data, 3, &state));
	EXPECT_FALSE(ParseDualSenseReport(data, 0, &state));
	return true;
}
#endif

static bool TestRenameReplace() {
	const Path src("unittest_rename_src.tmp");
	const Path dest("unittest_rename_dest.tmp");
	File::Delete(src, true);
	File::Delete(dest, true);

	std::string data;
	// No destination yet.
	EXPECT_TRUE(File::WriteStringToFile(false, "first", src));
	EXPECT_TRUE(File::RenameReplace(src, dest));
	EXPECT_FALSE(File::Exists(src));
	EXPECT_TRUE(File::ReadBinaryFileToString(dest, &data));
	EXPECT_EQ_STR(data, std::string("first"));

	// Replacing an existing, longer file.
	EXPECT_TRUE(File::WriteStringToFile(false, "2nd", src));
	EXPECT_TRUE(File::RenameReplace(src, dest));
	EXPECT_FALSE(File::Exists(src));
	EXPECT_TRUE(File::ReadBinaryFileToString(dest, &data));
	EXPECT_EQ_STR(data, std::string("2nd"));

	// A missing source leaves the destination alone.
	EXPECT_FALSE(File::RenameReplace(src, dest));
	EXPECT_TRUE(File::Exists(dest));

	EXPECT_TRUE(File::Delete(dest));
	return true;
}

// Tilts a device in landscape around the X axis, by an angle in radians. Returns the resulting stick Y.
static float TiltAndReadStickY(float angle) {
	const float g = 9.81f;
	TiltEventProcessor::ProcessTilt(true, 0.0f, g * cosf(angle), 0.0f, g * sinf(angle), false, false, 1.0f, 1.0f);
	float x, y;
	__CtrlPeekAnalog(CTRL_STICK_LEFT, &x, &y);
	return y;
}

static bool TestTiltHold() {
	const int savedType = g_Config.iTiltInputType;
	const bool savedEnabled = g_Config.bTiltInputEnabled;
	const bool savedOnlyWhileHeld = g_Config.bTiltOnlyWhileHeld;
	const float savedDeadzone = g_Config.fTiltAnalogDeadzoneRadius;
	const float savedInverseDeadzone = g_Config.fTiltInverseDeadzone;

	auto run = []() -> bool {
		// The stick is stored in 8 bits, so the center isn't exactly 0.
		const float center = 0.01f;

		g_Config.iTiltInputType = TILT_ANALOG;
		g_Config.bTiltInputEnabled = false;
		g_Config.bTiltOnlyWhileHeld = true;
		g_Config.fTiltAnalogDeadzoneRadius = 0.0f;
		g_Config.fTiltInverseDeadzone = 0.0f;
		TiltEventProcessor::ResetTiltEvents();

		// A hold does nothing when tilt is disabled.
		TiltEventProcessor::SetTiltHold(true);
		TiltAndReadStickY(0.8f);
		EXPECT_TRUE(fabsf(TiltAndReadStickY(1.0f)) < center);
		TiltEventProcessor::SetTiltHold(false);

		// Enabled but not held, only the preview moves.
		g_Config.bTiltInputEnabled = true;
		TiltEventProcessor::RecenterHold();
		EXPECT_TRUE(fabsf(TiltAndReadStickY(0.8f)) < center);
		EXPECT_TRUE(fabsf(TiltEventProcessor::rawTiltAnalogY) < center);
		EXPECT_TRUE(fabsf(TiltAndReadStickY(1.0f)) < center);
		EXPECT_TRUE(TiltEventProcessor::rawTiltAnalogY > 0.5f);

		// The first angle in the hold is the center, and releasing centers the stick.
		TiltEventProcessor::SetTiltHold(true);
		EXPECT_TRUE(fabsf(TiltAndReadStickY(0.8f)) < center);
		EXPECT_TRUE(TiltAndReadStickY(1.0f) > 0.5f);
		EXPECT_TRUE(TiltAndReadStickY(0.6f) < -0.5f);
		TiltEventProcessor::SetTiltHold(false);
		EXPECT_TRUE(fabsf(TiltAndReadStickY(1.0f)) < center);

		// The next hold gets a new center. A repeated press doesn't.
		TiltEventProcessor::SetTiltHold(true);
		EXPECT_TRUE(fabsf(TiltAndReadStickY(0.2f)) < center);
		TiltEventProcessor::SetTiltHold(true);
		EXPECT_TRUE(TiltAndReadStickY(0.4f) > 0.5f);
		TiltEventProcessor::SetTiltHold(false);

		// Across the point where the angle wraps around.
		TiltEventProcessor::SetTiltHold(true);
		EXPECT_TRUE(fabsf(TiltAndReadStickY(3.1f)) < center);
		const float y = TiltAndReadStickY(-3.1f);
		EXPECT_TRUE(y > 0.1f && y < 0.5f);
		TiltEventProcessor::SetTiltHold(false);

		// With tilt always on, the configured calibration is back after the hold.
		g_Config.bTiltOnlyWhileHeld = false;
		EXPECT_TRUE(TiltAndReadStickY(0.2f) > 0.5f);
		TiltEventProcessor::SetTiltHold(true);
		EXPECT_TRUE(fabsf(TiltAndReadStickY(0.2f)) < center);
		TiltEventProcessor::SetTiltHold(false);
		EXPECT_TRUE(TiltAndReadStickY(0.2f) > 0.5f);
		g_Config.bTiltOnlyWhileHeld = true;
		TiltEventProcessor::ResetTiltEvents();

		// Releasing lets go of the buttons tilt pressed, but not of others.
		g_Config.iTiltInputType = TILT_DPAD;
		__CtrlUpdateButtons(CTRL_LEFT, 0);
		TiltEventProcessor::SetTiltHold(true);
		TiltAndReadStickY(0.0f);
		TiltAndReadStickY(0.5f);
		EXPECT_EQ_HEX(__CtrlPeekButtons(), (u32)(CTRL_LEFT | CTRL_UP));
		TiltEventProcessor::SetTiltHold(false);
		EXPECT_EQ_HEX(__CtrlPeekButtons(), (u32)CTRL_LEFT);
		return true;
	};
	const bool result = run();

	TiltEventProcessor::SetTiltHold(false);
	TiltEventProcessor::ResetTiltEvents();
	__CtrlUpdateButtons(0, CTRL_LEFT);
	g_Config.iTiltInputType = savedType;
	g_Config.bTiltInputEnabled = savedEnabled;
	g_Config.bTiltOnlyWhileHeld = savedOnlyWhileHeld;
	g_Config.fTiltAnalogDeadzoneRadius = savedDeadzone;
	g_Config.fTiltInverseDeadzone = savedInverseDeadzone;
	return result;
}

TestItem availableTests[] = {
#if PPSSPP_ARCH(ARM64) || PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86)
	TEST_ITEM(Arm64Emitter),
	TEST_ITEM(Arm64Disasm),
#endif
#if PPSSPP_ARCH(ARM) || PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86)
	TEST_ITEM(ArmEmitter),
	TEST_ITEM(ArmDisasm),
#endif
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86)
	TEST_ITEM(X64Emitter),
#endif
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86) || PPSSPP_ARCH(RISCV64)
	TEST_ITEM(RiscVEmitter),
#endif
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86) || PPSSPP_ARCH(LOONGARCH64)
	TEST_ITEM(LoongArch64Emitter),
#endif
	TEST_ITEM(VertexJit),
	TEST_ITEM(BoundingBoxFast),
	TEST_ITEM(DepthRaster),
	TEST_ITEM(VFPUSinCos),
	TEST_ITEM(VFPUDot),
	TEST_ITEM(MathUtil),
	TEST_ITEM(Parsers),
	TEST_ITEM(FirmwareVersions),
	TEST_ITEM(HomebrewFakeID),
	TEST_ITEM(TruncateCpy),
	TEST_ITEM(MemBlockInfoSaveState),
	TEST_ITEM(MemBlockInfoRangeWrap),
	TEST_ITEM(LogFileOpen),
	TEST_ITEM(Serializer),
	TEST_ITEM(BlockAllocator),
	TEST_ITEM(SymbolMap),
	TEST_ITEM(SymbolMapFiles),
	TEST_ITEM(Profiler),
	TEST_ITEM(Hashmaps),
	TEST_ITEM(Breakpoints),
	TEST_ITEM(TempBreakpoints),
	TEST_ITEM(Utf8),
	TEST_ITEM(TextDecoders),
	TEST_ITEM(IRPassSimplify),
	TEST_ITEM(Jit),
	TEST_ITEM(JitDotBench),
	TEST_ITEM(JitReplacementHooks),
	TEST_ITEM(CPUEret),
	TEST_ITEM(MMIO),
	TEST_ITEM(MESpace),
	TEST_ITEM(MeCore),
	TEST_ITEM(MeInterrupts),
	TEST_ITEM(MeWait),
	TEST_ITEM(MeDmacplus),
	TEST_ITEM(CPUEquivalence),
	TEST_ITEM(CPURoundingMode),
	TEST_ITEM(VFPUDotJit),
	TEST_ITEM(VFPUMatrixTranspose),
	TEST_ITEM(ParseLBN),
	TEST_ITEM(VersionStrings),
	TEST_ITEM(CachingFileLoader),
	TEST_ITEM(QuickTexHash),
	TEST_ITEM(CLZ),
	TEST_ITEM(ScreenSwitch),
	TEST_ITEM(MemMap),
	TEST_ITEM(BlockShadow),
	TEST_ITEM(ShaderGenerators),
	TEST_ITEM(Path),
	TEST_ITEM(OverlayHole),
	TEST_ITEM(AndroidContentURI),
	TEST_ITEM(Storage),
	TEST_ITEM(AndroidContentURIMore),
	TEST_ITEM(PathMore),
	TEST_ITEM(MemstickFolderCheck),
	TEST_ITEM(MemstickMove),
	TEST_ITEM(ThreadManager),
	TEST_ITEM(WrapText),
	TEST_ITEM(TinySet),
	TEST_ITEM(FastVec),
	TEST_ITEM(SmallDataConvert),
	TEST_ITEM(InputMapping),
	TEST_ITEM(ComboSuppression),
	TEST_ITEM(LegacyAxisRemap),
	TEST_ITEM(EscapeMenuString),
	TEST_ITEM(VFS),
	TEST_ITEM(Substitutions),
	TEST_ITEM(IniFile),
	TEST_ITEM(ColorConv),
	TEST_ITEM(CharQueue),
	TEST_ITEM(Buffer),
	TEST_ITEM(SIMD),
	TEST_ITEM(CrossSIMD),
	TEST_ITEM(VolumeFunc),
	TEST_ITEM(SasReverbFilters),
	TEST_ITEM(ConfigSettings),
	TEST_ITEM(SplitSearch),
	TEST_ITEM(FriendlyPath),
	TEST_ITEM(LinAlg),
	TEST_ITEM(Lang),
	TEST_ITEM(CmdLine),
	TEST_ITEM(ZipSlip),
	TEST_ITEM(PS1Eboot),
	TEST_ITEM(AchievementsLogin),
	TEST_ITEM(Lzrc),
	TEST_ITEM(KirkEcdsa),
	TEST_ITEM(KirkEcdsaBench),
	TEST_ITEM(CwCheat),
	TEST_ITEM(MpegCsc),
	TEST_ITEM(SplineTessellation),
	TEST_ITEM(GEMath),
	TEST_ITEM(DepthSwizzle),
	TEST_ITEM(Demangle),
	TEST_ITEM(TextureReplacer),
	TEST_ITEM(UITabOrder),
	TEST_ITEM(UIFocusNavigation),
	TEST_ITEM(UIFlowLayout),
	TEST_ITEM(UITextEdit),
	TEST_ITEM(TextDrawerCache),
	TEST_ITEM(TextDrawerSDL),
	TEST_ITEM(TextDrawerAlignment),
	TEST_ITEM(FatShortNames),
	TEST_ITEM(GEDumpGameID),
	TEST_ITEM(UmdDiscType),
	TEST_ITEM(ISOIoctl),
	TEST_ITEM(DirectoryFileSystemRemove),
	TEST_ITEM(QueueBuf),
	TEST_ITEM(RequestManager),
	TEST_ITEM(StackWalk),
	TEST_ITEM(InetPton),
	TEST_ITEM(SaveStateMounts),
	TEST_ITEM(SaveStatePeek),
	TEST_ITEM(StereoResamplerExcessDrop),
	TEST_ITEM(IconCacheLoad),
	TEST_ITEM(HTTPSplitHeaders),
#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
	TEST_ITEM(DualShockReports),
	TEST_ITEM(DualSenseReports),
#endif
	TEST_ITEM(RenameReplace),
	TEST_ITEM(TiltHold),
};

int main(int argc, const char *argv[]) {
	// Never block on a modal dialog - these get run from CI and from tooling.
	SetupCRT(true);
	SetCurrentThreadName("UnitTest");
	TimeInit();

	printf("CPU name: %s\n", cpu_info.cpu_string);
	printf("ABI: %s\n", GetCompilerABI());

	// In case we're on ARM, assume these are available.
	cpu_info.bNEON = true;
	cpu_info.bVFP = true;
	cpu_info.bVFPv3 = true;
	cpu_info.bVFPv4 = true;
	g_Config.bEnableLogging = true;
	g_logManager.DisableOutput(LogOutput::DebugString);  // not really needed

	// Collect the set of tests to run: "all", or one or more test names by
	// (case-insensitive) name. Every non-"all" argument must match a known test name, or we
	// bail out with the usage text - a silent partial run (e.g. from a typo) would be worse
	// than an error.
	std::vector<TestItem> testsToRun;
	bool badArg = false;
	if (argc == 2 && !strcasecmp(argv[1], "all")) {
		for (const auto &f : availableTests) {
			testsToRun.push_back(f);
		}
	} else {
		for (int i = 1; i < argc; ++i) {
			const TestItem *found = nullptr;
			for (const auto &f : availableTests) {
				if (!strcasecmp(argv[i], f.name)) {
					found = &f;
					break;
				}
			}
			if (found) {
				testsToRun.push_back(*found);
			} else {
				fprintf(stderr, "Unknown test: %s\n", argv[i]);
				badArg = true;
			}
		}
	}

	if (testsToRun.empty() || badArg) {
		fprintf(stderr, "You may select tests to run by passing one or more arguments, either \"all\" or one or more of the below.\n");
		fprintf(stderr, "\n");
		fprintf(stderr, "Available tests:\n");
		for (auto f : availableTests) {
			fprintf(stderr, "  * %s\n", f.name);
		}
		return 1;
	}

	int passes = 0;
	int fails = 0;
	std::vector<const char *> failedTests;
	for (const auto &f : testsToRun) {
		printf("\n**** Running test %s ****\n", f.name);
		if (f.func()) {
			++passes;
		} else {
			printf("%s: FAILED\n", f.name);
			failedTests.push_back(f.name);
			++fails;
		}
	}
	if (passes > 0) {
		printf("%d tests passed.\n", passes);
	}
	if (fails > 0) {
		printf("%d tests failed!\n", fails);
		for (auto testName : failedTests) {
			printf("  * %s\n", testName);
		}
		return 2;
	}

	return 0;
}
