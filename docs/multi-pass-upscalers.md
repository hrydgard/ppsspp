# Multi-pass upscaling shaders: xBR-lv2, xBRZ and ScaleFX

Four post-processing upscalers that split their work over several passes. The counts include the first one, which only
fetches the original pixels:

| Shader | Passes | Status |
|---|---|---|
| **5xBR lv2 Upscaler (multi-pass)** | 4 | Same image as the existing 5xBR lv2, which stays available |
| **xBRZ Upscaler (multi-pass)** | 4 | New as a post shader (it was only a texture upscaler), works at any output size |
| **ScaleFX Upscaler (multi-pass)** | 7 | New |
| **ScaleFX Smooth Upscaler (multi-pass)** | 8 | New, ScaleFX with smooth lines instead of small steps |

## Why multiple passes

Pixel art upscalers do two different jobs:

1. **Finding edges**: comparing a pixel with its neighbors, up to 21 of them in xBR. The answer depends
   only on the game's image, so there are 480x272 answers, about 130,000.
2. **Drawing**: blending each output pixel according to the edges found. That has to run for every pixel
   on the screen, about 2 million at 1080p.

A single-pass shader does both for every output pixel. At 4x, it finds the same edges 16 times over.
With multiple passes, the edges are found once per game pixel and stored in a small texture, and only
the drawing runs at the output resolution.

```mermaid
flowchart LR
    G[Game image<br>480x272] --> P1[Pass 1: corners<br>480x272]
    P1 --> P2[Pass 2: edges<br>480x272]
    P2 --> P3[Pass 3: drawing<br>output size]
    P1 -- colors --> P3
```

## Does xBR-lv2 benefit?

**Yes.** In PPSSPP itself, with a game at 3840x2160, it's about **2.2x faster**. GPU time per frame, from PPSSPP's
Vulkan profiler:

| 3840x2160 | Shader and output to the screen | Whole frame |
|---|---|---|
| No shader, rendering at 1x | 0.05 ms | 0.08 ms |
| No shader, rendering at 8x | 0.04 ms | 0.26 ms |
| 5xBR lv2, single pass | 0.26 ms | 0.29 ms |
| **xBR-lv2 multi-pass** | 0.12 ms | 0.16 ms |
| **xBRZ multi-pass** | 0.08 ms | 0.12 ms |
| **ScaleFX** | 0.08 ms | 0.13 ms |
| **ScaleFX Smooth** | 0.16 ms | 0.21 ms |

PPSSPP renders at 1x when the first shader is an upscaler, whatever the resolution setting is, so the rest of the
frame is cheaper with them. In this 2D game, all the multi-pass shaders cost less than rendering at 8x, which leaves
the sprites and text blocky. Rendering at 1x without a shader is the cheapest, and blurry.

A test page outside PPSSPP, which times only the shaders on a pixel art test image, shows how the gain grows with the
output size. It's larger there than in the emulator, so take these as a trend:

| Output | Single pass | Multi-pass | |
|---|---|---|---|
| 960x544 (2x) | 0.015 ms | 0.012 ms | 1.3x faster |
| 1920x1088 (4x) | 0.063 ms | 0.019 ms | **3.4x faster** |
| 3840x2176 (8x) | 0.239 ms | 0.046 ms | **5.2x faster** |

The work per output pixel explains the difference:

| | Single pass | Multi-pass output pass |
|---|---|---|
| Texture reads | 22 | 2 where there is no edge, at most 6 |
| D3D11 instructions | 289 | 118 at most |
| Texture reads per 1080p frame | 46 million | 8.5 to 17 million, all passes included |

At 2x the gain is small, as the edge passes cost almost as much as they save.

### How it's split

- **Pass 1, corners.** The main xBR comparison is between the two diagonals at a corner where four pixels
  meet. The single-pass shader does it from the point of view of each of the four. It's the same two
  sums every time, so this pass computes them once per corner: two sums per pixel, down from eight. The result
  has five possible values and goes in the alpha channel, next to the unchanged color.
- **Pass 2, edges.** Applies the rest of the xBR rules and stores five yes/no answers for each corner of
  the pixel, one corner per color channel.
- **Pass 3, output.** Reads the answers and blends. Pixels without edges (most of them) are done after
  two texture reads.

## xBRZ

The times from here on are from the test page too.

The same three-pass layout. The existing `tex_4xbrz.csh` needs a fixed scale, because it has a table of
blend factors for each of its 4x4 subpixels. The output pass here computes how much of each output pixel
the shape covers, so it works at **any output size**, 1080p and odd window sizes included.

