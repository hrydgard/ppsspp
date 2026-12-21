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

#include "ppsspp_config.h"

#include <deque>
#include <thread>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <set>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <memory>
#include <system_error>

// for crc32
extern "C" {
#include "zlib.h"
}

#include "Core/Reporting.h"
#include "Common/File/VFS/VFS.h"
#include "Common/CPUDetect.h"
#include "Common/Data/Format/JSONWriter.h"
#include "Common/File/FileUtil.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/StringUtils.h"
#include "Common/System/OSD.h"
#include "Common/System/System.h"
#include "Common/Data/Text/I18n.h"
#include "Common/Net/HTTPClient.h"
#include "Common/Net/Resolve.h"
#include "Common/Net/URL.h"
#include "Common/Thread/ThreadUtil.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/Config.h"
#include "Core/CwCheat.h"
#include "Core/Loaders.h"
#include "Core/SaveState.h"
#include "Core/System.h"
#include "Core/MIPS/MIPS.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/FileSystems/BlockDevices.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/HLE/Plugins.h"
#include "Core/HLE/sceKernelMemory.h"
#include "Core/HLE/sceKernelModule.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/HLE/scePower.h"
#include "Core/HW/Display.h"
#include "Core/Util/GameDB.h"
#include "Core/Util/PSARUnpack.h"
#include "GPU/GPUCommon.h"
#include "GPU/GPUState.h"

namespace Reporting
{
	const int DEFAULT_PORT = 80;
	const u32 SPAM_LIMIT = 100;
	const int PAYLOAD_BUFFER_SIZE = 200;

	// Internal limiter on number of requests per instance.
	static u32 spamProtectionCount = 0;
	// Keeps track of whether a harmful setting was ever used.
	static bool everUnsupported = false;
	// Support is cached here to avoid checking it on every single request.
	static bool currentSupported = false;
	// Whether the most recent server request seemed successful.
	static bool serverWorking = true;
	// The latest compatibility result from the server.
	static std::vector<std::string> lastCompatResult;
	// A compatibility report has been sent and not answered yet.
	static std::atomic<bool> compatPending(false);

	static std::string lastModuleName;
	static int lastModuleVersion;
	static uint32_t lastModuleCrc;

	// The disc image's size, and how it compares with GameDB: worked out on the first report of a
	// boot. Both empty without a disc image.
	static std::mutex discInfoLock;
	static bool discInfoValid = false;
	static std::string discSize;
	static std::string discDB;

	enum class RequestType {
		NONE,
		MESSAGE,
		COMPAT,
	};

	struct Payload {
		RequestType type;
		std::string string1;
		std::string string2;
		int int1;
		int int2;
		int int3;
		// Crash reports only: 1 if the user asked for it, 0 if automatic. -1 leaves the field out.
		int crashManual = -1;
		// Crash reports only: the loaded modules, as JSON. Empty leaves the field out.
		std::string modules;
		// Crash reports only: the ad hoc state, as JSON. Empty leaves the field out.
		std::string adhoc;
		// Where to send it, if not the configured server.
		std::string host;
	};

	// The server the settings enable.
	static const char *const DEFAULT_HOST = "report.ppsspp.org";

	static std::mutex crcLock;
	static std::condition_variable crcCond;
	static Path crcFilename;
	static std::map<Path, u32> crcResults;
	static std::atomic<bool> crcPending{};
	static std::atomic<bool> crcCancel{};
	static std::thread crcThread;

	static u32 CalculateCRC(BlockDevice *blockDevice, std::atomic<bool> *cancel) {
		auto ga = GetI18NCategory(I18NCat::GAME);

		u32 crc = crc32(0, Z_NULL, 0);

		u8 block[2048];
		u32 numBlocks = blockDevice->GetNumBlocks();
		for (u32 i = 0; i < numBlocks; ++i) {
			if (cancel && *cancel) {
				g_OSD.RemoveProgressBar("crc", false, 0.0f);
				return 0;
			}
			if (!blockDevice->ReadBlock(i, block, true)) {
				ERROR_LOG(Log::FileSystem, "Failed to read block for CRC");
				g_OSD.RemoveProgressBar("crc", false, 0.0f);
				return 0;
			}
			crc = crc32(crc, block, 2048);
			g_OSD.SetProgressBar("crc", std::string(ga->T("Calculate CRC")), 0.0f, (float)numBlocks, (float)i, 0.5f);
		}

		g_OSD.RemoveProgressBar("crc", true, 0.0f);
		return crc;
	}

