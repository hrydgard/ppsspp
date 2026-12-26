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
| `NO_DEPTH_CANNOT_DISCARD_STENCIL_PVR` | Vulkan | IMGTEC Rogue | GE8320 (driver 1.13) | The Adreno and Mali bug: a shader that discards, drawn without depth writes, sometimes writes stencil for discarded fragments anyway, in 2x2 to 8x8 blocks that change from run to run. Tales of Phantasia's color-keyed background tiles got holes in every replay. Splitting passes, barriers, clearing depth/stencil and full precision didn't help. OpenGL on the same phone is fine, and so is a BXM-8-256 (Moto G54, driver 1.15). Unlike on Adreno and Mali, it only applies to shaders that alpha or color test: writing `gl_FragDepth` costs PowerVR its hidden surface removal, and made Wipeout Pulse 64% slower when every stencil-without-depth draw got it |
| `PVR_BAD_16BIT_TEXFORMATS` | Vulkan | all IMGTEC | ? | |
| `PVR_UNUSED_DYNAMIC_UBO_OVERRUN` | Vulkan | all IMGTEC | BXM-8-256 | F1 2009 page faults |
| `PVR_SHADER_COMPILE_RACE` | Vulkan | all IMGTEC | BXM-8-256 (driver 1.15), GE8320 (driver 1.13) | Creating pipelines and shader modules on several threads crashes libufwriter (`BILParseStream`) or makes garbage colors. 9 in 250 cold starts of a 38-pipeline dump (an ATV Offroad Fury Pro one). Still 9 in 250 with a lock around pipeline creation only, none in 500 with the same lock around shader module creation too. Costs 0.5 to 1.2 s more compile time at the start of a game with a full shader cache. Crash reports come from several Rogue GPUs as well (MT6765, MT6761, SC9863A). On a GE8320 with driver 1.13 (Galaxy A21), 5 of about 145 runs went wrong without the lock (4 slightly wrong images, 1 crash), and none of 200 with it. 1.20.4 crashes there the same way |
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
  The X1-85 renders the Hitman Reborn HUD right without `ADRENO_DISCARD_DEPTH_REJECTED`.- Vulkan Turnip (Mesa's driver for Adreno) gets none of the Qualcomm workarounds. It's detected by driver ID
  (`VK_DRIVER_ID_MESA_TURNIP`), since many builds don't say Turnip in the name ("Adreno 830 (git-62ac221a33)/unknown",
  "PurpleVK-public Adreno 740").
- Vulkan PowerVR: `EQUAL_DEPTH_TEST_BROKEN`, `RASTER_DEPTH_COPY_INEXACT` and `NO_DEPTH_CANNOT_DISCARD_STENCIL_PVR`
  on Rogue only (seen on GE8320). A BXM-8-256 (driver 1.15) renders the dumps that show them the same without them. Older drivers (1.437, 1.473)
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

**Adreno 5xx on Vulkan: z-fighting on coplanar draws.** Depth interpolated per pixel differs slightly from
other GPUs, so a surface drawn again over itself with GEQUAL (or LEQUAL) fails on some rows or pixels. Seen on
a Redmi Note 4 (Adreno 506, Android 7.0) in Dissidia 012 (the arena floor), LEGO Harry Potter: Years 1-4,
LEGO Pirates of the Caribbean (the ground through the water), Naruto Shippuden: Ultimate Ninja Impact and
Wipeout Pulse (the ship select screen), all badly. The Adreno 630 doesn't do it. Rounding depth to 16 bits per
vertex doesn't help; rounding it per pixel (`GPU_ROUND_FRAGMENT_DEPTH_TO_16BIT`) fixes all of them, but writing
fragment depth turns off early-Z, which is too expensive to turn on before a release. If it's done later, it
should go through a per-game list like `OldAdrenoPixelDepthRoundingGL` (#16015), which already lists Naruto.
That GL flag only applies on Android 8 and later; the Redmi has the problem on Vulkan on Android 7.0.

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