| 1920x1088 | 4xBRZ for each output pixel | Multi-pass | |
|---|---|---|---|
| Pixel art | 0.057 ms | 0.016 ms | **3.5x faster** |
| Smooth image | 0.066 ms | 0.018 ms | **3.6x faster** |
| Random noise (worst case) | 0.161 ms | 0.037 ms | **4.4x faster** |

PPSSPP has no single-pass xBRZ post shader, so the first column is the code of `tex_4xbrz.csh` run as one.

## ScaleFX

ScaleFX was designed for multiple passes, and is **hardly possible without them**. It follows edges over
long distances to get smooth lines at shallow angles, so each output pixel depends on 116 game pixels.
Simply nesting the passes into one shader would take about 5,200 texture reads per output pixel. Split up, it's 44
reads per game pixel, plus two for each pixel of a 3x image.

| Output | ScaleFX | Single-pass xBR-lv2, for comparison |
|---|---|---|
| 960x544 | 0.034 ms | 0.015 ms |
| 1920x1088 | 0.037 ms | 0.063 ms |
| 3840x2176 | 0.060 ms | 0.239 ms |

Its cost hardly depends on the output size, since only the last pass runs at the output resolution. That
pass is the existing sharp bilinear shader, fitting the 3x image to the screen.

ScaleFX has three settings: **Threshold**, **Filter antialiased edges** and **Filter corners**.

### ScaleFX Smooth

ScaleFX gives each subpixel of its 3x image one of the original colors, without blending. At 4K a subpixel is about
2.7 pixels wide, so slopes have visible steps. xBR and xBRZ don't, as they draw lines at the output resolution and
blend along them.

ScaleFX Smooth does that too. It shares the first six passes with ScaleFX, and ends with two others:

- **Lines, at 3x.** Follows each edge between two subpixels to the steps at both ends of its run, and stores a straight
  line from the middle of one step to the middle of the other. Only steps that ScaleFX made count, so edges it left
  alone stay sharp.
- **Drawing, at the output resolution.** Blends along the lines, about one output pixel wide.

This also shows what splitting passes is worth: with the line search in the output pass, the shader took 0.31 ms at 4K
instead of 0.16 ms.

Known flaws: very small dots, like the one on an "i", come out slightly slanted, and slopes with runs longer than
4 subpixels can still have slight bends.

### Precision

Upstream ScaleFX keeps its first two passes in float textures. PPSSPP's post-processing uses 8 bits per
channel, so the corner strengths are stored as a square root, which keeps more precision in the small
values most of them have. Pixels that differ visibly (by more than 24 of 255) from upstream with float textures:

| Image | Upstream's passes in 8 bits | This version |
|---|---|---|
| Pixel art | 0.003% | 0.001% |
| Smooth image | 0.010% | 0.001% |
| Random noise | 2.8% | 1.1% |

## Games that stretch lower resolution graphics

Ports from older consoles and arcade machines often stretch graphics made for something like 320x240 to the PSP's
480x272. The upscalers then see blurry pixels of uneven sizes, instead of the ones the artists drew.

All four have settings for that, shared between them:

- **Original width** and **Original height**: the resolution the graphics were made for, if they covered the whole
  screen. A game that scales X by 3/2 and Y by 17/15 needs 480 * 2/3 = 320 and 272 * 15/17 = 240. With black bars, count
  them too: 320 pixels shown 360 wide are 480 * 320/360 = 427.
- **Original resolution**: a list of common ones, which sets both.

At 480x272, the default, the game renders at 1x as before. With any other size, it renders at the resolution in the
settings, and the first pass reads the middle of each original pixel, where the stretching hasn't blurred it. **Set the
rendering resolution to 4x or more for this**, as at 1x the middle is blurry too.

There is one size for the whole screen. When a game mixes graphics of different sizes, only those that match look right.

## Is the image the same?

| Compared | Result |
|---|---|
| xBR-lv2 multi-pass and single pass, 2x, 3x, 4x | Fewer than 0.001% of pixels differ, from rounding. Identical on the smooth image |
| xBR-lv2 multi-pass and single pass, 2.7x | Up to 0.011% differ (0.11% on noise), where an output pixel falls right between two game pixels |
| xBRZ multi-pass and `tex_4xbrz.csh`, 4x | The same edges everywhere. Colors are off by up to 17 of 255, from computing the coverage instead of using the table |

## Other benefits

- **Scales to high resolutions.** The heavy passes always run at 480x272. On the test page, going from 1080p to 4K makes
  single-pass xBR-lv2 3.8x slower, and the multi-pass version 2.5x.
- **Cheap where nothing happens.** Pixels without edges leave the output pass early. The single-pass shader
  does all its work for a flat sky too.
