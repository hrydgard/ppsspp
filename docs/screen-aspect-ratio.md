# Automatic screen aspect ratio

The automatic screen-aspect option is available under **Graphics → Screen aspect ratio**.

## Settings

- **Automatic screen aspect ratio** enables display-aware framing.
- **Screen aspect mode** selects Automatic or Custom.
- In Custom mode, the existing **Aspect Ratio** projection control remains available.
- The existing 3D camera hacks remain independently controlled.

The settings are stored per game.

## Automatic mode

The feature compares the active output aspect ratio with the PSP's native orientation ratio:

- Landscape: 480:272.
- Portrait: 272:480.

For perspective projections, it adjusts the horizontal projection scale when the output is wider, or the vertical projection scale when the output is taller/narrower. This reveals more of the 3D scene along the axis with additional screen space instead of stretching rendered pixels.

The final presentation rectangle is adjusted to the output frame at the same time. Orthographic projections are not modified, protecting the common 2D/HUD path.

## Rendering and display changes

The projection adjustment is applied in the shared `GetRenderProjMatrix()` path and does not require enabling the separate 3D camera hacks setting. Cached projection uniforms are refreshed when the automatic setting, selected mode, custom ratio, display dimensions, or device orientation changes.

The implementation uses PPSSPP's shared projection path and GLES shader uniform handling.

## Compatibility notes

Games may use non-standard projection matrices, fixed cameras, pre-rendered backgrounds, or unusual HUD layouts. Those cases require game-by-game runtime testing.

## Validation

- [ ] Windows build
- [ ] Android build
- [ ] Vulkan runtime test
- [ ] OpenGL/GLES runtime test
- [ ] Landscape and portrait orientation
- [ ] Square or near-square display
- [ ] Rotation lock and display resize
- [ ] HUD and orthographic elements remain unchanged
- [ ] Representative games with perspective and fixed cameras