	static int CalculateCRCThread() {
		SetCurrentThreadName("ReportCRC");

		AndroidJNIThreadContext jniContext;

		IdentifiedFileType type;

		std::string errorString;
		FileLoader *fileLoader = ResolveFileLoaderTarget(ConstructFileLoader(crcFilename), &type, &errorString);
		if (!fileLoader) {
			ERROR_LOG(Log::Loader, "Failed to construct file loader for CRC: %s", errorString.c_str());
			std::lock_guard<std::mutex> guard(crcLock);
			crcResults[crcFilename] = 0;
			crcPending = false;
			crcCond.notify_one();
			return 0;
		}

		std::unique_ptr<BlockDevice> blockDevice(ConstructBlockDevice(fileLoader, &errorString));

		u32 crc = 0;
		if (blockDevice) {
			crc = CalculateCRC(blockDevice.get(), &crcCancel);
		} else {
			ERROR_LOG(Log::Loader, "Failed to read from block device for CRC: %s", errorString.c_str());
		}

		blockDevice.reset();
		delete fileLoader;

		std::lock_guard<std::mutex> guard(crcLock);
		crcResults[crcFilename] = crc;
		crcPending = false;
		crcCond.notify_one();
		return 0;
	}

	void QueueCRC(const Path &gamePath) {
		std::lock_guard<std::mutex> guard(crcLock);

		auto it = crcResults.find(gamePath);
		if (it != crcResults.end()) {
			// Nothing to do, we've already calculated it.
			// Note: we assume it stays static until the app is closed.
			return;
		}

		if (crcPending) {
			// Already in process. This is OK - on the crash screen we call this in a polling fashion.
			return;
		}

		INFO_LOG(Log::System, "Starting CRC calculation");
		crcFilename = gamePath;
		crcPending = true;
		crcCancel = false;
		if (crcThread.joinable()) {
			// A finished calculation for another game that nobody retrieved.
			crcThread.join();
		}
		try {
			crcThread = std::thread(CalculateCRCThread);
		} catch (const std::system_error &e) {
			// Out of threads or memory. Record a failed CRC like the thread does, so RetrieveCRC doesn't wait forever.
			ERROR_LOG(Log::System, "Couldn't start the CRC thread: %s", e.what());
			crcResults[gamePath] = 0;
			crcPending = false;
		}
	}

	bool HasCRC(const Path &gamePath) {
		std::lock_guard<std::mutex> guard(crcLock);
		return crcResults.find(gamePath) != crcResults.end();
	}

	uint32_t RetrieveCRC(const Path &gamePath) {
		QueueCRC(gamePath);

		std::unique_lock<std::mutex> guard(crcLock);
		auto it = crcResults.find(gamePath);
		while (it == crcResults.end()) {
			crcCond.wait(guard);
			it = crcResults.find(gamePath);
		}

		if (crcThread.joinable()) {
			INFO_LOG(Log::System, "Finished CRC calculation");
			crcThread.join();
		}
		return it->second;
	}

	static uint32_t RetrieveCRCUnlessPowerSaving(const Path &gamePath) {
		// It's okay to use it if we have it already.
		if (Core_GetPowerSaving() && !HasCRC(gamePath)) {
			return 0;
		}

		return RetrieveCRC(gamePath);
	}

