#ifdef __SWITCH2__
#include "Common/CodeBlock.h"
#endif
#include "ppsspp_config.h"
#include "libretro/LibretroVR.h"
#include <array>
#include <cstring>
#include <cassert>
#include <thread>
#include <atomic>
#include <vector>
#include <cstdlib>
#include <mutex>

// Puts the exact compiler version in the build log, to see what libretro's buildbot runs. Clang reports
// this pragma as a warning, so only MSVC and GCC.
#define LIBRETRO_STRINGIFY2(x) #x
#define LIBRETRO_STRINGIFY(x) LIBRETRO_STRINGIFY2(x)
#if defined(_MSC_VER) && !defined(__clang__)
#pragma message("Compiler: MSVC " LIBRETRO_STRINGIFY(_MSC_FULL_VER) ", _MSVC_LANG " LIBRETRO_STRINGIFY(_MSVC_LANG))
#elif defined(__GNUC__) && !defined(__clang__)
#pragma message("Compiler: GCC " __VERSION__ ", __cplusplus " LIBRETRO_STRINGIFY(__cplusplus))
#endif

#include "Common/CPUDetect.h"
#include "Common/Log.h"
#include "Common/Log/LogManager.h"
#include "Common/System/Display.h"
#include "Common/System/NativeApp.h"
#include "Common/System/System.h"
#include "Common/TimeUtil.h"
#include "Common/File/FileUtil.h"
#include "Common/Serialize/Serializer.h"
#include "Common/Input/InputState.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/File/VFS/VFS.h"
#include "Common/File/VFS/DirectoryReader.h"
#include "Common/Data/Text/I18n.h"
#include "Common/StringUtils.h"

#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/Core.h"
#include "Core/MIPS/MIPS.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceKernelModule.h"
#include "Core/HLE/sceUmd.h"
#include "Core/HLE/sceUtility.h"
#include "Core/HLE/__sceAudio.h"
#include "Core/HW/MemoryStick.h"
#include "Core/MemMap.h"
#include "Core/SaveState.h"
#include "Core/System.h"
#include "Core/Loaders.h"
#include "Core/Util/PSARUnpack.h"
#include "Core/CoreTiming.h"
#include "Core/HW/Display.h"
#include "Core/CwCheat.h"
#include "Core/ELF/ParamSFO.h"

#include "GPU/GPUState.h"
#include "GPU/GPUCommon.h"
#include "GPU/Common/FramebufferManagerCommon.h"
#include "GPU/Common/TextureScalerCommon.h"
#include "GPU/Common/PresentationCommon.h"

#include "UI/AudioCommon.h"

#include <libretro.h>
#include "libretro/LibretroGraphicsContext.h"
#include "libretro/libretro_core_options.h"

#if PPSSPP_PLATFORM(ANDROID)
#include <sys/system_properties.h>
#endif

#define DIR_SEP "/"
#ifdef _WIN32
#define DIR_SEP_CHRS "/\\"
#else
#define DIR_SEP_CHRS "/"
#endif

#ifdef HAVE_LIBRETRO_VFS
#include "streams/file_stream.h"
#endif

#define SAMPLERATE 44100

/* AUDIO output buffer */
static struct {
   int16_t *data;
   int32_t size;
   int32_t capacity;
} output_audio_buffer = {NULL, 0, 0};
// output_audio_buffer is filled by System_AudioPushSamples() on the emu
// thread (used with the GL backends, where PSP-side audio pushes arrive
// via the GL command queue) and drained + realloc'd on the libretro
// thread in retro_run()/init/shutdown — every access must hold this
// mutex or a realloc can free the pointer mid-read on the other thread.
static std::mutex output_audio_buffer_mutex;

// Calculated swap interval is 'stable' if the same
// value is recorded for a number of retro_run()
// calls equal to VSYNC_SWAP_INTERVAL_FRAMES
#define VSYNC_SWAP_INTERVAL_FRAMES 6
// Calculated swap interval is 'valid' if it is
// within VSYNC_SWAP_INTERVAL_THRESHOLD of an integer
// value
#define VSYNC_SWAP_INTERVAL_THRESHOLD 0.05f
// Swap interval detection is only enabled if the
// core is running at 'normal' speed - i.e. if
// run speed is within VSYNC_SWAP_INTERVAL_RUN_SPEED_THRESHOLD
// percent of 100
#define VSYNC_SWAP_INTERVAL_RUN_SPEED_THRESHOLD 5.0f

static bool libretro_supports_bitmasks = false;
static bool show_ip_address_options = true;
static bool show_upnp_port_option = true;
static bool show_detect_frame_rate_option = true;
static std::string changeProAdhocServer;

void* unserialize_data = NULL;
size_t unserialize_size = 0;

namespace Libretro
{
   LibretroGraphicsContext *ctx;
   retro_environment_t environ_cb;
   retro_hw_context_type backend = RETRO_HW_CONTEXT_DUMMY;
   static retro_audio_sample_batch_t audio_batch_cb;
   static retro_input_poll_t input_poll_cb;
   static retro_input_state_t input_state_cb;
   static retro_log_printf_t log_cb;

   bool g_pendingBoot = false;
   Path g_loadedGame;  // What the frontend gave us. The XMB boots other things.

   // The UMD drive, as the frontend sees it. An empty path is a slot with no disc.
   static std::vector<Path> g_discs;
   static unsigned g_discIndex = 0;
   static bool g_startInXMB = false;
   static bool g_discEjected = false;

   // What the frontend was last told.
   static void *g_mappedRAM = nullptr;
   static size_t g_mappedRAMSize = 0;
   std::string g_bootErrorString;

   struct PendingCheat {
      unsigned index;
      bool enabled;
      std::string code;
   };
   static struct {
      bool reset = false;
      std::vector<PendingCheat> codes;
   } pendingCheats;

   // Rumble: hand PPSSPP's emulated vibration (set by the CwCheat 0xA0/0xA1
   // codes, which plugins can drive by writing to RAM) to the frontend.
   static retro_rumble_interface rumble{};
   static bool rumbleQueried = false;
   static uint16_t rumbleSent[2] = { 0xFFFF, 0xFFFF };

   static void SendRumble(unsigned motor, uint16_t strength) {
      if (rumble.set_rumble_state && rumbleSent[motor] != strength) {
         rumble.set_rumble_state(0, motor == 0 ? RETRO_RUMBLE_STRONG : RETRO_RUMBLE_WEAK, strength);
         rumbleSent[motor] = strength;
      }
   }

   static void UpdateRumble() {
      if (!rumbleQueried) {
         rumbleQueried = true;
         if (!environ_cb(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE, &rumble))
            rumble.set_rumble_state = nullptr;
      }
      SendRumble(0, sceCtrlGetLeftVibration());
      SendRumble(1, sceCtrlGetRightVibration());
   }

   static void StopRumble() {
      SendRumble(0, 0);
      SendRumble(1, 0);
   }

   static bool detectVsyncSwapInterval = false;
   static bool detectVsyncSwapIntervalOptShown = true;
   static bool softwareRenderInitHack = false;
   // The DarkStalkers hack's mode in the last frame we handed over, which presents its 384x224 source.
   static DSStretch presentedDSStretch = DSStretch::Off;

   static s64 expectedTimeUsPerRun = 0;
   static uint32_t vsyncSwapInterval = 1;
   static uint32_t vsyncSwapIntervalLast = 1;
   static uint32_t vsyncSwapIntervalCounter = 0;
   static int numVBlanksLast = 0;
   static double fpsTimeLast = 0.0;
   static float runSpeed = 0.0f;
   static s64 runTicksLast = 0;

   // Must be called with output_audio_buffer_mutex held.
   static bool ensure_output_audio_buffer_capacity(int32_t capacity)
   {
      if (capacity <= output_audio_buffer.capacity) {
         return true;
      }

      int16_t *data = (int16_t*)realloc(output_audio_buffer.data, capacity * sizeof(*output_audio_buffer.data));
      if (!data) {
         // Keep the old buffer, drop the new samples.
         if (log_cb)
            log_cb(RETRO_LOG_ERROR, "Failed to grow output audio buffer to %d samples\n", capacity);
         return false;
      }
      output_audio_buffer.data = data;
      output_audio_buffer.capacity = capacity;
      if (log_cb)
         log_cb(RETRO_LOG_DEBUG, "Output audio buffer capacity set to %d\n", capacity);
      return true;
   }

   static void init_output_audio_buffer(int32_t capacity)
   {
      std::lock_guard<std::mutex> lock(output_audio_buffer_mutex);
      output_audio_buffer.data = NULL;
      output_audio_buffer.size = 0;
      output_audio_buffer.capacity = 0;
      ensure_output_audio_buffer_capacity(capacity);
   }

   static void free_output_audio_buffer()
   {
      std::lock_guard<std::mutex> lock(output_audio_buffer_mutex);
      free(output_audio_buffer.data);
      output_audio_buffer.data = NULL;
      output_audio_buffer.size = 0;
      output_audio_buffer.capacity = 0;
   }

   static void upload_output_audio_buffer()
   {
      std::lock_guard<std::mutex> lock(output_audio_buffer_mutex);
      if (output_audio_buffer.data && output_audio_buffer.size > 0)
         audio_batch_cb(output_audio_buffer.data, output_audio_buffer.size / 2);
      output_audio_buffer.size = 0;
   }


   /**
    * Clamp a value to a given range.
    *
    * This implementation was taken from `RGBAUtil.cpp` to allow building when `std::clamp()` is unavailable.
    *
    * @param f The value to clamp.
    * @param low The lower bound of the range.
    * @param high The upper bound of the range.
    * @return The clamped value.
    */
   template <typename T>
   static T clamp(T f, T low, T high) {
      if (f < low)
         return low;
      if (f > high)
         return high;
      return f;
   }

   static void VsyncSwapIntervalReset()
   {
      expectedTimeUsPerRun = (s64)(1000000.0f / (60.0f / 1.001f));
      vsyncSwapInterval = 1;
      vsyncSwapIntervalLast = 1;
      vsyncSwapIntervalCounter = 0;

      numVBlanksLast = 0;
      fpsTimeLast = 0.0;
      runSpeed = 0.0f;
      runTicksLast = 0;

      detectVsyncSwapIntervalOptShown = true;
   }

