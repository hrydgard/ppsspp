# GPU performance: what things cost

Measured costs of the choices the GPU backends make: when to convert a framebuffer in a separate pass, when
to blend in the shader, what a copy costs, and so on. Most of it comes from finding out why 2.0 was slower than
1.20.4 in some games. Add to it when you measure something, including the ideas that turned out to make no
difference, so nobody has to try them again.

Unless it says otherwise, numbers are milliseconds of wall time per displayed frame at 3x resolution, running a
savestate unthrottled in headless with three frames in flight. They are the median of 2 to 5 runs.

| Phone | GPU | Good for finding |
|---|---|---|
| POCO F1 | Adreno 630 | |
| Pixel 3a | Adreno 615 | Expensive fragment shaders |
| Nubia Neo (Z2464N) | Mali-G57 | Extra passes and copies, late depth testing |
| moto g54 5G | PowerVR BXM-8-256 | Shader depal |

## The short version

- **On these phones, passes and copies are the first thing to look for.** The GPU has to store the tiles of the
  current target and load them again. Every big regression so far except centroid and shader depal was one of these, or
  something waiting for the GPU.
- **Compare the count of passes and copies per frame with the old version before looking at shaders.** It takes
  a minute, and it's the same on every device with the same GPU features.
- **The GPUs disagree.** A change that does nothing on one can be worth a third of the frame on another, so
  measure on at least one Adreno and one Mali.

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

Running games on a phone with headless: [android-device-testing.md](android-device-testing.md). Comparing
binaries: [debugging.md](debugging.md). Driver bugs: [gpu-driver-bugs.md](gpu-driver-bugs.md).