	static void PurgeCRC() {
		std::unique_lock<std::mutex> guard(crcLock);
		if (crcPending) {
			INFO_LOG(Log::System, "Cancelling CRC calculation");
			crcCancel = true;
			while (crcPending) {
				crcCond.wait(guard);
			}
		} else {
			DEBUG_LOG(Log::System, "No CRC pending");
		}

		if (crcThread.joinable())
			crcThread.join();
	}

	void CancelCRC() {
		PurgeCRC();
	}

	// Returns the full host
	std::string ServerHost() {
		if (g_Config.sReportHost.compare("default") == 0)
			return "";
		return g_Config.sReportHost;
	}

	// Returns the length of the hostname part (e.g. before the :80.)
	static size_t ServerHostnameLength(const std::string &hostString)
	{
		if (hostString.empty())
			return hostString.npos;

		// IPv6 literal?
		if (hostString[0] == '[')
		{
			size_t length = hostString.find("]:");
			if (length != hostString.npos)
				++length;
			return length;
		}
		else
			return hostString.find(':');
	}

	// Returns only the hostname part (e.g. "report.ppsspp.org".)
	static std::string ServerHostname(const std::string &host) {
		size_t length = ServerHostnameLength(host);

		// This means there's no port number - it's already the hostname.
		if (length == host.npos)
			return host;
		else
			return host.substr(0, length);
	}

	// Returns only the port part (e.g. 80) as an int.
	static int ServerPort(const std::string &host)
	{
		size_t offset = ServerHostnameLength(host);
		// If there's no port, use the default one.
		if (offset == host.npos)
			return DEFAULT_PORT;

		// Skip the colon.
		std::string port = host.substr(offset + 1);
		return atoi(port.c_str());
	}

	// Should only be called once per request.
	bool CheckSpamLimited()
	{
		return ++spamProtectionCount >= SPAM_LIMIT;
	}

	// host is "hostname" or "hostname:port".
	static void SendReportRequest(const std::string &host, const char *uri, const std::string &data, const std::string &mimeType, std::function<void(http::Request &)> callback) {
		if (host.empty()) {
			return;
		}
		char url[1024];
		std::string hostname = ServerHostname(host);
		int port = ServerPort(host);
		snprintf(url, sizeof(url), "http://%s:%d%s", hostname.c_str(), port, uri);
		g_DownloadManager.AsyncPostWithCallback(url, data, mimeType, http::RequestFlags::Default, callback);
	}

	std::string StripTrailingNull(const std::string &str) {
		size_t pos = str.find_first_of('\0');
		if (pos != str.npos)
			return str.substr(0, pos);
		return str;
	}

	std::string GetPlatformIdentifer()
	{
		// TODO: Do we care about OS version?
#if defined(__ANDROID__)
		return "Android";
#elif defined(_WIN64) && defined(_M_ARM64)
		return "Windows ARM64";
#elif defined(_WIN64)
		return "Windows 64";
#elif defined(_WIN32)
		return "Windows";
#elif PPSSPP_PLATFORM(TVOS)
		return "tvOS";
#elif PPSSPP_PLATFORM(IOS)
		return "iOS";
#elif defined(__APPLE__)
		return "Mac";
#elif defined(LOONGSON)
		return "Loongson";
#elif defined(__SWITCH__)
		return "Switch";
#elif defined(__linux__)
		return "Linux";
#elif defined(__Bitrig__)
		return "Bitrig";
#elif defined(__DragonFly__)
		return "DragonFly";
#elif defined(__FreeBSD__)
		return "FreeBSD";
#elif defined(__FreeBSD_kernel__) && defined(__GLIBC__)
		return "GNU/kFreeBSD";
#elif defined(__NetBSD__)
		return "NetBSD";
#elif defined(__OpenBSD__)
		return "OpenBSD";
#else
		return "Unknown";
#endif
	}

	bool MessageAllowed();
	void SendReportMessage(const char *message, const char *formatted);

