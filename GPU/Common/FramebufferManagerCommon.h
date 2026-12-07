// Copyright (c) 2012- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

// TODO: We now have the tools in thin3d to nearly eliminate the backend-specific framebuffer managers.
// Here's a list of functionality to unify into FramebufferManagerCommon:
// * DrawActiveTexture
// * BlitFramebuffer
//
// Also, in TextureCache we should be able to unify texture-based depal.

#pragma once

#include <algorithm>
#include <vector>
#include <unordered_map>

#include "Common/CommonTypes.h"
#include "Common/Log.h"
#include "Common/GPU/thin3d.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "GPU/GPU.h"
#include "GPU/GPUDefinitions.h"
#include "GPU/ge_constants.h"
#include "GPU/Common/Draw2D.h"

enum {
	FB_USAGE_DISPLAYED_FRAMEBUFFER = 1,
	FB_USAGE_RENDER_COLOR = 2,
	FB_USAGE_TEXTURE = 4,
	FB_USAGE_CLUT = 8,
	FB_USAGE_DOWNLOAD = 16,
	FB_USAGE_DOWNLOAD_CLEAR = 32,
	FB_USAGE_BLUE_TO_ALPHA = 64,
	FB_USAGE_FIRST_FRAME_SAVED = 128,
	FB_USAGE_RENDER_DEPTH = 256,
	FB_USAGE_COLOR_MIXED_DEPTH = 512,
	FB_USAGE_INVALIDATE_DEPTH = 1024,  // used to clear depth buffers.
};

enum {
	FB_NON_BUFFERED_MODE = 0,
	FB_BUFFERED_MODE = 1,
};

namespace Draw {
	class Framebuffer;
}

class VulkanFBO;
class ShaderWriter;

// We have to track VFBs and depth buffers together, since bits are shared between the color alpha channel
// and the stencil buffer on the PSP.
// Sometimes, virtual framebuffers need to share a Z buffer. We emulate this by copying from on to the next
// when such a situation is detected. In order to reliably detect this, we separately track depth buffers,
// and they know which color buffer they were used with last.
// Two VirtualFramebuffer can occupy the same address range as long as they have different fb_format.
// In that case, the one with the highest colorBindSeq number is the valid one.
struct VirtualFramebuffer {
	u32 fb_address;
	u32 z_address;  // If 0, it's a "RAM" framebuffer.
	u16 fb_stride;
	u16 z_stride;

	// The original PSP format of the framebuffer.
	// In reality they are all RGBA8888 for better quality but this is what the PSP thinks it is. This is necessary
	// when we need to interpret the bits directly (depal or buffer aliasing).
	// NOTE: CANNOT be changed after creation anymore!
	GEBufferFormat fb_format;

	// Since its depth was last cleared, something was drawn writing depth: the scene, not just a sky (Vulkan MSAA with
	// Exact 16-bit blending, DrawEngineVulkan::UpdateSampleMode()).
	bool depthDrawnSinceClear = false;

	Draw::Framebuffer *fbo;

	// width/height: The detected size of the current framebuffer, in original PSP pixels.
	u16 width;
	u16 height;

	// bufferWidth/bufferHeight: The pre-scaling size of the buffer itself. May only be bigger than or equal to width/height.
	// In original PSP pixels - actual framebuffer is this size times the render resolution multiplier.
	// The buffer may be used to render a width or height from 0 to these values without being recreated.
	u16 bufferWidth;
	u16 bufferHeight;

	// renderWidth/renderHeight: The scaled size we render at. May be scaled to render at higher resolutions.
	// These are simply bufferWidth/Height * renderScaleFactor and are thus redundant.
	u16 renderWidth;
	u16 renderHeight;

	// Attempt to keep track of a bounding rectangle of what's been actually drawn. Coarse, but might be smaller
	// than width/height if framebuffer has been enlarged. In PSP pixels.
	u16 drawnWidth;
	u16 drawnHeight;

	// The dimensions at which we are confident that we can read back this buffer without stomping on irrelevant memory.
	u16 safeWidth;
	u16 safeHeight;

	// The scale factor at which we are rendering (to achieve higher resolution).
	u8 renderScaleFactor;
	// Whether it gets MSAA, if it's on.
	bool multisampled;

	u16 usageFlags;

	// These are used to track state to try to avoid buffer size shifting back and forth.
	// You might think that doesn't happen since we mostly grow framebuffers, but we do resize down,
	// if the size has shrunk for a while and the framebuffer is also larger than the stride.
	// At this point, the "safe" size is probably a lie, and we have had various issues with readbacks, so this resizes down to avoid them.
	// An example would be a game that always uses the address 0x00154000 for temp buffers, and uses it for a full-screen effect for 3 frames, then goes back to using it for character shadows or something much smaller.
	u16 newWidth;
	u16 newHeight;

	// The frame number at which this was last resized.
	int lastFrameNewSize;

	// Tracking for downloads-to-CLUT.
	u16 clutUpdatedBytes;

	// Means that the whole image has already been read back to memory.
	bool memoryUpdated;
	// The whole color image is in readbackShadows_, for partial readbacks to copy from. Like memoryUpdated,
	// it holds until the next render to the buffer.
	bool readbackShadowValid;

	// TODO: Fold into usageFlags?
	bool dirtyAfterDisplay;
	bool reallyDirtyAfterDisplay;  // takes frame skipping into account

	// A reinterpret changed the alpha, and the stencil hasn't been rebuilt from it yet.
	bool stencilFromAlphaPending;
	// The part it changed, in the buffer's own pixels (not clipped to it).
	int stencilPendingX1;
	int stencilPendingY1;
	int stencilPendingX2;
	int stencilPendingY2;

	// Global sequence numbers for the last time these were bound.
	// Not based on frames at all. Can be used to determine new-ness of one framebuffer over another,
	// can even be within a frame.
	int colorBindSeq;
	int depthBindSeq;

	// Rendered at 1x as an effect buffer (see FramebufferManagerCommon::IsEffectBuffer).
	bool effectAt1x = false;
	// Its color was read as another format, or it was read from another (see ReinterpretedAt1x), and at 1x for that.
	bool reinterpreted = false;
	bool reinterpretedAt1x = false;

	// These are mainly used for garbage collection purposes and similar.
	// Cannot be used to determine new-ness against a similar other buffer, since they are
	// only at frame granularity. Although, can be used to check for -1 to see if they have ever
	// been affected in that way.
	int last_frame_used;
	int last_frame_attached;
	int last_frame_render;
	int last_frame_displayed;
	int last_frame_clut;
	int last_frame_failed;
	int last_frame_depth_updated = -1;
	int last_frame_depth_render = -1;

	// Convenience methods
	inline int WidthInBytes() const { return width * BufferFormatBytesPerPixel(fb_format); }
	inline int BufferWidthInBytes() const { return bufferWidth * BufferFormatBytesPerPixel(fb_format); }
	inline int FbStrideInBytes() const { return fb_stride * BufferFormatBytesPerPixel(fb_format); }
	inline int ZStrideInBytes() const { return z_stride * 2; }

	inline int Stride(RasterChannel channel) const { return channel == RASTER_COLOR ? fb_stride : z_stride; }
	inline u32 Address(RasterChannel channel) const { return channel == RASTER_COLOR ? fb_address : z_address; }
	inline GEBufferFormat Format(RasterChannel channel) const { return channel == RASTER_COLOR ? fb_format : GE_FORMAT_DEPTH16; }
	inline int BindSeq(RasterChannel channel) const { return channel == RASTER_COLOR ? colorBindSeq : depthBindSeq; }

