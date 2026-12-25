# PPSSPP Agent instructions

These rules apply to this repository by default.

Ignore the folder ai_instructions in the root directory, it's old stuff from contributors.

## Detailed guides

The rules below are the short version. These docs hold the detail, look them up when the task calls
for it:

| Doc | When you need it |
|---|---|
| [docs/building.md](docs/building.md) | Build commands for every target (VS/MSBuild, CMake, UWP, legacy Android NDK, libretro), unit tests, pspautotests |
| [docs/android-device-testing.md](docs/android-device-testing.md) | Running a build on a real Android device or a Quest over adb: installing the build you think you are, forcing activity recreates, measuring retained activities, VR, running the C++ unit tests on a device (`Tools/android_unittest.py`), starting the app with options (`Tools/android_run.py`), the storage tests that exercise content URIs in the app (`Tools/android_storage_test.py`), and timing or profiling a game with headless on a device without copying the game to it (a savestate alone, or `Tools/serve_games.py` over `adb reverse`) |
| [docs/ios-device-testing.md](docs/ios-device-testing.md) | Running a build on a real iPhone or iPad: `devicectl` on iOS 17+, and on iOS 15/16 (the A8X iPad Air 2, the oldest Metal GPU) registering the device, stale provisioning profiles, installing with `ideviceinstaller`, and finding why the app crashed at startup from the system log and its `.ips` crash report |
| [docs/switch.md](docs/switch.md) | Building for the Nintendo Switch: the libretro core and the standalone SDL3 `.nro`, in devkitPro's Docker image |
| [docs/android-todo.md](docs/android-todo.md) | Known Android Java issues found in reviews and not fixed yet - check before reviewing or changing that code |
| [docs/debugging.md](docs/debugging.md) | Driving the WebSocket debugger and PPSSPPHeadless from a script, measuring a commercial game with headless, comparing binaries' speed (`Tools/headless_bench.py`), finding a game's hot JIT blocks (`--jit-profile`), timing the JIT compiler and checking a change to it leaves the IR and code alone (`--jit-bench`), finding what makes frames stall (`--profile-log`, `Tools/profile_report.py`), breakpoint reliability per CPU backend, debugging a game that works on hardware, finding and hashing a game function (like its own `memcpy`) for `ReplaceTables` when hardware backends miss CPU writes to VRAM |
| [docs/DebuggerThreading.md](docs/DebuggerThreading.md) | `Core_RunOnCPUThread` / `g_frameMutex` / shutdown-lock rules - required reading before touching debugger code |
| [docs/HLEModules.md](docs/HLEModules.md) | Adding an HLE module or function, and the seven build files a new source file goes in |
| [docs/translations.md](docs/translations.md) | Translating UI strings with Tools/langtool |
| [docs/pspautotests.md](docs/pspautotests.md) | Workflow for improving PPSSPP using pspautotests, and running the tests that need the real firmware modules (`--disable-hle`, a firmware memstick) |
| [docs/pspautotests-hardware.md](docs/pspautotests-hardware.md) | Writing a new pspautotest, and running it on a real PSP over PSPLink to record its `.expected` |
| [docs/adhoc-multiplayer-testing.md](docs/adhoc-multiplayer-testing.md) | Playing a game's ad hoc multiplayer with several headless instances (`Tools/adhoc_session.py`), with and without the relay, and simulating network delay, jitter and loss |
| [docs/frametest.md](docs/frametest.md) | Framedump rendering tests, and replaying a dump on a real PSP |
| [docs/sceGe.md](docs/sceGe.md) | How the firmware queues display lists, what SIGNAL and FINISH interrupts do and in which order, and how `ProcessDLQueue()` keeps that order |
| [docs/sceAudio.md](docs/sceAudio.md) | How the audio output calls block, how deep they buffer, and what each error means |
| [docs/WebSocketDebugger.md](docs/WebSocketDebugger.md) | WebSocket debugger protocol reference |
| [docs/reverse-engineering.md](docs/reverse-engineering.md) | Disassembling a firmware PRX with `--re-module`, to find out what the hardware actually does |
| [docs/adhoc-packet-decryption.md](docs/adhoc-packet-decryption.md) | Decrypting a sniffed capture of real-PSP ad hoc traffic (`Tools/adhoc_decrypt.py`, `adhoc_recover.c`) to compare hardware framing against PPSSPP's HLE-level ad hoc |
| [docs/command-line.md](docs/command-line.md) | Adding a command-line option - the `g_autoParams` table, per-mode options, `ApplyToConfig()` |
| [docs/patching-files.md](docs/patching-files.md) | Editing files from a script without wrecking the diff: line endings, and heredoc backslash escaping |
| [docs/VSHBootInvestigation.md](docs/VSHBootInvestigation.md) | Booting the PSP's Visual Shell with `--vsh` against a real firmware dump |
| [docs/POPS.md](docs/POPS.md) | PS1 EBOOTs: how the firmware's POPS manager and emulator are booted, and what's patched in them |
| [docs/PsarFileFormat.md](docs/PsarFileFormat.md) | The PSAR archive inside a firmware updater - the format `Core/Util/PSARUnpack.cpp` walks |
| [docs/pkg_notes.md](docs/pkg_notes.md) | The NPDRM `.pkg` format PSP game updates ship in, and how PPSSPP installs them |
| [docs/cpu-equivalence.md](docs/cpu-equivalence.md) | Making the CPU cores agree bit for bit on every host: the `CPUEquivalence` fuzzer, what it found, and the differences still open (several waiting on a hardware test) |
| [docs/dnas-patches.md](docs/dnas-patches.md) | Game patches installed on a real PSP (Killzone: Liberation's DLC): installing one over PSPLink, and the Fuse-ID-keyed PGD and type 3 PRX that `sceKernelLoadModuleDNAS` decrypts |
| [docs/kernel-hle-review.md](docs/kernel-hle-review.md) | Findings from a review pass over `Core/HLE/sceKernel*.cpp`, and what was verified clean |
| [docs/gpu-driver-bugs.md](docs/gpu-driver-bugs.md) | The GPU driver bug flags set with no driver or hardware cutoff, checking whether a newer GPU still needs one (`--ignore-gpu-bugs`), the test devices, and known driver problems we chose not to work around |
| [docs/gpu-performance.md](docs/gpu-performance.md) | What GPU choices cost on phones, measured: passes and copies, framebuffer fetch, shader depal against a separate pass, shader blending, depth writes, centroid, what made no difference, and how to measure it. Read before changing one of these for speed, and add what you find |
| [docs/shader-compilation.md](docs/shader-compilation.md) | Shader/pipeline compile stutter: where the time goes on MoltenVK (Metal's MSL compile, not glslang), the caches involved, how game-specific shaders are, and how to measure a cold start |
| [docs/metal-backend.md](docs/metal-backend.md) | The Metal backend: shader translation, the render manager (recording, replay, pass merging), programmable blending, how it was tested against Vulkan, and what isn't done |
| [docs/lag-sync.md](docs/lag-sync.md) | How lag sync ("Force real clock sync") paces emulation every millisecond and falls back to bursting, and how to benchmark it on a platform (speed near the host's limit, CPU cost, sleep lateness) |
| [docs/async-savestates.md](docs/async-savestates.md) | How savestate compression and file I/O run on a worker thread: the save/load/rewind pipelines, ordering, memory rules, what stays synchronous, and testing slots with the `game.state.*` debugger commands |
| [docs/render-manager-unification.md](docs/render-manager-unification.md) | The plan for one render manager interface across backends, thin3d on top of it, pipelines owned by the render managers, GL's uniform-cracking corner, and later game draws through it with a shared command list that frame effects (SSAO, inserted passes, frame interpolation) can edit |

## General instructions

1. Keep style changes minimal unless requested. Follow existing code patterns and conventions.
2. Keep cross-platform parity in mind when changing shared code. See below for more multiplatform tips
3. **Commit freely, push only when asked.** Once a change is done and tested, commit it on its
   branch without waiting to be told. Never `git push` (to any remote) without the user's explicit
   approval. The exception is a useful new or re-recorded test in `pspautotests`, which goes
   straight to its `master` without asking (see [docs/pspautotests-hardware.md](docs/pspautotests-hardware.md#committing)).
4. **Don't write code on `master`.** When asked to make a code change while on `master`, create an
   appropriately named branch first (`git checkout -b some-descriptive-name`) and do the work there.
   If you're already on a topic branch, just keep working on it.
5. **Never assume a file's line endings - preserve whatever is on disk.** Which ending a file has
   depends on where it was checked out: on Windows everything is auto-checked-out as CRLF, while a
   Linux checkout leaves files as they are stored, so the same file (`.vcxproj`, `.vcxproj.filters`,
   `android/jni/Android.mk`, `libretro/Makefile.common`, this file, much of the source) is CRLF in one
   working copy and LF in another. Don't hardcode either, and don't "fix" a file's endings to match
   what a doc claims. If you patch one with a script, read *and* write with `newline=''`, which keeps
   whatever was there; reading with Python's default universal-newline translation and writing with
   `newline=''` silently converts the whole file, turning a two-line addition into a 5000-line diff.
   Check `git diff --stat` before committing - a whole-file rewrite is obvious there and invisible in
   the editor. Prefer the Edit tool, which does exact string replacement and can't do this.

   **Don't verify this with `grep -c $'\r$'`** - Git Bash's grep normalises line endings, so it counts
   a bare-LF line as having a CR and reports any file as clean. The opposite mistake to a whole-file
   rewrite is inserting a handful of LF lines into a CRLF file (a Python `"""..."""` block written with
   `newline=''` does exactly this), and that shows in `--stat` only as the lines you meant to add. Check
   the bytes instead, e.g. `python -c "d=open(F,'rb').read(); print(d.count(b'\r\n'), d.count(b'\n'))"`,
   and treat git's "LF will be replaced by CRLF the next time Git touches it" as the warning it is
   rather than autocrlf noise.
6. **On Windows, never put a backslash in a heredoc.** Not in a search string, a replacement, a regex
   or a bytes literal; not even with a quoted delimiter (`<<'PY'`). The Bash tool passes the command
   to Git Bash as a `bash -c` argument, and the MSYS runtime turns every `\\` into `\` before bash
   parses it (single quotes don't help either), so the script that runs is not the one you wrote. No
   error, just a patch that quietly did nothing. Use the Edit tool, or Write the script to a file and
   run `python file.py`, which is not affected. A hook in `.claude/settings.json` refuses such
   commands. Details: [docs/patching-files.md](docs/patching-files.md).
   Details and the other two failure shapes: [docs/patching-files.md](docs/patching-files.md).

7. **NEVER run more than one PSP hardware operation at a time.** There is one PSP. Every
   `gentest.py`, `pspsh` or other PSPLink call gets its own message, containing that one tool call
   and nothing else, and the next one starts only after the previous one has returned. Never put two
   of them in the same message as parallel tool calls, never background one and start another, and
   never loop over tests in one shell command. Re-recording a directory means one test, wait,
   the next test. Concurrent runs collide in PSPLink and `host0:`: they time out, their results are
   garbage, and the PSP wedges until someone resets it by hand. This has happened repeatedly; there
   is no case where it is acceptable.
8. **Update submodules when you start working.** Run `git submodule update --init --recursive`
   before anything else, and again after switching or rebasing branches, so that builds and tests
   use the submodule commits the branch records.
9. **Pin every dependency.** CI container images go by digest, GitHub Actions and fetched sources
   by commit or tag, and tools and packages by exact version. Something published only as
   `:latest` changes under us (the Switch 2 libretro image did, on 2026-12-07, and broke the
   build). Move a pin on purpose, after a build against the new version. System libraries on Linux
   (SDL3 and the like) are fine unpinned. Where a pin would do more harm than good (a published
   image that should get security updates, say), leave it unpinned with a comment saying why.

## Core Safety Checks

1. For HLE, CPU, GPU, timing, threading, and memory changes, call out regression risks explicitly.
2. Consider savestate compatibility when changing serialized state.
3. **Never insert an entry into the middle of an `HLEFunction` array.** A savestate stores the
   syscall opcode, which encodes the entry's *index* in that array - so inserting anywhere but the
   end silently repoints every later entry, and old savestates start calling the wrong function.
   This applies to adding a *single* function to an *existing* module, which is when it is easiest
   to forget: put it last in the array even when alphabetical or NID order would put it elsewhere,
   and even when the array is otherwise tidily sorted. The same rule governs the order of
   `Register_*()` calls in `Core/HLE/HLETables.cpp` - new modules go at the very end.
4. **Changing a shader cache key means bumping the cache version, in the OpenGL, Vulkan and Metal
   caches** (one shared `SHADER_CACHE_VERSION` in `GPU/Common/ShaderCommon.h`). Their
   on-disk caches store raw key bits with nothing to tell an old layout from a new one. OpenGL
   stores `VShaderID`/`FShaderID`, and Vulkan and Metal store those plus their pipeline keys (the
   raster state key and the decoded vertex format ID). So adding, removing, moving or reinterpreting any
   of those bits needs the bump, or an old cache precompiles shaders for keys that now mean
   something else, including combinations the generators assert on. D3D11 doesn't store shader IDs
   on disk. Keys that only live in memory, like `SamplerCacheKey`, don't need a bump.
5. **"As on hardware" needs a hardware test behind it.** A commit message or comment that says the
   PSP does something names the pspautotests test that shows it, recorded before the change. And the
   test has to reach the code path the change is about: when the HLE code handles the same call
   differently by dialog type, mode or size, cover each of those. A dialog fix once claimed
   hardware behaviour that the test recorded an hour later contradicted, and the test ran a message
   dialog, which took a different branch from the savedata dialog that then hung Freak Out.

## Build and validation

- Linux/Mac: `./b.sh --debug` for a full configure+build; after that, `cd build ; make -j32; cd ..`.
- Windows: always build through `Windows/PPSSPP.sln`, even if a stray CMake-generated `build/` directory
  exists at the repo root. Drive it with `MSBuild.exe` (found via `vswhere.exe`) rather than the GUI:

```powershell
$installPath = & "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$msbuild = "$installPath\MSBuild\Current\Bin\MSBuild.exe"
& $msbuild "Windows\PPSSPP.sln" /t:UnitTest /p:Configuration=Debug /p:Platform=<platform> /m
```

- **`<platform>` is whatever the machine is - look it up, don't assume.** It is `ARM64` or `x64`, and
  the build lands in `Windows\<platform>\<configuration>\` to match, so building one and running the
  other is easy to do without noticing. On Windows-on-ARM an x64 build runs anyway, under emulation,
  which is what makes it easy to miss: it works, but it is slower than the native build, it is not
  the code ARM users get, and any benchmark from it measures the emulator. Get the host from
  `python -c "import platform; print(platform.machine())"`, not `$PROCESSOR_ARCHITECTURE`, which
  describes the *shell* and says `AMD64` from an emulated one. The binaries say which they are too -
  `UnitTest.exe` prints an `ABI:` line at startup.
- Kill leftover `PPSSPPHeadless.exe`/`PPSSPP*.exe` instances before building - one holding the exe makes
  the link fail with `LNK1168`, which looks like a build problem and isn't.
- **A stale binary lies consistently.** After a `git stash` cycle that touched a header, do a
  `/t:Rebuild`; when bisecting a behavioural change, confirm the binary actually changed before you
  believe the result.
- **If a savestate fails to load, first suspect the branch, not the loader.** Either your branch is
  behind the build that made the state (rebase it on `origin/master` and rebuild), or the state was
  made on a branch that hasn't been merged yet. Only once you've ruled out both is it a savestate
  compatibility bug.

UWP, the legacy Android NDK build and the libretro core have their own build systems.

## Testing

After a chunk of work (not after every edit), run both suites:

- C++ unit tests: build the `UnitTest` project and run `Windows/<platform>/Debug/UnitTest.exe all`
  (Linux/Mac: configure with `-DUNITTEST=ON`, run `build/PPSSPPUnitTest all`). Tests are listed in
  `availableTests` in `unittest/UnitTest.cpp`; pass names instead of `all` to run a subset.
- pspautotests (HLE coverage) - run them **exactly the way CI does**:

```bash
python test.py -g --graphics=software
```

  **The `-g` matters**: without it you also get `tests_next`, the expected-to-fail to-do list, and
  around a hundred failures that mean nothing is wrong. The only meaningful result is `0 tests failed`.
  (The debug-CRT "Detected memory leaks!" dump after the summary line is normal, not a failure.)

When the thing under test is a commercial game rather than a suite, headless needs `--log` before it prints
anything (to stderr). On Windows it defaults its memory stick to `<exe dir>/memstick` rather than the app's
(on Mac and Linux it uses the app's default), so the firmware you installed in the app may not be there.
`test.py` and `frametests.py` pass `<exe dir>/memstick` everywhere. Pass `--memstick=<the app's memstick>` for any run that is
meant to exercise a real firmware module. Without it, a library whose HLE the config has disabled has
nothing left to resolve against, and the game does not fall back to our HLE - it gets unresolved imports and
dies. The tell is a single line early on, `sceMpeg HLE is disabled, but flash0:/kd/mpeg.prx isn't in the
firmware and the game didn't bring its own`, followed by a run that logs happily for its whole timeout with
zero `sceDisplaySetFramebuf` calls and a handful of cached textures. Count flips before concluding anything
about a game's behaviour. A run configured
differently from what you asked for, or one that never reached the code, produces the same all-zero counts as
a clean one, so assert the exit code and a positive "we got here" counter before believing any error count.
The traps in full: [docs/debugging.md](docs/debugging.md).

Unresolved-import errors early in a game run, for `scePsmfPlayer` in particular, are expected and not a
problem: many games ship libpsmfplayer (and similar libraries) on the disc, and the imports resolve when the
game loads the module. Don't change the setup (dropping `--memstick`, turning HLE back on) to make them go
away; a run should be as close to a real one as possible, with firmware modules running as LLE.

Keep game runs short and fast, so nobody has to watch them: always pass `--timeout-wall=30` (alongside any
`--timeout-emulated`) unless there's a real reason for longer, use `--graphics=vulkan` rather than
`--graphics=software` (if Vulkan doesn't work in headless, fix that), prefer a Release build, and leave out
debug-level `--log` unless you need it. Each of those can cost an order of magnitude: Outrun loading a state
took minutes with a Debug build, software rendering and a 300MB log, and about a second without them. To
check that a game renders, `--screenshot-save=FILE.png` beats grepping the log. (pspautotests through
`test.py` are different: they have their own per-test timeouts and use `--graphics=software` like CI.)

Testing on a real Android device has its own traps, the worst of which is silent: `adb install -r`
of a shorter branch over a longer one fails with `INSTALL_FAILED_VERSION_DOWNGRADE`, because
`versionCode` is the commit count. The device keeps running the old build and every measurement after
that describes the wrong binary. Use `adb install -r -d`, don't swallow the install output, and check
`adb shell dumpsys package org.ppsspp.ppsspp | grep versionName` afterwards. See
[docs/android-device-testing.md](docs/android-device-testing.md).

New unit tests are added to `availableTests`; large ones go in their own file in `unittest/`, which has
to be listed in **three** build files, not two: `CMakeLists.txt`, `unittest/UnitTests.vcxproj` (and its
`.filters`), and `android/jni/Android.mk`, which builds a unit test executable of its own. Miss the last
one and it builds everywhere you can easily try it, and fails on Android CI.

## Multiplatform considerations

The emulator has multiple platform-specific entry points. Some of these will be merged or removed in the future, but are all
still there. To verify that a change works, technically we need to compile for all these systems, but in practice we'll
just compile locally and test the platform we are currently on, and let CI handle the cross platform considerations.

System_-prefixed wrapper functions implement kind of a platform wrapper for some functionality, and are implemented in
the following list of files for each system. If we change one, we need to change them all.

Windows/main.cpp
ios/main.cpp
SDL/SDLMain.cpp
UWP/PPSSPP_UWPMain.cpp
android/jni/app-android.cpp
libretro/libretro.cpp

**Attach threads to JNI if they do anything Android-related.** Any thread, in shared code too, that does file I/O
(paths can be content URIs), calls a `System_` function or uses an Android system API like AAudio needs an
`AndroidJNIThreadContext` right after `SetCurrentThreadName()`, declared before any locks or objects whose
destructors might need it. It does nothing on other platforms. It's needed even without JNI calls of our own: on
Android 8.1, closing an AAudio stream on a thread that wasn't attached crashed inside the system's binder code. The
same goes for callbacks on threads that a library like Oboe creates, if they open or close things.

**Never include `Common/GPU/Vulkan/VulkanLoader.h` directly from `UI/`.** On Linux the Vulkan headers
bring in X11, whose definitions (`Screen` among them) break `Common/UI/Screen.h`. Windows and Android
builds don't show it, so it only fails on CI. The same goes for including UI headers (`View.h`, `Screen.h`) in a
file that has the Vulkan ones. Put what UI code needs in a header without Vulkan includes, like
`Common/GPU/Vulkan/VulkanDriverVars.h`, or pass the value in from the UI side.

## Reverse-engineering the firmware

When a question about hardware behaviour can't be settled from the docs or from JPCSP - what a field in
a codec context means, what a library returns when a buffer runs dry - read the firmware.
`PPSSPPHeadless --re-module flash0:/kd/libmp3.prx --re-out DIR` loads one PRX standalone and writes an
annotated disassembly, the export/import tables with NIDs resolved, and a call graph. It needs a
firmware dump (`--memstick` pointing at one; `--unpack-updater` can produce one).

Two things to know before trusting what you read there:

- **Don't infer a function's arity from the registers it reads.** MIPS code routinely leaves an
  argument untouched for a callee to pick up, so a function that reads only `a0` may well take
  three. The per-function register evidence block flags this as `FORWARDED`; follow the callees.
- **Record how you know.** A comment saying which module and function a fact came from is worth
  more than the fact alone, since the next person can re-derive it. Behavioural findings belong
  in the tree; bulk transcriptions of Sony's code do not.

## Command-line parsing

All command-line parsing for both the main app and headless builds belongs in `Core/CmdLine.cpp` /
`Core/CmdLine.h` (`CommandLineOptions`), not in the platform entry points (`Windows/main.cpp`,
`headless/Headless.cpp`, `UI/NativeApp.cpp`, etc.). Don't re-parse `argv` manually in those files - add
a field to `CommandLineOptions`, and push it into `g_Config` from `ApplyToConfig()` so every platform
gets it for free. How to declare one: [docs/command-line.md](docs/command-line.md).

## File formats, codecs, and other format handlers

Before implementing any file format handler, decompressor, codec, or similar from scratch, search the
codebase first - PPSSPP already has implementations of many formats (CSO, LZRC, zlib-based loaders, ISO
handlers, PBP, SevenZip, etc.), possibly in several places. Reuse or extend an existing one instead of
writing a new one (e.g. there is an LZRC decompressor in Core/FileSystems/tlzrc.cpp).

For string sanitation, we already have SanitizeString in StringUtils.cpp - add new modes if needed.

## Framedump rendering tests (frametests)

`frametests.py` replays GE frame dumps (`.ppdmp`) through PPSSPPHeadless and compares the output against
reference images, with a JSON config per test set. Consider running these when changing rendering code.

Note: `headless/Compare.cpp` reads back framebuffers top-down; the flip to bottom-up is only applied when
writing BMPs (and when reading BMP references). `TranslateDebugBufferToCompare` also exists as a copy in
`libretro/LibretroGraphicsContext.cpp` - keep the two in sync.

## Adding HLE modules

HLE module implementations live in `Core/HLE/sce<ModuleName>.cpp` / `.h`, as a `const HLEFunction
<name>[]` table registered via `RegisterHLEModule()`. Both the function table and the `Register_*()`
calls are append-only - see Core Safety Checks above, which is what breaks old savestates silently
if ignored. A kernel/driver function whose NID differs between firmware versions gets one entry
(the 6.60 NID) plus a row in `hleKernelNids` in `HLETables.cpp`, never one duplicate entry per NID.

Also: a new `.cpp`/`.c` file has to be added to **seven** build files (CMake, Core.vcxproj + filters,
the two UWP projects, `android/jni/Android.mk`, `libretro/Makefile.common`); headers to the first five.
Full details, the format-string legend and the UWP build command are in
[docs/HLEModules.md](docs/HLEModules.md).

## Translated UI strings (assets/lang)

**When implementing new UI, translations come last, in their own commit after everything else is
done.** Write the English strings, get the feature built and working, commit that - then stop and ask
the user to check the English wording before translating anything.

Don't hand-edit the ~47 language files, and don't run langtool's own AI commands either - do the
translating yourself and let `Tools/langtool` do the file surgery. The workflow is in
[docs/translations.md](docs/translations.md).

## Debugging

PPSSPP has a JSON/WebSocket debugger and automation API (read/write memory, breakpoints, stepping, GPU
state, input injection, log tailing), served at `/debugger` on the Remote ISO port and enabled with
`--debugger=PORT` on both the application and headless builds. `Tools/wsdbg/` is a CLI client for it.

Read [docs/WebSocketDebugger.md](docs/WebSocketDebugger.md) before changing the interface, and update
it when you add a command.

- Breakpoints are most reliable on the interpreter (`--cpu=interpreter`): under the JITs, memory breakpoints only work
  for constant addresses and register breakpoints never trip at all.
- **Debugger code that runs off the CPU thread has a lock order that has deadlocked for real** -
  `Core_RunOnCPUThread()` for mutations, `g_frameMutex` for hot reads. Read
  [docs/DebuggerThreading.md](docs/DebuggerThreading.md) before touching it.

## Commit message style

Keep commit messages focused, not overly long (although sometimes it's motivated if a single commit
is super complex). Do not report things like 100/100 tests passed - that's a given, if tests break
you aren't supposed to make a commit.

**Be clear rather than clever**, in titles, commit bodies and PR descriptions alike. Prefer the plain
word over the elegant one, say directly what was wrong and what changed, and don't make the reader
decode a turn of phrase. A commit or PR title names the function or subsystem and the concrete
situation that changes, with a plain verb: "Adhoc: Fix the length PtpSend reports after WOULD_BLOCK,
TIMEOUT and DISCONNECTED", not a sentence about behaviour like "Adhoc: A PTP send that doesn't send
everything says how much it did". The reader should know what changed from the title alone; the
explanation goes in the body.

When a commit fixes a GitHub issue, the title comes first as usual, then a blank line, then
`- Fixes #N` as the first line of the body, then a blank line and the rest of the summary:

```
GE: Nest CALLs only two deep, like the hardware

- Fixes #7395

The GE has two return address registers, ...
```

The blank line after the title matters: without it, git and GitHub treat both lines as the title.
GitHub shows a reference that stands alone in a list item with the issue's title, so the PR
(which takes its description from the commit) shows what is being fixed, and the keyword closes the
issue on merge. Don't repeat the number in the body.

A `Co-Authored-By:` trailer is fine, and gets a blank line before it.

## Making pull requests

Only make pull requests from your branches if the user requests it.

Prefix your PR messages with this: "### Claude says".

## Code style

4-wide tabs, not spaces.

Instead of:

`printf("%.*s", (int)part.size(), part.data());`

we have a macro:

`printf("%.*s", STR_VIEW(part));`

Style example:

```cpp
class MyClass {
public:
  MyClass(int memberVar) : memberVar_(memberVar) {}
  int MemberFunc() const {
    int localVar = 0;
  }

private:
  int memberVar_;
  int initializedMemberVar_ = 0;
}
```

But generally follow the surrounding style. Braces are preferred on the same line. Braces are always used even when they could be omitted due the inner part being just a single line.

If a large `else {}` block can be avoided with an early return when writing new code, do that
instead. Don't wrap existing code in a new `else` and reindent it, either - it makes the diff
much bigger than the change.

### Comments

Keep comments tight. Say the thing once; don't restate what the code already shows, and don't
allude to a previous, now-corrected version ("eight addresses and nothing else" - the "and nothing
else" only makes sense against the old wrong layout, which is history). Cut filler like "the two
are the same shape" down to "(the same shape)".

Avoid AI clichés like "not this, but that".

For a parenthetical aside, prefer parentheses over a pair of spaced dashes: write "the audio thread
that paces playback", or "the audio thread (which paces playback)", not "the audio thread - which
paces playback -". A single trailing dash to tack on an example is fine.

We've been inconsistent with copyright notices, but for new files, have the year at 2012, and add the "This program is free software..." as in other files.

`// Copyright (c) 2012- PPSSPP Project.`
