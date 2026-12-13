# GPU performance: what things cost

Measured costs of the choices the GPU backends make: when to convert a framebuffer in a separate pass, when
to blend in the shader, what a copy costs, and so on. Most of it comes from finding out why 2.0 was slower than
1.20.4 in some games. Add to it when you measure something, including the ideas that turned out to make no
difference, so nobody has to try them again.

Unless it says otherwise, numbers are milliseconds of wall time per displayed frame at 3x resolution, running a
savestate unthrottled in headless with three frames in flight. They are the median of 2 to 5 runs.

**The 1.20.4 columns can't be compared with the others.** Until #23421, `--frame-stats` timed our builds from
before the state loaded and left the last unfinished second's flips out, which made them 5 to 30% slower than
they were. The 1.20.4 builds were timed correctly. Comparisons between two current builds hold.

| Phone | GPU | Good for finding |
|---|---|---|
| POCO F1 | Adreno 630 | |
| Pixel 3a | Adreno 615 | Expensive fragment shaders |
| Nubia Neo (Z2464N) | Mali-G57 | Extra passes and copies, late depth testing |
| moto g54 5G | PowerVR BXM-8-256 | Shader depal |
| Moto G31 | Mali-G52 | OpenGL driver overhead |
| Redmi Note 4 | Adreno 506 | Slow CPU (eight Cortex-A53s), Android 7 |
| Galaxy A21 | PowerVR GE8320 | The EQUAL depth test workaround |

## The short version

- **On these phones, passes and copies are the first thing to look for.** The GPU has to store the tiles of the
  current target and load them again. Every big regression so far except centroid and shader depal was one of these, or
  something waiting for the GPU.
- **Compare the count of passes and copies per frame with the old version before looking at shaders.** It takes
  a minute, and it's the same on every device with the same GPU features.
- **The GPUs disagree.** A change that does nothing on one can be worth a third of the frame on another, so
  measure on at least one Adreno and one Mali.
- **When OpenGL is much slower than Vulkan, look at the render thread's CPU time.** The GL drivers can turn one
  call into a lot of work (`glCopyImageSubData` on Mali, below).

## Passes and copies