	// Computed from stride.
	int BufferByteSize(RasterChannel channel) const { return BufferByteStride(channel) * height; }
	int BufferByteStride(RasterChannel channel) const {
		return channel == RASTER_COLOR ? fb_stride * (fb_format == GE_FORMAT_8888 ? 4 : 2) : z_stride * 2;
	}
	int BufferByteWidth(RasterChannel channel) const {
		return channel == RASTER_COLOR ? width * (fb_format == GE_FORMAT_8888 ? 4 : 2) : width * 2;
	}
};

struct FramebufferHeuristicParams {
	u32 fb_address;
	u32 z_address;
	u16 fb_stride;
	u16 z_stride;
	GEBufferFormat fb_format;
	bool isClearingDepth;
	bool isWritingDepth;
	bool isDrawing;
	bool isModeThrough;
	bool isBlending;
	int viewportWidth;
	int viewportHeight;
	int16_t regionWidth;
	int16_t regionHeight;
	int16_t scissorLeft;
	int16_t scissorTop;
	int16_t scissorRight;
	int16_t scissorBottom;
};

struct GEState;
extern GEState gstate;

void GetFramebufferHeuristicInputs(FramebufferHeuristicParams *params, const GEState &gstate);

enum BindFramebufferColorFlags {
	BINDFBCOLOR_SKIP_COPY = 0,
	BINDFBCOLOR_MAY_COPY = 1,
	BINDFBCOLOR_MAY_COPY_WITH_UV = 3,  // includes BINDFBCOLOR_MAY_COPY
	BINDFBCOLOR_APPLY_TEX_OFFSET = 4,
	// Used when rendering to a temporary surface (e.g. not the current render target.)
	BINDFBCOLOR_FORCE_SELF = 8,
	BINDFBCOLOR_UNCACHED = 16,
	// The draw reads only the bits its write mask keeps. See maskCopy_.
	BINDFBCOLOR_MASK_READ = 32,
	// A plain color read, which may be smoothed when it draws an effect buffer over the scene (SmoothEffectComposite).
	BINDFBCOLOR_EFFECT_SOURCE = 64,
	// Exact 16-bit blending's copy shared by several draws (see ColorRoundingShareDraws()).
	BINDFBCOLOR_ROUND_SHARE = 128,
};

enum DrawTextureFlags {
	DRAWTEX_DEFAULT = 0,
	DRAWTEX_NEAREST = 0,
	DRAWTEX_LINEAR = 1,
	DRAWTEX_TO_BACKBUFFER = 8,
	DRAWTEX_DEPTH = 16,
};

inline DrawTextureFlags operator | (DrawTextureFlags lhs, DrawTextureFlags rhs) {
	return DrawTextureFlags((u32)lhs | (u32)rhs);
}

// g_Config.iBloomHack: 0 is off, 1-3 force 1x by framebuffer size. From BLOOMHACK_AUTO up, effect buffers
// are found by how they're used instead.
enum {
	BLOOMHACK_AUTO = 4,  // Effect buffers are rendered at 1x.
	BLOOMHACK_AUTO_SMOOTH = 5,  // Like BLOOMHACK_AUTO, and smoothly scaled up where an effect is drawn over the scene.
	// Outlines found as filters are drawn sharp instead (see DrawCelOutline).
};

// Effect buffers render at 1x.
inline bool BloomHackRendersEffectsAt1x(int bloomHack) {
	return bloomHack == BLOOMHACK_AUTO || bloomHack == BLOOMHACK_AUTO_SMOOTH;
}

enum class TempFBO {
	DEPAL,
	BLIT,
	// For copies of framebuffers (e.g. shader blending.)
	COPY,
	// The same, for a draw reading what it blends over (BINDFBCOLOR_UNCACHED): those are copied for every draw,
	// and in COPY they'd overwrite the copy a draw textures from, which stays as it was (see SelfTextureFitsCache()).
	COPY_UNCACHED,
	// Used for copies when setting color to depth.
	Z_COPY,
	// Used to copy stencil data, means we need a stencil backing.
	STENCIL,
	// Depth moved within one framebuffer, for rendering at an X offset.
	DEPTH_SHIFT,
	// The first samples of a multisampled framebuffer.
	SAMPLE0,
	// A multisampled framebuffer's color, to draw back into its samples (see RestoreSamples).
	MSAA_RESTORE,
	// A copy for draws that read only the bits outside their write mask.
	MASK_COPY,
	// The depth that draws with gstate_c.shaderDepthEqual test against.
	DEPTH_COPY,
	// Effect buffers being scaled up smoothly (see SmoothEffectComposite).
	EFFECT_SOURCE,
	// The two passes of its blur.
	EFFECT_SOURCE_2,
	EFFECT_SOURCE_3,
	// A framebuffer at 1x for a filter effect to read (see FilterSourceAt1x).
	EFFECT_FILTER_SOURCE,
	// The scene scaled down by averaging, for a draw into an effect buffer (see AveragedSourceForEffect).
	EFFECT_AVERAGED_SOURCE,
	// A 1x effect buffer's pieces of the scene, at full resolution (see SaveSceneCopies).
	SCENE_COPY,
	// The passes of DrawCelOutline, and the white texture the game's own draws get instead.
	CEL,
	CEL_2,
	CEL_WHITE,
	// The scene before draws through a soft stencil, and the mask's two forms (see BeginSoftStencil).
	SOFT_STENCIL_SCENE,
	SOFT_STENCIL_MASK,
	// Effects spread under 100%: the brightest around the effect in blocks (two, for the passes down), those grown
	// by a block, the effect with its dark lines filled in (two passes), and the result (see SmoothEffectTexture).
	EFFECT_SPREAD_MAX,
	EFFECT_SPREAD_MAX_2,
	EFFECT_SPREAD_MAX_GROWN,
	EFFECT_SPREAD_CLOSE,
	EFFECT_SPREAD_CLOSE_2,
	EFFECT_SPREAD_RESULT,
	// Exact 16-bit blending's copy shared by several draws (see ColorRoundingShareDraws()).
	ROUND_SHARE,
};

inline Draw::DataFormat GEFormatToThin3D(GEBufferFormat geFormat) {
	switch (geFormat) {
	case GE_FORMAT_4444:
		return Draw::DataFormat::A4R4G4B4_UNORM_PACK16;
	case GE_FORMAT_5551:
		return Draw::DataFormat::A1R5G5B5_UNORM_PACK16;
	case GE_FORMAT_565:
		return Draw::DataFormat::R5G6B5_UNORM_PACK16;
	case GE_FORMAT_8888:
		return Draw::DataFormat::R8G8B8A8_UNORM;
	case GE_FORMAT_DEPTH16:
		return Draw::DataFormat::D16;
	default:
		// TODO: Assert?
		return Draw::DataFormat::UNDEFINED;
	}
}

// Dimensions are in bytes, later steps get to convert back into real coordinates as appropriate.
// Makes it easy to see if blits match etc.
struct BlockTransferRect {
	VirtualFramebuffer *vfb;
	RasterChannel channel;  // We usually only deal with color, but we have limited depth block transfer support now.

	int x_bytes;
	int y;
	int w_bytes;
	int h;

