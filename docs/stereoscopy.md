# Stereo rendering

On Vulkan and Metal devices with multiview support, open Settings > Graphics > Stereo rendering.
The Stereo rendering checkbox enables both eyes. Select Anaglyph in Stereoscopic 3D Mode
for red/blue glasses. Buffered rendering also supports
half and full side-by-side or top-and-bottom, interleaved layouts, and optional
[DisplayXR on Android](displayxr-android.md).

Vulkan uses multiview and Metal uses layered instanced draws. Headset VR supplies its own views.

## Screen-space depth

All flat-screen modes use Separation and Convergence. Separation controls the distance
between the two images at the horizon. Convergence sets which part of the scene appears
at screen depth. This lets players place most of the scene behind the screen and bring
nearby objects slightly forward.

Changing camera spacing alone leaves the horizon at screen depth and depends on a
game-specific world scale. Using one method across layouts keeps the controls consistent
and avoids maintaining a second depth path.

For games listed under `[UnitsPerMeter]` in `compatvr.ini`, each slider unit represents
10 cm. The default 20 places the screen plane two meters from the game camera. This
compensates for different world units, though camera positions still vary. Increase
Convergence to bring more of the scene in front of the screen. Separation stays unchanged.

Older profiles keep their global slider value. Custom per-game values are converted to
preserve the old distance up to 20 meters. A saved 20 uses the new default distance.
Games without a known scale keep the original slider curve.

After the vertex shader converts to clip space, each eye moves along x:

```
clip_x += eyeScale * (w - convergence)
```

`eyeScale` is minus the separation for the left eye and plus for the right, or 0 and twice the separation
with a dominant eye. Separation is the setting / 1000, in clip space (a share of the render target's half
width). For a convergence setting c (limited to 0..200), the distance in game units is
`c / 10 * UnitsPerMeter` or, without a scale, `c / 10 + 2980 * (c / 200)^4`.
The final per-eye shift is clamped
to ±0.2 NDC after dominant-eye scaling. At w = convergence the eyes agree (screen depth). Detected UI
uses the configured UI or Second Layer
depth exactly, without a contribution from its original Z: `uiDepth * w`.

## UI detection

Safe is the default. In the fork author's game tests, Safe and the experimental Default mode
(using the VR HUD detector) produced similar results. The author kept Safe because it had
more extensive testing in the original stereoscopic release. Headset VR keeps its own detector.

Each draw gets a class on the CPU (`ClassifyStereoDraw` in `ShaderUniforms.cpp`), passed as uniforms, so
it costs no shader variants:

- **Flat** (not shifted): clears, 2D draws of framebuffers (post effects, compositing, already stereo), and
  with detection off, all through mode and orthographic draws.
- **UI**: through mode draws and orthographic projections (constant w).
- **Crosshair**: with Crosshair Depth not 0, a UI draw at most 64 pixels across whose screen bounding box
  lies within 64 pixels of the PSP screen's center horizontally and 48 vertically, in a render target at
  least 480x272, while a World draw happened in this host frame or the last (a 30 FPS game can draw a frame
  across two), and while the center isn't busy: fewer than 4 other 2D draws (not full screen) reaching
  within 120x80 pixels of it, in this host frame so far and in the last one that drew something
  (`stereoNearCenter2D`), so a menu drawn after its icons counts too. Peace Walker's HUD has none there,
  its inventory about 30, with icons and text in the crosshair's area. `DecodeVerts` finds the box
  (`stereoBounds2D`), for orthographic draws through the world-view-projection and viewport, from the
  draws in the batch that cover an area: Peace Walker draws each part of a rifle's crosshair with five
  rectangles at 0,0 whose vertex data is all zero, merged into its batch, which made the crosshair's own
  parts count as busy. It's at the UI depth plus the Crosshair Depth (the sum clamped to
  ±100), so 0 leaves it with the UI. Peace Walker's aiming reticle is four dots, each an orthographic quad
  of a few pixels; its 64x64 blur buffers are what the render target size rule keeps out.