	void Init() {
		// New game, clean slate.
		spamProtectionCount = 0;
		ResetCounts();
		everUnsupported = false;
		currentSupported = IsSupported();
		Reporting::SetupCallbacks(&MessageAllowed, &SendReportMessage);

		lastModuleName.clear();
		lastModuleVersion = 0;
		lastModuleCrc = 0;

		std::lock_guard<std::mutex> guard(discInfoLock);
		discInfoValid = false;
	}

	void Shutdown() {
		PurgeCRC();

		// Just so it can be enabled in the menu again.
		Init();
	}

	void DoState(PointerWrap &p) {
		const int LATEST_VERSION = 1;
		auto s = p.Section("Reporting", 0, LATEST_VERSION);
		if (!s || s < LATEST_VERSION) {
			// Don't report from old savestates, they may "entomb" bugs.
			everUnsupported = true;
			return;
		}

		bool reportingWasUnsupported = everUnsupported;
		Do(p, everUnsupported);
		if (!reportingWasUnsupported && everUnsupported) {
			INFO_LOG(Log::System, "Reporting became unsupported due to loading an old savestate.");
		}
	}

	void UpdateConfig() {
		currentSupported = IsSupported();
		if (!currentSupported && PSP_GetBootState() == BootState::Complete)
			everUnsupported = true;
	}

	void NotifyDebugger() {
		currentSupported = false;
		everUnsupported = true;
	}

	void NotifyExecModule(const char *name, int ver, uint32_t crc) {
		lastModuleName = name;
		lastModuleVersion = ver;
		lastModuleCrc = crc;
	}

	std::string CurrentGameID()
	{
		// TODO: Maybe ParamSFOData shouldn't include nulls in std::strings?  Don't work to break savedata, though...
		const std::string disc_id = StripTrailingNull(g_paramSFO.GetDiscID());
		const std::string disc_version = StripTrailingNull(g_paramSFO.GetValueString("DISC_VERSION"));
		return disc_id + "_" + disc_version;
	}

	// The container the game image is in, from its header: "cso", "chd", "pbp" or "iso". Empty for
	// a directory. Cached, since it only changes with the game.
	static std::string DiscContainer(const Path &path) {
		static std::mutex cacheLock;
		static Path cachedPath;
		static std::string cachedContainer;

		std::lock_guard<std::mutex> guard(cacheLock);
		if (path == cachedPath) {
			return cachedContainer;
		}
		cachedPath = path;
		cachedContainer.clear();

		std::unique_ptr<FileLoader> loader(ConstructFileLoader(path));
		char header[8]{};
		if (!loader || !loader->Exists() || loader->IsDirectory() || loader->ReadAt(0, 1, 8, header) != 8) {
			return cachedContainer;
		}
		if (!memcmp(header, "CISO", 4)) {
			cachedContainer = "cso";
		} else if (!memcmp(header, "MComprHD", 8)) {
			cachedContainer = "chd";
		} else if (!memcmp(header, "\0PBP", 4)) {
			cachedContainer = "pbp";
		} else {
			cachedContainer = "iso";
		}
		return cachedContainer;
	}

	// Tells an original disc from a modified one: a patched ISO keeps the game's ID but not its size,
	// and some mods make up IDs that no disc has. disc_db is "match" when GameDB has an entry with the
	// ID and this size, "size_mismatch" when it has the ID but not at this size, and "unknown_id"
	// when it doesn't have the ID at all.
	static void UpdateDiscInfo() {
		std::lock_guard<std::mutex> guard(discInfoLock);
		if (discInfoValid) {
			return;
		}
		discInfoValid = true;
		discSize.clear();
		discDB.clear();

		// ISO, CSO and CHD. Not a PSN PBP (PSP_ISO_NP), which GameDB doesn't list.
		if (PSP_CoreParameter().fileType != IdentifiedFileType::PSP_ISO) {
			return;
		}
		IFileSystem *fs = pspFileSystem.GetSystem("umd0:");
		std::shared_ptr<BlockDevice> blockDevice = fs ? fs->GetBlockDevice() : nullptr;
		if (!blockDevice || !blockDevice->IsDisc()) {
			return;
		}
		const uint64_t size = blockDevice->GetUncompressedSize();
		discSize = StringFromFormat("%llu", (unsigned long long)size);

		std::vector<GameDBInfo> infos;
		if (!g_gameDB.GetGameInfos(StripTrailingNull(g_paramSFO.GetDiscID()), &infos)) {
			discDB = "unknown_id";
			return;
		}
		discDB = "size_mismatch";
		for (const GameDBInfo &info : infos) {
			if (info.size == size) {
				discDB = "match";
				break;
			}
		}
	}