	std::string ToString() const;

	int w_pixels() const {
		return w_bytes / BufferFormatBytesPerPixel(vfb->fb_format);
	}
	int x_pixels() const {
		return x_bytes / BufferFormatBytesPerPixel(vfb->fb_format);
	}
};

namespace Draw {
class DrawContext;
}

struct DrawPixelsEntry {
	Draw::Texture *tex;
	uint64_t contentsHash;
	int frameNumber;
};

struct GPUDebugBuffer;
class VertexDecoder;
class DrawEngineCommon;
class PresentationCommon;
struct OutputParams;
class ShaderManagerCommon;
class TextureCacheCommon;
struct DisplayLayoutConfig;

class FramebufferManagerCommon {
public:
	FramebufferManagerCommon(const FramebufferManagerCommon &) = delete;
	FramebufferManagerCommon &operator=(const FramebufferManagerCommon &) = delete;
	FramebufferManagerCommon(Draw::DrawContext *draw);
	virtual ~FramebufferManagerCommon();

	void SetTextureCache(TextureCacheCommon *tc) {
		textureCache_ = tc;
	}
	void SetShaderManager(ShaderManagerCommon * sm) {
		shaderManager_ = sm;
	}
	void SetDrawEngine(DrawEngineCommon *td) {
		drawEngine_ = td;
	}
	DrawEngineCommon *GetDrawEngine() const {
		return drawEngine_;
	}

	void Init(int msaaLevel);
	virtual void BeginFrame(const DisplayLayoutConfig &config);
	void SetDisplayFramebuffer(u32 framebuf, u32 stride, GEBufferFormat format);
	void DestroyFramebuf(VirtualFramebuffer *v);

	VirtualFramebuffer *DoSetRenderFrameBuffer(FramebufferHeuristicParams &params, u32 skipDrawReason);
	VirtualFramebuffer *SetRenderFrameBuffer(bool framebufChanged, int skipDrawReason, bool *changed) {
		// Inlining this part since it's so frequent.
		if (!framebufChanged && currentRenderVfb_) {
			currentRenderVfb_->last_frame_render = gpuStats.totals.numFlips;
			currentRenderVfb_->dirtyAfterDisplay = true;
			if (!skipDrawReason)
				currentRenderVfb_->reallyDirtyAfterDisplay = true;
			*changed = false;
			return currentRenderVfb_;
		} else {
			// This is so that we will be able to drive DoSetRenderFramebuffer with inputs
			// that come from elsewhere than gstate.
			FramebufferHeuristicParams inputs;
			GetFramebufferHeuristicInputs(&inputs, gstate);
			VirtualFramebuffer *vfb = DoSetRenderFrameBuffer(inputs, skipDrawReason);
			_dbg_assert_msg_(vfb, "DoSetRenderFramebuffer must return a valid framebuffer.");
			_dbg_assert_msg_(currentRenderVfb_, "DoSetRenderFramebuffer must set a valid framebuffer.");
			*changed = true;
			return vfb;
		}
	}
	void SetDepthFrameBuffer(bool isClearingDepth);

	void RebindFramebuffer(const char *tag);
	std::vector<const VirtualFramebuffer *> GetFramebufferList() const;

	void PrepareCopyDisplayToOutput(const DisplayLayoutConfig &config, bool reallyDirty);
	void CopyDisplayToOutput(const DisplayLayoutConfig &config);

	bool NotifyFramebufferCopy(u32 src, u32 dest, int size, GPUCopyFlag flags, u32 skipDrawReason);
	void PerformWriteFormattedFromMemory(u32 addr, int size, int width, GEBufferFormat fmt, int rectWidth);
	void WriteRectFromMemory(u32 addr, int size, int stride, GEBufferFormat fmt, int rectWidth);
	void UpdateFromMemory(u32 addr, int size);
	void ApplyClearToMemory(int x1, int y1, int x2, int y2, u32 clearColor);
	bool PerformWriteStencilFromMemory(u32 addr, int size, WriteStencil flags);
	bool ReadbackStencilToMemory(u32 addr, int size);
	void WriteStencilFromFramebufferAlpha(VirtualFramebuffer *dst);
	void RebuildPendingStencil(VirtualFramebuffer *vfb);
	// Call before a draw to the current render target. Rebuilds its stencil if a reinterpret left it pending
	// and the draw uses the stencil.
	void RebuildStencilIfPending(VirtualFramebuffer *vfb) {
		if (vfb->stencilFromAlphaPending) {
			RebuildPendingStencil(vfb);
		}
	}

	// We changed our depth mode, gotta start over.
	// Ideally, we should convert depth buffers here, not just clear them.
	void ClearAllDepthBuffers();

	// Returns true if it's sure this is a direct FBO->FBO transfer and it has already handle it.
	// In that case we hardly need to actually copy the bytes in VRAM, they will be wrong anyway (unless
	// read framebuffers is on, in which case this should always return false).
	// If this returns false, a memory copy will happen and NotifyBlockTransferAfter will be called.
	bool NotifyBlockTransferBefore(u32 dstBasePtr, int dstStride, int dstX, int dstY, u32 srcBasePtr, int srcStride, int srcX, int srcY, int w, int h, int bpp, u32 skipDrawReason);

	// This gets called after the memory copy, in case NotifyBlockTransferBefore returned false.
	// Otherwise it doesn't get called.
	void NotifyBlockTransferAfter(u32 dstBasePtr, int dstStride, int dstX, int dstY, u32 srcBasePtr, int srcStride, int srcX, int srcY, int w, int h, int bpp, u32 skipDrawReason);