   static void VsyncSwapIntervalDetect()
   {
      if (!detectVsyncSwapInterval)
         return;

      // All bets are off if core is running at
      // the 'wrong' speed (i.e. cycle count for
      // this run will be meaningless if internal
      // frame rate is dropping below expected
      // value, or fast forward is enabled)
      double fpsTime = time_now_d();
      int numVBlanks = __DisplayGetNumVblanks();
      int frames = numVBlanks - numVBlanksLast;

      if (frames >= VSYNC_SWAP_INTERVAL_FRAMES << 1)
      {
         double fps = (double)frames / (fpsTime - fpsTimeLast);
         runSpeed = fps / ((60.0f / 1.001f) / 100.0f);

         fpsTimeLast = fpsTime;
         numVBlanksLast = numVBlanks;
      }

      float speedDelta = 100.0f - runSpeed;
      speedDelta = (speedDelta < 0.0f) ? -speedDelta : speedDelta;

      // Speed is measured relative to a 60 Hz refresh
      // rate. If we are transitioning from a low internal
      // frame rate to a higher internal frame rate, then
      // 'full speed' may actually equate to
      // (100 / current_swap_interval)...
      if ((vsyncSwapInterval > 1) &&
          (speedDelta >= VSYNC_SWAP_INTERVAL_RUN_SPEED_THRESHOLD))
      {
         speedDelta = 100.0f - (runSpeed * (float)vsyncSwapInterval);
         speedDelta = (speedDelta < 0.0f) ? -speedDelta : speedDelta;
      }

      if (speedDelta >= VSYNC_SWAP_INTERVAL_RUN_SPEED_THRESHOLD)
      {
         // Swap interval detection is invalid - bail out
         vsyncSwapIntervalCounter = 0;
         return;
      }

      // Get elapsed time (us) for this run
      s64 runTicks = CoreTiming::GetTicks(currentMIPS);
      s64 runTimeUs = cyclesToUs(runTicks - runTicksLast);

      // Check if current internal frame rate is a
      // factor of the default ~60 Hz
      float swapRatio = (float)runTimeUs / (float)expectedTimeUsPerRun;
      uint32_t swapInteger;
      float swapRemainder;

      // If internal frame rate is equal to (within threshold)
      // or higher than the default ~60 Hz, fall back to a
      // swap interval of 1
      if (swapRatio < (1.0f + VSYNC_SWAP_INTERVAL_THRESHOLD))
      {
         swapInteger = 1;
         swapRemainder = 0.0f;
      }
      else
      {
         swapInteger = (uint32_t)(swapRatio + 0.5f);
         swapRemainder = swapRatio - (float)swapInteger;
         swapRemainder = (swapRemainder < 0.0f) ?
               -swapRemainder : swapRemainder;
      }

      // > Swap interval is considered 'valid' if it is
      //   within VSYNC_SWAP_INTERVAL_THRESHOLD of an integer
      //   value
      // > If valid, check if new swap interval differs from
      //   previously logged value
      if ((swapRemainder <= VSYNC_SWAP_INTERVAL_THRESHOLD) &&
          (swapInteger != vsyncSwapInterval))
      {
         vsyncSwapIntervalCounter =
               (swapInteger == vsyncSwapIntervalLast) ?
                     (vsyncSwapIntervalCounter + 1) : 0;

         // Check whether swap interval is 'stable'
         if (vsyncSwapIntervalCounter >= VSYNC_SWAP_INTERVAL_FRAMES)
         {
            vsyncSwapInterval = swapInteger;
            vsyncSwapIntervalCounter = 0;

            // Notify frontend
            retro_system_av_info avInfo;
            retro_get_system_av_info(&avInfo);
            environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &avInfo);
         }

         vsyncSwapIntervalLast = swapInteger;
      }
      else
         vsyncSwapIntervalCounter = 0;

      runTicksLast = runTicks;
   }
} // namespace Libretro

using namespace Libretro;

void RetroLogCallback(const LogMessage &message, void *userdata) {
   retro_log_printf_t fn = (retro_log_printf_t)userdata;
   switch (message.level) {
   case LogLevel::LVERBOSE:
   case LogLevel::LDEBUG:
      (fn)(RETRO_LOG_DEBUG, "[%s] %s", message.log, message.msg.c_str());
      break;

   case LogLevel::LERROR:
      (fn)(RETRO_LOG_ERROR, "[%s] %s", message.log, message.msg.c_str());
      break;
   case LogLevel::LNOTICE:
   case LogLevel::LWARNING:
      (fn)(RETRO_LOG_WARN, "[%s] %s", message.log, message.msg.c_str());
      break;
   case LogLevel::LINFO:
   default:
      (fn)(RETRO_LOG_INFO, "[%s] %s", message.log, message.msg.c_str());
      break;
   }
}

static bool set_variable_visibility(void)
{
   struct retro_core_option_display option_display;
   struct retro_variable var;
   bool updated = false;

   // Show/hide IP address options
   bool show_ip_address_options_prev = show_ip_address_options;
   show_ip_address_options = true;

   var.key = "ppsspp_change_pro_ad_hoc_server_address";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && strcmp(var.value, "IP address"))
      show_ip_address_options = false;

   if (show_ip_address_options != show_ip_address_options_prev)
   {
      option_display.visible = show_ip_address_options;
      for (int i = 0; i < 12; i++)
      {
         char key[64] = {0};
         option_display.key = key;
         snprintf(key, sizeof(key), "ppsspp_pro_ad_hoc_server_address%02d", i + 1);
         environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);
      }
      updated = true;
   }

   // Show/hide 'UPnP Use Original Port' option
   bool show_upnp_port_option_prev = show_upnp_port_option;
   show_upnp_port_option = true;

   var.key = "ppsspp_enable_upnp";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && !strcmp(var.value, "disabled"))
      show_upnp_port_option = false;

   if (show_upnp_port_option != show_upnp_port_option_prev)
   {
      option_display.visible = show_upnp_port_option;
      option_display.key = "ppsspp_upnp_use_original_port";
      environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);
      updated = true;
   }

   // Show/hide 'Detect Frame Rate Changes' option
   bool show_detect_frame_rate_option_prev = show_detect_frame_rate_option;
   int frameskip = 0;
   bool auto_frameskip = false;
   bool dupe_frames = false;
   show_detect_frame_rate_option = true;

   var.key = "ppsspp_frameskip";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && strcmp(var.value, "disabled"))
      frameskip = atoi(var.value);
   var.key = "ppsspp_auto_frameskip";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && !strcmp(var.value, "enabled"))
      auto_frameskip = true;
   var.key = "ppsspp_frame_duplication";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && !strcmp(var.value, "enabled"))
      dupe_frames = true;

   show_detect_frame_rate_option = (frameskip == 0) && !auto_frameskip && !dupe_frames;
   if (show_detect_frame_rate_option != show_detect_frame_rate_option_prev)
   {
      option_display.visible = show_detect_frame_rate_option;
      option_display.key = "ppsspp_detect_vsync_swap_interval";
      environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);
      updated = true;
   }

   return updated;
}

void retro_set_environment(retro_environment_t cb)
{
   environ_cb = cb;

   bool option_categories = false;
   libretro_set_core_options(environ_cb, &option_categories);
   struct retro_core_options_update_display_callback update_display_cb;
   update_display_cb.callback = set_variable_visibility;
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK, &update_display_cb);

#ifdef HAVE_LIBRETRO_VFS
   struct retro_vfs_interface_info vfs_iface_info { 2, nullptr };
   if (cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs_iface_info))
      File::InitLibretroVFS(&vfs_iface_info);
#endif
}

static int get_language_auto(void)
{
   retro_language val = RETRO_LANGUAGE_ENGLISH;
   environ_cb(RETRO_ENVIRONMENT_GET_LANGUAGE, &val);

   switch (val)
   {
      default:
      case RETRO_LANGUAGE_ENGLISH:
         return PSP_SYSTEMPARAM_LANGUAGE_ENGLISH;
      case RETRO_LANGUAGE_JAPANESE:
         return PSP_SYSTEMPARAM_LANGUAGE_JAPANESE;
      case RETRO_LANGUAGE_FRENCH:
         return PSP_SYSTEMPARAM_LANGUAGE_FRENCH;
      case RETRO_LANGUAGE_GERMAN:
         return PSP_SYSTEMPARAM_LANGUAGE_GERMAN;
      case RETRO_LANGUAGE_SPANISH:
         return PSP_SYSTEMPARAM_LANGUAGE_SPANISH;
      case RETRO_LANGUAGE_ITALIAN:
         return PSP_SYSTEMPARAM_LANGUAGE_ITALIAN;
      case RETRO_LANGUAGE_PORTUGUESE_BRAZIL:
      case RETRO_LANGUAGE_PORTUGUESE_PORTUGAL:
         return PSP_SYSTEMPARAM_LANGUAGE_PORTUGUESE;
      case RETRO_LANGUAGE_RUSSIAN:
         return PSP_SYSTEMPARAM_LANGUAGE_RUSSIAN;
      case RETRO_LANGUAGE_DUTCH:
         return PSP_SYSTEMPARAM_LANGUAGE_DUTCH;
      case RETRO_LANGUAGE_KOREAN:
         return PSP_SYSTEMPARAM_LANGUAGE_KOREAN;
      case RETRO_LANGUAGE_CHINESE_TRADITIONAL:
         return PSP_SYSTEMPARAM_LANGUAGE_CHINESE_TRADITIONAL;
      case RETRO_LANGUAGE_CHINESE_SIMPLIFIED:
         return PSP_SYSTEMPARAM_LANGUAGE_CHINESE_SIMPLIFIED;
   }
}

static std::string map_psp_language_to_i18n_locale(int val)
{
   switch (val)
   {
      default:
      case PSP_SYSTEMPARAM_LANGUAGE_ENGLISH:
         return "en_US";
      case PSP_SYSTEMPARAM_LANGUAGE_JAPANESE:
         return "ja_JP";
      case PSP_SYSTEMPARAM_LANGUAGE_FRENCH:
         return "fr_FR";
      case PSP_SYSTEMPARAM_LANGUAGE_GERMAN:
         return "de_DE";
      case PSP_SYSTEMPARAM_LANGUAGE_SPANISH:
         return "es_ES";
      case PSP_SYSTEMPARAM_LANGUAGE_ITALIAN:
         return "it_IT";
      case PSP_SYSTEMPARAM_LANGUAGE_PORTUGUESE:
         return "pt_PT";
      case PSP_SYSTEMPARAM_LANGUAGE_RUSSIAN:
         return "ru_RU";
      case PSP_SYSTEMPARAM_LANGUAGE_DUTCH:
         return "nl_NL";
      case PSP_SYSTEMPARAM_LANGUAGE_KOREAN:
         return "ko_KR";
      case PSP_SYSTEMPARAM_LANGUAGE_CHINESE_TRADITIONAL:
         return "zh_TW";
      case PSP_SYSTEMPARAM_LANGUAGE_CHINESE_SIMPLIFIED:
         return "zh_CN";
   }
}

static void check_dynamic_variables(CoreParameter &coreParam) {
   if (g_Config.bForceLagSync)
   {
      bool isFastForwarding;
      if (environ_cb(RETRO_ENVIRONMENT_GET_FASTFORWARDING, &isFastForwarding))
         coreParam.fastForward = isFastForwarding;
   }
}

extern int DefaultDepthRaster();