	void AddGameInfo(UrlEncoder &postdata)
	{
		postdata.Add("game", CurrentGameID());
		postdata.Add("file_type", IdentifiedFileTypeToString(PSP_CoreParameter().fileType));
		postdata.Add("disc_container", DiscContainer(PSP_CoreParameter().fileToStart));
		postdata.Add("game_title", StripTrailingNull(g_paramSFO.GetValueString("TITLE")));
		postdata.Add("sdkver", sceKernelGetCompiledSdkVersion());
		postdata.Add("module_name", lastModuleName);
		postdata.Add("module_ver", lastModuleVersion);
		postdata.Add("module_crc", lastModuleCrc);

		UpdateDiscInfo();
		std::lock_guard<std::mutex> guard(discInfoLock);
		postdata.Add("disc_size", discSize);
		postdata.Add("disc_db", discDB);
	}

	void AddSystemInfo(UrlEncoder &postdata)
	{
		std::string gpuPrimary, gpuFull;
		if (gpu)
			gpu->GetReportingInfo(gpuPrimary, gpuFull);
		
		postdata.Add("version", PPSSPP_GIT_VERSION);
		postdata.Add("gpu", gpuPrimary);
		postdata.Add("gpu_full", gpuFull);
		postdata.Add("cpu", cpu_info.Summarize());
		postdata.Add("platform", GetPlatformIdentifer());
#if PPSSPP_PLATFORM(ANDROID)
		// On Android, SYSPROP_NAME is the device: "MANUFACTURER:MODEL".
		postdata.Add("os", StringFromFormat("Android API %d", (int)System_GetPropertyInt(SYSPROP_SYSTEMVERSION)));
		postdata.Add("device_model", System_GetProperty(SYSPROP_NAME));
#else
		postdata.Add("os", System_GetProperty(SYSPROP_NAME));
		postdata.Add("device_model", System_GetProperty(SYSPROP_DEVICE_MODEL));
#endif
		postdata.Add("os_build", System_GetProperty(SYSPROP_SYSTEMBUILD));

		// Empty when there's no full firmware install (nothing, or just fonts pulled off a disc).
		InstalledFirmwareInfo firmware;
		ReadInstalledFirmwareInfo(g_Config.nandRootDirectory, &firmware, false);
		postdata.Add("firmware", firmware.version);
	}

	void AddConfigInfo(UrlEncoder &postdata)
	{
		postdata.Add("pixel_width", PSP_CoreParameter().pixelWidth);
		postdata.Add("pixel_height", PSP_CoreParameter().pixelHeight);

		g_Config.GetReportingInfo(postdata);
	}

	void AddGameplayInfo(UrlEncoder &postdata)
	{
		// Just to get an idea of how long they played.
		if (PSP_GetBootState() == BootState::Complete) {
			postdata.Add("ticks", (const uint64_t)CoreTiming::GetTicks(currentMIPS));
			// Emulated seconds. Ticks alone don't say this, since games change the CPU clock.
			postdata.Add("seconds_played", (double)CoreTiming::PeekGlobalTimeUs() / 1000000.0);
		}

		float vps, fps;
		__DisplayGetAveragedFPS(&vps, &fps);
		postdata.Add("vps", vps);
		postdata.Add("fps", fps);

		postdata.Add("savestate_used", SaveState::HasLoadedState());
	}