**Converting a framebuffer between 16 and 32 bits (reinterpret).** MX vs. ATV Untamed reads its 16-bit screen as
32-bit in 16-pixel strips. We converted the whole buffer back to 16-bit after each one, 15 times a frame, though
only the original had been drawn to. Skipping that (#23395):

| | Vulkan before | after | OpenGL before | after |
|---|---|---|---|---|
| Adreno 630 | 52.9 | 32.4 | 56.8 | 35.3 |
| Adreno 615 | 153.9 | 80.0 | 152.2 | 81.6 |
| Mali-G57 | 124.3 | 69.1 | 137.1 | 82.7 |

**Copying the target for draws that texture from it.** MotorStorm: Arctic Edge scales its frame down in place in
30 strips, with a full copy for each. One shared copy instead (2 a frame rather than 31, #23399):

| | Vulkan before | after | OpenGL before | after |
|---|---|---|---|---|
| Adreno 630 | 61.7 | 52.0 | 66.1 | 55.1 |
| Adreno 615 | 72.2 | 73.6 | 93.0 | 72.5 |
| Mali-G57 | 50.9 | 25.5 | 44.5 | 26.9 |

Copying only the part each strip reads was the first attempt. It made OpenGL on the Mali-G57 much slower (44 to
140 ms): the number of copies mattered there, not their size.

**A readback that blocks makes the GPU's time count in full.** MotorStorm waits for the GPU every frame, so all
the time for those copies went straight into the frame time.

**On Mali in OpenGL, `glCopyImageSubData` is what's slow, not the copy.** It made every pass after it expensive
on the CPU (about 0.35 ms for a pass with one draw), and the render thread waited for the GPU about 10 ms a frame.
That's probably also why more copies were so slow above. `glCopyTexSubImage2D` from the source framebuffer gives
the same pixels without either. Milliseconds per frame after startup, Moto G31 at 1x:

| | `glCopyImageSubData` | `glBlitFramebuffer` | `glCopyTexSubImage2D` |
|---|---|---|---|
| Jak and Daxter: The Lost Frontier (30 copies) | 56.5 | 48 | 24.3 |
| God of War: Chains of Olympus (6 copies) | 36.0 | | 7.6 |

On the Adreno 630 and 506 all three cost the same. Look for this when OpenGL is much slower than Vulkan on a Mali.

**The PowerVR EQUAL depth test workaround copies depth.** The GE8320 gets EQUAL wrong against depth from an
earlier pass, so the shader tests against a copy instead. Making a copy for every draw that tests EQUAL meant 37
copies and passes a frame in Split/Second (about 80 ms at 2x on a Galaxy A21). Depth written in the current pass
doesn't need it, which brought that to 23 ms (#23423).

## Framebuffer fetch (OpenGL ES only)

Reading the target in the shader is cheap in itself. What cost time was what it replaced. With fetch available,
the BlueToAlpha workaround was skipped, so Split/Second's target switched between 4444 and 565, with a copy and a
new pass each time: 80 passes a frame instead of 36, and 22 copies instead of 10. Using BlueToAlpha again (#23398):

| | 1.20.4 | with fetch | with BlueToAlpha |
|---|---|---|---|
| Mali-G57 | 11.2 | 18.0 | 12.1 |
| Adreno 615 | 12.8 | 18.9 | 14.0 |
| PowerVR BXM-8-256 | 10.0 | 14.5 | 11.2 |
| Adreno 630 | 11.5 | 13.6 | 13.3 |

`--disable-gpu-features=framebuffer-fetch` is a quick way to see if fetch is involved. Vulkan doesn't use it here,
and neither does the Mac, so this kind of problem only shows up on a phone in OpenGL.

## Palette lookups on framebuffers (depal)

In the shader, a filtered draw does four texel and four palette lookups per pixel. A separate pass converts each
pixel once, and the hardware filters the result, which is also the GE's order. The pass is only cheap where the
current render pass has no draws yet. Anywhere else it costs a store and load of the target, so there we keep
the lookup in the shader.

The 3rd Birthday, Vulkan:

| | 1.20.4 | in the shader | separate pass |
|---|---|---|---|
| PowerVR BXM-8-256 | 4.6 | 7.7 | 5.1 |
| Adreno 615 | 9.4 | 12.9 | 11.5 |
| Mali-G57 | 9.4 | 9.9 | 7.9 |
| Adreno 630 | 8.5 | 11.2 | 11.3 |

And in OpenGL:

| | 1.20.4 | in the shader | separate pass |
|---|---|---|---|
| PowerVR BXM-8-256 | 5.1 | 7.2 | 5.9 |
| Adreno 615 | 8.4 | 11.9 | 9.8 |
| Mali-G57 | 9.2 | 10.1 | 8.0 |
| Adreno 630 | 7.7 | 9.8 | 10.3 |

On PowerVR in OpenGL the driver needs a `glWaitSync` before the separate pass (`PVR_MISSING_PASS_DEPENDENCY` in
[gpu-driver-bugs.md](gpu-driver-bugs.md)), which costs about 0.1 ms a frame. A `glFinish` there took it from 10 to 21 ms.

Dragon Ball Z: Tenkaichi Tag Team draws full-screen blur passes this way. Seconds of wall time for 15 emulated seconds, Vulkan:

| | in the shader | separate pass |
|---|---|---|
| Adreno 615 | 10.5 | 6.8 |
| Mali-G57 | 9.0 | 5.8 |
| Adreno 630 | 4.5 | 4.7 (within the noise) |

## Blending in the shader

**Exact FIXA/FIXB blends** (`IsGEExactFixedBlend`) compute the source term in the shader and let the hardware blend
the rest. Split/Second has one full-screen draw like that. Vulkan, with the shader cache off:

| | exact | exact, fewer instructions | plain hardware blend |
|---|---|---|---|
| Adreno 615 | 15.6 | 15.6 | 14.9 |
| Adreno 630 | 14.3 | 14.2 | 14.5 |
| Mali-G57 | 11.7 | 11.7 | 11.9 |
| PowerVR BXM-8-256 | 9.3 | 9.3 | 9.1 |

So it costs about 0.7 ms for a full-screen draw on the Adreno 615, and nothing we can measure on the others. The
version with fewer instructions left out the two `floor` calls on the blend constants, so trimming those isn't
worth it. God Eater Burst's bloom needs the exact blend.

## Depth

**Writing depth in the fragment shader turns off early depth testing.** Where there's no depth clamp, we emulate
it with `gl_FragDepth`, and skinned draws got that nearly always. Without it, God of War on the Mali-G57 went from
15.9 to 14.5 s for the same stretch of emulated time (1.20.4: 13.1 s) (#23384).

## Interpolation

**`centroid` is expensive on Adreno.** Removing it from the texture coordinates and colors took 18 to 36% off the
frame time on the Adreno 630 (God of War 36%, Colin McRae and Dragon Ball Z 26%). It made no difference on the
Mali. It only matters with MSAA, but costs the same without it (#23379).

## Not worth changing

Tried in Split/Second, on the Adreno 630, Adreno 615 and Mali-G57, with differences no bigger than the noise:

- Dropping the near clip plane, or that and the min/max Z clip planes, from the vertex shader.
- Dropping the rounding of Z and W at the end of the vertex shader.
- In OpenGL, on the Mali and the Adreno 615: turning off depth clamp, clip and cull distances, dual source
  blending, fragment depth writes, `glDrawRangeElements` or clip control.

## CPU work that looks like GPU work

**Depth raster on a worker thread.** On Android and iOS the OS puts the worker on a slow core, and the emulator
thread waits for it at the end of every list. Wipeout Pure, 15 emulated seconds (#23384):

| | 1.20.4 | worker | on the emulator thread |
|---|---|---|---|
| Adreno 630 | 12.1 s | 16.6 s | 10.9 s |
| Mali-G57 | 8.4 s | 9.4 s | 7.4 s |

**SAS mixing on its own thread** cost more than it saved where the cores are slow or few, because the emulator
thread waited for it. On the emulation thread by default since #23416.

**The bounding box test runs on every draw now.** 1.20.4 only tested draws of up to 6 vertices. Now it also
decides how a draw is clipped and depth clamped, so it sees every vertex: in Asphalt: Urban GT 2, 59,000 a frame,
0.8 ms a frame on a Cortex-A53 (14 ns a vertex). Skipping the division for vertices clearly inside the Z planes
(#23415, not merged) was faster on big cores and slightly slower on the A55.

**Games that wait by polling the clock.** Asphalt: Urban GT 2 calls `sceRtcGetCurrentTick` about 350,000 times
an emulated second, in 1.20.4 too. Each call charges 300 cycles and reschedules, so how often the game loops, and
most of the emulator thread's time in that game, depends on that charge. It's right: a call takes 1450 ns on a
PSP at 222 MHz and 1408 in PPSSPP (pspautotests `rtc/timing`), so the game really does loop that much. CoreTiming
looked 0.45 ms a frame more expensive than in 1.20.4 there, but trimming `Advance` to the bone gained only 1%.

## Measuring without fooling yourself

- **Compare the same settings.** 1.20.4's headless decoded vertices without the JIT, unlike the app, which made
  2.0 look better than it was. Frames in flight also have to match.
- **Keep the process on the fast cores** (`taskset c0` or `f0`, see the core clocks in
  `/sys/devices/system/cpu/*/cpufreq/cpuinfo_max_freq`). The scheduler often leaves part of it on slow ones, which
  hid real differences and showed others that weren't there: The 3rd Birthday in Vulkan on the Adreno 630 was 25%
  slower than in 1.20.4 without it, and 14% with it.
- **Alternate the builds**, with a rest between runs, so that heat doesn't favor one of them.
- **Clear the shader caches** in each build's memstick folder first, and check the hash of what you installed.
- **Copy `assets/compat.ini` along with the binary.** With an old one, a fix behind a compat flag does nothing.
- **Check what the binary was built from** before crediting a change with a difference.
- **Look at the phone's own shaders.** MoltenVK gets different ones.
- **The Mac is good for counting passes, not for timing them.** It didn't show the Split/Second slowdown at all.
- Per-pass GPU times work in Vulkan on the Adrenos. On the PowerVR we got no timestamps.
- **Check that both builds count the same flips for the same emulated time** before comparing milliseconds per
  flip. A game with `LimitFrameRateTo30` in one version's compat.ini (Midnight Club: L.A. Remix) draws half as
  many, and the timing mistake above showed up as a few dozen missing flips.
- **OpenGL compiles shaders in the timed part, and more than the app does.** The driver compiles and links on the
  render thread after the state has loaded, about 36 ms a program on an Adreno 506. The app gets Android's shader
  cache (`EGL_ANDROID_blob_cache`), which headless, not being an app, doesn't, so it compiles everything on every
  run. Short OpenGL runs look much slower than they play. Time from a few seconds in: run 4 and 16 emulated
  seconds, and divide the difference in wall time by the difference in flips.
- **Find which thread is busy before guessing.** simpleperf's `--sort comm` gives each thread's share; with
  `--percent-limit`, the shares leave out the small symbols and add up to much less than they are. The tick counts
  in `/proc/<pid>/task/*/stat` aren't in hundredths of a second on every phone. On the Redmi Note 4 (Android 7),
  only the older `simpleperf26` records, and `perf_harden` has to be off (the Moto G31's isn't).
- **When neither thread is busy, something waits.** Time the waits in the render manager (the fence wait in
  `BeginFrame`, `FlushSync`, the render thread waiting for work) and the GL calls by type, rather than guessing.

Running games on a phone with headless: [android-device-testing.md](android-device-testing.md). Comparing
binaries: [debugging.md](debugging.md). Driver bugs: [gpu-driver-bugs.md](gpu-driver-bugs.md).