	bool BindFramebufferAsColorTexture(int stage, VirtualFramebuffer *framebuffer, int flags, int layer);
	// A draw into the current render target samples the color of src. Feeds the effect buffer detection.
	// Effect buffers (FramebufferEffects.cpp): the calls from the rest of the GPU code.
	void NotifyEffectTextureBound(VirtualFramebuffer *framebuffer);
	Draw::Framebuffer *EffectDepalTexture(const VirtualFramebuffer *framebuffer, Draw::Framebuffer *depalFBO, int depalWidth, bool celOutline);
	// Returns whether the draw goes through the soft stencil.
	bool NotifyEffectThroughDraw(VirtualFramebuffer *vfb, const void *verts, const void *inds, int count, const VertexDecoder *decoder, u32 vertexType, const DrawnBounds &drawnBounds);
	bool SoftStencilChanges(bool softStencil) const;
	void SetSoftStencil(bool softStencil);
	void NotifyFramebufferSampled(VirtualFramebuffer *src);
	// The framebuffer a through mode draw into dst reads, if its texture is one (the newest at that address).
	VirtualFramebuffer *GetThroughDrawSource(u32 texAddr, const VirtualFramebuffer *dst) const;
	// A through mode draw into dst reads src with its texture coordinates offset by (dx, dy) from its positions,
	// and nearby if some of its vertices have them a pixel or two off that. Feeds the effect buffer detection:
	// see EFFECT_SIGNAL_FILTERED.
	void NotifyThroughDrawOffset(VirtualFramebuffer *src, VirtualFramebuffer *dst, float dx, float dy, bool nearby, const ThroughDrawBounds &bounds);
	// "Lower resolution for effects" changed since the framebuffers were made, which needs them remade.
	bool BloomHackChanged() const {
		return bloomHack_ != EffectiveBloomHack();
	}
	// The current draw puts an effect buffer over a framebuffer that isn't one, with Effects opacity Off.
	bool SkipsEffectDraw(const VirtualFramebuffer *target) const;
	// Drawing src, an effect buffer, over the current render target, with Auto (smooth).
	bool DrawsEffectOverScene(const VirtualFramebuffer *src) const;
	// Drawing src, an effect buffer, over a 16-bit scene with an Auto level: its Effect16BitMode, else 0.
	u8 Effect16BitForComposite(const VirtualFramebuffer *src) const;
	// Auto (smooth) scales src up smoothly where it's drawn over the current render target (SmoothEffectComposite).
	bool SmoothsEffectComposite(const VirtualFramebuffer *src) const;
	// The same for a texture made from it, like a depal pass's output. w x h at 1x. masked is
	// EffectCompositeIsMasked(). Returns nullptr on failure, and leaves another render target bound.
	Draw::Framebuffer *SmoothEffectTexture(Draw::Framebuffer *from, int w, int h, bool masked, float blurScale = 1.0f, bool applyOpacity = true);
	// The current draw is limited to part of the scene by a stencil test (see SmoothEffectTexture).
	static bool EffectCompositeIsMasked();
	// The current draw multiplies the scene by the effect, so it's dark lines or shading (see SmoothEffectTexture).
	static bool EffectCompositeDarkens();
	// The current draw darkens the scene where the effect is bright: a shadow (see SmoothEffectTexture).
	static bool EffectCompositeShadows();
	// Auto (smooth): the current draw multiplies the scene by an outline found as a filter (see DrawCelOutline).
	bool DrawsCelOutline(const VirtualFramebuffer *src) const;
	// Draws the outline over the scene once a frame, and returns a white texture for the game's own draws.
	Draw::Framebuffer *DrawCelOutline(const VirtualFramebuffer *src, Draw::Framebuffer *factor);
	// Auto (smooth): a draw from effect buffer src over the current target, limited by the stencil test. The game's
	// stencil there is usually the squares of its sprites, sharp at any resolution, so the draws' edges are faded.
	bool DrawsThroughSoftStencil(const VirtualFramebuffer *src) const;
	// Call with the draws before flushed. Saves the scene, which the draws then fade into at their stencil's edges
	// when EndSoftStencil is called (with them flushed too). Does nothing if already begun with the same test.
	void BeginSoftStencil();
	void EndSoftStencil();
	bool InSoftStencil() const { return softStencilVfb_ != nullptr; }
	bool SoftStencilMatches() const { return softStencilVfb_ && softStencilVfb_ == currentRenderVfb_ && softStencilParam_ == SoftStencilParam(); }
	// The parameters of the current stencil test, as DRAW2D_STENCIL_MASK takes them.
	static int SoftStencilParam();
	// A framebuffer's color was read as another format (see GPUCommon::BeginHostFrame).
	bool ReinterpretsColor() const {
		return reinterpretsColor_;
	}
	bool SmoothsEffects() const {
		return bloomHack_ == BLOOMHACK_AUTO_SMOOTH;
	}
	bool TracksEffectBuffers() const {
		return bloomHack_ >= BLOOMHACK_AUTO && renderScaleFactor_ != 1 && useBufferedRendering_;
	}
	void ReadFramebufferToMemory(VirtualFramebuffer *vfb, int x, int y, int w, int h, RasterChannel channel, Draw::ReadbackMode mode);
	// Reads the rows covering size bytes from the start of the framebuffer at addr. Returns false if there is none.
	bool ReadbackFramebufferRows(u32 addr, int size, Draw::ReadbackMode mode);

	void DownloadFramebufferForClut(u32 fb_address, u32 loadBytes);
	bool DrawFramebufferToOutput(const DisplayLayoutConfig &config, const u8 *srcPixels, int srcStride, GEBufferFormat srcPixelFormat);

	// TODO: Should split into one that uses config, and one that doesn't.
	void DrawPixels(VirtualFramebuffer *vfb, int dstX, int dstY, const u8 *srcPixels, GEBufferFormat srcPixelFormat, int srcStride, int width, int height, RasterChannel channel, const char *tag);

	size_t NumVFBs() const { return vfbs_.size(); }

	u32 PrevDisplayFramebufAddr() const {
		return prevDisplayFramebuf_ ? prevDisplayFramebuf_->fb_address : 0;
	}
	u32 CurrentDisplayFramebufAddr() const {
		return displayFramebuf_ ? displayFramebuf_->fb_address : 0;
	}

	u32 DisplayFramebufAddr() const {
		return displayFramebufPtr_;
	}
	// Whether the displayed framebuffer has a new frame to present since the last call, for
	// GPUCommonHW's FramebufferDirty() (really = false) and FramebufferReallyDirty() (really = true),
	// which each consume their own flags.
	bool ConsumeDisplayDirty(bool really);
	u32 DisplayFramebufStride() const {
		return displayStride_;
	}
	GEBufferFormat DisplayFramebufFormat() const {
		return displayFormat_;
	}

	bool UseBufferedRendering() const {
		return useBufferedRendering_;
	}

	void ForceUseBufferedRendering(bool buf) {
		useBufferedRendering_ = true;
	}

	// TODO: Maybe just include the last depth buffer address in this, too.
	bool MayIntersectFramebufferColor(u32 start) const {
		// Clear the cache/kernel bits.
		start &= 0x3FFFFFFF;
		if (Memory::IsVRAMAddress(start))
			start &= 0x041FFFFF;
		// Most games only have two framebuffers at the start.
		if (start >= framebufColorRangeEnd_ || start < PSP_GetVidMemBase()) {
			return false;
		}
		return true;
	}

	VirtualFramebuffer *GetCurrentRenderVFB() const {
		return currentRenderVfb_;
	}

	// This only checks for the color channel, and if there are multiple overlapping ones
	// with different color depth, this might get things wrong.
	// DEPRECATED FOR NEW USES - avoid whenever possible.
	VirtualFramebuffer *GetVFBAt(u32 addr) const;

	// This will only return exact matches of addr+stride+format.
	VirtualFramebuffer *GetExactVFB(u32 addr, int stride, GEBufferFormat format) const;
	VirtualFramebuffer *FindDebugVFB(u32 fb_address, int fb_stride) const;

	// If this doesn't find the exact VFB, but one with a different color format with matching stride,
	// it'll resolve the newest one at address to the format requested, and return that.
	VirtualFramebuffer *ResolveVFB(u32 addr, int stride, GEBufferFormat format);

	// Utility to get the display VFB.
	VirtualFramebuffer *GetDisplayVFB();

	int GetRenderWidth() const { return currentRenderVfb_ ? currentRenderVfb_->renderWidth : 480; }
	int GetRenderHeight() const { return currentRenderVfb_ ? currentRenderVfb_->renderHeight : 272; }
	int GetTargetWidth() const { return currentRenderVfb_ ? currentRenderVfb_->width : 480; }
	int GetTargetHeight() const { return currentRenderVfb_ ? currentRenderVfb_->height : 272; }
	int GetTargetBufferWidth() const { return currentRenderVfb_ ? currentRenderVfb_->bufferWidth : 480; }
	int GetTargetBufferHeight() const { return currentRenderVfb_ ? currentRenderVfb_->bufferHeight : 272; }
	int GetTargetStride() const { return currentRenderVfb_ ? currentRenderVfb_->fb_stride : 512; }
	GEBufferFormat GetTargetFormat() const { return currentRenderVfb_ ? currentRenderVfb_->fb_format : displayFormat_; }