static void check_variables(CoreParameter &coreParam)
{

   check_dynamic_variables(coreParam);

   struct retro_variable var = {0};
   std::string sTextureShaderName_prev;
   int iInternalResolution_prev;
   int iTexScalingType_prev;
   int iTexScalingLevel_prev;
   int iMultiSampleLevel_prev;
   bool bDisplayCropTo16x9_prev;

   var.key = "ppsspp_vr_mode";
   VRMode vrMode = VRMode::Off;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
      if (!strcmp(var.value, "Stereoscopic")) {
         vrMode = VRMode::Stereoscopic;
      } else if (!strcmp(var.value, "Immersive")) {
         vrMode = VRMode::Immersive;
      }
   }
   SetVRMode(vrMode);

   var.key = "ppsspp_start_in_xmb";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_startInXMB = !strcmp(var.value, "enabled");

   var.key = "ppsspp_language";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "Automatic"))
         g_Config.iLanguage = -1;
      else if (!strcmp(var.value, "English"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_ENGLISH;
      else if (!strcmp(var.value, "Japanese"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_JAPANESE;
      else if (!strcmp(var.value, "French"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_FRENCH;
      else if (!strcmp(var.value, "Spanish"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_SPANISH;
      else if (!strcmp(var.value, "German"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_GERMAN;
      else if (!strcmp(var.value, "Italian"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_ITALIAN;
      else if (!strcmp(var.value, "Dutch"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_DUTCH;
      else if (!strcmp(var.value, "Portuguese"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_PORTUGUESE;
      else if (!strcmp(var.value, "Russian"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_RUSSIAN;
      else if (!strcmp(var.value, "Korean"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_KOREAN;
      else if (!strcmp(var.value, "Chinese Traditional"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_CHINESE_TRADITIONAL;
      else if (!strcmp(var.value, "Chinese Simplified"))
         g_Config.iLanguage = PSP_SYSTEMPARAM_LANGUAGE_CHINESE_SIMPLIFIED;
   }

#ifndef __EMSCRIPTEN__
   var.key = "ppsspp_cpu_core";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "JIT"))
         g_Config.iCpuCore = (int)CPUCore::JIT;
      else if (!strcmp(var.value, "IR JIT"))
         g_Config.iCpuCore = (int)CPUCore::IR_INTERPRETER;
      else if (!strcmp(var.value, "Interpreter"))
         g_Config.iCpuCore = (int)CPUCore::INTERPRETER;
   }

   if (System_GetPropertyBool(SYSPROP_CAN_JIT) == false && g_Config.iCpuCore == (int)CPUCore::JIT) {
       // Just gonna force it to the IR interpreter on startup.
       // We don't hide the option, but we make sure it's off on bootup. In case someone wants
       // to experiment in future iOS versions or something...
       g_Config.iCpuCore = (int)CPUCore::IR_INTERPRETER;
   }
#else
   g_Config.iCpuCore = (int)CPUCore::INTERPRETER;
#endif

   var.key = "ppsspp_fast_memory";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bFastMemory = false;
      else
         g_Config.bFastMemory = true;
   }

   var.key = "ppsspp_ignore_bad_memory_access";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bIgnoreBadMemAccess = false;
      else
         g_Config.bIgnoreBadMemAccess = true;
   }

   var.key = "ppsspp_io_timing_method";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "Fast"))
         g_Config.iIOTimingMethod = IOTIMING_FAST;
      else if (!strcmp(var.value, "Host"))
         g_Config.iIOTimingMethod = IOTIMING_HOST;
      else if (!strcmp(var.value, "Simulate UMD delays"))
         g_Config.iIOTimingMethod = IOTIMING_REALISTIC;
      else if (!strcmp(var.value, "Simulate UMD slow reading speed"))
         g_Config.iIOTimingMethod = IOTIMING_UMDSLOWREALISTIC;
   }

   var.key = "ppsspp_force_lag_sync";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bForceLagSync = false;
      else
         g_Config.bForceLagSync = true;
   }

   var.key = "ppsspp_locked_cpu_speed";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.iLockedCPUSpeed = atoi(var.value);

   var.key = "ppsspp_cache_iso";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bCacheFullIsoInRam = false;
      else
         g_Config.bCacheFullIsoInRam = true;
   }

   var.key = "ppsspp_cheats";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bEnableCheats = false;
      else
         g_Config.bEnableCheats = true;
   }

   var.key = "ppsspp_cheats_refresh";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.iCwCheatRefreshIntervalMs = atoi(var.value);

   var.key = "ppsspp_psp_model";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "psp_1000"))
         g_Config.iPSPModel = PSP_MODEL_FAT;
      else if (!strcmp(var.value, "psp_2000_3000"))
         g_Config.iPSPModel = PSP_MODEL_SLIM;
   }

   var.key = "ppsspp_button_preference";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "Cross"))
         g_Config.iButtonPreference = PSP_SYSTEMPARAM_BUTTON_CROSS;
      else if (!strcmp(var.value, "Circle"))
         g_Config.iButtonPreference = PSP_SYSTEMPARAM_BUTTON_CIRCLE;
   }

   var.key = "ppsspp_analog_is_circular";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bAnalogIsCircular = false;
      else
         g_Config.bAnalogIsCircular = true;
   }

   var.key = "ppsspp_analog_deadzone";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.fAnalogDeadzone = atof(var.value);

   var.key = "ppsspp_analog_sensitivity";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.fAnalogSensitivity = atof(var.value);

   var.key = "ppsspp_memstick_inserted";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bMemStickInserted = false;
      else
         g_Config.bMemStickInserted = true;
   }

   var.key = "ppsspp_internal_resolution";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      iInternalResolution_prev = g_Config.iInternalResolution;

      if (!strcmp(var.value, "480x272"))
         g_Config.iInternalResolution = 1;
      else if (!strcmp(var.value, "960x544"))
         g_Config.iInternalResolution = 2;
      else if (!strcmp(var.value, "1440x816"))
         g_Config.iInternalResolution = 3;
      else if (!strcmp(var.value, "1920x1088"))
         g_Config.iInternalResolution = 4;
      else if (!strcmp(var.value, "2400x1360"))
         g_Config.iInternalResolution = 5;
      else if (!strcmp(var.value, "2880x1632"))
         g_Config.iInternalResolution = 6;
      else if (!strcmp(var.value, "3360x1904"))
         g_Config.iInternalResolution = 7;
      else if (!strcmp(var.value, "3840x2176"))
         g_Config.iInternalResolution = 8;
      else if (!strcmp(var.value, "4320x2448"))
         g_Config.iInternalResolution = 9;
      else if (!strcmp(var.value, "4800x2720"))
         g_Config.iInternalResolution = 10;

      // Force resolution to 1x without hardware context
      if (backend == RETRO_HW_CONTEXT_NONE)
         g_Config.iInternalResolution = 1;
   }

   var.key = "ppsspp_software_rendering";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!PSP_IsInited())
      {
         if (!strcmp(var.value, "disabled") && backend != RETRO_HW_CONTEXT_NONE)
            g_Config.bSoftwareRendering = false;
         else
            g_Config.bSoftwareRendering = true;
      }

      // Force resolution to 1x with software rendering
      if (g_Config.bSoftwareRendering)
         g_Config.iInternalResolution = 1;
   }

   var.key = "ppsspp_mulitsample_level";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      iMultiSampleLevel_prev = g_Config.iMultiSampleLevel;

      if (!strcmp(var.value, "Disabled"))
         g_Config.iMultiSampleLevel = 0;
      else if (!strcmp(var.value, "x2"))
         g_Config.iMultiSampleLevel = 1;
      else if (!strcmp(var.value, "x4"))
         g_Config.iMultiSampleLevel = 2;
      else if (!strcmp(var.value, "x8"))
         g_Config.iMultiSampleLevel = 3;
   }

   var.key = "ppsspp_cropto16x9";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      bDisplayCropTo16x9_prev = g_Config.bDisplayCropTo16x9;

      if (!strcmp(var.value, "disabled"))
         g_Config.bDisplayCropTo16x9 = false;
      else
         g_Config.bDisplayCropTo16x9 = true;
   }

   var.key = "ppsspp_frameskip";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.iFrameSkip = atoi(var.value);

   var.key = "ppsspp_auto_frameskip";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bAutoFrameSkip = false;
      else
         g_Config.bAutoFrameSkip = true;
   }

   var.key = "ppsspp_frame_duplication";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bRenderDuplicateFrames = false;
      else
         g_Config.bRenderDuplicateFrames = true;
   }

   var.key = "ppsspp_detect_vsync_swap_interval";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         detectVsyncSwapInterval = false;
      else
         detectVsyncSwapInterval = true;
   }

   var.key = "ppsspp_inflight_frames";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "No buffer"))
         g_Config.iInflightFrames = 1;
      else if (!strcmp(var.value, "Up to 1"))
         g_Config.iInflightFrames = 2;
      else if (!strcmp(var.value, "Up to 2"))
         g_Config.iInflightFrames = 3;
   }

   var.key = "ppsspp_depth_raster";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "auto"))
         g_Config.iDepthRasterMode = (int)DepthRasterMode::DEFAULT;
      else if (!strcmp(var.value, "low"))
         g_Config.iDepthRasterMode = (int)DepthRasterMode::LOW_QUALITY;
      else if (!strcmp(var.value, "off"))
         g_Config.iDepthRasterMode = (int)DepthRasterMode::OFF;
      else if (!strcmp(var.value, "always_on"))
         g_Config.iDepthRasterMode = (int)DepthRasterMode::FORCE_ON;
      else
         g_Config.iDepthRasterMode = DefaultDepthRaster();
   }

   var.key = "ppsspp_skip_buffer_effects";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bSkipBufferEffects = false;
      else
         g_Config.bSkipBufferEffects = true;
   }

   var.key = "ppsspp_skip_gpu_readbacks";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.iSkipGPUReadbackMode = (int)SkipGPUReadbackMode::NO_SKIP;
      else
         g_Config.iSkipGPUReadbackMode = (int)SkipGPUReadbackMode::SKIP;
   }

   var.key = "ppsspp_lower_resolution_for_effects";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.iBloomHack = 0;
      else if (!strcmp(var.value, "Safe"))
         g_Config.iBloomHack = 1;
      else if (!strcmp(var.value, "Balanced"))
         g_Config.iBloomHack = 2;
      else if (!strcmp(var.value, "Aggressive"))
         g_Config.iBloomHack = 3;
   }

   var.key = "ppsspp_texture_scaling_type";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      iTexScalingType_prev = g_Config.iTexScalingType;

      if (!strcmp(var.value, "xbrz"))
         g_Config.iTexScalingType = TextureScalerCommon::XBRZ;
      else if (!strcmp(var.value, "hybrid"))
         g_Config.iTexScalingType = TextureScalerCommon::HYBRID;
      else if (!strcmp(var.value, "bicubic"))
         g_Config.iTexScalingType = TextureScalerCommon::BICUBIC;
      else if (!strcmp(var.value, "hybrid_bicubic"))
         g_Config.iTexScalingType = TextureScalerCommon::HYBRID_BICUBIC;
   }

   var.key = "ppsspp_texture_scaling_level";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      iTexScalingLevel_prev = g_Config.iTexScalingLevel;

      if (!strcmp(var.value, "disabled"))
         g_Config.iTexScalingLevel = 1;
      else if (!strcmp(var.value, "2x"))
         g_Config.iTexScalingLevel = 2;
      else if (!strcmp(var.value, "3x"))
         g_Config.iTexScalingLevel = 3;
      else if (!strcmp(var.value, "4x"))
         g_Config.iTexScalingLevel = 4;
      else if (!strcmp(var.value, "5x"))
         g_Config.iTexScalingLevel = 5;
   }

   var.key = "ppsspp_texture_deposterize";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bTexDeposterize = false;
      else
         g_Config.bTexDeposterize = true;
   }

   var.key = "ppsspp_texture_shader";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      sTextureShaderName_prev = g_Config.sTextureShaderName;

      if (!strcmp(var.value, "disabled"))
         g_Config.sTextureShaderName = "Off";
      else if (!strcmp(var.value, "2xBRZ"))
         g_Config.sTextureShaderName = "Tex2xBRZ";
      else if (!strcmp(var.value, "4xBRZ"))
         g_Config.sTextureShaderName = "Tex4xBRZ";
      else if (!strcmp(var.value, "MMPX"))
         g_Config.sTextureShaderName = "TexMMPX";
   }

   var.key = "ppsspp_texture_anisotropic_filtering";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.iAnisotropyLevel = 0;
      else if (!strcmp(var.value, "2x"))
         g_Config.iAnisotropyLevel = 1;
      else if (!strcmp(var.value, "4x"))
         g_Config.iAnisotropyLevel = 2;
      else if (!strcmp(var.value, "8x"))
         g_Config.iAnisotropyLevel = 3;
      else if (!strcmp(var.value, "16x"))
         g_Config.iAnisotropyLevel = 4;
   }

   var.key = "ppsspp_texture_filtering";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "Auto"))
         g_Config.iTexFiltering = 1;
      else if (!strcmp(var.value, "Nearest"))
         g_Config.iTexFiltering = 2;
      else if (!strcmp(var.value, "Linear"))
         g_Config.iTexFiltering = 3;
      else if (!strcmp(var.value, "Auto max quality"))
         g_Config.iTexFiltering = 4;
   }

   var.key = "ppsspp_smart_2d_texture_filtering";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bSmart2DTexFiltering = false;
      else
         g_Config.bSmart2DTexFiltering = true;
   }

   var.key = "ppsspp_texture_replacement";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bReplaceTextures = false;
      else
         g_Config.bReplaceTextures = true;
   }

   var.key = "ppsspp_enable_wlan";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bEnableWlan = false;
      else
         g_Config.bEnableWlan = true;
   }

   var.key = "ppsspp_wlan_channel";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.iWlanAdhocChannel = atoi(var.value);

   var.key = "ppsspp_enable_builtin_pro_ad_hoc_server";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bEnableAdhocServer = false;
      else
         g_Config.bEnableAdhocServer = true;
   }

   var.key = "ppsspp_change_pro_ad_hoc_server_address";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      changeProAdhocServer = var.value;

   var.key = "ppsspp_enable_upnp";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bEnableUPnP = false;
      else
         g_Config.bEnableUPnP = true;
   }

   var.key = "ppsspp_upnp_use_original_port";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bUPnPUseOriginalPort = false;
      else
         g_Config.bUPnPUseOriginalPort = true;
   }

   var.key = "ppsspp_port_offset";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.iPortOffset = atoi(var.value);

   var.key = "ppsspp_minimum_timeout";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_Config.iMinTimeout = atoi(var.value);

   var.key = "ppsspp_forced_first_connect";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         g_Config.bForcedFirstConnect = false;
      else
         g_Config.bForcedFirstConnect = true;
   }

   std::string ppsspp_change_mac_address[12];
   int ppsspp_pro_ad_hoc_ipv4[12];
   char key[64] = {0};
   var.key = key;
   g_Config.sMACAddress = "";
   g_Config.sProAdhocServer = "";
   for (int i = 0; i < 12; i++)
   {
      snprintf(key, sizeof(key), "ppsspp_change_mac_address%02d", i + 1);
      if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      {
         ppsspp_change_mac_address[i] = var.value;

         if (i && i % 2 == 0)
             g_Config.sMACAddress += ":";

         g_Config.sMACAddress += ppsspp_change_mac_address[i];
      }

      snprintf(key, sizeof(key), "ppsspp_pro_ad_hoc_server_address%02d", i + 1);
      if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
         ppsspp_pro_ad_hoc_ipv4[i] = atoi(var.value);
   }

   if (g_Config.sMACAddress == "00:00:00:00:00:00")
   {
      g_Config.sMACAddress = CreateRandMAC();

      for (int i = 0; i < 12; i++)
      {
         snprintf(key, sizeof(key), "ppsspp_change_mac_address%02d", i + 1);
         std::string digit = {g_Config.sMACAddress[i + i / 2]};
         var.value = digit.c_str();
         environ_cb(RETRO_ENVIRONMENT_SET_VARIABLE, &var);
      }
   }

   if (changeProAdhocServer == "IP address")
   {
      g_Config.sProAdhocServer = "";
      bool leadingZero = true;
      for (int i = 0; i < 12; i++)
      {
         if (i && i % 3 == 0)
         {
            g_Config.sProAdhocServer += '.';
            leadingZero = true;
         }

         int addressPt = ppsspp_pro_ad_hoc_ipv4[i];
         if (addressPt || i % 3 == 2)
            leadingZero = false; // We are either non-zero or the last digit of a byte

         if (! leadingZero)
            g_Config.sProAdhocServer += static_cast<char>('0' + addressPt);
      }
   }
   else
      g_Config.sProAdhocServer = changeProAdhocServer;

   g_Config.bTexHardwareScaling = g_Config.sTextureShaderName != "Off";

   if (gpu && (g_Config.iTexScalingType != iTexScalingType_prev
         || g_Config.iTexScalingLevel != iTexScalingLevel_prev
         || g_Config.sTextureShaderName != sTextureShaderName_prev))
   {
      gpu->NotifyConfigChanged();
   }

   if (g_Config.iLanguage < 0)
      g_Config.iLanguage = get_language_auto();

   g_Config.sLanguageIni = map_psp_language_to_i18n_locale(g_Config.iLanguage);
   g_i18nrepo.LoadIni(g_Config.sLanguageIni);

   // Cannot detect refresh rate changes if:
   // > Frame skipping is enabled
   // > Frame duplication is enabled
   detectVsyncSwapInterval &=
         !g_Config.bAutoFrameSkip &&
         (g_Config.iFrameSkip == 0) &&
         !g_Config.bRenderDuplicateFrames;

   bool updateAvInfo = false;
   bool updateGeometry = false;
   bool resetHWContext = false;

   if (!detectVsyncSwapInterval && (vsyncSwapInterval != 1))
   {
      vsyncSwapInterval = 1;
      updateAvInfo = true;
   }

   if (g_Config.iInternalResolution != iInternalResolution_prev && backend != RETRO_HW_CONTEXT_NONE)
   {
      coreParam.pixelWidth  = coreParam.renderWidth  = g_Config.iInternalResolution * NATIVEWIDTH;
      coreParam.pixelHeight = coreParam.renderHeight = g_Config.iInternalResolution * NATIVEHEIGHT;

      if (gpu)
      {
         retro_system_av_info avInfo;
         retro_get_system_av_info(&avInfo);
         environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &avInfo);
         updateAvInfo = false;
         gpu->NotifyDisplayResized();
         if (ctx && ctx->GetGPUCore() != GPUCORE_VULKAN)
            resetHWContext = true;
      }
   }

   if (g_Config.bDisplayCropTo16x9 != bDisplayCropTo16x9_prev && PSP_IsInited())
   {
      updateGeometry = true;
      if (gpu)
         gpu->NotifyDisplayResized();
      if (ctx && backend != RETRO_HW_CONTEXT_NONE && ctx->GetGPUCore() != GPUCORE_VULKAN)
         resetHWContext = true;
   }

   if (g_Config.iMultiSampleLevel != iMultiSampleLevel_prev && PSP_IsInited())
   {
      if (gpu)
      {
         const DisplayLayoutConfig &config = g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation());
         gpu->NotifyRenderResized(config);
      }
   }

   if (updateAvInfo)
   {
      retro_system_av_info avInfo;
      retro_get_system_av_info(&avInfo);
      environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &avInfo);
   }
   else if (updateGeometry)
   {
      retro_system_av_info avInfo;
      retro_get_system_av_info(&avInfo);
      environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &avInfo);
   }

   /* Must reset context to resize render area properly while running,
    * but not necessary with software, and not working with Vulkan.. (TODO) */
   if (resetHWContext)
      ((LibretroHWRenderContext *)ctx)->ContextReset();

   set_variable_visibility();
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }

static const struct retro_controller_description psp_controllers[] =
{
   { "PSP", RETRO_DEVICE_JOYPAD },
   { NULL, 0 }
};

static const struct retro_controller_info ports[] =
{
   { psp_controllers, 1 },
   { NULL, 0 }
};

// RetroLogCallback's handle, so retro_deinit() can remove it
static int log_callback_handle = -1;

// The settings that aren't core options.
static void ApplyFixedConfig() {
   const char *nickname = nullptr;
   if (environ_cb(RETRO_ENVIRONMENT_GET_USERNAME, &nickname) && nickname)
      g_Config.sNickName = std::string(nickname);
   g_Config.bEnableNetworkChat = false;
   g_Config.bDiscordRichPresence = false;
   // There's no game browser, so currentDirectory has no games in it.
   g_Config.iXmbDiscImageSource = (int)XmbDiscImageSource::MEMSTICK_ISO;
}

void retro_init(void)
{
   TimeInit();
   SetCurrentThreadName("Main");
   // The frontend scales the image itself.
   g_DarkStalkersNativeOutput = true;

   struct retro_log_callback log;
   if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
   {
      log_cb = log.log;
      g_logManager.Init(&g_Config.bEnableLogging);
      // Also enable LogOutput::DebugString unconditionally (not just via Init()'s IsDebuggerPresent()
      // auto-detection, which only fires if a debugger was already attached before Init() ran) so the
      // log always shows up in the debugger's Output window when debugging the core in-process with
      // RetroArch, regardless of where RetroArch itself routes the ExternalCallback log messages.
      g_logManager.EnableOutput(LogOutput::DebugString);
      // AddExternalLogCallback() enables LogOutput::ExternalCallback itself. Removed in retro_deinit().
      log_callback_handle = g_logManager.AddExternalLogCallback(&RetroLogCallback, (void *)log_cb);
   }

   VsyncSwapIntervalReset();

   struct retro_input_descriptor desc[] = {
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "D-Pad Left" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "D-Pad Up" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "D-Pad Down" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Cross" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Circle" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Triangle" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Square" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "L" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "R" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Right Analog X" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Right Analog Y" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Left Analog X" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Left Analog Y" },
      { 0 },
   };
   environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, desc);
   environ_cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*)ports);

   if (environ_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, NULL))
      libretro_supports_bitmasks = true;

   // Builds the pointer to setting lookup, which sceReg's registry mapping uses.
   g_Config.Init();
   g_Config.Load("", "");
   g_Config.iInternalResolution = 0;

   // Log levels must be set after g_Config.Load
   g_logManager.SetAllLogLevels(LogLevel::LINFO);

   Path retro_base_dir;
   Path retro_save_dir;
   const char* dir_ptr = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir_ptr) && dir_ptr)
      retro_base_dir = Path(dir_ptr);

   if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &dir_ptr) && dir_ptr)
      retro_save_dir = Path(dir_ptr);

   retro_base_dir /= "PPSSPP";

   // Check if '<system_dir>/PPSSPP/compat.ini' exists, if not we can assume
   // the user is missing the assets entirely, so let's warn them about it.
   if (!File::Exists(Path(retro_base_dir / "compat.ini")))
   {
      const char* str = "Core system files missing, expect bugs.";
      unsigned msg_interface_version = 0;
      environ_cb(RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION, &msg_interface_version);

      if (msg_interface_version >= 1)
      {
         retro_message_ext msg = {
            str,
            3000,
            3,
            RETRO_LOG_WARN,
            RETRO_MESSAGE_TARGET_ALL,
            RETRO_MESSAGE_TYPE_NOTIFICATION,
            -1
         };
         environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &msg);
      }
      else
      {
         retro_message msg = {
            str,
            180
         };
         environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &msg);
      }

      // OSD messages should be kept pretty short, but
      // let's give the user a bit more info in logs.
      WARN_LOG(Log::System, "Please check the docs for more informations on how to install "
                            "the PPSSPP assets: https://docs.libretro.com/library/ppsspp/");
   }

   g_Config.currentDirectory = retro_base_dir;
   g_Config.defaultCurrentDirectory = retro_base_dir;
   g_Config.memStickDirectory = retro_save_dir;
   g_Config.internalDataDirectory = retro_base_dir;
   ApplyFixedConfig();
   g_Config.nandRootDirectory = GetSysDirectory(PSPDirectories::DIRECTORY_NAND);

   g_VFS.Register("", new DirectoryReader(retro_base_dir));

   g_threadManager.Init(cpu_info.num_cores, cpu_info.logical_cpu_count);

   init_output_audio_buffer(2048);
}