- **Easier to change.** Each rule set is in its own short shader, and can be looked at on its own in a tool like RenderDoc.

## When it's not better

- **At 2x or less**, there's little or nothing to gain. ScaleFX is slower than single-pass xBR-lv2 there.
- **On phones**, switching render targets costs more than on a desktop GPU (see
  [gpu-performance.md](gpu-performance.md)). High-resolution phone screens should still come out ahead, but
  this has **not been measured**. The single-pass 5xBR lv2 is still there to compare with.
- **Memory**: about 1 MB of extra render targets for xBR-lv2 and xBRZ, 6.5 MB for ScaleFX,
  and 11 MB for ScaleFX Smooth.

## Changes to post-processing

- **`Sampler1=` in shader ini files.** Names an earlier pass in the same chain, whose output the shader then
  gets as `sampler1`. Without it, `sampler1` is the game's image as before. That image can't replace it: it isn't
  cropped to the screen (it's often 512 wide), and lacks the effect of shaders earlier in the list.
  Render targets that a later pass still needs aren't reused.
- **`SourceResolution=True`** makes a pass the size its settings say, and keeps the passes after it at that size, up to
  the first with `OutputResolution=True`.
- **Fix: wrong `u_texelDelta` in the last pass.** When the last shader ran at the output resolution after another one,
  it got the texel size of the game's framebuffer, not of the previous pass's output. When those differ, as with
  a higher internal resolution or a 512 wide framebuffer, an upscaler after another shader (like 5xBR after FXAA)
  reads the wrong pixels. At 8x, 5xBR after FXAA did nothing at all. This broke in `c139d4aaf`.

A multi-pass shader in an ini file looks like this:

```ini
[MyShader-Pass1]
Name=My shader (1)
Visible=False
Fragment=my_pass1.fsh
Vertex=multipass.vsh
Upscaling=True
[MyShader]
Name=My shader
Parent=MyShader-Pass1
Sampler1=MyShader-Pass1
Fragment=my_output.fsh
Vertex=multipass.vsh
OutputResolution=True
Upscaling=True
```

`Upscaling=True` on every pass keeps them at 480x272 until the last one, and turns off texture filtering.

## How this was measured

On an RTX 5070 Ti. The PPSSPP times are medians of 150 frames of a frame dump (ULES01521), with Vulkan. The GPU
wasn't at its full clocks in most runs, so compare them with each other.

The other times are GPU timer queries in a WebGL 2 page (Direct3D 11 underneath) that reads
`defaultshaders.ini` and runs the chains with the same sizes, formats and filtering as PPSSPP. The times are
medians of six runs of 100 frames on a pixel art test image unless noted, so compare them with each other and
don't expect the same numbers in the emulator.

With smooth and noisy images at 1080p, xBR-lv2 goes from 0.060 to 0.020 ms, and from 0.060 to 0.038 ms.

## What was tested

xBR-lv2, xBRZ and ScaleFX ran in PPSSPP itself on Windows with Vulkan, Direct3D 11 and OpenGL, at 1440x816 (3x), using two
demos from pspautotests: alone, with FXAA before them (xBR-lv2 and ScaleFX), with Vignette after ScaleFX, and with
LCD Persistence after xBR-lv2. On the demo with a still image, all three backends show the same picture, and
xBR-lv2 multi-pass matches the single-pass shader in every pixel, with and without FXAA. A build without the
changes to `PresentationCommon` showed the same image for the existing shaders on that demo.

A frame dump of a game (ULES01521) ran with Vulkan at 3840x2160 and the resolution set to 8x, with each of the three
shaders, and without shaders at 1x and 8x. There, xBR-lv2 multi-pass differs from the single-pass shader in 0.0003%
of pixels, by 10 of 255 at most. ScaleFX Smooth came later, and ran only with this dump, on Vulkan.
FXAA followed by the single-pass 5xBR was also compared with and without the `u_texelDelta` fix: without it, the image
isn't upscaled.

The original resolution settings came last, and were tried with Vulkan only, on two more frame dumps. The times above are
from before that, when xBR-lv2 and xBRZ had one pass less, a copy at 1x.

With LCD Persistence after it, xBR-lv2 has no visible effect. The single-pass shader does the same, also without
these changes.

Not tested: Android, iOS, macOS, OpenGL ES, stereo rendering, and games other than that one.

## Credits

- xBR-lv2 by Hyllian, tweaked by guest.r (MIT)
- xBRZ by Zenju. These shaders are based on the DeSmuME team's 4xBRZ shader (GPL 2+)
- ScaleFX by Sp00kyFox (MIT)