	void AddScreenshotData(MultipartFormDataEncoder &postdata, const Path &filename)
	{
		std::string data;
		if (!filename.empty() && File::ReadBinaryFileToString(filename, &data)) {
			postdata.Add("screenshot", data, "screenshot.jpg", "image/jpeg");
		}

		const std::string iconFilename = "disc0:/PSP_GAME/ICON0.PNG";
		std::vector<u8> iconData;
		if (pspFileSystem.ReadEntireFile(iconFilename, iconData) >= 0) {
			postdata.Add("icon", iconData, "icon.png", "image/png");
		}
	}

	int Process(const Payload &payload) {
		Buffer output;

		std::string host = payload.host;
		if (host.empty() && IsEnabled()) {
			host = ServerHost();
		}

		MultipartFormDataEncoder postdata;
		AddSystemInfo(postdata);
		AddGameInfo(postdata);
		AddConfigInfo(postdata);
		AddGameplayInfo(postdata);

		switch (payload.type) {
		case RequestType::MESSAGE:
			// TODO: Add CRC?
			postdata.Add("message", payload.string1);
			postdata.Add("value", payload.string2);
			if (payload.crashManual >= 0) {
				postdata.Add("crash_manual", payload.crashManual ? "1" : "0");
			}
			if (!payload.modules.empty()) {
				postdata.Add("modules", payload.modules);
			}
			if (!payload.adhoc.empty()) {
				postdata.Add("adhoc", payload.adhoc);
			}
			// We tend to get corrupted data, this acts as a very primitive verification check.
			postdata.Add("verify", payload.string1 + payload.string2);

			postdata.Finish();
			SendReportRequest(host, "/report/message", postdata.ToString(), postdata.GetMimeType(), [=](http::Request &req) {
				serverWorking = !req.Failed();
			});
			break;

		case RequestType::COMPAT:
			postdata.Add("compat", payload.string1);
			// We tend to get corrupted data, this acts as a very primitive verification check.
			postdata.Add("verify", payload.string1);
			postdata.Add("graphics", StringFromFormat("%d", payload.int1));
			postdata.Add("speed", StringFromFormat("%d", payload.int2));
			postdata.Add("gameplay", StringFromFormat("%d", payload.int3));
			postdata.Add("crc", StringFromFormat("%08x", RetrieveCRCUnlessPowerSaving(PSP_CoreParameter().fileToStart)));
			postdata.Add("suggestions", payload.string1 != "perfect" && payload.string1 != "playable" ? "1" : "0");
			AddScreenshotData(postdata, Path(payload.string2));

			postdata.Finish();
			serverWorking = true;
			// Until the answer is in, there's nothing to say about this report (or its suggestions).
			lastCompatResult.clear();
			compatPending = !host.empty();
			SendReportRequest(host, "/report/compat", postdata.ToString(), postdata.GetMimeType(), [=](http::Request &req) {
				compatPending = false;
				if (req.Failed()) {
					serverWorking = false;
					return;
				}
				serverWorking = true;

				std::string result;
				req.buffer().TakeAll(&result);
				lastCompatResult.clear();
				if (result.empty() || result[0] == '0')
					serverWorking = false;
				else if (result[0] != '1')
					SplitString(result, '\n', lastCompatResult);
			});
			break;
		case RequestType::NONE:
			break;
		}
		return 0;
	}

	bool IsSupported()
	{
		// Disabled when using certain hacks, because they make for poor reports.
		if (CheatsOrPluginsInEffect())
			return false;
		if (GetLockedCPUSpeedMhz() != 0)
			return false;
		if (g_Config.uJitDisableFlags != 0)
			return false;
		// Don't allow builds without version info from git.  They're useless for reporting.
		if (strcmp(PPSSPP_GIT_VERSION, "unknown") == 0)
			return false;
		// Don't report from games without a version ID (i.e. random hashed homebrew IDs.)
		// The problem is, these aren't useful because the hashes end up different for different people.
		// TODO: Should really hash the ELF instead of the path, but then that affects savestates/cheats.
		if (PSP_GetBootState() == BootState::Complete && g_paramSFO.GetValueString("DISC_VERSION").empty())
			return false;
		// Firmware updaters only run far enough to crash: their VSH libraries want memory partitions a
		// game boot doesn't set up. They're for installing the firmware (InstallUpdateScreen), not running.
		if (PSP_GetBootState() != BootState::Off && g_paramSFO.GetValueString("DISC_ID") == "MSTKUPDATE")
			return false;

		return !everUnsupported;
	}