void retro_deinit(void)
{
   g_threadManager.Teardown();
   g_logManager.RemoveExternalLogCallback(log_callback_handle);
   log_callback_handle = -1;
   g_logManager.Shutdown();
   log_cb = NULL;

   libretro_supports_bitmasks = false;

   VsyncSwapIntervalReset();

   free_output_audio_buffer();
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
	(void)port;
	(void)device;
}

void retro_get_system_info(struct retro_system_info *info)
{
   *info = {};
   info->library_name     = "PPSSPP";
   info->library_version  = PPSSPP_GIT_VERSION;
   info->need_fullpath    = true;
   info->valid_extensions = "elf|iso|cso|prx|pbp|chd";
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
   *info = {};
   info->timing.fps            = (60.0 / 1.001) / (double)vsyncSwapInterval;
   info->timing.sample_rate    = SAMPLERATE;

   _dbg_assert_(g_Config.iInternalResolution != 0);

   info->geometry.base_width   = g_Config.iInternalResolution * NATIVEWIDTH;
   info->geometry.base_height  = g_Config.iInternalResolution * NATIVEHEIGHT;
   info->geometry.max_width    = g_Config.iInternalResolution * NATIVEWIDTH;
   info->geometry.max_height   = g_Config.iInternalResolution * NATIVEHEIGHT;

   if (g_Config.bDisplayCropTo16x9)
      info->geometry.base_height -= g_Config.iInternalResolution * 2;

   info->geometry.aspect_ratio = (float)info->geometry.base_width / (float)info->geometry.base_height;

   PSP_CoreParameter().pixelWidth  = PSP_CoreParameter().renderWidth  = info->geometry.base_width;
   PSP_CoreParameter().pixelHeight = PSP_CoreParameter().renderHeight = info->geometry.base_height;

	if (ctx && ctx->GetGPUCore() == GPUCORE_VULKAN) {
		// Reserve room for both eyes so changing VR mode needs no context reset.
		info->geometry.max_width *= 2;
		if (VRActive()) {
			info->geometry.base_width *= 2;
			info->geometry.aspect_ratio *= 2.0f;
		}
	}

   // The frame is smaller than the backbuffer then, so this goes after setting pixelWidth/Height.
   if (presentedDSStretch != DSStretch::Off)
   {
      info->geometry.base_width   = DS_SOURCE_WIDTH;
      info->geometry.base_height  = DS_SOURCE_HEIGHT;
      // The game stretches it to the full screen, or to 384x272 between black bars.
      info->geometry.aspect_ratio = (presentedDSStretch == DSStretch::Wide ? 480.0f : 384.0f) / 272.0f;
   }
}

void Libretro::GetFrameSize(unsigned *width, unsigned *height)
{
	if (VRActive()) {
		*width *= 2;
		return;
	}
   DSStretch stretch = DSStretch::Off;
   if (gpu && PSP_CoreParameter().gpuCore == GPUCORE_SOFTWARE)
      stretch = static_cast<SoftGPU *>(gpu)->PresentedDarkStalkersNative();

   if (stretch != presentedDSStretch)
   {
      presentedDSStretch = stretch;
      retro_system_av_info avInfo;
      retro_get_system_av_info(&avInfo);
      environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &avInfo.geometry);
   }

   if (stretch != DSStretch::Off)
   {
      *width  = DS_SOURCE_WIDTH;
      *height = DS_SOURCE_HEIGHT;
   }
}

unsigned retro_api_version(void) { return RETRO_API_VERSION; }

namespace Libretro {
   bool useEmuThread = false;
   std::atomic<EmuThreadState> emuThreadState(EmuThreadState::DISABLED);

   static std::thread emuThread;
   static void EmuFrame() {
      ctx->SetRenderTarget();
      Draw::DrawContext *draw = ctx->GetDrawContext();
      if (draw) {
         draw->BeginFrame(Draw::DebugFlags::NONE);
      }

      const DisplayLayoutConfig &displayLayoutConfig = g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation());
      if (gpu) {
         gpu->BeginHostFrame(displayLayoutConfig);
      }

      PSP_RunLoopWhileState();
      switch (coreState) {
      case CORE_POWERDOWN:
         // retro_run() boots what was asked for. Until then, stay stopped.
         if (PSP_HasBootRequest())
            break;
         [[fallthrough]];
      case CORE_NEXTFRAME:
         // Reached the end of the frame while running at full blast, all good. Set back to running for the next frame
         coreState = CORE_RUNNING_CPU;
         break;
      default:
         // We're not handling the various states used for debugging in the libretro port.
         break;
      }

      if (gpu) {
         gpu->EndHostFrame();
         if (draw) {
            gpu->PrepareCopyDisplayToOutput(displayLayoutConfig);
         }
      }

      // gotta do the backbuffer bind somewhere.
      using namespace Draw;
      if (draw) {
         draw->BindFramebufferAsRenderTarget(draw->GetPrimarySwapchain(), {RPAction::CLEAR, RPAction::CLEAR, RPAction::CLEAR, 0xFF000000}, "BackBuffer");
      }

      if (gpu && draw) {
         gpu->CopyDisplayToOutput(displayLayoutConfig);
      }