	void SetColorUpdated(int skipDrawReason) {
		if (currentRenderVfb_) {
			SetColorUpdated(currentRenderVfb_, skipDrawReason);
		}
	}
	void SetSafeSize(int w, int h);

	void NotifyRenderResized(const DisplayLayoutConfig &config, int msaaLevel);
	virtual void NotifyDisplayResized();
	void NotifyConfigChanged();

	void CheckPostShaders(const DisplayLayoutConfig &config);

	virtual void DestroyAllFBOs();

	virtual void DeviceLost();
	virtual void DeviceRestore(Draw::DrawContext *draw);

	// msaaLevel is only used for DEPTH_SHIFT, which needs the samples of the framebuffer it shifts.
	Draw::Framebuffer *GetTempFBO(TempFBO reason, u16 w, u16 h, int msaaLevel = 0);
	// A single-sampled copy of the first sample of each pixel of a multisampled framebuffer, or null if it isn't
	// multisampled or the backend can't. For reading colors as values, which averaging the samples would corrupt.
	Draw::Framebuffer *CopyColorSample0(VirtualFramebuffer *vfb);
	// A multisampled framebuffer drawn on without its samples (Draw::Framebuffer::SamplesUpToDate()) has them
	// drawn over with what it has, so the rest is multisampled again. Rebinds it.
	bool RestoreSamples(VirtualFramebuffer *vfb);

	// Debug features
	virtual bool GetFramebuffer(u32 fb_address, int fb_stride, GEBufferFormat format, GPUDebugBuffer &buffer, int maxRes);
	// The 480x272 the display shows, wherever in a framebuffer it is.
	bool GetDisplayFramebuffer(GPUDebugBuffer &buffer, int maxRes);
	virtual bool GetDepthbuffer(u32 fb_address, int fb_stride, u32 z_address, int z_stride, GPUDebugBuffer &buffer);
	virtual bool GetStencilbuffer(u32 fb_address, int fb_stride, GPUDebugBuffer &buffer);
	virtual bool GetOutputFramebuffer(GPUDebugBuffer &buffer);

	const std::vector<VirtualFramebuffer *> &Framebuffers() const {
		return vfbs_;
	}

	Draw2D *GetDraw2D() {
		return &draw2D_;
	}

	// If a vfb with the target format exists, resolve it (run CopyToColorFromOverlappingFramebuffers).
	// If it doesn't exist, create it and do the same.
	// Returns the resolved framebuffer.
	VirtualFramebuffer *ResolveFramebufferColorToFormat(VirtualFramebuffer *vfb, GEBufferFormat newFormat);

	Draw2DPipeline *Get2DPipeline(Draw2DShader shader);
	Draw2DPipeline *GetEffect2DPipeline(Draw2DShader shader);  // The effect passes' shaders, in Draw2DEffects.cpp.

	// If from==to, returns a copy pipeline.
	Draw2DPipeline *GetReinterpretPipeline(GEBufferFormat from, GEBufferFormat to, float *scaleFactorX);

	// Public to be used from the texture cache's depal shenanigans.
	void BlitUsingRaster(
		Draw::Framebuffer *src, float srcX1, float srcY1, float srcX2, float srcY2,
		Draw::Framebuffer *dest, float destX1, float destY1, float destX2, float destY2,
		bool linearFilter,
		int scaleFactor,  // usually unused, except for swizzle...
		Draw2DPipeline *pipeline, const char *tag);

	void ReleasePipelines();

	int GetMSAALevel() const {
		return msaaLevel_;
	}

	void DiscardFramebufferCopy() {
		currentFramebufferCopy_ = nullptr;
		maskCopy_ = nullptr;
		depthCopy_ = nullptr;
		roundShareCopy_ = nullptr;
		roundShareDrawCount_ = 0;
	}
	// Exact 16-bit blending's shared copy (ColorRoundingShareDraws()). Draws that don't go through it write over
	// what it has: a draw sharing it there needs a new one.
	bool HasRoundShareCopy() const {
		return roundShareCopy_ != nullptr;
	}
	void NoteRoundShareOverwrite(const DrawnBounds &bounds) {
		roundShareOverwritten_.Add(bounds);
	}
	bool RoundShareOverwritten(const DrawnBounds &bounds) const {
		return bounds.Intersects(roundShareOverwritten_);
	}
	// How many draws sharing the copy already cover some of bounds (each change was worked out from the copy, not
	// from the ones under it), then counts this one. Bounds past the list's room count as covering everything.
	int NoteRoundShareDraw(const DrawnBounds &bounds) {
		int under = roundShareDrawCount_ > MAX_ROUND_SHARE_DRAWS ? roundShareDrawCount_ - MAX_ROUND_SHARE_DRAWS : 0;
		const int listed = std::min(roundShareDrawCount_, MAX_ROUND_SHARE_DRAWS);
		for (int i = 0; i < listed; i++) {
			if (bounds.Intersects(roundShareDraws_[i])) {
				under++;
			}
		}
		if (roundShareDrawCount_ < MAX_ROUND_SHARE_DRAWS) {
			roundShareDraws_[roundShareDrawCount_] = bounds;
		}
		roundShareDrawCount_++;
		return under;
	}
	// Where the draw being flushed can read the framebuffer from its shader (only at its own pixels), so a copy
	// for it needs only that. Empty when not known: then the copy is of all of it.
	void SetShaderReadBounds(const DrawnBounds &bounds) {
		shaderReadBounds_ = bounds;
	}
	void ClearShaderReadBounds() {
		shaderReadBounds_.Clear();
	}
	// Whether a draw went through the shared copy since the last call.
	bool TakeRoundShareUsed() {
		const bool used = roundShareUsed_;
		roundShareUsed_ = false;
		return used;
	}
	void DiscardRoundShareCopy() {
		roundShareCopy_ = nullptr;
		roundShareDrawCount_ = 0;
	}
	// Binds a copy of the current render target's depth, for gstate_c.shaderDepthEqual. The copy is kept until
	// DiscardDepthCopy(), which the caller does when a draw may have changed the depth.
	bool BindDepthCopyAsTexture(int stage);
	void DiscardDepthCopy() {
		depthCopy_ = nullptr;
	}
	// The target hasn't changed, but texturing from it should see the latest drawing.
	void DiscardSelfTextureCopy() {
		currentFramebufferCopy_ = nullptr;
	}
	bool HasSelfTextureCopy() const {
		return currentFramebufferCopy_ != nullptr;
	}
	// A draw into the current render target after the self-texturing copy was taken.
	void NoteDrawAfterSelfTextureCopy(const DrawnBounds &bounds) {
		drawnSinceSelfTextureCopy_.Add(bounds);
	}
	// Call before a draw to the current render target.
	void CheckMaskCopy(const VirtualFramebuffer *vfb) {
		if (maskCopy_) {
			CheckMaskCopyStillValid(vfb);
		}
	}
	void CheckMaskCopyStillValid(const VirtualFramebuffer *vfb);

	bool PresentedThisFrame() const;
	void SetPresentationOutput(const OutputParams *output);
	bool PresentsToOtherOutput() const;

	const std::vector<VirtualFramebuffer *> &GetVFBs() const {
		return vfbs_;
	}