	bool IsEnabled()
	{
		if (g_Config.sReportHost.empty() || (!currentSupported && PSP_GetBootState() == BootState::Complete))
			return false;
		// Disabled by default for now.
		if (g_Config.sReportHost.compare("default") == 0)
			return false;
		return true;
	}

	bool Enable(bool flag, const std::string &host)
	{
		if (IsSupported() && IsEnabled() != flag)
		{
			// "" means explicitly disabled.  Don't ever turn on by default.
			// "default" means it's okay to turn it on by default.
			g_Config.sReportHost = flag ? host : "";
			return true;
		}
		return false;
	}

	void EnableDefault()
	{
		g_Config.sReportHost = "default";
	}

	ReportStatus GetStatus() {
		if (compatPending)
			return ReportStatus::BUSY;
		if (!serverWorking)
			return ReportStatus::FAILING;
		return ReportStatus::WORKING;
	}

	bool MessageAllowed() {
		// Checked directly: currentSupported, which IsEnabled() relies on, is only updated on config
		// changes, and cheats switched on in game start a moment after that.
		if (!IsEnabled() || CheatsOrPluginsInEffect() || CheckSpamLimited())
			return false;
		return true;
	}

	void SendReportMessage(const char *message, const char *formatted) {
		// MessageAllowed is checked first.

		Payload payload{};
		payload.type = RequestType::MESSAGE;
		payload.string1 = message;
		payload.string2 = formatted;

		Process(payload);
	}

	void ReportCompatibility(const char *compat, int graphics, int speed, int gameplay, const std::string &screenshotFilename) {
		if (!IsEnabled())
			return;
		Payload payload{};
		payload.type = RequestType::COMPAT;
		payload.string1 = compat;
		payload.string2 = screenshotFilename;
		payload.int1 = graphics;
		payload.int2 = speed;
		payload.int3 = gameplay;

		Process(payload);
	}

	std::vector<std::string> CompatibilitySuggestions() {
		return lastCompatResult;
	}

	bool CanReportCrashManually() {
		return !IsEnabled() && IsSupported();
	}

	bool CheatsOrPluginsInEffect() {
		return CheatsInEffect() || HLEPlugins::HasEnabled();
	}

	bool CrashReportsOff() {
		// The VSH crashes too often for its reports to be worth having. Homebrew it launches (such as
		// ARK's menu) still has the VSH's ID, though not g_runningVSH: LoadExec clears that, but not
		// PARAM.SFO.
		return __KernelIsRunningVSH() || StripTrailingNull(g_paramSFO.GetDiscID()) == VSH_DISC_ID;
	}

	// Crashes reported this run, by game ID and formatted crash. Resuming, resetting or loading a
	// state often runs straight back into the same crash, which the server doesn't need twice.
	static std::mutex reportedCrashesLock;
	static std::set<std::string> reportedCrashes;