      if (draw) {
         draw->EndFrame();
         draw->Present(Draw::PresentMode::FIFO);
      }
   }

   static void EmuThreadFunc() {
      SetCurrentThreadName("EmuThread");

      for (;;) {
         EmuThreadState state = emuThreadState;
         switch (state)
         {
            case EmuThreadState::RUNNING:
               EmuFrame();
               break;
            case EmuThreadState::PAUSE_REQUESTED:
               // CAS so a concurrent QUIT_REQUESTED is not clobbered; the loop re-reads the state.
               emuThreadState.compare_exchange_strong(state, EmuThreadState::PAUSED);
               break;
            case EmuThreadState::PAUSED:
               sleep_ms(1, "libretro-paused");
               break;
            case EmuThreadState::QUIT_REQUESTED:
               ctx->NotifyEmuThreadExit();
               emuThreadState = EmuThreadState::STOPPED;
               return;
            default:
               _dbg_assert_(false);
               return;
         }
      }
      // Unreachable
   }

   void EmuThreadStart() {
      EmuThreadState state = emuThreadState;
      bool wasPaused = state == EmuThreadState::PAUSED;

      if (state == EmuThreadState::RUNNING || (emuThread.joinable() && !wasPaused))
         return;

      emuThreadState = EmuThreadState::RUNNING;

      if (!wasPaused)
      {
         ctx->ThreadStart();
         emuThread = std::thread(&EmuThreadFunc);
      }
   }

   void EmuThreadStop() {
      // Stop and join from any live state, not just RUNNING: unloading while
      // PAUSED (the state retro_serialize_size() leaves behind) must not leave
      // a live thread over freed engine state or a joinable std::thread.
      if (!emuThread.joinable())
         return;

      if (emuThreadState != EmuThreadState::STOPPED)
         emuThreadState = EmuThreadState::QUIT_REQUESTED;

      // Eat remaining frames.
      while (ctx->ThreadFrame()) {}

      emuThread.join();
      ctx->ThreadEnd();
   }

   void EmuThreadPause() {
      if (emuThreadState != EmuThreadState::RUNNING)
         return;

      emuThreadState = EmuThreadState::PAUSE_REQUESTED;

      // Drain queued frames until the emu thread parks at a frame boundary.
      // A single frame is not enough when the emu thread is blocked on a
      // readback sync in the following frame, and ThreadFrame() blocks on an
      // empty queue, so only pump it when work is queued.
      while (emuThreadState != EmuThreadState::PAUSED) {
         if (ctx->ThreadFramePending())
            ctx->ThreadFrame();
         else
            sleep_ms(1, "libretro-pause-poll");
      }
   }

   // Unload and reset can come while the loader thread is still booting. Let it finish
   // before shutting down, since it uses the memory and file systems PSP_Shutdown tears down.
   static void FinishPendingBoot() {
      if (g_pendingBoot) {
         std::string errorString;
         while (PSP_InitUpdate(&errorString) == BootState::Booting)
            sleep_ms(1, "libretro-boot-drain");
         g_pendingBoot = false;
      }
      // A state queued for the boot is stale now.
      free(unserialize_data);
      unserialize_data = nullptr;
      unserialize_size = 0;
   }

   static bool IsDiscImage(const Path &path) {
      std::unique_ptr<FileLoader> loader(ConstructFileLoader(path));
      std::string errorString;
      switch (Identify_File(loader.get(), &errorString)) {
      case IdentifiedFileType::PSP_ISO:
      case IdentifiedFileType::PSP_ISO_NP:
      case IdentifiedFileType::PSP_UMD_VIDEO_ISO:
         return true;
      default:
         return false;
      }
   }

   static bool IsXMB(const Path &path) {
      return path.GetFilename() == "vshmain.prx";
   }

   static Path DiscInDrive() {
      return g_discEjected || g_discIndex >= g_discs.size() ? Path() : g_discs[g_discIndex];
   }

   // Makes the emulated drive hold what the frontend's does.
   static void SyncDrive() {
      // Done once booted, otherwise.
      if (g_pendingBoot || PSP_HasBootRequest() || PollBootState() != BootState::Complete)
         return;

      if (useEmuThread)
         EmuThreadPause();  // retro_run() resumes it.
      ScopedContextLock contextLock;

      const Path disc = DiscInDrive();
      if (__KernelIsRunningVSH()) {
         if (disc == __UmdGetPath() && !disc.empty())
            return;
         __UmdEject();
         std::string errorString;
         if (!disc.empty() && !__UmdInsert(disc, &errorString))
            ERROR_LOG(Log::sceIo, "Couldn't insert %s: %s", disc.c_str(), errorString.c_str());
         return;
      }

      // A game only hears of another disc, not of an empty drive. One that the XMB started from the
      // memory stick has its own image mounted instead of the disc.
      const std::optional<VSHLaunch> &launchedFromVSH = PSP_CoreParameter().launchedFromVSH;
      if (disc.empty() || disc == __UmdGetPath() || (launchedFromVSH && launchedFromVSH->previousDisc))
         return;
      __UmdReplace(disc);
   }

   // The loader is still filling in g_paramSFO during boot, GetDiscID() would cache a fake ID. And the
   // cheats are for the game, not for the XMB that it's going to be started from.
   static bool CheatsMustWait() {
      return !PSP_IsInited() || IsXMB(PSP_CoreParameter().fileToStart);
   }

   // Once booted.
   static void ApplyPendingCheats() {
      const Path &running = PSP_CoreParameter().fileToStart;
      // Not to another game that the XMB started.
      if (CheatsMustWait() || (running != g_loadedGame && std::find(g_discs.begin(), g_discs.end(), running) == g_discs.end()))
         return;

      // RetroArch sends a reset even with no codes. Leave the game's own INI alone in that case.
      if (pendingCheats.reset && !pendingCheats.codes.empty())
         retro_cheat_reset();
      for (const auto &cheat : pendingCheats.codes)
         retro_cheat_set(cheat.index, cheat.enabled, cheat.code.c_str());
      pendingCheats = {};
   }

   // Tells the frontend where the RAM is, if that changed. Every boot maps it again, maybe somewhere else,
   // and achievements and cheats keep the pointer.
   static void UpdateMemoryMap() {
      void *ram = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
      const size_t size = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM);
      if (!ram || (ram == g_mappedRAM && size == g_mappedRAMSize))
         return;
      g_mappedRAM = ram;
      g_mappedRAMSize = size;

      retro_memory_descriptor desc{};
      desc.flags = RETRO_MEMDESC_SYSTEM_RAM;
      desc.ptr = ram;
      desc.start = PSP_GetKernelMemoryBase();
      desc.len = size;
      retro_memory_map map{ &desc, 1 };
      environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
   }

   static bool SetEjectState(bool ejected) {
      if (ejected != g_discEjected) {
         g_discEjected = ejected;
         SyncDrive();
      }
      return true;
   }

   static bool GetEjectState() {
      return g_discEjected;
   }

   static unsigned GetImageIndex() {
      return g_discIndex;
   }

   static bool SetImageIndex(unsigned index) {
      if (!g_discEjected)
         return false;
      // Past the end is no disc.
      g_discIndex = std::min(index, (unsigned)g_discs.size());
      return true;
   }

   static unsigned GetNumImages() {
      return (unsigned)g_discs.size();
   }

   static bool ReplaceImageIndex(unsigned index, const struct retro_game_info *info) {
      if (!g_discEjected || index >= g_discs.size())
         return false;
      if (info && info->path) {
         g_discs[index] = Path(info->path);
         return true;
      }
      g_discs.erase(g_discs.begin() + index);
      if (g_discIndex > index)
         g_discIndex--;
      return true;
   }

   static bool AddImageIndex() {
      g_discs.emplace_back();
      return true;
   }

   static bool GetImagePath(unsigned index, char *path, size_t size) {
      if (index >= g_discs.size() || g_discs[index].empty())
         return false;
      truncate_cpy(path, size, g_discs[index].c_str());
      return true;
   }

   static bool GetImageLabel(unsigned index, char *label, size_t size) {
      if (index >= g_discs.size() || g_discs[index].empty())
         return false;
      truncate_cpy(label, size, g_discs[index].GetFilename());
      return true;
   }

   static void SetDiskControlInterface() {
      static const struct retro_disk_control_ext_callback ext = {
         SetEjectState, GetEjectState, GetImageIndex, SetImageIndex, GetNumImages, ReplaceImageIndex,
         AddImageIndex, nullptr, GetImagePath, GetImageLabel,
      };
      static const struct retro_disk_control_callback basic = {
         SetEjectState, GetEjectState, GetImageIndex, SetImageIndex, GetNumImages, ReplaceImageIndex,
         AddImageIndex,
      };
      unsigned version = 0;
      if (environ_cb(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION, &version) && version >= 1)
         environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, (void *)&ext);
      else
         environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, (void *)&basic);
   }

   // Shuts down for another boot, and returns what that starts from.
   static CoreParameter ShutdownForBoot() {
      const bool hadGameConfig = g_Config.IsGameSpecific();
      // A failed boot has already shut down.
      if (PollBootState() != BootState::Off)
         PSP_Shutdown(true);

      CoreParameter coreParam = PSP_CoreParameter();
      // The last game may have forced software rendering.
      coreParam.gpuCore = ctx->GetGPUCore();
      if (hadGameConfig) {
         // Shutting down went back to the main config, which doesn't have what the frontend set.
         ApplyFixedConfig();
         check_variables(coreParam);
      }
      return coreParam;
   }

   // What to boot from cold.
   static void ApplyColdBoot(CoreParameter *coreParam) {
      BootRequest boot;
      boot.fileToStart = g_loadedGame;
      if (g_startInXMB && IsDiscImage(g_loadedGame)) {
         const Path vshmain = GetVSHBootPath();
         if (!vshmain.empty())
            boot.fileToStart = vshmain;
         else
            WARN_LOG(Log::Boot, "No firmware with an XMB is installed, starting the game instead");
      }
      // Homebrew stays what we boot, with the disc in the drive. Another disc replaces the one we loaded.
      if (IsXMB(boot.fileToStart) || !IsDiscImage(g_loadedGame))
         boot.mountIso = DiscInDrive();
      else if (!DiscInDrive().empty())
         boot.fileToStart = DiscInDrive();
      boot.ApplyTo(coreParam);
      if (IsXMB(boot.fileToStart)) {
         // The disc waits in the XMB.
         if (!boot.mountIso.empty())
            coreParam->umdAutoboot = false;
         // Without this folder, the XMB says there are no games, also when there are disc images to list.
         File::CreateFullPath(GetSysDirectory(DIRECTORY_GAME));
      }
   }

   // The XMB starting a game, or a game going back to it. Only starts the boot, retro_run() finishes it.
   static void BootRequested() {
      if (useEmuThread)
         EmuThreadStop();

      BootRequest request;
      if (!PSP_TakeBootRequest(&request))
         return;

      // The game may have been running with its disc taken out, or another put in.
      if (IsXMB(request.fileToStart))
         request.mountIso = DiscInDrive();

      ScopedContextLock contextLock;
      CoreParameter coreParam = ShutdownForBoot();
      request.ApplyTo(&coreParam);
      g_pendingBoot = PSP_InitStart(coreParam);
   }

} // namespace Libretro

static void retro_check_backend(void) {
   struct retro_variable var = {0};

   var.key = "ppsspp_backend";
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
      if (!strcmp(var.value, "auto"))
         backend = RETRO_HW_CONTEXT_DUMMY;
      else if (!strcmp(var.value, "opengl"))
         backend = RETRO_HW_CONTEXT_OPENGL;
      else if (!strcmp(var.value, "vulkan"))
         backend = RETRO_HW_CONTEXT_VULKAN;
      else if (!strcmp(var.value, "d3d11"))
         backend = RETRO_HW_CONTEXT_D3D11;
      else if (!strcmp(var.value, "none"))
         backend = RETRO_HW_CONTEXT_NONE;
   }
}

bool retro_load_game(const struct retro_game_info *game) {
   retro_pixel_format fmt = retro_pixel_format::RETRO_PIXEL_FORMAT_XRGB8888;
   if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) {
      ERROR_LOG(Log::System, "XRGB8888 is not supported.\n");
      return false;
   }

   SetDiskControlInterface();
   retro_check_backend();

   ctx       = LibretroGraphicsContext::CreateGraphicsContext();

   INFO_LOG(Log::System, "Using %s backend", ctx->Ident());

   Core_SetGraphicsContext(ctx);
   SetGPUBackend((GPUBackend)g_Config.iGPUBackend);

   useEmuThread              = ctx->GetGPUCore() == GPUCORE_GLES;

   // default to interpreter to allow startup in platforms w/o JIT capability
   // TODO: I guess we should auto detect? And also, default to IR Interpreter...
   g_Config.iCpuCore         = (int)CPUCore::INTERPRETER;

   CoreParameter coreParam   = {};
   coreParam.enableSound     = true;
   g_loadedGame              = Path(game->path);
   coreParam.startBreak      = false;
   coreParam.headLess        = true;  // really?
   coreParam.graphicsContext = ctx;
   coreParam.gpuCore         = ctx->GetGPUCore();
   check_variables(coreParam);

   g_discs                   = { IsDiscImage(g_loadedGame) ? g_loadedGame : Path() };
   g_discIndex               = 0;
   g_discEjected             = false;
   ApplyColdBoot(&coreParam);

   // TODO: OpenGL goes black when inited with software rendering,
   // therefore start without, set back after init, and reset.
   softwareRenderInitHack    = ctx->GetGPUCore() == GPUCORE_GLES && g_Config.bSoftwareRendering;
   if (softwareRenderInitHack)
      g_Config.bSoftwareRendering = false;

   // set cpuCore from libretro setting variable
   coreParam.cpuCore         =  (CPUCore)g_Config.iCpuCore;
   coreParam.bUseVertexDecoderJit = System_GetPropertyBool(SYSPROP_CAN_JIT);
#if PPSSPP_PLATFORM(SWITCH)
   // Only use the vertex decoder JIT together with the CPU JIT.
   if (coreParam.cpuCore != CPUCore::JIT)
      coreParam.bUseVertexDecoderJit = false;
#endif

   g_pendingBoot = true;

   struct retro_core_option_display option_display;

   // Show/hide 'MSAA' and 'Texture Shader' options, Vulkan only
   option_display.visible = (g_Config.iGPUBackend == (int)GPUBackend::VULKAN);
   option_display.key = "ppsspp_mulitsample_level";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);
   option_display.key = "ppsspp_texture_shader";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);

   // Show/hide 'Buffered Frames' option, Vulkan/GL only
   option_display.visible = (g_Config.iGPUBackend == (int)GPUBackend::VULKAN ||
      g_Config.iGPUBackend == (int)GPUBackend::OPENGL);
   option_display.key = "ppsspp_inflight_frames";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);

   set_variable_visibility();

   // NOTE: At this point we haven't really booted yet, but "in-game" we'll just keep polling
   // PSP_InitUpdate until done.

   // Launch the init process.
   if (!PSP_InitStart(coreParam)) {
      g_bootErrorString = coreParam.errorString;
      // Can't really fail, the errors normally happen later during InitUpdate
      ERROR_LOG(Log::Boot, "%s", g_bootErrorString.c_str());
      g_pendingBoot = false;
      return false;
   }

   return true;
}