	// Hack, only needed for non-buffered rendering.
	const DisplayLayoutConfig &GetDisplayLayoutConfigCopy() const {
		return displayLayoutConfigCopy_;
	}

	// For the debugger.
	inline int PeekBindSeqCount() const { return fbBindSeqCount_; }

protected:
	// With shadow, writes there instead of to PSP memory, at the same offsets from the buffer's address.
	virtual void ReadbackFramebuffer(VirtualFramebuffer *vfb, int x, int y, int w, int h, RasterChannel channel, Draw::ReadbackMode mode, u8 *shadow = nullptr);
	bool ReadFromShadow(VirtualFramebuffer *vfb, int x, int y, int w, int h);
	static int ShadowWidth(const VirtualFramebuffer *vfb) {
		return std::min((int)vfb->bufferWidth, (int)vfb->fb_stride);
	}
	// Used for when a shader is required, such as GLES.
	virtual bool ReadbackDepthbuffer(Draw::Framebuffer *fbo, int x, int y, int w, int h, uint16_t *pixels, int pixelsStride, int destW, int destH, Draw::ReadbackMode mode);
	virtual bool ReadbackStencilbuffer(Draw::Framebuffer *fbo, int x, int y, int w, int h, uint8_t *pixels, int pixelsStride, Draw::ReadbackMode mode);
	void SetViewport2D(int x, int y, int w, int h);
	Draw::Texture *MakePixelTexture(const u8 *srcPixels, GEBufferFormat srcPixelFormat, int srcStride, int width, int height);
	void DrawActiveTexture(float x, float y, float w, float h, float destW, float destH, float u0, float v0, float u1, float v1, int uvRotation, int flags);

	void CopyToColorFromOverlappingFramebuffers(VirtualFramebuffer *dest);
	// Returns true if it copied depth into dest.
	bool CopyToDepthFromOverlappingFramebuffers(VirtualFramebuffer *dest);

	bool UpdateRenderSize(int msaaLevel);
	bool ShouldMultisample(const VirtualFramebuffer *vfb) const;

	void FlushBeforeCopy();
	virtual void DecimateFBOs();  // keeping it virtual to let D3D do a little extra

	// Used by ReadFramebufferToMemory and later framebuffer block copies
	void BlitFramebuffer(VirtualFramebuffer *dst, int dstX, int dstY, VirtualFramebuffer *src, int srcX, int srcY, int w, int h, int bpp, RasterChannel channel, const char *tag);

	void CopyFramebufferForColorTexture(VirtualFramebuffer *dst, VirtualFramebuffer *src, int flags, int layer, bool *partial, DrawnBounds *copied = nullptr);

	void EstimateDrawingSize(u32 fb_address, int fb_stride, GEBufferFormat fb_format, int viewport_width, int viewport_height, int region_width, int region_height, int scissor_width, int scissor_height, int &drawing_width, int &drawing_height);

	void NotifyRenderFramebufferCreated(VirtualFramebuffer *vfb);
	static void NotifyRenderFramebufferUpdated(VirtualFramebuffer *vfb);
	void NotifyRenderFramebufferSwitched(VirtualFramebuffer *prevVfb, VirtualFramebuffer *vfb, bool isClearingDepth);

	// Returns true if it copied.
	bool BlitFramebufferDepth(VirtualFramebuffer *src, VirtualFramebuffer *dst, bool allowSizeMismatch = false);
	void CopyDepthRect(Draw::Framebuffer *src, int srcX, int srcY, Draw::Framebuffer *dst, int dstX, int dstY, int w, int h, int scaleFactor, const char *tag);
	void ShiftDepthForOffsetRendering(VirtualFramebuffer *vfb, int xOffset);
	void EnsureStencilWritePipeline(bool useExportShader);
	void DrawStencilWritePasses(GEBufferFormat format, int values, u8 usedBits, bool useExportShader);

	void ResizeFramebufFBO(VirtualFramebuffer *vfb, int w, int h, bool force = false, bool skipCopy = false);

	static bool ShouldDownloadFramebufferColor(const VirtualFramebuffer *vfb);
	static bool ShouldDownloadFramebufferDepth(const VirtualFramebuffer *vfb);
	void DownloadFramebufferOnSwitch(VirtualFramebuffer *vfb);
	VirtualFramebuffer *FindDisplayVFB(u32 fbaddr, u32 *offsetX, u32 *offsetY);
	VirtualFramebuffer *FindDisplayContainingVFB(u32 addr) const;
	bool ReadFramebufferForDebug(VirtualFramebuffer *vfb, int x, int y, int w, int h, GPUDebugBuffer &buffer, int maxScaleFactor);

	bool FindTransferFramebuffer(u32 basePtr, int stride, int x, int y, int w, int h, int bpp, bool destination, BlockTransferRect *rect);

	VirtualFramebuffer *FindDownloadTempBuffer(VirtualFramebuffer *vfb, RasterChannel channel);
	virtual void UpdateDownloadTempBuffer(VirtualFramebuffer *nvfb) {}

	VirtualFramebuffer *CreateRAMFramebuffer(uint32_t fbAddress, int width, int height, int stride, GEBufferFormat format);

	void UpdateFramebufUsage(VirtualFramebuffer *vfb) const;

	int GetFramebufferLayers() const;

	static void SetColorUpdated(VirtualFramebuffer *dstBuffer, int skipDrawReason) {
		dstBuffer->memoryUpdated = false;
		dstBuffer->readbackShadowValid = false;
		dstBuffer->clutUpdatedBytes = 0;
		dstBuffer->dirtyAfterDisplay = true;
		dstBuffer->drawnWidth = dstBuffer->width;
		dstBuffer->drawnHeight = dstBuffer->height;
		if ((skipDrawReason & SKIPDRAW_SKIPFRAME) == 0)
			dstBuffer->reallyDirtyAfterDisplay = true;
	}

	// For use when binding.
	inline int GetBindSeqCount() { return fbBindSeqCount_++; }

	static SkipGPUReadbackMode GetSkipGPUReadbackMode();

	PresentationCommon *presentation_ = nullptr;

	Draw::DrawContext *draw_ = nullptr;

	TextureCacheCommon *textureCache_ = nullptr;
	ShaderManagerCommon *shaderManager_ = nullptr;
	DrawEngineCommon *drawEngine_ = nullptr;

	bool needBackBufferYSwap_ = false;

	u32 displayFramebufPtr_ = 0;
	// For ConsumeDisplayDirty(): the address displayed before the latest switch, whether a switch hasn't
	// been reported yet (one flag per caller), and how many checks ago the latest switch was.
	u32 displaySwitchedFromPtr_ = 0;
	bool displaySwitched_ = false;
	bool displaySwitchedReally_ = false;
	int displayChecksSinceSwitch_ = 0;
	u32 displayStride_ = 0;
	GEBufferFormat displayFormat_ = GE_FORMAT_565;
	u32 prevDisplayFramebufPtr_ = 0;

	int fbBindSeqCount_ = 0;

	VirtualFramebuffer *displayFramebuf_ = nullptr;
	VirtualFramebuffer *prevDisplayFramebuf_ = nullptr;
	VirtualFramebuffer *prevPrevDisplayFramebuf_ = nullptr;
	int frameLastFramebufUsed_ = 0;

	VirtualFramebuffer *currentRenderVfb_ = nullptr;

