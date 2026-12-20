#pragma once

#include <optional>
#include <string>
#include <vector>
#include "Common/Log.h"
#include "Core/ConfigValues.h"

enum class CommandLineParseResult {
	Continue,
	Exit,
	Error,
};

enum class CmdLineMode {
	Both,
	Application,
	Headless,
};

// We collect command line options in this struct, then we apply it to the config after it's been loaded.
// This parser is shared between regular PPSSPP and headless, so there are some options that are only useful
// in one of them.
// When adding new options, don't forget to update g_autoParams in CmdLine.cpp (or write manual parsing).
struct CommandLineOptions {
	// If returns CommandLineParseResult::Exit or ::Error, the program should exit immediately (with an error return code if Error).
	CommandLineParseResult Parse(int argc, const char *argv[], CmdLineMode mode = CmdLineMode::Application);
	void ApplyToConfig() const;
	// The options that pick which folders and config files to use (--memstick, --config and so on),
	// quoted as a Windows command line. A restart with new arguments needs to pass these on.
	std::string FolderArgsForRestart() const;
	int PrintUsage(const char *progname, const char *situationText) const;

	CmdLineMode mode;

	std::optional<bool> fullscreen;
	std::optional<GPUBackend> gpuBackend;
	std::optional<bool> softwareRendering;
	// --graphics=null: headless only, see GPU_Null.h.
	std::optional<bool> nullGraphics;
	std::optional<bool> enableLogging;
	std::optional<bool> skipLogo;
	std::optional<LogLevel> logLevel;  // Override log level with this.
	std::optional<std::string> log;
	std::vector<std::string> bootFilenames;

	std::optional<CPUCore> cpuCore;

	std::optional<std::string> startScreen;

	std::optional<bool> escapeExit;
	std::optional<bool> gameWindow;
	// Run as if no memory stick were inserted.
	std::optional<bool> memStickInserted;
	// Quit the app instead of going to the main menu when the game ends, for external launchers.
	std::optional<bool> pauseMenuExit;
	// Point the Homebrew Store at dev-store.ppsspp.org.
	std::optional<bool> devStore;

	// Enables the WebSocket debugger on startup, on this port (0 = pick automatically).
	// Also breaks the CPU at start in the headless build. See docs/WebSocketDebugger.md.
	std::optional<int> debuggerPort;
	// Same, but without breaking at the entry point first.
	std::optional<int> debuggerRunPort;
	// Headless serves the debugger on 127.0.0.1 only, unless this asks for every interface.
	std::optional<bool> debuggerPublic;

	// The port either of the two debugger options asked for, if any.
	std::optional<int> DebuggerPort() const {
		return debuggerPort.has_value() ? debuggerPort : debuggerRunPort;
	}
	// --debugger waits at the entry point for a client to drive it; --debugger-run doesn't.
	bool DebuggerBreaksAtStart() const {
		return debuggerPort.has_value();
	}

	// Overrides g_Config.bAutoSaveLoadSymbols for this run only (see SymbolMap::SaveModuleSymbols/
	// LoadModuleSymbols and Core/HLE/sceKernelModule.cpp) - handy for headless runs that want
	// symbol names without persisting the setting via Settings > Developer Tools.
	std::optional<bool> autoSaveLoadSymbols;

	// Attempts to boot the vsh, which will only work if the correct files are present in the flash
	// and once we've fixed all the bugs. This is just here to allow testing.
	std::optional<bool> bootVSH;
	// What CoreParameter::umdAutoboot gets. --vsh --mount=DISC only puts the disc in the drive,
	// whatever the XMB's "UMD auto-start" setting says.
	std::optional<bool> UmdAutoboot() const {
		if (bootVSH.value_or(false) && bootFilenames.empty() && !mountIso.value_or("").empty()) {
			return false;
		}
		return std::nullopt;
	}

	std::optional<std::string> appendConfig;
	std::optional<std::string> root;  // This is supposed to configure host0:.

	std::optional<std::string> nand;  // Set the root nand directory (one level above flash0, ...)

	// Memory stick root (the directory containing PSP/GAME, PSP/SYSTEM, ...). Mainly for headless,
	// which otherwise always uses "memstick" next to the executable - so testing a real game there
	// meant copying it in. Points at the same layout the app uses, so the two can share one.
	std::optional<std::string> memStick;
	std::optional<std::string> stateToLoad;
	std::optional<std::string> stateToSave;

	// Headless: unpack the firmware inside an official updater EBOOT.PBP (given as the boot
	// filename) into this directory, then exit without booting anything.
	// See Core/Util/PSARUnpack.h - the API can also filter to a subfolder, which the command line
	// deliberately doesn't expose since the in-app use is specifically flash0:/font.
	std::optional<std::string> unpackUpdater;
	// Headless: which PSP model the unpacker resolves names against - "01g".."12g", or "any"
	// (the default) to take whatever file list names each file first.
	std::optional<std::string> unpackUpdaterModel;
	std::optional<std::string> unpackUpdaterFilter;
	// Headless: install the firmware bundled on the disc being booted into a scratch NAND, and
	// boot against that.
	std::optional<bool> firmwareFromDisc;

