# The Metal backend

A native Metal backend for Mac and iOS (tvOS too), alongside OpenGL, D3D11 and Vulkan. It's selected as
`GPUBackend::METAL` (`--graphics=metal`). It's the only backend in the iOS and tvOS apps, which no longer ship
MoltenVK; Vulkan through MoltenVK stays the default on Mac. Written 2026-10-19; file references will drift.

**Why:** programmable blending. Apple GPUs let a fragment shader read the color it's about to blend with
(`[[color(0)]]`), so PSP blend modes that need shader blending no longer copy the framebuffer for every
draw. MoltenVK can't expose that.

## Where things are

| Path | What |
|---|---|
| `Common/GPU/Metal/MetalRenderManager.h/.mm` | Command recording and replay, push buffers, shader translation, background compiles |
| `Common/GPU/Metal/thin3d_metal.mm` | thin3d's `DrawContext`, for the UI, presentation and the shared GPU code |
| `Common/GPU/Metal/MetalGraphicsContext.h/.mm` | The `GraphicsContext`: device, layer (or an offscreen backbuffer for headless), render thread |
| `GPU/Metal/` | The emulation side: draw engine, shader manager, texture cache, framebuffer manager, `GPU_Metal` |

The backend only exists where `PPSSPP_API(METAL)` is set: Mac and iOS, not the libretro cores. The Objective-C
files are compiled with ARC.

## Shaders

The backend uses the same shaders as Vulkan: the generators emit Vulkan GLSL, glslang compiles it to
SPIR-V, and SPIRV-Cross's `CompilerMSL` turns that into MSL 2.3 (`TranslateVulkanGLSLToMSL`). Generating
MSL directly was considered and dropped. Translation takes about 0.5 to 0.7 ms (glslang) plus 0.2 to 0.4 ms
(SPIRV-Cross) per shader, against around 100 ms for Metal's own compile of the MSL when it isn't in the
system's Metal cache.

- **Bindings:** a Vulkan binding number is used as the Metal buffer, texture and sampler index. The vertex
  buffer is at index 16, and compute shaders' push constants at 15.
- **Coordinates:** `flip_vert_y` makes clip space match Vulkan's, so everything else (viewports,
  framebuffer origin, texture coordinates) matches Vulkan exactly. thin3d reports the Vulkan coordinate
  convention.
- **Framebuffer reads:** the fragment shader generator declares a `subpassInput` for shader blending when
  `FS_BIT_USE_FRAMEBUFFER_FETCH` is set, and SPIRV-Cross (`use_framebuffer_fetch_subpasses`) turns it into
  `[[color(0)]]`. Only Apple GPUs report `framebufferFetchSupported`.
- **Invariance:** functions are compiled with `preserveInvariance`, since multipass effects depend on
  different vertex shaders producing identical positions. It costs no measurable speed.

Shaders are translated when the shader manager creates them, since recording needs the texture masks the
translation produces. The MSL compile and the pipeline state are created on compile threads
(`RunOnCompileThread`). Draws record a `MetalPipelineState` that may still be compiling, and the replay
waits for it, as Vulkan does. Nothing is skipped.

Each game's shader IDs and pipeline keys go to `<discID>.mtlshadercache` (with a checksum, like the Vulkan
and GL caches), and are recreated while the game boots. Cold Wipeout Pure, 5 emulated seconds from a
savestate: 3.0 s with synchronous compiles, 1.6 s with background compiles.

## The render manager

The emulator thread records commands into a chunk, and they're encoded into Metal command buffers on a
render thread (when `bRenderMultiThreading` is on and more than one frame is in flight), or inline at
submit.

- **Lazy passes.** A render pass starts on its first draw, since Metal needs the load actions up front and
  resets all encoder state with each pass. A clear restarts the pass with clear load actions; binding the
  framebuffer that's already bound continues the pass, like Vulkan.