	Draw::Framebuffer *currentFramebufferCopy_ = nullptr;
	Draw::Framebuffer *roundShareCopy_ = nullptr;
	const VirtualFramebuffer *roundShareVfb_ = nullptr;
	bool roundShareUsed_ = false;
	DrawnBounds roundShareOverwritten_{};
	static constexpr int MAX_ROUND_SHARE_DRAWS = 64;
	DrawnBounds roundShareDraws_[MAX_ROUND_SHARE_DRAWS]{};
	int roundShareDrawCount_ = 0;
	DrawnBounds shaderReadBounds_{};
	// A copy of only the part a draw read is kept when the texture fits in the PSP's texture cache (see
	// BindFramebufferAsColorTexture), for draws of the same texture that read inside that part.
	bool currentFramebufferCopyPartial_ = false;
	DrawnBounds currentFramebufferCopyRect_{};
	u32 currentFramebufferCopyTexKey_[2]{};
	// What's been drawn over the render target since currentFramebufferCopy_ was taken, in its pixels.
	DrawnBounds drawnSinceSelfTextureCopy_{};
	// A draw with a write mask only reads the bits the mask keeps, and doesn't change them. So while the same
	// mask draws on, without blending or a logic op, one copy serves every draw: DBZ Tenkaichi Tag Team draws
	// its shadows one bit at a time, which took a copy per flush.
	Draw::Framebuffer *maskCopy_ = nullptr;
	const VirtualFramebuffer *maskCopyVfb_ = nullptr;
	u32 maskCopyMask_ = 0;

	// See BindDepthCopyAsTexture.
	Draw::Framebuffer *depthCopy_ = nullptr;
	const VirtualFramebuffer *depthCopyVfb_ = nullptr;

	// The range of PSP memory that may contain FBOs.  So we can skip iterating.
	u32 framebufColorRangeEnd_ = 0;

	bool useBufferedRendering_ = false;
	bool postShaderIsUpscalingFilter_ = false;
	bool postShaderIsSupersampling_ = false;

	std::vector<VirtualFramebuffer *> vfbs_;
	std::vector<VirtualFramebuffer *> bvfbs_; // blitting framebuffers (for download)

	std::vector<DrawPixelsEntry> drawPixelsCache_;

	// Whole color buffers, read back for partial readbacks to copy from (see ReadFramebufferToMemory).
	std::unordered_map<const VirtualFramebuffer *, std::vector<u8>> readbackShadows_;

	// Sampled in BeginFrame/UpdateSize for safety.
	float renderWidth_ = 0.0f;
	float renderHeight_ = 0.0f;

	int msaaLevel_ = 0;
	int renderScaleFactor_ = 1;
	int pixelWidth_ = 0;
	int pixelHeight_ = 0;
	int bloomHack_ = 0;
	bool updatePostShaders_ = false;
	bool ReinterpretedAt1x(const VirtualFramebuffer *vfb) const;
	static int EffectiveBloomHack();
	void ForgetEffectFramebuffer(const VirtualFramebuffer *v);
	void ResetEffects();
	void UpdateEffectRenderTarget(VirtualFramebuffer *vfb);
	Draw::Framebuffer *EffectTextureFor(VirtualFramebuffer *framebuffer, int flags);
	void ReleaseEffectPipelines();

	// Effect buffers (bloom, glow, blur) found by how they're drawn and sampled, for the Auto levels of
	// "Lower resolution for effects". Keyed by EffectKey(), the address: games keep framebuffers of several
	// sizes over the same memory, which are parts of one effect (God of War has 864, 736 and 480 wide ones at
	// one address), and they need to be at the same scale, or the copies between them show 1x texels.
	// Each buffer collects signals over its use, and is an effect buffer once their weights (EffectSignalWeight)
	// add up to EFFECT_SCORE_THRESHOLD. A single signal is never enough.
	enum EffectSignal : u16 {
		EFFECT_SIGNAL_DOWNSAMPLED = 1,  // Drawn from a framebuffer at least twice its size.
		EFFECT_SIGNAL_CHAINED = 2,      // Drawn from a candidate (see below) without being enlarged: blur passes.
		EFFECT_SIGNAL_FEEDS_CHAIN = 4,  // A candidate drawn into another one (the next blur pass).
		EFFECT_SIGNAL_UPSAMPLED = 8,    // Drawn into a framebuffer at least twice its size.
		EFFECT_SIGNAL_BLENDED = 16,     // That, blended over what's there: how glows, blurs and the like are put over the scene.
		EFFECT_SIGNAL_SMALL = 32,       // Small enough for the Balanced size preset.
		EFFECT_SIGNAL_FILTERED = 64,    // Copied from another framebuffer, then drawn from it again a pixel or less off (a filter).
		EFFECT_SIGNAL_FILTERS = 128,    // Filtered, and drawn into another framebuffer that way too.
		EFFECT_SIGNAL_BLURS_ITSELF = 256,  // Drawn over itself, blended, a pixel or two off at least twice: a soft shadow.
		// A candidate is a buffer that may be part of an effect chain, which takes one of these.
		EFFECT_SIGNALS_CANDIDATE = EFFECT_SIGNAL_DOWNSAMPLED | EFFECT_SIGNAL_CHAINED,
	};
	enum {
		EFFECT_SCORE_THRESHOLD = 8,
	};
	struct EffectBufferInfo {
		u16 signals = 0;
		bool confirmed = false;
		// A filter multiplied over the scene: an outline (see DrawCelOutline).
		bool multiplied = false;
	};
	static int EffectSignalWeight(EffectSignal signal);
	static bool GetQueuedDrawScale(bool *shrinks, bool *grows);
	void AddEffectSignals(const VirtualFramebuffer *vfb, u16 signals);
	void NotifyEffectBufferDisplayed(const VirtualFramebuffer *vfb);
	void SetEffect16Bit(const VirtualFramebuffer *vfb);
	static u64 EffectKey(const VirtualFramebuffer *vfb);
	bool IsEffectBuffer(const VirtualFramebuffer *vfb) const;
	bool MayBeEffectBuffer(const VirtualFramebuffer *vfb) const;
	std::unordered_map<u64, EffectBufferInfo> effectBuffers_;
	// The first offset seen this frame for each texture address and render target pair, for NotifyThroughDrawOffset.
	struct EffectTap {
		const VirtualFramebuffer *src;
		const VirtualFramebuffer *dst;
		int frame;
		float dx;
		float dy;
		bool copied;
		bool filtered;
	};
	std::vector<EffectTap> effectTaps_;
	bool CanBeEffectTarget(const VirtualFramebuffer *dst) const;

