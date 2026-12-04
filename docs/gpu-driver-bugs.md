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
| `RASTER_DEPTH_COPY_INEXACT` | GL | all Qualcomm | Adreno 630, 506 | Colin McRae Rally ground shading |
| `RASTER_DEPTH_COPY_INEXACT` | GL | all ARM | Mali-G57, still on G78 (r38p0) | Silent Hill: Origins flashlight shadows |
| `ANY_MAP_BUFFER_RANGE_SLOW` | GL | all but NVIDIA | ? | Performance; "TODO: make this more lenient" |
| `PVR_GENMIPMAP_HEIGHT_GREATER` | GL | all IMGTEC | ? | Old commit 8974cd675e, has a TODO about newer devices |
| `BROKEN_NAN_IN_CONDITIONAL` | GL | all Vivante, Broadcom | ? | Also NVIDIA below GL 3.0 (bounded) |
| `RASPBERRY_SHADER_COMP_HANG` | GL | Broadcom on ARMv7 | Raspberry Pi | Probably fine to leave |
| `BROKEN_FLAT_IN_SHADER` | GL | Apple (iOS) | ? | Comment says M1 doesn't have it |
| `DUAL_SOURCE_BLENDING_BROKEN` | Vulkan | all Intel | ? | "TODO: re-enable after some driver version" |
| `NO_DEPTH_CANNOT_DISCARD_STENCIL_MALI` | Vulkan | all ARM | still on G78 (r38p0) | #13833; reportedly fixed in driver major 40. Writes depth in the fragment shader, so it's costly. On the G78, 58 dumps break without it (Tales of Phantasia, Ghosts 'n Goblins, The Simpsons Game, Silent Hill shadows) |
| `MALI_CONSTANT_LOAD_BUG` | Vulkan | ARM driver major >= 32 | ? | #15661; reportedly fixed in 40 |
| `PVR_BAD_16BIT_TEXFORMATS` | Vulkan | all IMGTEC | ? | |
| `PVR_UNUSED_DYNAMIC_UBO_OVERRUN` | Vulkan | all IMGTEC | BXM-8-256 | F1 2009 page faults |
| `maxCullDistances = 0` | Vulkan | all IMGTEC | BXM-8-256 | Not a bug flag, but the same kind of workaround |

## Already bounded

These end at a driver version or cover only an old hardware generation, so they need no work unless they turn
out to be wrong:

- GL: `DUAL_SOURCE_BLENDING_BROKEN` below GL 3.0, `ADRENO_RESOURCE_DEADLOCK` (Adreno below 600 on Android 8+).
- Vulkan Adreno: `NO_DEPTH_CANNOT_DISCARD_STENCIL_ADRENO` (5xx, driver below 0x80180000),
  `COLORWRITEMASK_BROKEN_WITH_DEPTHTEST` (driver below 0x801EA000 or below 6xx), `UNIFORM_INDEXING_BROKEN` (5xx),
  no MSAA below 6xx.
- Vulkan AMD: `DUAL_SOURCE_BLENDING_BROKEN` below driver 0x00407000.
- Vulkan Mali: `EMPTY_RENDERPASS_BROKEN_MALI` (one driver), `UNIFORM_INDEXING_BROKEN` (old T8xx drivers), no
  MSAA on old drivers.
- Vulkan Adreno: `ADRENO_DISCARD_DEPTH_REJECTED` on every 6xx (not Turnip). Seen on a 630 with driver 415 in
  Hitman Reborn Battle Arena 2's HUD, and believed to affect the whole 6xx generation, so it gets no driver cutoff.
  The 7xx is believed fine (not checked yet).
- Vulkan PowerVR: `EQUAL_DEPTH_TEST_BROKEN` and `RASTER_DEPTH_COPY_INEXACT` on Rogue only (seen on GE8320). A
  BXM-8-256 (driver 1.15) renders the dumps that show them the same without them.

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
| Galaxy A21 (SM-A215U1) | PowerVR GE8320 | GL build 1.13 |
| Moto G31 | Mali-G52 MC2 | r26p0 |
| Galaxy S21 Ultra (SM-G998B) | Mali-G78 | r38p0 |
| Moto G54 | PowerVR BXM-8-256 | build 1.15 |

The Adreno flags still need a newer Adreno (7xx) to find their cutoffs.
