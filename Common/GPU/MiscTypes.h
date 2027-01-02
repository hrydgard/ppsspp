#pragma once

#include "Common/Common.h"

#include <functional>
#include <cstdint>


// Not all will be usable on all platforms, of course...
enum WindowSystem {
	WINDOWSYSTEM_UNINITIALIZED,
	WINDOWSYSTEM_WIN32,
	WINDOWSYSTEM_ANDROID,
	WINDOWSYSTEM_METAL_EXT,
	WINDOWSYSTEM_XLIB,
	WINDOWSYSTEM_XCB,
	WINDOWSYSTEM_WAYLAND,
	WINDOWSYSTEM_DISPLAY,
	WINDOWSYSTEM_SDL,
	WINDOWSYSTEM_NONE,
};

// Flags and structs shared between backends that haven't found a good home.

enum class InvalidationFlags {
	CACHED_RENDER_STATE = 1,
};
ENUM_CLASS_BITOPS(InvalidationFlags);

enum class InvalidationCallbackFlags {
	RENDER_PASS_STATE = 1,
	COMMAND_BUFFER_STATE = 2,
};
ENUM_CLASS_BITOPS(InvalidationCallbackFlags);

typedef std::function<void(InvalidationCallbackFlags)> InvalidationCallback;

// These are separate from FrameData because we store some history of these.
// Also, this might be joined with more non-GPU timing information later.
struct FrameTimeData {
	uint64_t frameId;

	int waitCount;

	double frameBegin;
	double afterFenceWait;
	double firstSubmit;
	double queuePresent;

	double actualPresent;
	double desiredPresentTime;
	double earliestPresentTime;
	double presentMargin;
};
constexpr size_t FRAME_TIME_HISTORY_LENGTH = 32;

// When a present was displayed, from backends that find out. Times as time_now_d().
struct PresentFeedback {
	// When it was queued.
	double queuePresent = 0.0;
	// When it started to show (a vblank).
	double actualPresent = 0.0;
	// Where the presentation engine says: the display's refresh period, or 0 if not known, and whether
	// its refresh rate is variable (VRR), if refreshRateKnown.
	double refreshPeriod = 0.0;
	bool refreshRateKnown = false;
	bool variableRefresh = false;
};
// Called on the thread that presents.
typedef void (*PresentFeedbackFunc)(const PresentFeedback &feedback);

// Different APIs use different coordinate conventions
enum class CoordConvention {
	Direct3D11,
	Vulkan,
	OpenGL,
};