	Draw::Framebuffer *TightenEffect(Draw::Framebuffer *from, int w, int h, float spread);
	Draw::Framebuffer *ResampleEffectSource(Draw::Framebuffer *from, int fromW, int fromH, int w, int h, TempFBO reason = TempFBO::EFFECT_SOURCE);
	Draw::Framebuffer *BlurEffectSource(Draw::Framebuffer *from, int w, int h, float sigma);
	Draw::Framebuffer *SmoothEffectComposite(VirtualFramebuffer *src);
	Draw::Framebuffer *AveragedSourceForEffect(VirtualFramebuffer *src);
	Draw::Framebuffer *FilterSourceAt1x(VirtualFramebuffer *src);
	bool IsFeedbackSource(const VirtualFramebuffer *src, const VirtualFramebuffer *dst) const;
	bool IsRamGlowSource(const VirtualFramebuffer *src) const;
	void SaveSceneCopies(VirtualFramebuffer *src);
	Draw::Framebuffer *RestoredSceneCopy(VirtualFramebuffer *src);
	// Copies of the scene into a 1x effect buffer this frame, 1:1 without blending, to repeat at full resolution.
	struct SceneCopy {
		const VirtualFramebuffer *src;
		const VirtualFramebuffer *dst;
		float u1, v1, u2, v2;  // In the scene, in PSP pixels.
		float dx, dy;  // Texture coordinates minus positions.
	};
	std::vector<SceneCopy> pendingSceneCopies_;
	const VirtualFramebuffer *sceneCopyOwner_ = nullptr;
	Draw::Framebuffer *sceneCopyFbo_ = nullptr;
	int sceneCopyFrame_ = -1;
	Draw::Framebuffer *SoftFeedback(VirtualFramebuffer *src);
	float FeedbackAlpha() const;
	const VirtualFramebuffer *feedbackVfb_ = nullptr;
	Draw::Framebuffer *feedbackCopy_ = nullptr;
	int feedbackBindSeq_ = -1;
	int feedbackFrame_ = -1;
	int feedbackParam_ = -1;
	bool IsFilterBuffer(const VirtualFramebuffer *vfb) const;
	bool CanDrawCelOutlines() const;
	bool IsCelOutlineBuffer(const VirtualFramebuffer *vfb) const;
	void CelPass(Draw2DPipeline *pipeline, Draw::Framebuffer *dest, Draw::Framebuffer *tex0, Draw::Aspect aspect0, Draw::Framebuffer *tex1, Draw::Aspect aspect1, Draw::Framebuffer *tex2, Draw::Aspect aspect2, int param);
	const VirtualFramebuffer *celSourceVfb_ = nullptr;
	int celSourceBindSeq_ = -1;
	int celSourceFrame_ = -1;
	const VirtualFramebuffer *filterSourceVfb_ = nullptr;
	Draw::Framebuffer *filterSourceCopy_ = nullptr;
	int filterSourceBindSeq_ = -1;
	int filterSourceFrame_ = -1;
	bool reinterpretsColor_ = false;
	const VirtualFramebuffer *averagedSourceVfb_ = nullptr;
	Draw::Framebuffer *averagedSourceCopy_ = nullptr;
	int averagedSourceBindSeq_ = -1;
	int averagedSourceFrame_ = -1;
	int averagedSourceScale_ = 0;
	enum class EffectOpacityMode {
		COLOR,
		ALPHA,
		FIXED_COLORS,
	};
	static EffectOpacityMode GetEffectOpacityMode();
	static bool FadesEffectInVertices();
	// The last filtered source, reused until the source is drawn to again.
	const VirtualFramebuffer *effectSourceVfb_ = nullptr;
	Draw::Framebuffer *effectSourceCopy_ = nullptr;
	int effectSourceBindSeq_ = -1;
	int effectSourceFrame_ = -1;
	int effectSourceParam_ = 0;

	struct TempFBOInfo {
		Draw::Framebuffer *fbo;
		int last_frame_used;
	};

	std::unordered_map<u64, TempFBOInfo> tempFBOs_;
	// The render target address the depth was last shifted for (see ShiftDepthForOffsetRendering).
	u32 depthShiftedFor_ = 0;
	u32 lastRenderAddress_ = 0;

	std::vector<Draw::Framebuffer *> fbosToDelete_;

	// Aggressively delete unused FBOs to save gpu memory.
	enum {
		FBO_OLD_AGE = 5,
		FBO_OLD_USAGE_FLAG = 15,
	};

	// Thin3D stuff for reinterpreting image data between the various 16-bit color formats.
	// Safe, not optimal - there might be input attachment tricks, etc, but we can't use them
	// since we don't want N different implementations.
	Draw2DPipeline *reinterpretFromTo_[4][4]{};

	// Common implementation of stencil buffer upload. Also not 100% optimal, but not performance
	// critical either.
	Draw::Pipeline *stencilWritePipeline_ = nullptr;
	Draw::Pipeline *stencilClearPipeline_ = nullptr;
	Draw::SamplerState *stencilWriteSampler_ = nullptr;

	// Used on GLES where we can't directly readback depth or stencil, but here for simplicity.
	Draw::Pipeline *stencilReadbackPipeline_ = nullptr;
	Draw::SamplerState *stencilReadbackSampler_ = nullptr;
	Draw::Pipeline *depthReadbackPipeline_ = nullptr;
	Draw::SamplerState *depthReadbackSampler_ = nullptr;

	// Draw2D pipelines
	Draw2DPipeline *draw2DPipelineCopyColor_ = nullptr;
	Draw2DPipeline *draw2DPipelineColorRect2Lin_ = nullptr;
	Draw2DPipeline *draw2DPipelineColorSample0_ = nullptr;
	Draw2DPipeline *draw2DPipelineCopyDepth_ = nullptr;
	Draw2DPipeline *draw2DPipelineEncodeDepth_ = nullptr;
	Draw2DPipeline *draw2DPipeline565ToDepth_ = nullptr;
	Draw2DPipeline *draw2DPipeline565ToDepthDeswizzle_ = nullptr;
	Draw2DPipeline *draw2DPipelineGaussianH_ = nullptr;
	Draw2DPipeline *draw2DPipelineGaussianV_ = nullptr;
	Draw2DPipeline *draw2DPipelineCopyColorBlend_ = nullptr;
	Draw2DPipeline *draw2DPipelineCopyColorMin_ = nullptr;
	Draw2DPipeline *draw2DPipelineCopyScaleRGB_ = nullptr;
	Draw2DPipeline *draw2DPipelineCopyScaleAlpha_ = nullptr;
	Draw2DPipeline *draw2DPipelineCelEdges_ = nullptr;
	Draw2DPipeline *draw2DPipelineCelMinH_ = nullptr;
	Draw2DPipeline *draw2DPipelineCelMinV_ = nullptr;
	Draw2DPipeline *draw2DPipelineCelMinD_ = nullptr;
	Draw2DPipeline *draw2DPipelineCelOutline_ = nullptr;
	Draw2DPipeline *draw2DPipelineCopyColorMultiply_ = nullptr;
	Draw2DPipeline *draw2DPipelineStencilMask_ = nullptr;
	Draw2DPipeline *draw2DPipelineSoftStencilRestore_ = nullptr;
	Draw2DPipeline *draw2DPipelineCopyFadeWhite_ = nullptr;
	Draw2DPipeline *draw2DPipelineEffectMaxDown4_ = nullptr;
	Draw2DPipeline *draw2DPipelineEffectMaxMin3x3_ = nullptr;
	Draw2DPipeline *draw2DPipelineEffectTighten_ = nullptr;

	// See BeginSoftStencil.
	VirtualFramebuffer *softStencilVfb_ = nullptr;
	int softStencilParam_ = 0;

	Draw2D draw2D_;
	// The fragment shaders are "owned" by the pipelines since they're 1:1.

	// Depth readback helper state
	u8 *convBuf_ = nullptr;
	u32 convBufSize_ = 0;

	DisplayLayoutConfig displayLayoutConfigCopy_{};
};

// Should probably live elsewhere.
bool GetOutputFramebuffer(Draw::DrawContext *draw, GPUDebugBuffer &buffer);