void retro_unload_game(void) {
   Libretro::StopRumble();
   if (Libretro::useEmuThread) {
      Libretro::EmuThreadStop();
   }

	{
		ScopedContextLock contextLock;
		Libretro::FinishPendingBoot();
		pendingCheats = {};
		g_mappedRAM = nullptr;
		// A failed boot has already shut down.
		if (PollBootState() != BootState::Off)
			PSP_Shutdown(true);
	}
	g_VFS.Clear();

	delete ctx;
	ctx = nullptr;
	PSP_CoreParameter().graphicsContext = nullptr;
	presentedDSStretch = DSStretch::Off;
}

void retro_reset(void) {
   // EmuFrame() must not run while the core is torn down; retro_run()
   // restarts the thread.
   if (Libretro::useEmuThread)
      Libretro::EmuThreadStop();

   ScopedContextLock contextLock;
   Libretro::FinishPendingBoot();

   // Not the game that the XMB started, if that's what we loaded.
   CoreParameter coreParam = ShutdownForBoot();
   ApplyColdBoot(&coreParam);

   if (BootState::Complete != PSP_Init(coreParam, &g_bootErrorString)) {
      ERROR_LOG(Log::Boot, "%s", g_bootErrorString.c_str());
      environ_cb(RETRO_ENVIRONMENT_SHUTDOWN, nullptr);
      return;
   }
   UpdateMemoryMap();
   ApplyPendingCheats();
}

static void retro_input(void) {
   unsigned i;
   int16_t ret = 0;
   // clang-format off
   static struct
   {
      u32 retro;
      u32 sceCtrl;
   } map[] = {
      { RETRO_DEVICE_ID_JOYPAD_UP,     CTRL_UP },
      { RETRO_DEVICE_ID_JOYPAD_DOWN,   CTRL_DOWN },
      { RETRO_DEVICE_ID_JOYPAD_LEFT,   CTRL_LEFT },
      { RETRO_DEVICE_ID_JOYPAD_RIGHT,  CTRL_RIGHT },
      { RETRO_DEVICE_ID_JOYPAD_X,      CTRL_TRIANGLE },
      { RETRO_DEVICE_ID_JOYPAD_A,      CTRL_CIRCLE },
      { RETRO_DEVICE_ID_JOYPAD_B,      CTRL_CROSS },
      { RETRO_DEVICE_ID_JOYPAD_Y,      CTRL_SQUARE },
      { RETRO_DEVICE_ID_JOYPAD_L,      CTRL_LTRIGGER },
      { RETRO_DEVICE_ID_JOYPAD_R,      CTRL_RTRIGGER },
      { RETRO_DEVICE_ID_JOYPAD_START,  CTRL_START },
      { RETRO_DEVICE_ID_JOYPAD_SELECT, CTRL_SELECT },
   };
   // clang-format on

   input_poll_cb();

   if (libretro_supports_bitmasks) {
      ret = input_state_cb(0, RETRO_DEVICE_JOYPAD,
         0, RETRO_DEVICE_ID_JOYPAD_MASK);
   } else {
      for (i = RETRO_DEVICE_ID_JOYPAD_B; i <= RETRO_DEVICE_ID_JOYPAD_R; i++)
         if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, i))
            ret |= (1 << i);
   }

   u32 buttons = 0;
   u32 controlledButtons = 0;
   for (i = 0; i < sizeof(map) / sizeof(*map); i++) {
      controlledButtons |= map[i].sceCtrl;
      if (ret & (1 << map[i].retro))
         buttons |= map[i].sceCtrl;
   }
   // One update, so the emu thread can't sample a half-updated set of buttons.
   __CtrlUpdateButtons(buttons, controlledButtons & ~buttons);

   float x_left = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X) / 32767.0f;
   float y_left = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y) / -32767.0f;
   float x_right = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X) / 32767.0f;
   float y_right = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y) / -32767.0f;

   // Analog circle vs square gate compensation,
   // deadzone and sensitivity copied from ControlMapper.cpp's
   // ConvertAnalogStick and MapAxisValue functions
   const bool isCircular = g_Config.bAnalogIsCircular;

   float norm = std::max(fabsf(x_left), fabsf(y_left));

   if (norm == 0.0f)
   {
      __CtrlSetAnalogXY(CTRL_STICK_LEFT, x_left, y_left);
      __CtrlSetAnalogXY(CTRL_STICK_RIGHT, x_right, y_right);
      return;
   }

   if (isCircular)
   {
      float newNorm = sqrtf(x_left * x_left + y_left * y_left);
      float factor = newNorm / norm;
      x_left *= factor;
      y_left *= factor;
      norm = newNorm;
   }

   const float deadzone = g_Config.fAnalogDeadzone;
   const float sensitivity = g_Config.fAnalogSensitivity;
   const float sign = norm >= 0.0f ? 1.0f : -1.0f;
   float mappedNorm = norm;

   // Apply deadzone
   mappedNorm = Libretro::clamp((fabsf(mappedNorm) - deadzone) / (1.0f - deadzone), 0.0f, 1.0f);

   // Apply sensitivity
   if (mappedNorm != 0.0f)
      mappedNorm = Libretro::clamp(mappedNorm * sensitivity * sign, -1.0f, 1.0f);

   x_left = Libretro::clamp(x_left / norm * mappedNorm, -1.0f, 1.0f);
   y_left = Libretro::clamp(y_left / norm * mappedNorm, -1.0f, 1.0f);

   __CtrlSetAnalogXY(CTRL_STICK_LEFT, x_left, y_left);
   __CtrlSetAnalogXY(CTRL_STICK_RIGHT, x_right, y_right);
}

// Called every frame by retroarch.
void retro_run(void) {
   // Hold the graphics context for the frame. SwapBuffers lets go of it before handing the frame over.
   ctx->BeginFrameAccess();
   struct FrameAccessEnd {
      ~FrameAccessEnd() {
         if (ctx) {
            ctx->EndFrameAccess();
         }
      }
   } frameAccessEnd;

   const bool rebooting = !g_pendingBoot && PSP_HasBootRequest();
   if (rebooting)
      BootRequested();

   if (g_pendingBoot) {
      BootState state = PSP_InitUpdate(&g_bootErrorString);
      // The frontend may use the RAM it got from retro_get_memory_data() after any frame, so don't
      // return to it while that's unmapped.
      while (rebooting && state == BootState::Booting) {
         sleep_ms(1, "libretro-reboot-poll");
         state = PSP_InitUpdate(&g_bootErrorString);
      }
      switch (state) {
      case BootState::Failed:
         g_pendingBoot = false;
         pendingCheats = {};
         ERROR_LOG(Log::Boot, "%s", g_bootErrorString.c_str());
         environ_cb(RETRO_ENVIRONMENT_SHUTDOWN, nullptr);
         return;
      case BootState::Booting:
         // Not done yet. Do maintenance stuff and bail.
         retro_input();
         ctx->SwapBuffers();
         return;
      case BootState::Off:
         // shouldn't happen.
         _dbg_assert_(false);
         return;
      case BootState::Complete:
         // done, continue.
         break;
      }

      // BootState is BootState::Complete.
      // Here's where we finish the boot process.
      coreState = CORE_RUNNING_CPU;
      g_bootErrorString.clear();
      g_pendingBoot = false;

      UpdateMemoryMap();
      ApplyPendingCheats();

      if (unserialize_data) {
         retro_unserialize(unserialize_data, unserialize_size);

         free(unserialize_data);
         unserialize_data = NULL;
      }

      SyncDrive();
   }

   // TODO: This seems dubious.
   if (softwareRenderInitHack) {
      log_cb(RETRO_LOG_DEBUG, "Software rendering init hack for opengl triggered.\n");
      softwareRenderInitHack = false;
      g_Config.bSoftwareRendering = true;
      retro_reset();
   }

   // Update setting if any have changed.
   bool updated = false;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
      // The emu thread reads g_Config mid-frame; it is resumed below.
      if (useEmuThread)
         EmuThreadPause();
      check_variables(PSP_CoreParameter());
   } else
      check_dynamic_variables(PSP_CoreParameter());

   // Process input.
   retro_input();
   UpdateRumble();

   // The shared VR renderer's camera state is consumed by the emulation thread.
   if (useEmuThread && (Libretro::VRRequested() || Libretro::VRActive()))
      EmuThreadPause();
   Libretro::UpdateVR();

   // Handle thread pumping.
   if (useEmuThread) {
      // Also resumes from PAUSED, so a retro_serialize_size() without a
      // following retro_serialize() cannot freeze emulation.
      if (emuThreadState != EmuThreadState::RUNNING) {
         EmuThreadStart();
      }

      if (!ctx->ThreadFrame()) {
         // We're done processing the last frame from the emu thread.
         VsyncSwapIntervalDetect();
         return;
      }
   }
   else
      EmuFrame();

   VsyncSwapIntervalDetect();
   ctx->SwapBuffers();
   upload_output_audio_buffer();
}

unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t num) { return false; }

// At the end of the frontend's buffer. The frontend only knows what it loaded, not what the XMB started.
struct StateTrailer {
   char magic[8];
   char discID[24];

   static StateTrailer Current() {
      StateTrailer trailer{};
      memcpy(trailer.magic, "PSPGAME", sizeof(trailer.magic));
      truncate_cpy(trailer.discID, g_paramSFO.GetDiscID());
      return trailer;
   }
};

// Like in the standalone app, see IsVSHSession() in SaveState.cpp.
static bool CanUseSavestates() {
   static bool warned = false;
   if (!IsXMB(PSP_CoreParameter().fileToStart)) {
      warned = false;
      return true;
   }
   // Rewind tries to save every frame.
   if (!warned)
      WARN_LOG(Log::SaveState, "Save states are not available in the XMB");
   warned = true;
   return false;
}

size_t retro_serialize_size(void)
{
   if (!gpu) // The HW renderer isn't ready on first pass.
      return 134217728; // 128MB ought to be enough for anybody.

   ScopedContextLock contextLock;
   SaveState::SaveStart state;
   // TODO: Libretro API extension to use the savestate queue
   if (useEmuThread)
      EmuThreadPause();

   return (CChunkFileReader::MeasurePtr(state) + sizeof(StateTrailer) + 0x800000) & ~0x7FFFFF;
   // We don't unpause intentionally
}

