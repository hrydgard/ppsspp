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

## Original ultrawide behavior and FOV

The original ultrawide presentation adjustment from the first project is retained. When automatic screen aspect is disabled, the legacy PSP-framing path is available for standard landscape output wider than 16:9, with the default scale and centered offsets. It does not override integer scaling, VR, overlay-hole layouts, custom offsets, or an enabled automatic-aspect mode.

When automatic mode is enabled, that legacy crop path is bypassed: the perspective projection expands on the axis with extra display space, and the presentation rectangle follows the physical output so the image fills the screen without black bars. This does not stretch the rendered pixels.

The official **Field of view scale** control remains intact and independent. Its value is preserved in the shared perspective-projection calculation; no replacement FOV setting is introduced.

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