- **Redundant state** is dropped while recording.
- **Pass merging.** The replay merges later passes to the same framebuffer into earlier ones when nothing
  in between reads or overwrites it, by the rules of `VulkanQueueRunner::ApplyRenderPassMerge`. God of War
  went from 41 to 18 render passes a frame.
- **Depth.** A pass where no draw tests or writes depth or stencil neither loads nor stores it. The
  backbuffer's depth is memoryless on Apple GPUs.
- **Uploads** for new textures go in a command buffer of their own, enqueued before the frame's commands.
  Texture scaling's compute dispatches run there too.
- **Lifetimes.** Command buffers don't retain what they use (`commandBufferWithUnretainedReferences`), which
  saves a retain and release per binding. Anything that may still be in use goes through `DeferRelease`,
  which keeps it until the GPU is done with the frame. Frames in flight are limited by a semaphore.
- **Push buffers** keep 256 bytes free after each allocation, since the vertex decoder can write past the
  end of its output.

## Textures and framebuffers

- 16-bit PSP textures (5650, 5551, 4444) stay 16-bit on Apple GPUs, in `B5G6R5Unorm`, `BGR5A1Unorm` and
  `ABGR4Unorm` with a swizzle. Metal names packed channels from the lowest bits up, and the PSP stores red
  lowest.
- At max quality filtering, textures up to 256x256 get a full mip chain, generated with a blit.
- Hardware texture scaling runs the same compute shaders as Vulkan. Shaders with a constant buffer (only the
  smiley test shader) aren't supported.
- Framebuffers are `RGBA8Unorm` with `Depth32Float_Stencil8`. A depth-only or stencil-only copy goes
  through a buffer, since texture copies take both planes.
- MSAA works like the Vulkan backend's: a multisampled framebuffer has multisampled color and depth textures
  that are drawn to and kept between passes, and each pass resolves them into the ordinary ones (depth and
  stencil to sample 0), which everything else reads. Copies between two multisampled framebuffers copy the
  samples too. Metal can't copy a single plane of a multisampled depth/stencil texture, so those copy both.
  With programmable blending, the shader blends each sample with its own color, so edges come out a little
  different from Vulkan's, which blends with the resolved color.
- Readbacks for the GE debugger and screenshots work. Headless has no backbuffer to read, like headless
  Vulkan, and the debugger falls back to the PSP's framebuffer.

## Stereo rendering

Flat stereo (`GPU_USE_SINGLE_PASS_STEREO`) works like Vulkan's multiview, with layered rendering in its place.
Framebuffers are 2D array textures with a layer per eye, and SPIRV-Cross's `multiview` option turns each
vertex shader into one that's drawn as two instances: it works out `gl_ViewIndex` from the instance index and
writes it to `[[render_target_array_index]]`, which the fragment shader reads back. Both stages read a view
mask (first view, view count) at buffer index 18, which the replay sets when a multiview pipeline is bound.