	// Bitmask of DisableHLEFlags: run the real firmware module instead of our HLE for those
	// libraries. Needs a firmware dump under the NAND directory.
	std::optional<int> disableHLE;

	// The opposite: put our HLE back for libraries that now run the real module by default. The
	// way to compare the two without editing a config, and the way out if the real one breaks a game.
	std::optional<int> forceHLE;

	// Overrides g_Config.iLockedCPUSpeed, in MHz.
	std::optional<int> lockedCPUSpeed;

	// Headless: install the game update in a .pkg (given as the boot filename) into this
	// directory, then exit without booting anything. The directory is the game folder itself -
	// the app puts that under PSP/GAME/<DISC_ID>, but here the caller picks. See
	// Core/Util/PkgUnpack.h.
	std::optional<std::string> installPkg;

	// Headless: load one PRX standalone (no game) and write a reverse-engineering report -
	// module header, exports/imports, per-function disassembly and a call graph - then exit.
	// See headless/ReverseEngineer.cpp.
	std::optional<std::string> reModule;
	// Where the report goes. Defaults to "re-out" next to the current directory.
	std::optional<std::string> reOut;
	// Only disassemble this one function, by name or "0x08801234".
	std::optional<std::string> reFunc;
	// A .ppsym file of already-known names to apply before dumping, so the disassembly comes
	// out readable. Module-relative, same format the emulator saves.
	std::optional<std::string> reSyms;
	// Headless: analyze --re-module as a flat code image loaded at this address instead of as a
	// PRX. The decrypted ME images are raw MIPS with no ELF around them; the address they were
	// linked for is recoverable from their own jal targets.
	std::optional<std::string> reRawBase;
	// Headless: decrypt one encrypted PSP file (a tagged PRX, or an ME image from
	// flash0:/kd/resource) to --re-decrypt-out and exit. Nothing is loaded or run.
	std::optional<std::string> reDecrypt;
	// Where the plaintext goes. Defaults to "decrypted.bin".
	std::optional<std::string> reDecryptOut;
	// The 16-byte secure install ID (32 hex digits) a game patch installed on a PSP was decrypted
	// with - what the game passes to sceKernelLoadModuleDNAS.
	std::optional<std::string> reDecryptKey;
	// The Fuse ID of the PSP a game patch was installed on, overriding the FuseID setting.
	std::optional<std::string> fuseId;
	// Headless: copy one file out of the disc image given as the positional argument, to
	// --dump-file-out, and exit.
	std::optional<std::string> dumpFile;
	std::optional<std::string> dumpFileOut;

	std::optional<int> memReadAction;
	std::optional<int> memWriteAction;
	std::optional<int> breakAction;

	// Log a native stack trace (Windows only) on an otherwise-unhandled access violation.
	std::optional<bool> logNativeCrashes;

	// SDL only: Option to force a specific OpenGL version (42="4.2",
	// etc.; -1 means "try them all").
	// Implemented as a workaround for https://github.com/hrydgard/ppsspp/issues/20687
	// Headless on Android takes 20 (--graphics=gles2), for testing the ES 2.0 paths.
	// NOTE: this is currently not persistent (doesn't
	// go to config), even though --graphics=openglX.Y
	// also sets the GPU backend which does persist.
	int force_gl_version = -1;

#ifndef _DEBUG
	bool showLogWindow = false;
#else
	bool showLogWindow = true;
#endif
	std::string configFilename = "";
	std::string controlsConfigFilename = "";

	std::optional<bool> oldAtrac;
	std::optional<std::string> jitProfile;
	std::optional<int> jitBench;

	// Headless options that may also be mildly useful in application mode
	std::optional<int> resolutionScale;
	std::optional<int> msaa;


	// Headless options
	std::optional<bool> compare;
	std::optional<bool> bench;
	std::optional<bool> verbose;
	// Two independent limits on a headless run, either or both may be set - whichever is reached
	// first stops it. Wall-clock is what CI wants (a test that hangs must not hang the machine);
	// emulated is what you want when the question is "has the game had long enough", since a
	// heavy scene can run tens of times slower than real time and a near-idle one much faster.
	std::optional<double> timeoutWall;
	std::optional<double> timeoutEmulated;
	std::optional<bool> printEqualLines;
	// Headless: print flips per emulated second at the end, counted from the loaded state (if any).
	std::optional<bool> frameStats;
	// Headless: pull audio through the resampler like an output device with this period, in frames
	// at 48 kHz, and print how full the buffer was and how often it ran dry.
	std::optional<int> audioSinkPeriod;
	std::optional<bool> audioGranular;
	// Headless: which of several instances running at once this is (sets PPSSPP_ID, and with it the
	// instance's 127.0.0.N address and MAC), and whether to run at PSP speed rather than flat out.
	// Both are for ad hoc tests where instances talk to each other.
	std::optional<int> instance;
	// Headless: keep in step in emulated time with the other instances sharing this file (see
	// InitInstanceSync), of which there are syncCount in all.
	std::optional<std::string> syncFile;
	std::optional<int> syncCount;
	std::optional<bool> realtime;
	// Headless with --realtime: run at this percentage of PSP speed, through alternate speed 1.
	std::optional<int> speedPercent;
	// Added to every ad hoc port on the host. Back-to-back test runs vary it, so a connection doesn't
	// collide with the previous run's, still in TCP TIME_WAIT.
	std::optional<int> portOffset;
	std::optional<bool> adhocServer;
	std::optional<bool> lagSync;
	std::optional<std::string> nickname;
	std::optional<int> adhocDelayMs;
	std::optional<int> adhocJitterMs;
	std::optional<int> adhocLossPercent;
	// Frame profiler logging (builds with USE_PROFILER). See Profiler_SetLogging.
	std::optional<std::string> profileLog;
	std::optional<double> profileHitchMs;
	std::optional<double> profileSpanMs;

