# GPU driver bug flags and their cutoffs

`Draw::Bugs` flags (set in `Common/GPU/OpenGL/thin3d_gl.cpp` and `Common/GPU/Vulkan/thin3d_vulkan.cpp`) turn
on workarounds that cost performance or accuracy. Most bugs were seen on one old GPU or driver, but many flags
are set for the whole vendor, forever. Newer GPUs in the same family usually don't have the bug, so each flag
should end at a driver version or hardware generation once we know where.

The plan: reproduce each bug below on the oldest device we have that should show it, then on newer devices
from the same family, and add a rough cutoff. A frame dump that shows the bug, run with `frametests.py --adb`
or with the device steps in [frametest.md](frametest.md), is the quickest repro.

Headless takes `--ignore-gpu-bugs=NAME,NAME` (names as in `Draw::Bugs::GetBugName`) to drop workarounds, and
warns about a name the GPU doesn't have set. Render a dump on the device with and without it: if the images are
the same, that GPU doesn't need the workaround. Without a known repro, run every dump in two `frametests.py`
variants, one with the option, and compare the device's renders (`adb-shots/<variant>/`) between them.
(`ANY_MAP_BUFFER_RANGE_SLOW` and `RASPBERRY_SHADER_COMP_HANG` are read when the draw context is created, so
they can't be dropped this way.)

## Set with no cutoff

| Flag | Backend | Set for | Seen on | Notes |
|---|---|---|---|---|
| `RASTER_DEPTH_COPY_INEXACT` | GL | all Qualcomm | Adreno 630, 506, still on 840 | Colin McRae Rally ground shading. Not worth a cutoff: the workaround blits depth instead of drawing it, which costs no more |
| `RASTER_DEPTH_COPY_INEXACT` | GL | all ARM | Mali-G57, still on G78 (r38p0) | Silent Hill: Origins flashlight shadows |
| `ANY_MAP_BUFFER_RANGE_SLOW` | GL | all but NVIDIA | ? | Performance; "TODO: make this more lenient" |
| `PVR_GENMIPMAP_HEIGHT_GREATER` | GL | all IMGTEC | ? | Old commit 8974cd675e, has a TODO about newer devices |
| `PVR_MISSING_PASS_DEPENDENCY` | GL | all IMGTEC | BXM-8-256 (build 1.15) | Dragon Ball Z: Tenkaichi Tag Team's blur covered the characters (dumps 13517, 15005 and 18561) when its palette lookup became a pass of its own. A `glFlush` doesn't help; a `glWaitSync` before or after that pass does, for about 0.1 ms a frame. Vulkan on the same phone is fine |
| `BROKEN_NAN_IN_CONDITIONAL` | GL | all Vivante, Broadcom | ? | Also NVIDIA below GL 3.0 and ARM on OpenGL ES 2.0 (bounded): GLSL ES 1.00 doesn't require NaNs, and a Mali-T830 in an ES 2.0 context drew God of War's culled triangles as fans across the screen (#23502). Not the Utgard Malis (400/450/470): a Mali-450 (Huawei P8 lite) handles the NaN, and Sengoku Cannon and Flatout broke without the culling |
| `RASPBERRY_SHADER_COMP_HANG` | GL | Broadcom on ARMv7 | Raspberry Pi | Probably fine to leave |
| `BROKEN_FLAT_IN_SHADER` | GL | Apple (iOS) | ? | Comment says M1 doesn't have it |
| `DUAL_SOURCE_BLENDING_BROKEN` | Vulkan | all Intel | still on Iris Xe | "TODO: re-enable after some driver version". The Iris Xe gets 20 of the 23 dumps that use dual-source blending right without it, but Star Wars: Lethal Alliance draws a laser beam bright cyan that's faint on NVIDIA and invisible in the software renderer |
| `NO_DEPTH_CANNOT_DISCARD_STENCIL_MALI` | Vulkan | all ARM | still on G78 (r38p0) and G57 (r54p1) | #13833; reported fixed in driver major 40, but r54 still has it. Writes depth in the fragment shader, so it's costly. On the G78, 58 dumps break without it (Tales of Phantasia, Ghosts 'n Goblins, The Simpsons Game, Silent Hill shadows); on the G57 with r54, 9 (The Simpsons Game, OutRun 2006's water, Syphon Filter: Logan's Shadow) |
| `MALI_CONSTANT_LOAD_BUG` | Vulkan | ARM driver major >= 32 | ? | #15661; reportedly fixed in 40. No dump changes without it on the G57 with r54, but none is known to show the bug. Cheap |
| `PVR_BAD_16BIT_TEXFORMATS` | Vulkan | all IMGTEC | ? | |
| `PVR_UNUSED_DYNAMIC_UBO_OVERRUN` | Vulkan | all IMGTEC | BXM-8-256 | F1 2009 page faults |
| `PVR_SHADER_COMPILE_RACE` | Vulkan | all IMGTEC | BXM-8-256 (driver 1.15), GE8320 (driver 1.13) | Creating pipelines and shader modules on several threads crashes libufwriter (`BILParseStream`) or makes garbage colors. 9 in 250 cold starts of a 38-pipeline dump (an ATV Offroad Fury Pro one). Still 9 in 250 with a lock around pipeline creation only, none in 500 with the same lock around shader module creation too. Costs 0.5 to 1.2 s more compile time at the start of a game with a full shader cache. Crash reports come from several Rogue GPUs as well (MT6765, MT6761, SC9863A). On a GE8320 with driver 1.13 (Galaxy A21), 5 of about 145 runs went wrong without the lock (4 slightly wrong images, 1 crash), and none of 200 with it. 1.20.4 crashes there the same way |
| `ADRENO_PIPELINE_CREATE_RACE` | Vulkan | Adreno 6xx with driver 512.490 (0x801EA000) or later | Adreno 615 (driver 512.490) | Only worked around in headless, as there are no reports from the app. `vkCreateGraphicsPipelines` collects register values (blending, color outputs, shader inputs) in a static array without a lock, then copies them to the pipeline, so pipelines created on several threads can get each other's state. There's no error or crash: draws go missing, or lose their blending or textures. 23 of 420 cold starts of a 35-pipeline M.A.C.H. dump, none of 298 with the same lock as `PVR_SHADER_COMPILE_RACE`. Patching the driver in memory to lock only the function with the array also fixed it (none of 172, against 10 of 172 with the same patch and no lock). The lock makes all pipelines ready after about 760 ms instead of 150. Creating them without a `VkPipelineCache` makes it rarer (1 of 220), probably only by changing the timing, and a cache per thread doesn't help. Drivers 512.415 (a 630) and 512.842 (an 840) have the array on the stack; the ones in between 512.490 and 512.842 are unchecked. The 630 gave no wrong images in 322 runs, but 2 of them crashed because of `ADRENO_PIPELINE_CACHE_RACE` |
| `ADRENO_PIPELINE_CACHE_RACE` | Vulkan | Adreno with a driver below 512.490 (0x801EA000) | Adreno 630 (driver 512.415) | `vkCreateGraphicsPipelines` looks up and adds shaders in the `VkPipelineCache` without taking its lock. An added entry is visible before its data pointer is set, so another thread compiling a pipeline with the same new shader reads a null pointer and crashes (`vulkan.sdm845.so` 0x1b44cc), a handful of times in several hundred cold starts. A 2 ms delay added inside the driver at that point made 10 of 20 cold starts crash, none of 20 with the same delay just before it, without a cache, or with one compile at a time. 512.490 takes the lock. Worked around with a set of caches that are each used by one compile at a time (`ShaderCompileStrategy::SEPARATE_CACHES`), which costs 3 to 8% compile time. A cache per thread is about the same, no cache costs 48%, and making only compiles that share a new shader wait costs less CPU but makes pipelines ready 27% later. The Redmi Note 4's old driver (Adreno 506, Android 7) has the same missing lock, but handles the null pointer: none of 14 cold starts crashed with the delay. Play has crashes with the same shape from newer 5xx and 610 drivers |
| `MALI_UTGARD_REGISTER_ALLOCATION` | GL | Mali-4xx (400, 450, 470) | Mali-450 (P8 lite) | The compiler gives up on some vertex shaders with three or four lights ("Mali-400 GP register allocation failed"), and draws with them go missing. Reported on a Mali-450 (r8p0) and a 470 (r9p0) in Assassin's Creed: Bloodlines. Which ones fail varies with the driver and isn't about size: the P8 lite compiles the reported shader, but not the same one without `CpuLit`. Reordering the source changes nothing, adding branches changes which ones fail. So those shaders come with two more versions that differ in their branches (`VShaderLightVariant`), tried in order when one fails. Of random shaders with that many lights, about 2% failed on the P8 lite, a tenth of those with the first alternative too, and none with all three. The alternatives draw the same picture, bit for bit, in all the frame dumps tried on a PC. Each attempt needs a new shader object, as NVIDIA rejects valid code on one that failed before |
| `WINDOW_ALPHA_SHOWN` | both | Meta Quest (device name `Oculus:` or `Meta:`), not in VR builds | Quest 2 (Horizon OS v210) | Not a GPU bug: the 2D panel compositor blends the window with the backbuffer's alpha, though the surface is opaque, so alpha 0 showed a black window. The presentation draws then leave alpha at the clear's 1 instead of writing the PSP's (its stencil). The OpenXR layers of VR builds ignore alpha |
| `maxCullDistances = 0` | Vulkan | all IMGTEC | BXM-8-256 | Not a bug flag, but the same kind of workaround |
| `ADRENO_SAMPLE_SHADING_BROKEN` | Vulkan | Adreno 6xx, 7xx, 8xx and X (not Turnip) | 840 (driver 512.842.19), 650 (Quest 2, driver 819) | With MSAA, per-sample shading (on for draws that can discard) corrupts the image in small blocks: OutRun 2006's car, scenery and HUD, white speckles in Colin McRae Rally 2005's trees. Sync validation is clean and a full barrier before each pass doesn't help. The 630 (driver 415) was fine, so this may be the driver rather than the chip; the 7xx and X1-85 are unchecked. Without it, alpha-tested edges get no antialiasing within the texture |

## Already bounded

These end at a driver version or cover only an old hardware generation, so they need no work unless they turn
out to be wrong:

- GL: `DUAL_SOURCE_BLENDING_BROKEN` below GL 3.0, `ADRENO_RESOURCE_DEADLOCK` (Adreno below 600 on Android 8+).
- Vulkan Adreno: `NO_DEPTH_CANNOT_DISCARD_STENCIL_ADRENO` (5xx, driver below 0x80180000; and every 7xx and 8xx,
  see below), `COLORWRITEMASK_BROKEN_WITH_DEPTHTEST` (driver below 0x801EA000 or below 6xx), `UNIFORM_INDEXING_BROKEN` (5xx),
  no MSAA below 6xx.
- `COLORWRITEMASK_BROKEN_WITH_DEPTHTEST` covers two cases, both cured by blending with factors that change nothing:
  draws that mask out all color (Harvest Moon's clouds, #10421), and unblended draws after blended ones in the same
  render pass (M.A.C.H.'s water, #23412). Where such a draw fails the depth test, whole blocks turn black, though the
  depth buffer is right. The second was seen on an Adreno 506 (only at 3x) and a 630 with driver 415 (at 1x to 6x).
  A 615 with driver 490 and an 840 don't have it.
- Vulkan AMD: `DUAL_SOURCE_BLENDING_BROKEN` below driver 0x00407000.
- Vulkan Mali: `EMPTY_RENDERPASS_BROKEN_MALI` (one driver), `UNIFORM_INDEXING_BROKEN` (old T8xx drivers), no
  MSAA on old drivers.
- Vulkan Adreno: `ADRENO_DISCARD_DEPTH_REJECTED` on every 6xx (not Turnip). Seen on a 630 with driver 415 in
  Hitman Reborn Battle Arena 2's HUD, and believed to affect the whole 6xx generation, so it gets no driver cutoff.
  The Adreno 840 renders the HUD right without it; the 7xx is believed fine (not checked).
- Vulkan Adreno 7xx, 8xx and X: `NO_DEPTH_CANNOT_DISCARD_STENCIL_ADRENO`. The 5xx bug is back on the 840 (driver
  512.842.19): Silent Hill: Origins lost its flashlight in three dumps, and 12 dumps in all render closer to the
  host with the workaround, none further. The Adreno X1-85 (Windows on ARM, driver 512.827.0) renders those dumps
  exactly as the 840 does without it. The 630 doesn't have it. No 7xx phone was available, so it gets the
  workaround too; it's cheap, as only stencil draws without depth writes get it. These GPUs report Qualcomm chip
  IDs as device IDs (0x44050a31 on the 840, 0x36334330 on the X1-85), so this goes by the model in the name.
  The X1-85 renders the Hitman Reborn HUD right without `ADRENO_DISCARD_DEPTH_REJECTED`.
- Adreno 5xx on Vulkan: with `NO_DEPTH_CANNOT_DISCARD_STENCIL_ADRENO`, the shader writes `gl_FragCoord.z` to
  `gl_FragDepth`. On an Adreno 506 (Redmi Note 4, Android 7.0) that's a 24-bit depth step below what the rasterizer
  writes on about 8% of the pixels, and exact on the rest (tried with EQUAL and LEQUAL tests), so passes over the same
  surface failed GEQUAL in stripes: Naruto Shippuden: Ultimate Ninja Impact, Dissidia 012, LEGO Harry Potter, LEGO
  Pirates of the Caribbean and Wipeout Pulse. The shader now adds a step for GEQUAL and LESS. EQUAL can't be fixed that
  way. The 7xx, 8xx and X get the same: harmless on an 840, unchecked on the others. The workaround is also only for shaders that discard, as it turns
  off early depth testing: with both changes, Naruto at 3x on the 506 ran about 11% faster.
- Vulkan Turnip (Mesa's driver for Adreno) gets none of the Qualcomm workarounds. It's detected by driver ID
  (`VK_DRIVER_ID_MESA_TURNIP`), since many builds don't say Turnip in the name ("Adreno 830 (git-62ac221a33)/unknown",
  "PurpleVK-public Adreno 740").
- Vulkan PowerVR: `EQUAL_DEPTH_TEST_BROKEN` and `RASTER_DEPTH_COPY_INEXACT` on Rogue only (seen on GE8320). A
  BXM-8-256 (driver 1.15) renders the dumps that show them the same without them. Older drivers (1.437, 1.473)
  call B-Series GPUs Rogue ("PowerVR Rogue BXE-4-32"), so a B, C or D-Series name rules Rogue out first.
  EQUAL only goes wrong against depth from an earlier render pass: forcing a pass break before those draws breaks
  Split/Second and F1 2009 on a Galaxy A21, which are fine otherwise. So the workaround, which copies the depth and
  ends the pass, is left out once the pass has written depth. Of the 133 dumps that test EQUAL, none lost anything by it.

## Set but never read

`EQUAL_WZ_CORRUPTS_DEPTH` (all Mali, #11937), `SUBPASS_FEEDBACK_BROKEN` (all Qualcomm) and
`EMPTY_RENDERPASS_BROKEN_MALI` are set but nothing reads them, so they cost nothing. The Z/W workaround was
removed in 013fc094de and the subpass feedback code in 6d8069dfd1. The empty render pass workaround (#10723)
is still there, in `VulkanQueueRunner`, which checks the driver version (0xaa9c4b29) itself. The flags are kept
(marked dead in `thin3d.h`), as they still show which GPUs had the bug.

## Known, not worked around

**The fallback for dual-source blending isn't exact.** 23 dumps render differently without dual-source
blending (found by rendering every dump on the host with and without `--disable-gpu-features=dual-source-blend`):
WipEout Pure's shield and Disruptive Bolt effects, Juiced 2's decals, Ultimate Ghosts 'n Goblins, Star Wars:
Lethal Alliance, Tokimeki Memorial 4 and others. GPUs without it get the fallback: on Vulkan the Adreno 418 and
506 apparently don't offer it (the Nexus 5X's renders match the host's without dual-source), and Intel gets it
from `DUAL_SOURCE_BLENDING_BROKEN`. Making the fallback exact, or cutting off the Intel flag, would fix these.

**Adreno 4xx on Vulkan.** A Nexus 5X (Adreno 418, driver V@258, Android 8.1) runs all dumps without crashes,
with 146 failures against the host (the Adreno 506 has 180, the 630 has 124). It doesn't have the 5xx's
z-fighting. 19 failures are its own, the large ones Monster Hunter Portable 3rd (two dumps, 350-460 blocks),
Metal Gear Solid: Peace Walker (six dumps, about 130-150) and Fate/Extra (150). Not investigated: the 4xx is too
old to spend time on.

## Test devices

| Device | GPU | Driver |
|---|---|---|
| Nexus 5X | Adreno 418 | GL V@258.0, Android 8.1 |
| Redmi Note 4 | Adreno 506 | GL V@145.0, Android 7.0 |
| Pocophone F1 | Adreno 630 | GL V@415.0 |
| Galaxy S26 (SM-S948B) | Adreno 840 | V@0842.19, Vulkan 512.842.19, Android 17 |
| Galaxy A21 (SM-A215U1) | PowerVR GE8320 | GL build 1.13 |
| Moto G31 | Mali-G52 MC2 | r26p0 |
| Galaxy S21 Ultra (SM-G998B) | Mali-G78 | r38p0 |
| Moto G54 | PowerVR BXM-8-256 | build 1.15 |
| Nubia Z2464N (Unisoc UMS9632) | Mali-G57 | r54p1, Android 16 |
| Windows laptop | Intel Iris Xe | Vulkan, driver version not recorded |
| Windows on ARM laptop | Adreno X1-85 | Vulkan 512.827.0 |

No 7xx Adreno has been available.

## Finding out what GPUs and drivers users have

report.ppsspp.org has a read-only JSON API (`https://report.ppsspp.org/api/v1`, described in API.md in the
ppsspp-report repo): `/gpus` lists GPU models with their compat report counts, and `/gpus/:id` the driver
versions and the newest driver's extension list. It's how to check how a vendor names its GPUs before
matching on names (that's where the "PowerVR Rogue BXE-4-32" and Turnip names above came from), and how many
users a cutoff would reach (for example, how many Mali users have a Vulkan driver of major 40 or newer). Send a
User-Agent of your own: Cloudflare refuses Python's default one.