- Game vertex shaders are translated for multiview while stereo is on. thin3d's are translated again for
  multiview when a pipeline first draws to a layered target (Draw2D's draw to both); shaders that use
  `gl_ViewIndex` always are.
- Draws record their instance count: the pass's layer count for a multiview pipeline, 1 otherwise. A pipeline
  is multiview if either shader is, since both read the view mask. Metal refuses a vertex shader that writes
  the layer in a pass with no `renderTargetArrayLength`, so a single-layer pass where a multiview pipeline
  draws (the backbuffer with skip buffer effects, Draw2D to a one-layer target) gets a length of 1.
- Binding one layer of a stereo framebuffer as a texture binds a 2D view of it; all layers, the array.
- Framebuffer copies copy every layer. Readbacks read the first.
- Vertex amplification (Metal's own multiview) would need Apple7 and isn't in SPIRV-Cross, so it isn't used.

Checked by comparing each eye's layer against Vulkan's on the benchmark savestates.

## GPU families

iOS 15, the minimum, still runs on the A8 and A8X (iPad Air 2, iPad mini 4), which are
`MTLGPUFamilyApple2`. Features newer families add are checked with `SupportsAppleFamily()` in
`MetalRenderManager.h`, which is also true for every non-Apple GPU (Mac2 has them all).

| Feature | Needs | Without it |
|---|---|---|
| Texture swizzle | Apple3 | Text textures are RGBA8 instead of R8 with a swizzle |
| 16-bit packed formats (`B5G6R5Unorm` and the like) | Apple3 | 16-bit textures are expanded to 32-bit |
| Depth clip mode (depth clamp) | Apple3 | No depth clamp |
| Sampler compare functions | Apple3 | Not set |
| 2D textures up to 16384 | Apple3 | 8192 |
| Stencil export (`[[stencil]]`) | Apple5 | The stencil upload draws one bit at a time |
| MSAA (for the stencil resolve) | Apple5 | No MSAA, the same rule as the Vulkan backend |
| Clamp to border color | Apple7 on iOS | Clamp to edge |
| Filtering 32-bit float formats (and mipmap generation from them) | Apple9 on iOS | `R32_FLOAT` doesn't claim `FMT_AUTOGEN_MIPS` |
| 16 KB+ of threadgroup memory | Apple4 (16 KB on Apple2/3) | NNEDI3 4x texture scaling is refused, and textures aren't scaled |
| Texture-to-buffer copies at 16-byte offsets | Apple3 (64 on Apple2) | The depth-only or stencil-only framebuffer copy aligns its buffer to 64 |
| Layered rendering (stereo) | Apple5 | No stereo rendering (`multiViewSupported` is false) |

Using a missing feature doesn't fail quietly: Metal's feature check asserts and aborts the app, even
without the validation layer. That's how 2.0 crashed at startup on an iPad Air 2, on the first text
texture, which had a swizzle. The swizzle limit is confirmed on that device; the others come from Apple's
feature set tables. Those list texture swizzle as Apple2, though, so don't trust them over a device. The render
scale is capped at `maxTextureSize / 1024` (1024 being the widest framebuffer), so 8x on Apple2. Not
checked: filtering of the depth format, which Apple GPUs can't do before Apple9. We don't plan to filter
depth textures. How to run a build on an iOS 15 device and read its crash report:
[ios-device-testing.md](ios-device-testing.md).

## Testing

- `PPSSPPHeadless --graphics=metal` renders offscreen, for frame dumps, savestates and the WebSocket debugger.
- With `MTL_DEBUG_LAYER=1`, Metal validates the API use. Lifetime bugs show up more reliably in the app,
  booting and quitting a game with `NSZombieEnabled=YES` too.
- Comparing against Vulkan on the same Mac is the main check. All 1061 frame dumps in `ppsspp-framedumps`,
  rendered with both: 1049 are identical. Of the rest, 10 differ because of programmable blending, and are
  closer to the PSP captures (Tenchu went from about 10,000 differing pixels to 900). The Kurohyou dumps are
  unreliable. The benchmark savestates match Vulkan to within a few levels per channel.
- On iOS, pass launch options through `devicectl`'s process arguments (`--graphics=metal`); the app adds
  `--` options from its own launch arguments.

## Speed

Measured 2026-10-17 on an Apple Silicon Mac, 10 emulated seconds from 8 savestates, against Vulkan through
MoltenVK: wall time from 11.7% lower (Ridge Racer) to 2.6% higher, CPU time 2 to 11% lower. God of War was
6% faster after pass merging; before it, Metal was slower because of the extra render passes.

## Not done

- **Intel and AMD Macs** are untested. They get no programmable blending, no 16-bit textures and no
  memoryless depth (all Apple GPU only), so they take the same paths as other GPUs elsewhere.
- **tvOS** shares the iOS code, but hasn't been built or run with Metal.
- **The dev screen's pipeline list** is Vulkan only.
- **Making Metal the default on Mac, and removing MoltenVK,** come later. Existing iOS installs keep the
  backend saved in their ini; only new installs and reset settings get Metal. The render manager includes
  Vulkan headers for `GLSLtoSPV`, which has to change before MoltenVK can go.