- **Probe** and **probe copy** (`ClassifyStereoProbe`): lens flares measure how much of the sun is hidden
  with a probe. Peace Walker copies the 8x8 pixels at the sun into a scratch buffer, draws black and then
  white over them with a depth test at the sun's depth, copies the result out and shrinks it to a pixel
  (the flare's brightness, and a glare over the whole frame), and puts the saved pixels back. Shifted like
  UI, the squares showed beside the restored pixels, which aren't shifted, and the eyes measured the wrong
  pixels. So a through mode copy of at most 64x64 texels out of a framebuffer at least 480x272, pixel for
  pixel, records the area (`stereoProbeAreas`, for the host frame). Midnight Club keeps its bloom as a
  64x38 image in the corner of a full size framebuffer and stretches it over the screen: shifting where
  that samples moved the bloom by the parallax times the stretch. A 2D draw exactly over a recorded area (within a pixel)
  is a probe, at the far distance (UI depth 1), and a copy from inside one samples it shifted by the same
  amount without moving (`u_stereoUI.z`: the texture coordinates move by half the clip space shift, as the
  source's width in texels is the width the clip space spans twice). Each eye then probes, measures and
  restores where it sees the sun. The far distance is where suns are (Peace Walker's is 98% of the way);
  a probe for something nearer measures beside it by the difference in parallax.
- **Second layer**: a through mode draw covering at least 90% of the render target, like a menu background
  (`stereoFullscreen2D`, from the software transform). In Advanced mode, also 3D draws without depth
  test and depth write. These Advanced-only draw detections follow Second Layer Parallax.
  Safe UI keeps its usual UI depth.
- **World**: everything else, shifted by depth. In Advanced mode, world vertices with clip w below
  UI Detection Threshold (in the game's w units) use the configured UI depth exactly, in the vertex
  shader.

## Presentation

`GetStereoscopyLayout()` lays each eye out in its own viewport: half modes squeeze each eye into half the
frame, full modes keep its aspect ratio (two 16:9 eyes side by side make 32:9, letterboxed). Each eye is
laid out like a mono image would be in the whole frame, so stretching, integer scaling and pillarboxing work
per eye. Row-Interleaved and Column-Interleaved use the full frame for each eye, selecting alternating physical
output pixels in the final presentation shader. Even rows (from the top) or columns (from the left)
show the left eye; Swap Eyes reverses this. The pattern is anchored to the output, including when the
game is letterboxed, and follows output resolution rather than render resolution. Display scaling
after presentation can disturb the pattern; use the display's native resolution.

Swap eyes reverses the offsets before presentation. A mono source (a frame from RAM) is shown to both eyes.

In the dedicated layouts, post shaders run on both eyes together: the eyes are first composited side by side (or top and bottom) at
render resolution, cropped and swapped, into `stereoComposite_` (side by side for interleaved output).
The chain runs on that with its framebuffers twice as wide (or tall), and each eye then shows its half. So a shader sees one image twice the size, and
effects that depend on the position in the frame (vignette) span both eyes, while ones that sample neighbours
only bleed across the seam by their radius. The overlay and Cardboard VR are off while stereoscopy is on.

Auto render resolution sizes each eye for its frame: the full modes halve it, the half modes don't (their eye
is squeezed along one axis only, and keeps the full resolution along the other).

## Settings overlay

`UI/StereoscopyOverlay.cpp` changes the settings in game, without pausing it. It opens and closes with the
`Stereoscopy overlay` hotkey (Emulator controls, Ctrl+Shift+F1 or L1+L2 on iOS, XInput and SDL pads) or Game
Settings > Stereoscopy Overlay in the desktop menus. Press L1 first, since L2 alone pauses on XInput and SDL.
On touchscreens, assign `Stereoscopy overlay` to a custom touch button or gesture and tap the × in the
top right of the panel to close it. The hotkey
keeps its default in a `controls.ini` from before it existed (`KeepsDefaultIfMissing` in `KeyMap.cpp`).

- **Input.** The overlay takes the keys and axes mapped to the PSP's buttons (D-pad and left stick move and
  change, the confirm button cycles a choice, Triangle restores the default, the cancel button closes), plus
  the arrows, Enter and Escape. The control mapper still gets everything, as it has to see the hotkey, but
  EmuScreen drops button presses, sticks and virtual keys other than the hotkey while it's open, in the
  mapper's callbacks. Dropping them there rather than when queued vkeys are processed matters: Escape both
  closes the overlay and maps to Pause, and the overlay is already closed by the time the queue runs.
- **Convergence** changes by 0.1 per tap. Hold left or right to repeat every 80 ms after
  a 350 ms delay. The step increases to 1 after 1.5 seconds and 10 after 3 seconds.
  Release and tap again for fine adjustment at any value.
- **Changes** apply right away (the mode posts `GPU_CONFIG_CHANGED`, the rest are uniforms). The config is
  saved once, on close, if anything changed, to the game's ini when it has one. The header says which.
- **Drawing.** The panel background is 25% transparent. It's laid out for the whole screen in UI units, then drawn once per eye with that eye's
  viewport (`GetStereoscopyEyeViewports`), so the display's stretch of a half mode eye gives it the right
  aspect. Both eyes get the same image, which puts it at screen depth regardless of the UI depth. Touches are
  mapped back through the eye they land in. Without stereoscopy it's drawn once.
- **Selection** stays in RAM across overlay closes and game changes until the emulator exits. A disabled
  remembered row moves to the next enabled row. It is never saved to config. In interleaved modes the
  panel is drawn once at full size, giving both eyes the same screen-depth image.
- **Overlay position** is a global setting available only in the overlay. Left and right use
  one column. Top and bottom use two columns. Everything scales down together if it doesn't fit.

## Testing

Run StereoDepth, ShaderGenerators, DisplayXRPolicy and DisplayXRLayout in PPSSPPUnitTest.
Compare zero separation with mono in frame dumps. Check the final backbuffer in the app
for anaglyph, eye order, per-eye positioning and interleaving. Headless captures one eye.
Compare Safe and Advanced on the same HUD at nonzero UI depth.

## Known issues

- **AMD GPUs in Intel Macs corrupt single-sampled layered depth.** On a Radeon Pro Vega 20
  (macOS 15), Metal and Vulkan through MoltenVK leave holes in draws that use depth, even with
  separation 0. In 9 of 43 frame dumps, a scattering of pixels (a different set each run) keeps its
  old depth after a clear-mode draw, so later depth tests fail (FlatOut loses the car). The earlier
  developer option showed the same problem. The Intel UHD 630 in the same Mac matches mono in all
  43 dumps.

  In play, Midnight Club: L.A. Remix at native (1x) rendering resolution stretches these holes
  through its low-resolution effects into large blocks. The same frame renders correctly in mono,
  on the Intel UHD 630, or with 2x MSAA. Clearing each slice in a separate pass, keeping depth loaded
  and stored, using a depth format without stencil, disabling lossless compression, writing fragment
  depth explicitly, and padding the framebuffer height did not fix the corruption.

  A tested workaround forced at least 2x MSAA for Midnight Club in stereo at 1x resolution on AMD
  Macs. A driver bug flag (`BROKEN_SINGLE_SAMPLE_LAYERED_DEPTH`) and per-game `StereoMSAA` compat
  flag selected it without changing the saved MSAA setting. The effective sample count was checked
  each frame, and changing it recreated the framebuffers. Small effect targets stayed on the usual
  single-sampled path (`ShouldMultisample`). This avoided the visible corruption, at the cost of GPU
  time, memory, and antialiasing the scene. It was limited to that game because forcing MSAA for all
  stereo games introduced an effects glitch in Final Fantasy Type-0 on Metal.

  The automatic workaround and its flags are not included. The AMD Mac issue remains open;
  selecting 2x MSAA manually avoided it in the tested Midnight Club scene, but can change effects
  in other games.