	std::optional<std::string> screenshotFilename;
	std::optional<std::string> screenshotFilenameSave;
	// Headless: save each test's screenshot as DIR/<test path>.png, for many dumps in one run.
	std::optional<std::string> screenshotDir;
	// Headless: append a line per test to this file as each one finishes (see headless/README.md).
	std::optional<std::string> resultsFile;
	std::optional<std::string> depthFilenameSave;
	std::optional<std::string> stencilFilenameSave;
	std::optional<std::string> dumpAudioFilename;
	std::optional<std::string> pressScript;
	std::optional<std::string> screenshotAt;
	std::optional<std::string> recordDumpAt;
	std::optional<int> replayEnd;
	// Headless: apply the game's compatibility settings when replaying a GE frame dump.
	std::optional<bool> dumpCompat;
	std::optional<bool> hardwareTransform;
	std::optional<bool> vertexJit;
	std::optional<bool> shaderCache;
	std::optional<bool> emulateMediaEngine;
	// Headless: comma-separated clip-distance, cull-distance, depth-clamp, framebuffer-fetch, dual-source-blend, fragment-depth-write, range-culling.
	std::optional<std::string> disableGPUFeatures;
	// Headless: comma-separated Draw::Bugs names (RASTER_DEPTH_COPY_INEXACT...) to leave unworked-around.
	std::optional<std::string> ignoreGPUBugs;
	std::optional<bool> screenshotRenderTarget;
	std::optional<std::string> screenshotFilenameDiff;
	// Headless: preserve the alpha channel when saving PNG screenshots.
	std::optional<bool> screenshotSaveKeepAlpha;

	// Mount an ISO/CSO on umd1: when booting an ELF/PBP (or the VSH).
	std::optional<std::string> mountIso;
	// Headless: also log through OutputDebugString (Windows).
	std::optional<bool> odsLog;
	// Headless: maximum allowed MSE error for screenshot comparison.
	std::optional<double> maxScreenshotError;
	// Headless: test names to skip. May be specified more than once.
	std::vector<std::string> ignoredTests;
	// Headless: generate C++ interpreter dispatch code to stdout and exit.
	std::optional<bool> generateInterpreterDispatch;

	// Windows and SDL: the size of the window's client area in pixels, for this run only.
	std::optional<int> xres;
	std::optional<int> yres;
	// Windows and SDL: the display's scale factor, where 1.0 is 96 DPI. A phone at Android density D is D / 240.
	std::optional<double> dpi;
	// SDL only.
	std::optional<double> scale;

	// Shown on the main and About screens instead of the build's own version, so a beta build can take
	// screenshots for the release it is about to become.
	std::optional<std::string> versionOverride;
	// Windows: report a mobile device type, to get the phone and tablet UI.
	std::optional<bool> mobileUI;
	// Windows: report a TV device type, to get the TV UI.
	std::optional<bool> tvUI;
	// No Exit button on the main screen, like the iOS App Store build.
	std::optional<bool> hideExitButton;
	// Windows: "LEFT,TOP,RIGHT,BOTTOM" in pixels, the display's safe insets (notch, home indicator).
	std::optional<std::string> safeInsets;
	// Application: seconds to wait before taking the --screenshot-save screenshot and exiting.
	// When a game is booted, counted from when it's ready (see loadNewestState and pauseScreenAfter).
	std::optional<double> screenshotDelay;
	// Application: load the game's newest savestate once it has booted.
	std::optional<bool> loadNewestState;
	// Application: don't add the booted game to the recent list.
	std::optional<bool> noRecent;
	// Don't write any config files (the main ini, the controls ini, per-game configs).
	std::optional<bool> noSaveConfig;
	// Reset the touch control layout for this run, without saving it.
	std::optional<bool> defaultTouchLayout;
	// Application: open the pause screen this many seconds after the game is ready.
	std::optional<double> pauseScreenAfter;
	// Bool settings to turn on for this run, by ini name (--enable-config-bool, may be repeated).
	std::vector<std::string> enabledConfigBools;
	// And to turn off (--disable-config-bool).
	std::vector<std::string> disabledConfigBools;
};

// Splits a command line string into arguments. Handles double quotes and backslash escapes.
std::vector<std::string> SplitCommandLine(const std::string &value);
