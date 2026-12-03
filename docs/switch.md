# Nintendo Switch (libnx) builds

There are two Switch builds, both homebrew built with devkitPro's open toolchain:

- **The libretro core**, `make platform=libnx` in `libretro/`. CI builds it (`build_libretro_switch`
  in `.github/workflows/build.yml`), and the libretro buildbot ships it.
- **The standalone app**, `PPSSPPSDL.nro`, built with CMake and `-DUSE_LIBNX=ON`. It runs on SDL3.

Both render with desktop OpenGL through switch-mesa. There's no GLEW on the Switch: the GL entry
points are declared in `Common/GPU/OpenGL/GLSwitch.h` and resolved with `eglGetProcAddress` (or
`SDL_GL_GetProcAddress`) by `ResolveSwitchGLSymbols()`. Vulkan isn't available.

## The toolchain

Use devkitPro's Docker image. It has devkitA64, libnx, the CMake toolchain file and the Switch
portlibs:

```bash
docker pull devkitpro/devkita64
```

devkitPro's own package servers (`pkg.devkitpro.org`, `apt.devkitpro.org`) may answer scripted
downloads with a Cloudflare 403, and Docker Hub doesn't. On Windows, run all of this in WSL, with the
build directories on the WSL filesystem rather than under `/mnt/c`.

## SDL3

devkitPro only packages SDL2 for the Switch, so the standalone build needs an SDL3 port built
separately. Use p-sam's:

```bash
git clone -b switch-sdl-3.4.12-audout https://github.com/p-sam/SDL SDL-switch
docker run --rm -v "$PWD":/work -u $(id -u):$(id -g) devkitpro/devkita64 bash -c '
  cmake -S /work/SDL-switch -B /work/build-sdl -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/work/prefix \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF &&
  cmake --build /work/build-sdl -j$(nproc) && cmake --install /work/build-sdl'
```

Its configure summary should list `switch` among the video, audio and joystick drivers.

The port needs three fixes before touch and audio work:

- In `src/video/switch/SDL_switchtouch.c`, the `found = false;` inside both finger-matching loops
  should be `found = true;`, and the two `SDL_SendTouch()` calls should pass `SDL_EVENT_FINGER_DOWN`
  and `SDL_EVENT_FINGER_UP` where they pass `false` (SDL2 took a "down" bool there, SDL3 takes the
  event type). Without them no finger-down ever arrives, and every held finger gets a finger-up on
  every poll.
- In `src/audio/switch/SDL_switchaudio.c`, `SWITCHAUDIO_OpenDevice()` sets the sample format from
  audout but not the rate or channel count. Set `device->spec.freq = audoutGetSampleRate();` and
  `device->spec.channels = audoutGetChannelCount();` before `SDL_UpdatedAudioDeviceFormat()`.
  Without that SDL doesn't resample, and PPSSPP's 44.1 kHz audio plays at audout's 48 kHz. Its GL
context comes from SDL's generic EGL code, which honours the profile and version PPSSPP asks for.
There's no SDL3_ttf for the Switch, and the UI uses the font atlas without it.

## PPSSPP

With the PPSSPP checkout mounted at `/src`, and `/work/prefix` holding the SDL3 from above:

```bash
docker run --rm -v "$PWD":/work -v /path/to/ppsspp:/src -u $(id -u):$(id -g) devkitpro/devkita64 bash -c '
  cmake -S /src -B /work/build-ppsspp -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/work/prefix -DUSE_LIBNX=ON &&
  make -C /work/build-ppsspp -j$(nproc) PPSSPPSDL_nro'
```

That makes `PPSSPPSDL.nro`. FFmpeg is the bundled one (`ext/ffmpeg-build`). Its `config.h` has a
`__SWITCH__` case for what newlib and libnx don't have.

## Running it

Copy `PPSSPPSDL.nro` to `/switch/ppsspp/` on the SD card, and the repository's `assets` folder to
`/switch/ppsspp/assets`. Configuration and the memory stick live under `/switch/ppsspp/` too.

Without an nxlink host to send its log to, the app logs through `svcOutputDebugString`.

There's no HTTPS: naett would load libcurl with `dlopen`, which the Switch doesn't have. Plain HTTP
works (the homebrew store, for one).

### In Ryujinx

Without Switch hardware, Ryujinx (the Ryubing continuation) runs the `.nro` with no keys or firmware.
It complains about the missing `prod.keys` at startup; dismiss that, then use **File → Load
Application from File** (passing the `.nro` on the command line doesn't get past the warning). Its
SD card is `%APPDATA%\Ryujinx\sdcard`, so the assets go in `sdcard\switch\ppsspp\assets`. PPSSPP's
log shows up in Ryujinx's own log (`Logs\` next to `Ryujinx.exe`) as `OutputDebugString` lines.

Ryujinx starts the `.nro` without passing it a handle to its own process, as hbloader does on
hardware, so `MemArenaHorizon.cpp` gets one itself. Guest network access is off by default: turn on
**Options → Settings → Network → Enable guest Internet access**, or every DNS lookup fails.
Rendering problems seen only there may be Ryujinx's, since it emulates the Switch's GPU.