	// The message is what the server groups reports by, so the details only go in formatted.
	static bool FormatCrash(const MIPSExceptionInfo &info, const char **outMessage, std::string *outFormatted) {
		const char *message = nullptr;
		char formatted[1024];
		switch (info.type) {
		case MIPSExceptionType::MEMORY:
			message = "Crash: %s at %08x (PC %08x)";
			snprintf(formatted, sizeof(formatted), message, MemoryExceptionTypeAsString(info.memory_type), info.address, info.pc);
			break;
		case MIPSExceptionType::BAD_EXEC_ADDR:
			message = "Crash: %s to %08x (PC %08x, RA %08x)";
			snprintf(formatted, sizeof(formatted), message, ExecExceptionTypeAsString(info.exec_type), info.address, info.pc, info.ra);
			break;
		case MIPSExceptionType::FPU:
			message = "Crash: FPU %s (PC %08x)";
			snprintf(formatted, sizeof(formatted), message, FPUExceptionTypeAsString(info.fpu_type), info.pc);
			break;
		case MIPSExceptionType::BREAK:
			message = "Crash: break instruction (PC %08x)";
			snprintf(formatted, sizeof(formatted), message, info.pc);
			break;
		case MIPSExceptionType::HLE:
			message = "Crash: HLE error: %s (PC %08x, RA %08x)";
			snprintf(formatted, sizeof(formatted), message, info.info.c_str(), info.pc, info.ra);
			break;
		default:
			return false;
		}
		*outMessage = message;
		*outFormatted = formatted;
		return true;
	}

	// To map a crash's addresses to the modules they're in, as
	// [{"name": "...", "load_address": 142622720, "size": 1234}, ...] (a name can appear twice).
	static std::string ModulesJson() {
		const std::vector<LoadedModuleCode> modules = __KernelLoadedModuleCode();
		if (modules.empty()) {
			return "";
		}
		json::JsonWriter writer;
		writer.beginArray();
		for (const LoadedModuleCode &module : modules) {
			json::JsonWriter::DictScope dict(writer);
			writer.writeString("name", module.name);
			writer.writeUint("load_address", module.address);
			writer.writeUint("size", module.size);
		}
		writer.end();
		return writer.str();
	}

	// Whether the game was in multiplayer, as {"inited": true, "ctl_state": 1, ...}. The ad hoc
	// modules are HLE, so they don't show up in the module list.
	static std::string AdhocJson() {
		const NetAdhocReportState state = NetAdhoc_GetReportState();
		json::JsonWriter writer;
		writer.begin();
		writer.writeBool("inited", state.inited);
		writer.writeBool("ctl_inited", state.ctlInited);
		writer.writeBool("matching_inited", state.matchingInited);
		writer.writeBool("game_mode", state.gameMode);
		writer.writeInt("ctl_state", state.ctlState);
		writer.writeBool("relay", state.relay);
		writer.writeInt("pdp_sockets", state.pdpSockets);
		writer.writeInt("ptp_sockets", state.ptpSockets);
		writer.end();
		return writer.str();
	}

	static std::string CrashKey(const std::string &formatted) {
		return CurrentGameID() + " " + formatted;
	}

	bool CrashAlreadyReported(const MIPSExceptionInfo &info) {
		const char *message;
		std::string formatted;
		if (!FormatCrash(info, &message, &formatted)) {
			return false;
		}
		std::lock_guard<std::mutex> guard(reportedCrashesLock);
		return reportedCrashes.count(CrashKey(formatted)) != 0;
	}

	void ReportCrash(const MIPSExceptionInfo &info, bool userRequested) {
		// Checked directly too: currentSupported, which MessageAllowed() relies on, can be stale.
		if (CrashReportsOff() || CheatsOrPluginsInEffect() || (userRequested ? !CanReportCrashManually() : !MessageAllowed())) {
			return;
		}

		const char *message;
		std::string formatted;
		if (!FormatCrash(info, &message, &formatted)) {
			return;
		}
		{
			std::lock_guard<std::mutex> guard(reportedCrashesLock);
			if (!reportedCrashes.insert(CrashKey(formatted)).second) {
				return;
			}
		}

		std::string value = formatted;
		if (!info.stackTrace.empty()) {
			value += "\n";
			value += info.stackTrace.substr(0, 2000);
		}

		Payload payload{};
		payload.type = RequestType::MESSAGE;
		payload.string1 = message;
		payload.string2 = value;
		payload.crashManual = userRequested ? 1 : 0;
		payload.modules = ModulesJson();
		payload.adhoc = AdhocJson();
		if (userRequested) {
			payload.host = DEFAULT_HOST;
		}
		Process(payload);
	}
}