bool retro_serialize(void *data, size_t size) {
   if (!gpu) // The HW renderer isn't ready on first pass.
      return false;
   if (!CanUseSavestates() || size < sizeof(StateTrailer))
      return false;

   // TODO: Libretro API extension to use the savestate queue
   if (useEmuThread) {
      EmuThreadPause(); // Does nothing if already paused
   }

   ScopedContextLock contextLock;
   SaveState::SaveStart state;
   // The buffer was sized by an earlier retro_serialize_size(); the state
   // may have grown since, so never write past 'size'.
   u8 *buffer = (u8 *)data;
   size_t savedSize = size - sizeof(StateTrailer);
   auto err = CChunkFileReader::MeasureAndSavePtr(state, &buffer, &savedSize);
   if (err == CChunkFileReader::ERROR_BAD_ALLOC)
      ERROR_LOG(Log::SaveState, "Savestate does not fit in the frontend's buffer (%d bytes)", (int)size);
   bool retVal = err == CChunkFileReader::ERROR_NONE;
   if (retVal) {
      const StateTrailer trailer = StateTrailer::Current();
      memcpy((u8 *)data + size - sizeof(trailer), &trailer, sizeof(trailer));
   }

   if (useEmuThread)
      EmuThreadStart();

   return retVal;
}

bool retro_unserialize(const void *data, size_t size) {
   // The HW renderer isn't ready on first pass.
   // So we save the data until we are ready to use it.
   if (!gpu) {
      void *buffer = malloc(size);
      if (!buffer)
         return false;
      free(unserialize_data);
      unserialize_data = buffer;
      unserialize_size = size;
      memcpy(unserialize_data, data, size);
      return true;
   }
   if (!CanUseSavestates())
      return false;

   // TODO: Libretro API extension to use the savestate queue
   if (useEmuThread)
      EmuThreadPause(); // Does nothing if already paused

   ScopedContextLock contextLock;
   const StateTrailer current = StateTrailer::Current();
   StateTrailer saved{};
   if (size >= sizeof(saved))
      memcpy(&saved, (const u8 *)data + size - sizeof(saved), sizeof(saved));
   bool retVal = false;
   // Older states don't have the trailer.
   if (!memcmp(saved.magic, current.magic, sizeof(saved.magic)) && memcmp(saved.discID, current.discID, sizeof(saved.discID))) {
      WARN_LOG(Log::SaveState, "Not loading a state of %.*s in %s", (int)sizeof(saved.discID), saved.discID, current.discID);
   } else {
      std::string errorString;
      SaveState::SaveStart state;
      retVal = CChunkFileReader::LoadPtr((u8 *)data, size, state, &errorString)
         == CChunkFileReader::ERROR_NONE;
      SyncDrive();
      // The state may have another RAM size.
      UpdateMemoryMap();
   }

   if (useEmuThread)
      EmuThreadStart();

   return retVal;
}

void *retro_get_memory_data(unsigned id)
{
   // Frontends query this right after retro_load_game(), before the
   // deferred boot in retro_run() has mapped PSP memory.
   if (id == RETRO_MEMORY_SYSTEM_RAM && Memory::IsActive())
      return Memory::GetPointerWriteUnchecked(PSP_GetKernelMemoryBase());
   return NULL;
}

size_t retro_get_memory_size(unsigned id)
{
	if (id == RETRO_MEMORY_SYSTEM_RAM && Memory::IsActive())
		return Memory::g_MemorySize;
	return 0;
}

void retro_cheat_reset(void) {
   if (CheatsMustWait()) {
      pendingCheats.codes.clear();
      pendingCheats.reset = true;
      return;
   }

   // Init Cheat Engine
   CWCheatEngine cheatEngineObj(g_paramSFO.GetDiscID());
   CWCheatEngine *cheatEngine = &cheatEngineObj;
   Path file=cheatEngine->CheatFilename();

   // Output cheats to cheat file
   FILE *outFile = File::OpenCFile(file, "wb");
   if (outFile != nullptr) {
      fprintf(outFile, "_S %s\n", g_paramSFO.GetDiscID().c_str());
      fclose(outFile);
   }

   g_Config.bReloadCheats = true;

   // Parse and Run the Cheats
   cheatEngine->ParseCheats();
   if (cheatEngine->HasCheats()) {
      cheatEngine->Run();
   }

}

void retro_cheat_set(unsigned index, bool enabled, const char *code) {
   if (!code) {
      return;
   }
   if (CheatsMustWait()) {
      pendingCheats.codes.push_back({index, enabled, code});
      return;
   }

   // Initialize Cheat Engine
   CWCheatEngine cheatEngineObj(g_paramSFO.GetDiscID());
   CWCheatEngine *cheatEngine = &cheatEngineObj;
   cheatEngine->CreateCheatFile();
   Path file=cheatEngine->CheatFilename();

   // Read cheats file
   std::vector<std::string> cheats;
   std::string cheat_content;
   FILE *inFile = File::OpenCFile(file, "rb");
   if (inFile != nullptr) {
      std::array<uint8_t, 4096> buffer;
      for (;;) {
         size_t n = fread(buffer.data(), 1, buffer.size(), inFile);
         cheat_content.append((const char *)buffer.data(), n);
         if (n < buffer.size()) {
            break;
         }
      }
      fclose(inFile);
   }
   std::string existing_cheats=ReplaceAll(cheat_content, std::string("\n_C"), std::string("|"));
   SplitString(existing_cheats, '|', cheats);

   // Generate Cheat String
   std::stringstream cheat("");
   cheat << (enabled ? "1 " : "0 ") << index << std::endl;
   std::string code_str(code);
   std::vector<std::string> codes;
   code_str=ReplaceAll(code_str, std::string(" "), std::string("+"));
   SplitString(code_str, '+', codes);
   int part=0;
   for (int i=0; i < codes.size(); i++) {
      if (codes[i].size() <= 2) {
         // _L _M ..etc
         // Assume _L
      } else if (part == 0) {
         cheat << "_L " << codes[i] << " ";
         part++;
      } else {
         cheat << codes[i] << std::endl;
         part=0;
      }
   }

   // Add or Replace the Cheat
   if (cheats.empty()) {
      cheats.emplace_back();
   }
   if (index + 1 < cheats.size()) {
      cheats[index + 1]=cheat.str();
   } else {
      cheats.push_back(cheat.str());
   }

   // Output cheats to cheat file
   FILE *outFile = File::OpenCFile(file, "wb");
   if (outFile != nullptr) {
      fprintf(outFile, "_S %s\n", g_paramSFO.GetDiscID().c_str());
      // The first split field is the header, so cheat index 0 starts at field 1.
      for (size_t i = 1; i < cheats.size(); ++i) {
         fprintf(outFile, "_C%s\n", cheats[i].c_str());
      }
      fclose(outFile);
   }

   g_Config.bReloadCheats = true;

   // Parse and Run the Cheats
   cheatEngine->ParseCheats();
   if (cheatEngine->HasCheats()) {
      cheatEngine->Run();
   }
}

int64_t System_GetPropertyInt(SystemProperty prop) {
   switch (prop) {
      case SYSPROP_DEVICE_TYPE:
         return Libretro::VRRequested() && g_Config.iGPUBackend == (int)GPUBackend::VULKAN ? DEVICE_TYPE_VR : DEVICE_TYPE_DESKTOP;
      case SYSPROP_AUDIO_SAMPLE_RATE:
         return SAMPLERATE;
#if PPSSPP_PLATFORM(ANDROID)
      case SYSPROP_SYSTEMVERSION: {
         char sdk[PROP_VALUE_MAX] = {0};
         if (__system_property_get("ro.build.version.sdk", sdk) != 0) {
            return atoi(sdk);
         }
         return -1;
      }
#endif
      default:
         break;
   }

   return -1;
}

float System_GetPropertyFloat(SystemProperty prop) {
   switch (prop) {
      case SYSPROP_DISPLAY_REFRESH_RATE:
         return 60.0f / 1.001f;
      case SYSPROP_DISPLAY_SAFE_INSET_LEFT:
      case SYSPROP_DISPLAY_SAFE_INSET_RIGHT:
      case SYSPROP_DISPLAY_SAFE_INSET_TOP:
      case SYSPROP_DISPLAY_SAFE_INSET_BOTTOM:
         return 0.0f;
      default:
         break;
   }

   return -1;
}

bool System_GetPropertyBool(SystemProperty prop) {
   switch (prop) {
   case SYSPROP_CAN_JIT:
#if PPSSPP_PLATFORM(IOS)
      bool can_jit;
      return (environ_cb(RETRO_ENVIRONMENT_GET_JIT_CAPABLE, &can_jit) && can_jit);
#elif defined(__SWITCH2__)
      return Switch2JitAvailable();
#else
      return true;
#endif
   case SYSPROP_ENOUGH_RAM_FOR_FULL_ISO:
#ifdef LIBRETRO_CAN_CACHE_ISO_IN_RAM
      return true;
#else
      return false;
#endif
   default:
      return false;
   }
}

std::string System_GetProperty(SystemProperty prop) { return ""; }
std::vector<std::string> System_GetPropertyStringVec(SystemProperty prop) { return std::vector<std::string>(); }

void System_Notify(SystemNotification notification) {
   switch (notification) {
   default:
      break;
   }
}
bool System_MakeRequest(SystemRequestType type, int requestId, const std::string &param1, const std::string &param2, int64_t param3, int64_t param4) { return false; }
void System_PostUIMessage(UIMessage message, std::string_view param) {}
void System_RunOnMainThread(std::function<void()>) {}
void NativeFrame(GraphicsContext *graphicsContext) {}
void NativeResized() {}
void System_Toast(std::string_view str) {}
void System_LaunchUrl(LaunchUrlType urlType, std::string_view url) {}
void System_AskForPermission(SystemPermission permission) {}
PermissionStatus System_GetPermissionStatus(SystemPermission permission) { return PERMISSION_STATUS_GRANTED; }

inline int16_t Clamp16(int32_t sample) {
   if (sample < -32767) return -32767;
   if (sample > 32767) return 32767;
   return sample;
}

void System_AudioPushSamples(const int32_t *audio, int numSamples, float volume) {
   // We ignore volume here, because it's handled by libretro presumably.

   if (!audio || numSamples <= 0)
      return;

   std::lock_guard<std::mutex> lock(output_audio_buffer_mutex);

   int32_t values = numSamples * 2; // stereo
   if (output_audio_buffer.capacity - output_audio_buffer.size < values) {
      if (!ensure_output_audio_buffer_capacity((int32_t)((output_audio_buffer.capacity + values) * 1.5f)))
         return;
   }

   // Convert straight into the output buffer.
   int16_t *dst = output_audio_buffer.data + output_audio_buffer.size;
   for (int32_t i = 0; i < values; i++)
      dst[i] = Clamp16(audio[i]);
   output_audio_buffer.size += values;
}

void System_AudioGetDebugStats(char *buf, size_t bufSize) { if (buf) buf[0] = '\0'; }
void System_AudioClear() {}
#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(IOS)
bool System_AudioRecordingIsAvailable() { return false; }
#endif
// Stub for now.
std::vector<std::string> System_GetCameraDeviceList() { return std::vector<std::string>(); }

// TODO: To avoid having to define these here, these should probably be turned into system "requests".
bool NativeSaveSecret(std::string_view nameOfSecret, std::string_view data) { return false; }
std::string NativeLoadSecret(std::string_view nameOfSecret) {
   return "";
}
