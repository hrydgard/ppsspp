// Copyright (c) 2026- PPSSPP Project.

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

// Effect buffers: finding the framebuffers games draw glows, blurs and other effects in (detection),
// and the passes that make them look right above 1x (smoothing, blurs, cel outlines, soft stencil,
// feedback, scene copies, opacity). FramebufferManagerCommon calls into these from its draw and copy
// paths, when TracksEffectBuffers() or the related checks say so.

#include <algorithm>
#include <cmath>

#include "Common/GPU/thin3d.h"
#include "Common/CommonTypes.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "GPU/Common/Draw2D.h"
#include "GPU/Common/DrawEngineCommon.h"
#include "GPU/Common/EffectBlendState.h"
#include "GPU/Common/FramebufferManagerCommon.h"
#include "GPU/Common/PresentationCommon.h"
#include "GPU/Common/TextureCacheCommon.h"
#include "GPU/Common/VertexDecoderCommon.h"
#include "GPU/GPUCommon.h"
#include "GPU/GPUState.h"

// For a through mode draw, the first vertex's texture coordinates (in texels) minus its position, and whether
// another vertex has them a pixel or two off from that (one draw taking several taps of a filter). Also the
// bounds of the positions and texture coordinates.
static bool GetThroughTexOffset(const void *vdata, const void *idata, int vertexCount, const VertexDecoder *dec, u32 vertType, float *dx, float *dy, bool *nearby, ThroughDrawBounds *bounds) {
	IndexConverter conv(vertType, idata);
	const u32 posType = vertType & GE_VTYPE_POS_MASK;
	const u32 tcType = vertType & GE_VTYPE_TC_MASK;
	if (vertexCount <= 0 || posType == 0 || tcType == 0) {
		return false;
	}
	*nearby = false;
	// The first few are enough to find a filter's taps.
	for (int i = 0; i < std::min(vertexCount, 64); i++) {
		const u8 *v = (const u8 *)vdata + dec->VertexSize() * conv(i);
		float x, y, u, t;
		switch (posType) {
		case GE_VTYPE_POS_FLOAT: x = ((const float *)(v + dec->posoff))[0]; y = ((const float *)(v + dec->posoff))[1]; break;
		case GE_VTYPE_POS_16BIT: x = ((const s16 *)(v + dec->posoff))[0]; y = ((const s16 *)(v + dec->posoff))[1]; break;
		default: x = (v + dec->posoff)[0]; y = (v + dec->posoff)[1]; break;
		}
		switch (tcType) {
		case GE_VTYPE_TC_FLOAT: u = ((const float *)(v + dec->tcoff))[0]; t = ((const float *)(v + dec->tcoff))[1]; break;
		case GE_VTYPE_TC_16BIT: u = ((const u16 *)(v + dec->tcoff))[0]; t = ((const u16 *)(v + dec->tcoff))[1]; break;
		default: u = (v + dec->tcoff)[0]; t = (v + dec->tcoff)[1]; break;
		}
		if (i == 0) {
			*dx = u - x;
			*dy = t - y;
			*bounds = ThroughDrawBounds{ x, y, x, y, u, t, u, t };
		} else {
			const float ox = fabsf(u - x - *dx);
			const float oy = fabsf(t - y - *dy);
			if ((ox != 0.0f || oy != 0.0f) && ox <= 2.0f && oy <= 2.0f) {
				*nearby = true;
			}
			bounds->x1 = std::min(bounds->x1, x);
			bounds->y1 = std::min(bounds->y1, y);
			bounds->x2 = std::max(bounds->x2, x);
			bounds->y2 = std::max(bounds->y2, y);
			bounds->u1 = std::min(bounds->u1, u);
			bounds->v1 = std::min(bounds->v1, t);
			bounds->u2 = std::max(bounds->u2, u);
			bounds->v2 = std::max(bounds->v2, t);
		}
	}
	return true;
}

// The calls from the rest of the GPU code. Each one is all an effect feature needs there.

void FramebufferManagerCommon::ForgetEffectFramebuffer(const VirtualFramebuffer *v) {
	if (v == softStencilVfb_)
		softStencilVfb_ = nullptr;
	if (effectSourceVfb_ == v)
		effectSourceVfb_ = nullptr;
	if (filterSourceVfb_ == v)
		filterSourceVfb_ = nullptr;
	if (averagedSourceVfb_ == v)
		averagedSourceVfb_ = nullptr;
	if (celSourceVfb_ == v)
		celSourceVfb_ = nullptr;
	if (feedbackVfb_ == v)
		feedbackVfb_ = nullptr;
	if (sceneCopyOwner_ == v)
		sceneCopyOwner_ = nullptr;
	pendingSceneCopies_.clear();
}

void FramebufferManagerCommon::ResetEffects() {
	softStencilVfb_ = nullptr;
	effectBuffers_.clear();
	effectTaps_.clear();
	SetEffect16Bit(nullptr);
	effectSourceVfb_ = nullptr;
	effectSourceCopy_ = nullptr;
	filterSourceVfb_ = nullptr;
	filterSourceCopy_ = nullptr;
	averagedSourceVfb_ = nullptr;
	averagedSourceCopy_ = nullptr;
	celSourceVfb_ = nullptr;
	feedbackVfb_ = nullptr;
	sceneCopyOwner_ = nullptr;
	pendingSceneCopies_.clear();
}

void FramebufferManagerCommon::UpdateEffectRenderTarget(VirtualFramebuffer *vfb) {
	// Found to be an effect buffer after it was created, or found not to be one after all (it got displayed).
	// Its contents are copied over at the new size.
	if (useBufferedRendering_ && BloomHackRendersEffectsAt1x(bloomHack_) && (vfb->renderScaleFactor != 1 || vfb->effectAt1x) && vfb->effectAt1x != IsEffectBuffer(vfb)) {
		ResizeFramebufFBO(vfb, vfb->bufferWidth, vfb->bufferHeight, true);
		gstate_c.Dirty(DIRTY_VIEWPORTSCISSOR_STATE | DIRTY_FRAMEBUFFER_DIM);
	} else if (useBufferedRendering_ && vfb->renderScaleFactor != 1 && !vfb->reinterpretedAt1x && ReinterpretedAt1x(vfb)) {
		ResizeFramebufFBO(vfb, vfb->bufferWidth, vfb->bufferHeight, true);
		gstate_c.Dirty(DIRTY_VIEWPORTSCISSOR_STATE | DIRTY_FRAMEBUFFER_DIM);
	}
	SetEffect16Bit(vfb);
}

Draw::Framebuffer *FramebufferManagerCommon::EffectTextureFor(VirtualFramebuffer *framebuffer, int flags) {
	SaveSceneCopies(framebuffer);
	Draw::Framebuffer *fbo = RestoredSceneCopy(framebuffer);
	if (fbo != framebuffer->fbo) {
		return fbo;
	}
	// At most one of these applies: one draws from an effect buffer at 1x, the other into one.
	if ((flags & BINDFBCOLOR_EFFECT_SOURCE) && DrawsCelOutline(framebuffer)) {
		if (Draw::Framebuffer *white = DrawCelOutline(framebuffer, framebuffer->fbo)) {
			fbo = white;
		}
	} else if (flags & BINDFBCOLOR_EFFECT_SOURCE) {
		fbo = SmoothEffectComposite(framebuffer);
	}
	if (fbo == framebuffer->fbo) {
		fbo = FilterSourceAt1x(framebuffer);
	}
	if (fbo == framebuffer->fbo && IsFeedbackSource(framebuffer, currentRenderVfb_)) {
		fbo = SoftFeedback(framebuffer);
		gstate_c.effectVertexAlpha = FeedbackAlpha();
	} else if (fbo == framebuffer->fbo && IsRamGlowSource(framebuffer)) {
		fbo = SoftFeedback(framebuffer);
	} else if (fbo == framebuffer->fbo) {
		fbo = AveragedSourceForEffect(framebuffer);
	}
	return fbo;
}

void FramebufferManagerCommon::NotifyEffectTextureBound(VirtualFramebuffer *framebuffer) {
	NotifyFramebufferSampled(framebuffer);
	const u8 effect16Bit = Effect16BitForComposite(framebuffer);
	if (effect16Bit != EFFECT_16BIT_OFF) {
		gstate_c.effect16BitComposite = effect16Bit;
		gstate_c.Dirty(DIRTY_BLEND_STATE | DIRTY_FRAGMENTSHADER_STATE);
	}
	if (g_Config.iEffectsOpacity < 100 && DrawsEffectOverScene(framebuffer)) {
		gstate_c.effectOpacityActive = true;
		gstate_c.effectOpacity = std::max(g_Config.iEffectsOpacity, 0) / 100.0f;
		gstate_c.Dirty(DIRTY_BLEND_STATE | DIRTY_FRAGMENTSHADER_STATE | DIRTY_SHADERBLEND);
		if (FadesEffectInVertices()) {
			if (GetEffectOpacityMode() == EffectOpacityMode::ALPHA) {
				gstate_c.effectVertexAlpha = gstate_c.effectOpacity;
			} else {
				gstate_c.effectVertexRGB = gstate_c.effectOpacity;
			}
		}
	}
}

// Effects opacity, where the draw's fixed blend colors can't do it (GetEffectOpacityMode): by the vertices' alpha or
// color, where the texture function takes them into the result. That works whatever the effect buffer holds, and
// for any draw of it, smoothed or not: Macross Triangle Frontier adds its glow by the vertex alpha, with the
// texture's alpha unused. Through mode only (the vertices are transformed on the CPU). Otherwise the texture is
// scaled (in SmoothEffectTexture). Not for an effect that multiplies the scene, which fades toward white.
bool FramebufferManagerCommon::FadesEffectInVertices() {
	if (!gstate.isModeThrough() || !gstate.isTextureMapEnabled() || EffectCompositeDarkens()) {
		return false;
	}
	switch (GetEffectOpacityMode()) {
	case EffectOpacityMode::ALPHA:
		// Only a replace with the texture's alpha leaves the vertex alpha out.
		return !gstate.isTextureAlphaUsed() || gstate.getTextureFunction() != GE_TEXFUNC_REPLACE;
	case EffectOpacityMode::COLOR:
		return gstate.getTextureFunction() == GE_TEXFUNC_MODULATE;
	default:
		return false;
	}
}

Draw::Framebuffer *FramebufferManagerCommon::EffectDepalTexture(const VirtualFramebuffer *framebuffer, Draw::Framebuffer *depalFBO, int depalWidth, bool celOutline) {
	if (celOutline) {
		if (Draw::Framebuffer *white = DrawCelOutline(framebuffer, depalFBO)) {
			return white;
		}
		return depalFBO;
	}
	Draw::Framebuffer *smoothed = SmoothEffectTexture(depalFBO, depalWidth, framebuffer->renderHeight, EffectCompositeIsMasked());
	return smoothed ? smoothed : depalFBO;
}

bool FramebufferManagerCommon::NotifyEffectThroughDraw(VirtualFramebuffer *vfb, const void *verts, const void *inds, int count, const VertexDecoder *decoder, u32 vertexType, const DrawnBounds &drawnBounds) {
	gstate_c.queuedThroughDraws.Add(drawnBounds);
	// Drawing from itself counts too (a blur in place, see NotifyThroughDrawOffset).
	const u32 texAddr = gstate.getTextureAddress(0);
	VirtualFramebuffer *texFb = (texAddr & 0x3FFFFFFF) == (vfb->fb_address & 0x3FFFFFFF) ? vfb : GetThroughDrawSource(texAddr, vfb);
	if (!texFb) {
		return false;
	}
	float dx, dy;
	bool nearby;
	ThroughDrawBounds bounds;
	if (GetThroughTexOffset(verts, inds, count, decoder, vertexType, &dx, &dy, &nearby, &bounds)) {
		NotifyThroughDrawOffset(texFb, vfb, dx, dy, nearby, bounds);
	}
	return DrawsThroughSoftStencil(texFb);
}

bool FramebufferManagerCommon::SoftStencilChanges(bool softStencil) const {
	return softStencil ? !SoftStencilMatches() : InSoftStencil();
}

void FramebufferManagerCommon::SetSoftStencil(bool softStencil) {
	if (softStencil) {
		BeginSoftStencil();
	} else {
		EndSoftStencil();
	}
}

u64 FramebufferManagerCommon::EffectKey(const VirtualFramebuffer *vfb) {
	return ((u64)vfb->fb_address << 32) | (u64)vfb->fb_format;
}

// An effect buffer, or a candidate well under the screen's size that may turn out to be one. What an effect is
// drawn over only counts as the scene if it's neither: a chain's larger buffer is often confirmed last (when
// it's drawn over the scene), and the passes into it from smaller ones before that aren't drawing the effect
// over the scene (God Eater Burst). The size limit keeps the scene itself out before it's known to be displayed.
bool FramebufferManagerCommon::MayBeEffectBuffer(const VirtualFramebuffer *vfb) const {
	if (IsEffectBuffer(vfb)) {
		return true;
	}
	if ((int)vfb->width * (int)vfb->height * 2 > 480 * 272) {
		return false;
	}
	auto it = effectBuffers_.find(EffectKey(vfb));
	return it != effectBuffers_.end() && (it->second.signals & EFFECT_SIGNALS_CANDIDATE) != 0;
}

bool FramebufferManagerCommon::IsEffectBuffer(const VirtualFramebuffer *vfb) const {
	// Depth is read at full resolution (and a 1x buffer that gets used for depth goes back up anyway), and what's
	// on screen is the scene.
	if (vfb->usageFlags & (FB_USAGE_COLOR_MIXED_DEPTH | FB_USAGE_DISPLAYED_FRAMEBUFFER)) {
		return false;
	}
	auto it = effectBuffers_.find(EffectKey(vfb));
	return it != effectBuffers_.end() && it->second.confirmed;
}

// An effect draw whose blend scales the scene by the destination alpha (Assassin's Creed: Bloodlines puts its
// bloom on with src * 1 + dst * 2 * dstAlpha, which also brightens the scene): that part is the game's, not the
// effect's, so the draw is never dropped. Effects opacity scales just the effect's color instead, down to 0.
static bool EffectDrawScalesScene() {
	if (!gstate.isAlphaBlendEnabled() || gstate.getBlendEq() != GE_BLENDMODE_MUL_AND_ADD) {
		return false;
	}
	switch (gstate.getBlendFuncB()) {
	case GE_DSTBLEND_DSTALPHA:
	case GE_DSTBLEND_INVDSTALPHA:
	case GE_DSTBLEND_DOUBLEDSTALPHA:
	case GE_DSTBLEND_DOUBLEINVDSTALPHA:
		return true;
	default:
		return false;
	}
}

bool FramebufferManagerCommon::DrawsEffectOverScene(const VirtualFramebuffer *src) const {
	if (!SmoothsEffects() || (g_Config.iEffectsOpacity <= 0 && !EffectDrawScalesScene())) {
		return false;
	}
	// DrawCelOutline fades its own outline, and SoftFeedback the previous frame. A glow added from a copy in RAM
	// (IsRamGlowSource) isn't an effect buffer, but drawn the same way.
	if (!currentRenderVfb_ || src == currentRenderVfb_) {
		return false;
	}
	return (IsEffectBuffer(src) && !MayBeEffectBuffer(currentRenderVfb_) && !DrawsCelOutline(src)) || IsRamGlowSource(src);
}

bool FramebufferManagerCommon::SkipsEffectDraw(const VirtualFramebuffer *target) const {
	if (!SmoothsEffects() || g_Config.iEffectsOpacity > 0 || !TracksEffectBuffers()) {
		return false;
	}
	// Effects are blended over the scene: a draw that replaces what's there puts back a piece of it (see SaveSceneCopies).
	if (!target || !gstate.isTextureMapEnabled() || !gstate.isAlphaBlendEnabled() || gstate.isModeClear() || MayBeEffectBuffer(target) || EffectDrawScalesScene()) {
		return false;
	}
	// A model, testing and writing depth, isn't put over the scene like an effect, even with a texture drawn like
	// one: Jak and Daxter: The Lost Frontier draws Jak's face into a small buffer, filtered like an effect, and Effects
	// opacity at 0 took his face away with the glow.
	if (!gstate.isModeThrough() && gstate.isDepthTestEnabled() && gstate.isDepthWriteEnabled()) {
		return false;
	}
	u32 texAddr = gstate.getTextureAddress(0) & 0x3FFFFFFF;
	if (Memory::IsVRAMAddress(texAddr)) {
		texAddr &= 0x041FFFFF;
	}
	for (const VirtualFramebuffer *vfb : vfbs_) {
		if (vfb != target && texAddr >= vfb->fb_address && texAddr < vfb->fb_address + vfb->FbStrideInBytes() * vfb->bufferHeight && (IsEffectBuffer(vfb) || IsFeedbackSource(vfb, target) || IsRamGlowSource(vfb))) {
			return true;
		}
	}
	return false;
}

// Compares the texels the queued draws read (through-mode texcoords, in vertBounds) with the pixels they
// write. False when either isn't known.
bool FramebufferManagerCommon::GetQueuedDrawScale(bool *shrinks, bool *grows) {
	const KnownVertexBounds &uv = gstate_c.vertBounds;
	const DrawnBounds &drawn = gstate_c.queuedThroughDraws;
	if (uv.maxU <= uv.minU || uv.maxV <= uv.minV || drawn.IsEmpty()) {
		return false;
	}
	const int readW = uv.maxU - uv.minU;
	const int readH = uv.maxV - uv.minV;
	// The drawn bounds have a pixel added on each side.
	const int writeW = std::max(1, drawn.x2 - drawn.x1 - 2);
	const int writeH = std::max(1, drawn.y2 - drawn.y1 - 2);
	// A ratio of 1.75 or more along one side, the other not going the opposite way.
	*shrinks = readW >= writeW && readH >= writeH && (readW * 4 >= writeW * 7 || readH * 4 >= writeH * 7);
	*grows = writeW >= readW && writeH >= readH && (writeW * 4 >= readW * 7 || writeH * 4 >= readH * 7);
	return true;
}

int FramebufferManagerCommon::EffectSignalWeight(EffectSignal signal) {
	switch (signal) {
	case EFFECT_SIGNAL_DOWNSAMPLED: return 4;
	case EFFECT_SIGNAL_CHAINED: return 3;
	case EFFECT_SIGNAL_FEEDS_CHAIN: return 3;
	case EFFECT_SIGNAL_UPSAMPLED: return 2;
	case EFFECT_SIGNAL_BLENDED: return 3;
	case EFFECT_SIGNAL_SMALL: return 1;
	case EFFECT_SIGNAL_FILTERED: return 4;
	case EFFECT_SIGNAL_FILTERS: return 4;
	case EFFECT_SIGNAL_BLURS_ITSELF: return 6;
	default: return 0;
	}
}

// 16-bit effects: the PSP stores a 16-bit framebuffer's color with 5 (or 4, or 6) bits per channel,
// while it's kept here at 8.
// An effect chain blends into its buffers over many passes, and the PSP rounds down after each: a red glow's
// small green and blue fade out, where here they add up and turn it pink. So draws into a 16-bit effect buffer
// lose that precision too (in the shader, which also has to do their blending for that). Effect buffers are
// small, which keeps the cost of that down. The loss is smooth, without the PSP's banding, unless "16-bit color
// rounding" is set to Accurate.
static u8 Effect16BitModeFor(GEBufferFormat format) {
	switch (format) {
	case GE_FORMAT_5551: return EFFECT_16BIT_5551;
	case GE_FORMAT_565: return EFFECT_16BIT_565;
	case GE_FORMAT_4444: return EFFECT_16BIT_4444;
	default: return EFFECT_16BIT_OFF;
	}
}

void FramebufferManagerCommon::SetEffect16Bit(const VirtualFramebuffer *vfb) {
	u8 mode = EFFECT_16BIT_OFF;
	// Ratchet & Clank's bloom relies on the PSP's 16-bit buffers dropping its faintest light: at 8 bits that piles
	// up into a box around a glow. So effects always lose that precision, smoothly unless Accurate
	// rounding asks for the PSP's own (see GPU_USE_SMOOTH_16BIT_COLOR).
	if (vfb && BloomHackRendersEffectsAt1x(bloomHack_) && IsEffectBuffer(vfb)) {
		mode = Effect16BitModeFor(vfb->fb_format);
	}
	if (gstate_c.effect16Bit != mode) {
		gstate_c.effect16Bit = mode;
		gstate_c.Dirty(DIRTY_FRAGMENTSHADER_STATE | DIRTY_BLEND_STATE);
	}
	// "16-bit color rounding", for everything drawn into a 16-bit framebuffer. Only draws that really mix with
	// what's under them read the framebuffer for it (BlendReplacesDst()): Syphon Filter alpha blends thousands of
	// draws a frame, most of them with full alpha.
	const u8 round = vfb && g_Config.iRound16BitColor != 0 ? Effect16BitModeFor(vfb->fb_format) : EFFECT_16BIT_OFF;
	// Not "Exact" into a multisampled buffer: reading it for each translucent draw costs the most there, and smoke
	// gains nothing from the samples. Rounded before the blend instead, like without the option. The small buffers
	// glows are made in stay single-sampled (ShouldMultisample()), so they're still exact. On Vulkan, the scene
	// is drawn on single-sampled from its first such draw (DrawEngineVulkan::UpdateSampleMode()).
	const bool multisampled = vfb && vfb->fbo && vfb->fbo->MultiSampleLevel() != 0 && vfb->fbo->SamplesUpToDate();
	const bool exact = g_Config.iRound16BitColorExact != 0 && !multisampled;
	if (gstate_c.round16Bit != round || gstate_c.round16BitExact != exact || gstate_c.curRTMultisampled != multisampled) {
		gstate_c.round16Bit = round;
		gstate_c.round16BitExact = exact;
		// A multisampled target is never read in the pass (UsesFramebufferFeedback()).
		gstate_c.curRTMultisampled = multisampled;
		gstate_c.Dirty(DIRTY_FRAGMENTSHADER_STATE | DIRTY_BLEND_STATE);
	}
}

// The draw that adds the effect to the scene rounds too, where the scene is 16-bit (in Syphon Filter it's the
// draw that has the most left to lose).
u8 FramebufferManagerCommon::Effect16BitForComposite(const VirtualFramebuffer *src) const {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!dst || dst == src || !BloomHackRendersEffectsAt1x(bloomHack_) || !IsEffectBuffer(src) || MayBeEffectBuffer(dst)) {
		return EFFECT_16BIT_OFF;
	}
	return Effect16BitModeFor(dst->fb_format);
}

// The scene can collect signals before it's first shown, like while a loading screen draws into it, and would
// stay at 1x if it got confirmed then.
void FramebufferManagerCommon::NotifyEffectBufferDisplayed(const VirtualFramebuffer *vfb) {
	if (!TracksEffectBuffers()) {
		return;
	}
	auto it = effectBuffers_.find(EffectKey(vfb));
	if (it != effectBuffers_.end()) {
		if (it->second.confirmed) {
			INFO_LOG(Log::FrameBuf, "Displayed framebuffer %08x %dx%d isn't an effect buffer", vfb->fb_address, vfb->width, vfb->height);
		}
		effectBuffers_.erase(it);
	}
}

void FramebufferManagerCommon::AddEffectSignals(const VirtualFramebuffer *vfb, u16 signals) {
	const u64 key = EffectKey(vfb);
	auto it = effectBuffers_.find(key);
	if ((vfb->usageFlags & FB_USAGE_DISPLAYED_FRAMEBUFFER) || (it != effectBuffers_.end() && (it->second.signals | signals) == it->second.signals)) {
		return;
	}
	// Games only have a handful, so something odd is going on if this grows large.
	if (it == effectBuffers_.end() && effectBuffers_.size() >= 256) {
		effectBuffers_.clear();
	}

	EffectBufferInfo &info = effectBuffers_[key];
	info.signals |= signals;
	if (info.confirmed) {
		return;
	}
	int score = 0;
	for (int bit = 0; bit < 16; bit++) {
		score += EffectSignalWeight((EffectSignal)(info.signals & (1 << bit)));
	}
	DEBUG_LOG(Log::FrameBuf, "Effect signals for %08x %dx%d: %03x, score %d", vfb->fb_address, vfb->width, vfb->height, info.signals, score);
	if (score >= EFFECT_SCORE_THRESHOLD) {
		INFO_LOG(Log::FrameBuf, "Effect buffer: %08x %dx%d %s (signals %03x), rendering at 1x", vfb->fb_address, vfb->width, vfb->height, GeBufferFormatToString(vfb->fb_format), info.signals);
		info.confirmed = true;
	}
}

// Bloom and similar effects shrink the scene into a small buffer, maybe blur it between buffers of that
// size, then stretch it back over a larger one, usually adding to it. At a higher render resolution the
// small buffers keep enough detail for the blur's offset copies to show up as ghosts, so those get
// rendered at 1x. Each part of that pattern adds to a score, so that something like a shrunk copy of
// the screen drawn back as a picture (a pause menu, a save icon) isn't taken for an effect.
void FramebufferManagerCommon::NotifyFramebufferSampled(VirtualFramebuffer *src) {
	VirtualFramebuffer *dst = currentRenderVfb_;
	if (!TracksEffectBuffers() || !dst) {
		return;
	}
	if (!src->width || !src->height || !dst->width || !dst->height) {
		return;
	}

	// The draws' own scale where it's known. Games can keep a whole chain in one framebuffer: God of War
	// draws each level at another X offset of a 512-stride buffer, which becomes a single 864x272 one.
	bool shrinks = false;
	bool grows = false;
	if (!GetQueuedDrawScale(&shrinks, &grows)) {
		if (dst == src) {
			return;
		}
		// Otherwise the buffer sizes, in PSP pixels: at least half the size along one side and no larger along the other.
		shrinks = dst->width <= src->width && dst->height <= src->height && (dst->width * 2 <= src->width || dst->height * 2 <= src->height);
		grows = src->width <= dst->width && src->height <= dst->height && (src->width * 2 <= dst->width || src->height * 2 <= dst->height);
	}

	auto srcIt = effectBuffers_.find(EffectKey(src));
	const bool srcCandidate = srcIt != effectBuffers_.end() && (srcIt->second.signals & EFFECT_SIGNALS_CANDIDATE) != 0;
	// One blurred in place also needs to be stretched over something to count (see NotifyThroughDrawOffset).
	const bool srcBlursItself = srcIt != effectBuffers_.end() && (srcIt->second.signals & EFFECT_SIGNAL_BLURS_ITSELF) != 0;

	const bool dstCanBeEffect = CanBeEffectTarget(dst);
	u16 dstSignals = 0;
	if (dstCanBeEffect) {
		if (shrinks) {
			dstSignals |= EFFECT_SIGNAL_DOWNSAMPLED;
		} else if (srcCandidate && !grows) {
			dstSignals |= EFFECT_SIGNAL_CHAINED;
		}
		if (dstSignals && (dst->bufferWidth <= 256 || dst->bufferHeight <= 128)) {
			dstSignals |= EFFECT_SIGNAL_SMALL;
		}
	}

	u16 srcSignals = 0;
	if ((dstSignals & EFFECT_SIGNAL_CHAINED) && dst != src) {
		srcSignals |= EFFECT_SIGNAL_FEEDS_CHAIN;
	}
	if (grows) {
		srcSignals |= EFFECT_SIGNAL_UPSAMPLED;
		// Added to or taken from what's there (glows), or alpha blended over it. Dissidia 012 does both, taking a
		// blurred half size copy of the scene from it, and alpha blending a quarter size one over that.
		const GEBlendMode eq = gstate.getBlendEq();
		const bool addsOrSubtracts = (eq == GE_BLENDMODE_MUL_AND_ADD || eq == GE_BLENDMODE_MUL_AND_SUBTRACT || eq == GE_BLENDMODE_MUL_AND_SUBTRACT_REVERSE) &&
			gstate.getBlendFuncB() == GE_DSTBLEND_FIXB && gstate.getFixB() != 0;
		const bool alphaBlends = eq == GE_BLENDMODE_MUL_AND_ADD && gstate.getBlendFuncA() == GE_SRCBLEND_SRCALPHA && gstate.getBlendFuncB() == GE_DSTBLEND_INVSRCALPHA;
		if (gstate.isAlphaBlendEnabled() && (addsOrSubtracts || alphaBlends)) {
			srcSignals |= EFFECT_SIGNAL_BLENDED;
		}
	}

	// An outline (see IsCelOutlineBuffer).
	if (EffectCompositeDarkens() && IsFilterBuffer(src) && !MayBeEffectBuffer(dst)) {
		effectBuffers_[EffectKey(src)].multiplied = true;
	}

	if (dstSignals) {
		AddEffectSignals(dst, dstSignals);
	}
	// Only candidates collect the signals of what they're drawn into, or every texture would get an entry.
	if ((srcCandidate || srcBlursItself) && srcSignals) {
		AddEffectSignals(src, srcSignals);
	}
}

// What's displayed, and buffers also used for depth, are never effect buffers.
bool FramebufferManagerCommon::CanBeEffectTarget(const VirtualFramebuffer *dst) const {
	return (dst->usageFlags & (FB_USAGE_DISPLAYED_FRAMEBUFFER | FB_USAGE_COLOR_MIXED_DEPTH)) == 0 && dst->fb_address != displayFramebufPtr_;
}

// Filters like edge detection or a blur draw a framebuffer into another several times, a pixel or two apart
// (in one draw or several). Those offsets are in PSP pixels, so at a higher render resolution they're further
// apart than the detail they compare or blur: DBZ Tenkaichi Tag Team takes the difference of its characters'
// IDs (in the scene's alpha) against a copy 0.7 pixels off for an outline, then multiplies that over the scene
// at three offsets a pixel apart. That's a solid line two or three pixels wide on the PSP, but at 4x it's three
// thin lines off the models. With the buffer in between at 1x, it's what the PSP draws.
// Only the first draw's offset is kept for each pair, so a game drawing parts of a screen at other offsets
// doesn't count unless they're that close. The buffer in between is the one that gets a copy first (a draw
// without blending) and then filters into another; the scene is filtered into too, but by blending.
VirtualFramebuffer *FramebufferManagerCommon::GetThroughDrawSource(u32 texAddr, const VirtualFramebuffer *dst) const {
	VirtualFramebuffer *src = nullptr;
	for (VirtualFramebuffer *vfb : vfbs_) {
		if (vfb != dst && vfb->fb_address == texAddr && (!src || vfb->colorBindSeq > src->colorBindSeq)) {
			src = vfb;
		}
	}
	return src;
}

void FramebufferManagerCommon::NotifyThroughDrawOffset(VirtualFramebuffer *src, VirtualFramebuffer *dst, float dx, float dy, bool nearby, const ThroughDrawBounds &bounds) {
	const int frame = gpuStats.totals.numFlips;
	// Only blending counts for a buffer drawn from itself (see below).
	if (src == dst && !gstate.isAlphaBlendEnabled()) {
		return;
	}
	// A piece of the scene copied as it is into a 1x effect buffer (see SaveSceneCopies).
	const bool oneToOne = fabsf((bounds.u2 - bounds.u1) - (bounds.x2 - bounds.x1)) < 0.5f && fabsf((bounds.v2 - bounds.v1) - (bounds.y2 - bounds.y1)) < 0.5f;
	if (oneToOne && !nearby && !gstate.isAlphaBlendEnabled() && dst->renderScaleFactor == 1 && src->renderScaleFactor > 1 && IsEffectBuffer(dst) && !MayBeEffectBuffer(src) && pendingSceneCopies_.size() < 16) {
		pendingSceneCopies_.push_back(SceneCopy{ src, dst, bounds.u1, bounds.v1, bounds.u2, bounds.v2, dx, dy });
	}
	EffectTap *found = nullptr;
	for (EffectTap &tap : effectTaps_) {
		if (tap.src == src && tap.dst == dst && tap.frame == frame) {
			found = &tap;
			break;
		}
	}
	if (!found) {
		if (!effectTaps_.empty() && effectTaps_.front().frame != frame) {
			effectTaps_.clear();
		}
		if (effectTaps_.size() >= 64) {
			return;
		}
		effectTaps_.push_back(EffectTap{ src, dst, frame, dx, dy, !gstate.isAlphaBlendEnabled(), false });
		found = &effectTaps_.back();
	}
	if (found->filtered) {
		return;
	}
	if (!nearby) {
		const float ox = fabsf(dx - found->dx);
		const float oy = fabsf(dy - found->dy);
		if ((ox == 0.0f && oy == 0.0f) || ox > 2.0f || oy > 2.0f) {
			return;
		}
	}
	found->filtered = true;
	// A buffer blurred where it is: Ratchet & Clank: Size Matters softens its 64x64 shadow map by drawing it
	// over itself four times, a pixel off each way. At 4x those are four sharp copies 4 pixels apart, and the
	// shadow on the ground shows them as steps. It's only an effect once it's also stretched over something.
	if (src == dst) {
		if (CanBeEffectTarget(dst)) {
			AddEffectSignals(dst, EFFECT_SIGNAL_BLURS_ITSELF);
		}
		return;
	}
	if (found->copied && CanBeEffectTarget(dst)) {
		AddEffectSignals(dst, EFFECT_SIGNAL_FILTERED);
	}
	auto srcIt = effectBuffers_.find(EffectKey(src));
	if (srcIt != effectBuffers_.end() && (srcIt->second.signals & EFFECT_SIGNAL_FILTERED) != 0) {
		AddEffectSignals(src, EFFECT_SIGNAL_FILTERS);
	}
}

// Scales in steps of at most 2x with bilinear filtering: going down, each step averages 2x2 blocks; going up,
// each step stays smooth where a single big bilinear stretch would show creases. Draws keep their texture
// coordinates, which are relative to the whole buffer, so the size can be anything.
Draw::Framebuffer *FramebufferManagerCommon::ResampleEffectSource(Draw::Framebuffer *from, int fromW, int fromH, int w, int h, TempFBO reason) {
	Draw2DPipeline *pipeline = Get2DPipeline(DRAW2D_COPY_COLOR);
	auto step = [](int from, int to) {
		if (from > to) {
			return from <= to * 2 ? to : from / 2;
		}
		return from * 2 >= to ? to : from * 2;
	};
	while (from && (fromW != w || fromH != h)) {
		const int nextW = step(fromW, w);
		const int nextH = step(fromH, h);
		Draw::Framebuffer *to = GetTempFBO(reason, nextW, nextH);
		if (!to) {
			return nullptr;
		}
		BlitUsingRaster(from, 0.0f, 0.0f, (float)fromW, (float)fromH, to, 0.0f, 0.0f, (float)nextW, (float)nextH, true, 1, pipeline, "ResampleEffectSource");
		from = to;
		fromW = nextW;
		fromH = nextH;
	}
	return from;
}

// A draw into an effect buffer at 1x from the scene at a higher scale samples one bilinear spot in each PSP pixel's
// worth of it, a ninth of it at 3x. Which spot that is changes as the geometry moves by a fraction of a pixel, so
// the effect's edges flickered brighter and darker in steps (God of War: Ghost of Sparta's ship on the waves). It
// reads a copy scaled down to the effect buffer's scale by averaging instead, so each texel covers the whole of
// its PSP pixel like on the PSP.
Draw::Framebuffer *FramebufferManagerCommon::AveragedSourceForEffect(VirtualFramebuffer *src) {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!dst || !src->fbo || !BloomHackRendersEffectsAt1x(bloomHack_) || dst->renderScaleFactor >= src->renderScaleFactor || !IsEffectBuffer(dst)) {
		return src->fbo;
	}
	const int scale = std::max((int)dst->renderScaleFactor, 1);
	const int w = src->bufferWidth * scale;
	const int h = src->bufferHeight * scale;
	if (averagedSourceVfb_ == src && averagedSourceBindSeq_ == src->colorBindSeq && averagedSourceFrame_ == gpuStats.totals.numFlips && averagedSourceScale_ == scale) {
		return averagedSourceCopy_;
	}
	Draw::Framebuffer *copy = ResampleEffectSource(src->fbo, src->renderWidth, src->renderHeight, w, h, TempFBO::EFFECT_AVERAGED_SOURCE);
	RebindFramebuffer("After AveragedSourceForEffect");
	if (!copy) {
		return src->fbo;
	}
	averagedSourceVfb_ = src;
	averagedSourceCopy_ = copy;
	averagedSourceBindSeq_ = src->colorBindSeq;
	averagedSourceFrame_ = gpuStats.totals.numFlips;
	averagedSourceScale_ = scale;
	return copy;
}

// A filter (EFFECT_SIGNAL_FILTERED) compares or mixes texels a pixel or less apart, with the game's bilinear
// filtering. Rendered at 1x from a framebuffer at a higher scale, that filtering would only reach a fraction of a
// PSP pixel, so the outline DBZ Tenkaichi Tag Team finds that way came out in dashes. It reads a copy at 1x
// instead, made with nearest filtering like the PSP's own pixels.
Draw::Framebuffer *FramebufferManagerCommon::FilterSourceAt1x(VirtualFramebuffer *src) {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!dst || !src->fbo || src->renderScaleFactor <= 1 || dst->renderScaleFactor != 1 || !IsEffectBuffer(dst)) {
		return src->fbo;
	}
	auto it = effectBuffers_.find(EffectKey(dst));
	if (it == effectBuffers_.end() || (it->second.signals & EFFECT_SIGNAL_FILTERED) == 0) {
		return src->fbo;
	}
	if (filterSourceVfb_ == src && filterSourceBindSeq_ == src->colorBindSeq && filterSourceFrame_ == gpuStats.totals.numFlips) {
		return filterSourceCopy_;
	}
	Draw::Framebuffer *copy = GetTempFBO(TempFBO::EFFECT_FILTER_SOURCE, src->bufferWidth, src->bufferHeight);
	Draw2DPipeline *pipeline = Get2DPipeline(DRAW2D_COPY_COLOR);
	if (!copy || !pipeline) {
		return src->fbo;
	}
	BlitUsingRaster(src->fbo, 0.0f, 0.0f, (float)src->renderWidth, (float)src->renderHeight, copy, 0.0f, 0.0f, (float)src->bufferWidth, (float)src->bufferHeight, false, 1, pipeline, "FilterSourceAt1x");
	RebindFramebuffer("After FilterSourceAt1x");
	filterSourceVfb_ = src;
	filterSourceCopy_ = copy;
	filterSourceBindSeq_ = src->colorBindSeq;
	filterSourceFrame_ = gpuStats.totals.numFlips;
	return copy;
}

bool FramebufferManagerCommon::IsFilterBuffer(const VirtualFramebuffer *vfb) const {
	if (!IsEffectBuffer(vfb)) {
		return false;
	}
	auto it = effectBuffers_.find(EffectKey(vfb));
	return (it->second.signals & EFFECT_SIGNAL_FILTERED) != 0;
}

// With MSAA, the depth read is its first sample (the backends only multisample with that resolve).
bool FramebufferManagerCommon::CanDrawCelOutlines() const {
	return bloomHack_ == BLOOMHACK_AUTO_SMOOTH && draw_->GetDeviceCaps().textureDepthSupported;
}

// Stays at full resolution for DrawCelOutline. Until it's seen multiplied over the scene, it's at 1x and smoothed
// like other effects: a filter drawn over the scene another way (a blur) still is.
bool FramebufferManagerCommon::IsCelOutlineBuffer(const VirtualFramebuffer *vfb) const {
	if (!CanDrawCelOutlines() || !IsFilterBuffer(vfb)) {
		return false;
	}
	return effectBuffers_.find(EffectKey(vfb))->second.multiplied;
}

// Auto (smooth), for outlines. A game's own outline, found as a filter and multiplied over the scene, is a few PSP
// pixels wide, so at 1x it's blocky, and smoothed it's soft; and either way it lies over the models' edges as much
// as next to them. This draws one instead, as sharp as the models, only outside them, as wide as Effects spread
// says (0.75 PSP pixels at 100%, which at a high resolution reads like the PSP's line at its size):
// - CEL_EDGES finds the edges of whatever is in front: pixels with a neighbor that belongs to something else (by
//   the scene's alpha, where DBZ Tenkaichi Tag Team keeps its characters' IDs for its own outline) and is further
//   away. They take the darkness of the game's outline around them, so only edges the game outlines get one.
// - CEL_MIN_H, _V and _D, and CEL_OUTLINE find the nearest such edge and darkest line within the width (an
//   octagon: a square, then the two diagonals), and the line goes where the pixel is further away than that edge:
//   outside what's in front, never on it.
// The game's draws then multiply the scene by white. Needs the scene's depth as a texture.
bool FramebufferManagerCommon::DrawsCelOutline(const VirtualFramebuffer *src) const {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!CanDrawCelOutlines() || g_Config.iEffectsOpacity <= 0 || !dst || dst == src || !src->fbo || !dst->fbo) {
		return false;
	}
	if (src->renderWidth != dst->renderWidth || src->renderHeight != dst->renderHeight) {
		return false;
	}
	return IsCelOutlineBuffer(src) && !MayBeEffectBuffer(dst) && EffectCompositeDarkens();
}

void FramebufferManagerCommon::CelPass(Draw2DPipeline *pipeline, Draw::Framebuffer *dest, Draw::Framebuffer *tex0, Draw::Aspect aspect0, Draw::Framebuffer *tex1, Draw::Aspect aspect1, Draw::Framebuffer *tex2, Draw::Aspect aspect2, int param) {
	int w, h;
	draw_->GetFramebufferDimensions(dest, &w, &h);
	draw_->BindTexture(0, nullptr);
	draw_->BindTexture(1, nullptr);
	draw_->BindTexture(2, nullptr);
	draw_->BindFramebufferAsRenderTarget(dest, { Draw::RPAction::DONT_CARE, Draw::RPAction::DONT_CARE, Draw::RPAction::DONT_CARE }, "CelOutline");
	draw_->BindFramebufferAsTexture(tex0, 0, aspect0, Draw::ALL_LAYERS);
	if (tex1) {
		draw_->BindFramebufferAsTexture(tex1, 1, aspect1, Draw::ALL_LAYERS);
	}
	if (tex2) {
		draw_->BindFramebufferAsTexture(tex2, 2, aspect2, Draw::ALL_LAYERS);
	}
	Draw::SamplerState *nearest = draw2D_.NearestSampler();
	Draw::SamplerState *samplers[3] = { nearest, nearest, nearest };
	draw_->BindSamplerStates(0, 3, samplers);
	Draw::Viewport viewport{ 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
	draw_->SetViewport(viewport);
	draw_->SetScissorRect(0, 0, w, h);
	draw2D_.Blit(pipeline, 0.0f, 0.0f, (float)w, (float)h, 0.0f, 0.0f, (float)w, (float)h, (float)w, (float)h, (float)w, (float)h, false, param);
	draw_->BindTexture(1, nullptr);
	draw_->BindTexture(2, nullptr);
	gstate_c.Dirty(DIRTY_ALL_RENDER_STATE);
}

Draw::Framebuffer *FramebufferManagerCommon::DrawCelOutline(const VirtualFramebuffer *src, Draw::Framebuffer *factor) {
	VirtualFramebuffer *dst = currentRenderVfb_;
	Draw::Framebuffer *white = GetTempFBO(TempFBO::CEL_WHITE, 8, 8);
	if (!white) {
		return nullptr;
	}
	const int frame = gpuStats.totals.numFlips;
	if (celSourceVfb_ == src && celSourceBindSeq_ == src->colorBindSeq && celSourceFrame_ == frame) {
		return white;
	}
	Draw2DPipeline *edgesPipeline = Get2DPipeline(DRAW2D_CEL_EDGES);
	Draw2DPipeline *rowsPipeline = Get2DPipeline(DRAW2D_CEL_MIN_H);
	Draw2DPipeline *columnsPipeline = Get2DPipeline(DRAW2D_CEL_MIN_V);
	Draw2DPipeline *diagonalPipeline = Get2DPipeline(DRAW2D_CEL_MIN_D);
	Draw2DPipeline *outlinePipeline = Get2DPipeline(DRAW2D_CEL_OUTLINE);
	Draw2DPipeline *multiplyPipeline = Get2DPipeline(DRAW2D_COPY_COLOR_MULTIPLY);
	const int w = dst->renderWidth;
	const int h = dst->renderHeight;
	Draw::Framebuffer *edges = GetTempFBO(TempFBO::CEL, w, h);
	Draw::Framebuffer *rows = GetTempFBO(TempFBO::CEL_2, w, h);
	if (!edgesPipeline || !rowsPipeline || !columnsPipeline || !diagonalPipeline || !outlinePipeline || !multiplyPipeline || !edges || !rows) {
		return nullptr;
	}
	celSourceVfb_ = src;
	celSourceBindSeq_ = src->colorBindSeq;
	celSourceFrame_ = frame;

	// The game's draws multiply by white.
	draw_->BindTexture(0, nullptr);
	draw_->BindFramebufferAsRenderTarget(white, { Draw::RPAction::CLEAR, Draw::RPAction::DONT_CARE, Draw::RPAction::DONT_CARE, 0xFFFFFFFF }, "CelOutlineWhite");

	// Which way nearer goes, from the depth test the scene was drawn with.
	const GEComparison depthFunc = gstate.getDepthTestFunction();
	const int nearSign = depthFunc == GE_COMP_GREATER || depthFunc == GE_COMP_GEQUAL ? 1 : -1;
	const int scale = dst->renderScaleFactor;
	const float spread = std::min(std::max(g_Config.iEffectsSpread, 0), 300) / 100.0f;
	const float width = std::min(0.75f * spread * scale, 150.0f);
	// A regular octagon: the square's half side is 0.414 of its radius, the diagonal steps 0.293.
	const int square = std::max((int)(width * 0.414f + 0.5f), 1);
	// At least 1, which keeps the depth's sign in the last pass's scale factor.
	const int diagonal = std::max((int)(width * 0.293f + 0.5f), 1);
	const Draw::Aspect color = Draw::Aspect::COLOR_BIT;
	// With MSAA, which model a pixel is on (its alpha) comes from the same sample as the depth, not their average.
	Draw::Framebuffer *ids = dst->fbo;
	if (dst->fbo->MultiSampleLevel() != 0) {
		if (Draw::Framebuffer *sample0 = CopyColorSample0(dst)) {
			ids = sample0;
		}
	}
	CelPass(edgesPipeline, edges, factor, color, ids, color, dst->fbo, Draw::Aspect::DEPTH_BIT, scale * nearSign);
	CelPass(rowsPipeline, rows, edges, color, nullptr, color, nullptr, color, square);
	CelPass(columnsPipeline, edges, rows, color, nullptr, color, nullptr, color, square);
	CelPass(diagonalPipeline, rows, edges, color, nullptr, color, nullptr, color, diagonal);
	CelPass(outlinePipeline, edges, rows, color, dst->fbo, Draw::Aspect::DEPTH_BIT, nullptr, color, diagonal * nearSign);
	const int opacity = std::min(std::max(g_Config.iEffectsOpacity, 0), 100);
	BlitUsingRaster(edges, 0.0f, 0.0f, (float)w, (float)h, dst->fbo, 0.0f, 0.0f, (float)w, (float)h, false, opacity, multiplyPipeline, "CelOutlineMultiply");
	RebindFramebuffer("After DrawCelOutline");
	return white;
}

// God of War's shockwave when a boss dies: the game draws its glowing orbs as sprites, each setting a stencil bit over
// its whole square, then a blurred, warped copy of the scene over it all through that stencil. The squares' edges are
// sharp at any resolution, and above 1x the blur stops at them in squares. So the scene before such draws is saved,
// and afterwards put back over them where the stencil's edges are near: they fade out inside the squares instead.
bool FramebufferManagerCommon::DrawsThroughSoftStencil(const VirtualFramebuffer *src) const {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!SmoothsEffects() || !TracksEffectBuffers() || !gstate_c.Use(GPU_USE_DEPTH_TEXTURE) || !dst || !src || src == dst || !dst->fbo || dst->fb_format != GE_FORMAT_8888) {
		return false;
	}
	if (!gstate.isStencilTestEnabled() || !gstate.isAlphaBlendEnabled() || !gstate.isTextureMapEnabled()) {
		return false;
	}
	// Only reading the stencil.
	if (gstate.getStencilOpSFail() != GE_STENCILOP_KEEP || gstate.getStencilOpZFail() != GE_STENCILOP_KEEP || gstate.getStencilOpZPass() != GE_STENCILOP_KEEP) {
		return false;
	}
	const GEComparison func = gstate.getStencilTestFunction();
	if (func == GE_COMP_ALWAYS || func == GE_COMP_NEVER) {
		return false;
	}
	return IsEffectBuffer(src);
}

int FramebufferManagerCommon::SoftStencilParam() {
	return (gstate.getStencilTestRef() & 0xFF) | ((gstate.getStencilTestMask() & 0xFF) << 8) | ((int)gstate.getStencilTestFunction() << 16);
}

void FramebufferManagerCommon::BeginSoftStencil() {
	VirtualFramebuffer *dst = currentRenderVfb_;
	const int param = SoftStencilParam();
	if (softStencilVfb_ == dst && softStencilParam_ == param) {
		return;
	}
	EndSoftStencil();
	Draw2DPipeline *copyPipeline = Get2DPipeline(DRAW2D_COPY_COLOR);
	Draw::Framebuffer *scene = GetTempFBO(TempFBO::SOFT_STENCIL_SCENE, dst->renderWidth, dst->renderHeight);
	if (!copyPipeline || !scene || !Get2DPipeline(DRAW2D_STENCIL_MASK) || !Get2DPipeline(DRAW2D_SOFT_STENCIL_RESTORE)) {
		return;
	}
	const float w = (float)dst->renderWidth;
	const float h = (float)dst->renderHeight;
	BlitUsingRaster(dst->fbo, 0.0f, 0.0f, w, h, scene, 0.0f, 0.0f, w, h, false, 1, copyPipeline, "SoftStencilScene");
	RebindFramebuffer("After BeginSoftStencil");
	softStencilVfb_ = dst;
	softStencilParam_ = param;
}

void FramebufferManagerCommon::EndSoftStencil() {
	VirtualFramebuffer *dst = softStencilVfb_;
	if (!dst) {
		return;
	}
	softStencilVfb_ = nullptr;
	Draw2DPipeline *maskPipeline = Get2DPipeline(DRAW2D_STENCIL_MASK);
	Draw2DPipeline *restorePipeline = Get2DPipeline(DRAW2D_SOFT_STENCIL_RESTORE);
	Draw::Framebuffer *scene = GetTempFBO(TempFBO::SOFT_STENCIL_SCENE, dst->renderWidth, dst->renderHeight);
	// The mask at 1x: the stencil comes from sprites drawn at the PSP's resolution, and it's blurred anyway.
	const int mw = dst->renderWidth / std::max((int)dst->renderScaleFactor, 1);
	const int mh = dst->renderHeight / std::max((int)dst->renderScaleFactor, 1);
	Draw::Framebuffer *mask = GetTempFBO(TempFBO::SOFT_STENCIL_MASK, mw, mh);
	if (!maskPipeline || !restorePipeline || !scene || !mask || !dst->fbo) {
		return;
	}
	const float w = (float)dst->renderWidth;
	const float h = (float)dst->renderHeight;
	const int param = softStencilParam_ | (std::min((int)dst->renderScaleFactor, 15) << 20);
	draw_->BindTexture(0, nullptr);
	draw_->BindTexture(1, nullptr);
	draw_->BindFramebufferAsRenderTarget(mask, { Draw::RPAction::DONT_CARE, Draw::RPAction::DONT_CARE, Draw::RPAction::DONT_CARE }, "SoftStencilMask");
	draw_->BindFramebufferAsTexture(scene, 0, Draw::Aspect::COLOR_BIT, Draw::ALL_LAYERS);
	draw_->BindFramebufferAsTexture(dst->fbo, 1, Draw::Aspect::DEPTH_BIT, Draw::ALL_LAYERS);
	{
		Draw::SamplerState *samplers[2] = { draw2D_.NearestSampler(), draw2D_.NearestSampler() };
		draw_->BindSamplerStates(0, 2, samplers);
		Draw::Viewport viewport{ 0.0f, 0.0f, (float)mw, (float)mh, 0.0f, 1.0f };
		draw_->SetViewport(viewport);
		draw_->SetScissorRect(0, 0, mw, mh);
		draw2D_.Blit(maskPipeline, 0.0f, 0.0f, (float)mw, (float)mh, 0.0f, 0.0f, (float)mw, (float)mh, (float)mw, (float)mh, (float)mw, (float)mh, false, param);
		draw_->BindTexture(1, nullptr);
	}
	// A few PSP pixels, wider with Effects spread.
	const float spread = std::min(std::max(g_Config.iEffectsSpread, 0), 300) / 100.0f;
	Draw::Framebuffer *blurred = BlurEffectSource(mask, mw, mh, 2.0f * spread);
	if (!blurred) {
		RebindFramebuffer("After EndSoftStencil");
		return;
	}

	draw_->BindTexture(0, nullptr);
	draw_->BindTexture(1, nullptr);
	draw_->BindFramebufferAsRenderTarget(dst->fbo, { Draw::RPAction::KEEP, Draw::RPAction::KEEP, Draw::RPAction::KEEP }, "SoftStencilRestore");
	draw_->BindFramebufferAsTexture(scene, 0, Draw::Aspect::COLOR_BIT, Draw::ALL_LAYERS);
	draw_->BindFramebufferAsTexture(blurred, 1, Draw::Aspect::COLOR_BIT, Draw::ALL_LAYERS);
	Draw::SamplerState *samplers[2] = { draw2D_.NearestSampler(), draw2D_.LinearSampler() };
	draw_->BindSamplerStates(0, 2, samplers);
	Draw::Viewport viewport{ 0.0f, 0.0f, w, h, 0.0f, 1.0f };
	draw_->SetViewport(viewport);
	draw_->SetScissorRect(0, 0, (int)w, (int)h);
	draw2D_.Blit(restorePipeline, 0.0f, 0.0f, w, h, 0.0f, 0.0f, w, h, w, h, w, h, false, param);
	draw_->BindTexture(1, nullptr);
	gstate_c.Dirty(DIRTY_ALL_RENDER_STATE);
	RebindFramebuffer("After EndSoftStencil");
}

// A game can save a piece of the scene into a small buffer and draw it back later: MGS Peace Walker saves the
// grass or sky under a light into a 64x64 one, shrinks a copy of it there to see how much of the light shows,
// and puts the piece back. That buffer also takes part in its bloom, so it's an effect buffer at 1x, and the
// piece came back as a blurry square. So the copies into a 1x effect buffer (1:1, without blending, see
// NotifyThroughDrawOffset) are repeated into a full resolution copy of it, and a draw of it back the same way
// reads that instead. Only one buffer has one, for the frame it was made in.
void FramebufferManagerCommon::SaveSceneCopies(VirtualFramebuffer *src) {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (pendingSceneCopies_.empty() || !dst) {
		return;
	}
	Draw2DPipeline *copyPipeline = Get2DPipeline(DRAW2D_COPY_COLOR);
	const int scale = src->renderScaleFactor;
	Draw::Framebuffer *copy = GetTempFBO(TempFBO::SCENE_COPY, dst->width * scale, dst->height * scale);
	bool copied = false;
	for (const SceneCopy &c : pendingSceneCopies_) {
		if (c.src != src || c.dst != dst || !copy || !copyPipeline) {
			continue;
		}
		if (sceneCopyOwner_ != dst || sceneCopyFbo_ != copy || sceneCopyFrame_ != gpuStats.totals.numFlips) {
			sceneCopyOwner_ = dst;
			sceneCopyFbo_ = copy;
			sceneCopyFrame_ = gpuStats.totals.numFlips;
		}
		const float s = (float)scale;
		BlitUsingRaster(src->fbo, c.u1 * s, c.v1 * s, c.u2 * s, c.v2 * s, copy, (c.u1 - c.dx) * s, (c.v1 - c.dy) * s, (c.u2 - c.dx) * s, (c.v2 - c.dy) * s, false, 1, copyPipeline, "SaveSceneCopies");
		copied = true;
	}
	pendingSceneCopies_.clear();
	if (copied) {
		RebindFramebuffer("After SaveSceneCopies");
	}
}

Draw::Framebuffer *FramebufferManagerCommon::RestoredSceneCopy(VirtualFramebuffer *src) {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (sceneCopyOwner_ != src || sceneCopyFrame_ != gpuStats.totals.numFlips || !dst || !sceneCopyFbo_) {
		return src->fbo;
	}
	if (gstate.isAlphaBlendEnabled() || !gstate.isModeThrough() || dst->renderScaleFactor <= 1 || MayBeEffectBuffer(dst)) {
		return src->fbo;
	}
	return sceneCopyFbo_;
}

// The previous frame, blended over this one: what's displayed, drawn in 2D with alpha blending into another
// framebuffer of the same size. A game can do that to leave trails (motion blur) behind moving things: Armored
// Core: Last Raven Portable draws the previous frame twice at 25-31%, a few pixels off and slightly zoomed. On
// the PSP the copies are as soft as its pixels, so that's a smear; at a higher resolution they're sharp, so
// everything moving left a stack of sharp edges behind.
bool FramebufferManagerCommon::IsFeedbackSource(const VirtualFramebuffer *src, const VirtualFramebuffer *dst) const {
	if (!TracksEffectBuffers() || !dst || src == dst || !src->fbo || src->renderScaleFactor <= 1) {
		return false;
	}
	// Shown now, or before (the displayed address is the one shown, by the time the next frame is drawn).
	const bool displayed = (src->usageFlags & FB_USAGE_DISPLAYED_FRAMEBUFFER) != 0 || src->fb_address == displayFramebufPtr_;
	if (!displayed || src->width != dst->width || src->height != dst->height) {
		return false;
	}
	return gstate.isModeThrough() && gstate.isTextureMapEnabled() && gstate.isAlphaBlendEnabled() && !MayBeEffectBuffer(dst);
}

// Gives the previous frame the PSP's softness: shrunk to 1x (Auto). In Auto (smooth) the trails are also made
// more delicate, since even soft they're a stack of the last frames' poses, a few pixels apart:
// - They're blurred three times as wide as a stencil-limited effect (times Effects spread), so what moved turns
//   into a faint smear instead of copies of its shape.
// - They're faded: the draws' alpha comes from their vertices (not the texture), so it's scaled there (see
//   effectVertexAlpha), to half the game's at 100% Effects opacity. At 0 the draws are skipped.
float FramebufferManagerCommon::FeedbackAlpha() const {
	return SmoothsEffects() ? std::min(std::max(g_Config.iEffectsOpacity, 0), 100) / 200.0f : 1.0f;
}

Draw::Framebuffer *FramebufferManagerCommon::SoftFeedback(VirtualFramebuffer *src) {
	const int param = SmoothsEffects() ? g_Config.iEffectsSpread : -2;
	if (feedbackVfb_ == src && feedbackBindSeq_ == src->colorBindSeq && feedbackFrame_ == gpuStats.totals.numFlips && feedbackParam_ == param) {
		return feedbackCopy_;
	}
	const int w = src->renderWidth / src->renderScaleFactor;
	const int h = src->renderHeight / src->renderScaleFactor;
	Draw::Framebuffer *result = ResampleEffectSource(src->fbo, src->renderWidth, src->renderHeight, w, h);
	if (result && SmoothsEffects()) {
		result = SmoothEffectTexture(result, w, h, true, 3.0f, false);
	}
	RebindFramebuffer("After SoftFeedback");
	if (!result) {
		return src->fbo;
	}
	feedbackVfb_ = src;
	feedbackCopy_ = result;
	feedbackBindSeq_ = src->colorBindSeq;
	feedbackFrame_ = gpuStats.totals.numFlips;
	feedbackParam_ = param;
	return result;
}

// A copy of a framebuffer in RAM (made with BlockTransferAllowCreateFB, instead of reading it back) that's added
// over the scene. MX vs ATV Reflex shrinks a bright pass of its scene into a small buffer, copies that to RAM, and
// adds it over the scene about 30 times, a little off each time, for its glow. On the PSP that's a shapeless glow;
// the copy here kept the full resolution, so the glow came out as sharp ghosts of the bike and rider. It reads a
// 1x copy instead, smoothed in Auto (smooth), as for the previous frame in SoftFeedback.
bool FramebufferManagerCommon::IsRamGlowSource(const VirtualFramebuffer *src) const {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!TracksEffectBuffers() || !dst || src == dst || !src->fbo || src->renderScaleFactor <= 1 || Memory::IsVRAMAddress(src->fb_address)) {
		return false;
	}
	if (!gstate.isAlphaBlendEnabled() || gstate.getBlendEq() != GE_BLENDMODE_MUL_AND_ADD) {
		return false;
	}
	// Added: the destination is kept whole.
	return gstate.getBlendFuncB() == GE_DSTBLEND_FIXB && gstate.getFixB() == 0xFFFFFF;
}

// Auto (smooth): the effect buffer is at 1x as in Auto, so what it holds matches the PSP. But the draw that
// stretches it over the full resolution scene does so with plain bilinear filtering (or nearest), which shows
// every 1x texel as a block or diamond. That draw gets a copy scaled up smoothly instead (SmoothEffectTexture).
// Everything else stays as the game drew it.
bool FramebufferManagerCommon::SmoothsEffectComposite(const VirtualFramebuffer *src) const {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!SmoothsEffects() || (g_Config.iEffectsOpacity <= 0 && !EffectDrawScalesScene()) || !dst || dst == src || !src->fbo) {
		return false;
	}
	return src->renderScaleFactor == 1 && dst->renderScaleFactor > 1 && IsEffectBuffer(src) && !MayBeEffectBuffer(dst);
}

Draw::Framebuffer *FramebufferManagerCommon::SmoothEffectComposite(VirtualFramebuffer *src) {
	if (!SmoothsEffectComposite(src)) {
		return src->fbo;
	}
	const bool masked = EffectCompositeIsMasked();
	const int param = (g_Config.iEffectsSpread << 14) | (g_Config.iEffectsOpacity << 4) | ((int)EffectCompositeShadows() << 13) | ((int)EffectCompositeDarkens() << 3) | ((int)masked << 2) | ((int)FadesEffectInVertices() << 12) | (int)GetEffectOpacityMode();
	if (effectSourceVfb_ == src && effectSourceBindSeq_ == src->colorBindSeq && effectSourceFrame_ == gpuStats.totals.numFlips && effectSourceParam_ == param) {
		return effectSourceCopy_;
	}

	Draw::Framebuffer *result = SmoothEffectTexture(src->fbo, src->renderWidth, src->renderHeight, masked);
	RebindFramebuffer("After SmoothEffectComposite");
	if (!result) {
		return src->fbo;
	}

	effectSourceVfb_ = src;
	effectSourceCopy_ = result;
	effectSourceBindSeq_ = src->colorBindSeq;
	effectSourceFrame_ = gpuStats.totals.numFlips;
	effectSourceParam_ = param;
	return result;
}

// The work of SmoothEffectComposite, on any w x h texture at 1x (also the output of a depal pass). Leaves
// a temp FBO bound as the render target.
bool FramebufferManagerCommon::EffectCompositeIsMasked() {
	return gstate.isStencilTestEnabled() && gstate.getStencilTestFunction() != GE_COMP_ALWAYS;
}

bool FramebufferManagerCommon::EffectCompositeDarkens() {
	if (!gstate.isAlphaBlendEnabled() || gstate.getBlendEq() != GE_BLENDMODE_MUL_AND_ADD) {
		return false;
	}
	const GEBlendSrcFactor funcA = gstate.getBlendFuncA();
	const GEBlendDstFactor funcB = gstate.getBlendFuncB();
	return (funcA == GE_SRCBLEND_DSTCOLOR && funcB == GE_DSTBLEND_FIXB && gstate.getFixB() == 0) ||
		(funcA == GE_SRCBLEND_FIXA && gstate.getFixA() == 0 && funcB == GE_DSTBLEND_SRCCOLOR);
}

bool FramebufferManagerCommon::EffectCompositeShadows() {
	return gstate.isAlphaBlendEnabled() && gstate.getBlendEq() == GE_BLENDMODE_MUL_AND_ADD && gstate.getBlendFuncA() == GE_SRCBLEND_FIXA &&
		gstate.getFixA() == 0 && gstate.getBlendFuncB() == GE_DSTBLEND_INVSRCCOLOR;
}

Draw::Framebuffer *FramebufferManagerCommon::TightenEffect(Draw::Framebuffer *from, int w, int h, float spread) {
	Draw2DPipeline *maxPipeline = Get2DPipeline(DRAW2D_EFFECT_MAX_DOWN4);
	Draw2DPipeline *maxMinPipeline = Get2DPipeline(DRAW2D_EFFECT_MAX_MIN_3X3);
	Draw2DPipeline *tightenPipeline = Get2DPipeline(DRAW2D_EFFECT_TIGHTEN);
	if (!maxPipeline || !maxMinPipeline || !tightenPipeline) {
		return nullptr;
	}
	// The brightest in 4x4 blocks, twice: 16x16 texels.
	Draw::Framebuffer *m = from;
	int mw = w, mh = h;
	for (int pass = 0; pass < 2; pass++) {
		const int nw = std::max((mw + 3) / 4, 1), nh = std::max((mh + 3) / 4, 1);
		Draw::Framebuffer *next = GetTempFBO(pass ? TempFBO::EFFECT_SPREAD_MAX_2 : TempFBO::EFFECT_SPREAD_MAX, nw, nh);
		if (!next) {
			return nullptr;
		}
		BlitUsingRaster(m, 0.0f, 0.0f, (float)mw, (float)mh, next, 0.0f, 0.0f, (float)nw, (float)nh, false, 1, maxPipeline, "TightenEffect_Max");
		m = next;
		mw = nw;
		mh = nh;
	}
	Draw::Framebuffer *grown = GetTempFBO(TempFBO::EFFECT_SPREAD_MAX_GROWN, mw, mh);
	Draw::Framebuffer *a = GetTempFBO(TempFBO::EFFECT_SPREAD_CLOSE, w, h);
	Draw::Framebuffer *b = GetTempFBO(TempFBO::EFFECT_SPREAD_CLOSE_2, w, h);
	Draw::Framebuffer *result = GetTempFBO(TempFBO::EFFECT_SPREAD_RESULT, w, h);
	if (!grown || !a || !b || !result) {
		return nullptr;
	}
	CelPass(maxMinPipeline, grown, m, Draw::Aspect::COLOR_BIT, nullptr, Draw::Aspect::COLOR_BIT, nullptr, Draw::Aspect::COLOR_BIT, 0);
	Draw::Framebuffer *closed = from;
	for (int i = 0; i < 6; i++) {
		Draw::Framebuffer *next = (i & 1) ? b : a;
		CelPass(maxMinPipeline, next, closed, Draw::Aspect::COLOR_BIT, nullptr, Draw::Aspect::COLOR_BIT, nullptr, Draw::Aspect::COLOR_BIT, i < 3 ? 0 : 1);
		closed = next;
	}
	Draw::Framebuffer *maxFull = ResampleEffectSource(grown, mw, mh, w, h);
	if (!maxFull) {
		return nullptr;
	}
	const float p = 1.0f / std::max(spread * spread, 0.02f);
	const int alphaMode = GetEffectOpacityMode() == EffectOpacityMode::ALPHA ? 1 : 0;
	CelPass(tightenPipeline, result, from, Draw::Aspect::COLOR_BIT, maxFull, Draw::Aspect::COLOR_BIT, closed, Draw::Aspect::COLOR_BIT, alphaMode * 100000 + (int)(p * 100.0f + 0.5f));
	return result;
}

Draw::Framebuffer *FramebufferManagerCommon::SmoothEffectTexture(Draw::Framebuffer *from, int w, int h, bool masked, float blurScale, bool applyOpacity) {
	const VirtualFramebuffer *dst = currentRenderVfb_;
	if (!dst) {
		return nullptr;
	}
	const float spread = std::min(std::max(g_Config.iEffectsSpread, 0), 300) / 100.0f;
	// Not past what fits in a texture comfortably, for a wide buffer at a high scale.
	const int scale = std::min((int)dst->renderScaleFactor, std::max(2, 4096 / std::max(w, h)));
	const int fullW = w * scale;
	const int fullH = h * scale;

	// Layers: the effect at twice its size, then at 1x, 1/2 and 1/4, each blurred by 1.5 of its texels times
	// Effects spread (at least half a texel, for a smooth first layer). At up to 100%, only the first layer: the
	// effect spreads as far as the PSP's does (Jak and Daxter's glow got bigger above 1x, even at 25%). Past that,
	// the wider layers come in, combined from the smallest up, each into the next: there, the lower of the two
	// plus OUTWARD of the wider one's light is blended in by mix (more with more spread). So the effect's edges
	// fade into a gradient, mostly from the bright side. A wider layer blended in whole would lay its light over
	// the dark parts of the scene as a veil (God of War lays its glow over everything), while the lower of the
	// two alone gives a halo around something bright in the dark a hard outline (The 3rd Birthday). Without min
	// blending (old GLES 2), the layers are just blended.
	// An effect the game limits to part of the scene with a stencil test isn't spread past that, and only gets
	// the first layer: God of War draws a shrunk copy of the scene over the background for a soft focus, which
	// the wider layers smeared.
	// One that multiplies the scene, dark lines like DBZ Tenkaichi Tag Team's outlines, isn't light to spread
	// either: the wider layers turned them into a faint grey haze. It gets the first layer with a lighter blur,
	// then the darker of it and copies a quarter of a pixel (at 1x) to each side, so the lines stay as dark and
	// solid as the PSP draws them, only without its steps.
	// A shadow, the scene multiplied by one minus the effect (Ratchet & Clank: Size Matters' soft shadow under
	// characters), is the same: the wider layers spread it into a faint smudge without its shape. It only gets
	// the first layer, with the usual blur.
	// mix is 0 up to 100%, 0.34 at 150%, 0.68 at 200%, 0.85 from 225%.
	// Under 100%, the effect fades by how far it is below the brightest around it (within about 16 PSP pixels): as
	// a fraction of that, raised to 1 / spread^2 - 1. A glow's falloff gets that much steeper, so it reaches about
	// spread as far, while its middle keeps its brightness. How far below is judged on the effect with its dark
	// lines and gaps filled in (the brightest within 3 texels, then the darkest of that within 3), so the halo a
	// veil has around a dark line (God of War's title screen) fades like what's around it instead of deepening
	// into a shadow. The block maxima grow by a block before they're scaled up, so their edges don't show. Not for
	// an effect that darkens, or one that's masked.
	if (spread < 1.0f && !masked && !EffectCompositeDarkens()) {
		Draw::Framebuffer *tightened = TightenEffect(from, w, h, spread);
		if (tightened) {
			from = tightened;
		}
	}
	const float mix = std::min(std::max(spread - 1.0f, 0.0f) * 0.68f, 0.85f);
	const int alpha = (int)(mix * 256.0f + 0.5f);
	Draw2DPipeline *blendPipeline = Get2DPipeline(DRAW2D_COPY_COLOR_BLEND);
	Draw2DPipeline *minPipeline = Get2DPipeline(DRAW2D_COPY_COLOR_MIN);
	Draw2DPipeline *copyPipeline = Get2DPipeline(DRAW2D_COPY_COLOR);
	const int MAX_LEVELS = 4;
	const bool darkens = EffectCompositeDarkens();
	const int LEVELS = masked || darkens || EffectCompositeShadows() || alpha <= 0 ? 1 : MAX_LEVELS;
	const float OUTWARD = 0.35f;
	int levelW[MAX_LEVELS];
	int levelH[MAX_LEVELS];
	Draw::Framebuffer *levels[MAX_LEVELS]{};
	for (int i = 0; i < LEVELS; i++) {
		levelW[i] = i == 0 ? w * 2 : std::max(4, w >> (i - 1));
		levelH[i] = i == 0 ? h * 2 : std::max(4, h >> (i - 1));
		Draw::Framebuffer *scaled = ResampleEffectSource(from, w, h, levelW[i], levelH[i]);
		// Nine taps cover up to about 4.5 texels smoothly.
		levels[i] = scaled ? BlurEffectSource(scaled, levelW[i], levelH[i], (darkens ? 0.75f : std::max(1.5f * spread, 0.5f)) * blurScale) : nullptr;
		if (!levels[i]) {
			break;
		}
	}
	Draw::Framebuffer *result = nullptr;
	if (levels[LEVELS - 1] && blendPipeline) {
		for (int i = LEVELS - 1; i > 0; i--) {
			// Up to the next level's size in steps of 2x where needed, then blended over it.
			const int toW = levelW[i - 1];
			const int toH = levelH[i - 1];
			Draw::Framebuffer *up = levels[i];
			int upW = levelW[i];
			int upH = levelH[i];
			if (toW > upW * 2 || toH > upH * 2) {
				up = ResampleEffectSource(levels[i], upW, upH, toW / 2, toH / 2);
				upW = toW / 2;
				upH = toH / 2;
			}
			if (!up) {
				break;
			}
			// The blur's first pass target at this size is free again.
			Draw::Framebuffer *lower = minPipeline ? GetTempFBO(TempFBO::EFFECT_SOURCE_2, toW, toH) : nullptr;
			if (lower) {
				BlitUsingRaster(levels[i - 1], 0.0f, 0.0f, (float)toW, (float)toH, lower, 0.0f, 0.0f, (float)toW, (float)toH, false, 1, copyPipeline, "SmoothEffectComposite_Copy");
				BlitUsingRaster(up, 0.0f, 0.0f, (float)upW, (float)upH, lower, 0.0f, 0.0f, (float)toW, (float)toH, true, 1, minPipeline, "SmoothEffectComposite_Min");
				BlitUsingRaster(up, 0.0f, 0.0f, (float)upW, (float)upH, lower, 0.0f, 0.0f, (float)toW, (float)toH, true, (int)(OUTWARD * 256.0f), blendPipeline, "SmoothEffectComposite_Outward");
				up = lower;
				upW = toW;
				upH = toH;
			}
			BlitUsingRaster(up, 0.0f, 0.0f, (float)upW, (float)upH, levels[i - 1], 0.0f, 0.0f, (float)toW, (float)toH, true, alpha, blendPipeline, "SmoothEffectComposite_Blend");
		}
		result = ResampleEffectSource(levels[0], levelW[0], levelH[0], fullW, fullH);
	}
	if (result && darkens && minPipeline) {
		Draw::Framebuffer *dilated = GetTempFBO(TempFBO::EFFECT_SOURCE_3, fullW, fullH);
		if (dilated == result) {
			dilated = GetTempFBO(TempFBO::EFFECT_SOURCE_2, fullW, fullH);
		}
		if (dilated) {
			const float d = 0.25f * scale;
			BlitUsingRaster(result, 0.0f, 0.0f, (float)fullW, (float)fullH, dilated, 0.0f, 0.0f, (float)fullW, (float)fullH, false, 1, copyPipeline, "SmoothEffectComposite_Dark");
			const float offsets[4][2] = { { d, 0.0f }, { -d, 0.0f }, { 0.0f, d }, { 0.0f, -d } };
			for (const auto &o : offsets) {
				BlitUsingRaster(result, 0.0f, 0.0f, (float)fullW, (float)fullH, dilated, o[0], o[1], fullW + o[0], fullH + o[1], true, 1, minPipeline, "SmoothEffectComposite_DarkMin");
			}
			result = dilated;
		}
	}

	// Effects opacity, where the draw's blend can't do it with its fixed colors (see GetBlendFixA). The blur
	// targets are free again by now; at scale 2 the result may be one of them.
	const int opacity = std::min(std::max(g_Config.iEffectsOpacity, 0), 100);
	const EffectOpacityMode opacityMode = GetEffectOpacityMode();
	if (result && applyOpacity && opacity != 100 && opacityMode != EffectOpacityMode::FIXED_COLORS && !FadesEffectInVertices()) {
		// One that multiplies the scene fades toward white.
		const Draw2DShader shader = darkens ? DRAW2D_COPY_FADE_WHITE : opacityMode == EffectOpacityMode::ALPHA ? DRAW2D_COPY_SCALE_ALPHA : DRAW2D_COPY_SCALE_RGB;
		Draw2DPipeline *scalePipeline = Get2DPipeline(shader);
		Draw::Framebuffer *scaled = GetTempFBO(TempFBO::EFFECT_SOURCE_3, fullW, fullH);
		if (scaled == result) {
			scaled = GetTempFBO(TempFBO::EFFECT_SOURCE_2, fullW, fullH);
		}
		if (scaled && scalePipeline) {
			BlitUsingRaster(result, 0.0f, 0.0f, (float)fullW, (float)fullH, scaled, 0.0f, 0.0f, (float)fullW, (float)fullH, false, opacity, scalePipeline, "SmoothEffectComposite_Opacity");
			result = scaled;
		}
	}
	return result;
}

// How Effects opacity fades the effect for the current draw: an alpha blended one (The 3rd Birthday) by its
// alpha, one mixed in with fixed colors (God of War, God Eater Burst) by those (GetBlendFixA), anything else by
// its color, which is exact where the scene is kept whole (dst * 1).
FramebufferManagerCommon::EffectOpacityMode FramebufferManagerCommon::GetEffectOpacityMode() {
	if (!gstate.isAlphaBlendEnabled()) {
		return EffectOpacityMode::COLOR;
	}
	const GEBlendSrcFactor funcA = gstate.getBlendFuncA();
	if (funcA == GE_SRCBLEND_SRCALPHA || funcA == GE_SRCBLEND_DOUBLESRCALPHA) {
		return EffectOpacityMode::ALPHA;
	}
	if (gstate.getBlendEq() == GE_BLENDMODE_MUL_AND_ADD && funcA == GE_SRCBLEND_FIXA && gstate.getBlendFuncB() == GE_DSTBLEND_FIXB) {
		return EffectOpacityMode::FIXED_COLORS;
	}
	return EffectOpacityMode::COLOR;
}

// A separable gaussian, sigma in texels of from.
Draw::Framebuffer *FramebufferManagerCommon::BlurEffectSource(Draw::Framebuffer *from, int w, int h, float sigma) {
	Draw2DPipeline *horizontal = Get2DPipeline(DRAW2D_GAUSSIAN_H);
	Draw2DPipeline *vertical = Get2DPipeline(DRAW2D_GAUSSIAN_V);
	Draw::Framebuffer *pass1 = GetTempFBO(TempFBO::EFFECT_SOURCE_2, w, h);
	Draw::Framebuffer *pass2 = GetTempFBO(TempFBO::EFFECT_SOURCE_3, w, h);
	if (!horizontal || !vertical || !pass1 || !pass2) {
		return nullptr;
	}
	// The pipelines take sigma in sixteenths of a texel.
	const int sigma16 = std::max(1, (int)(sigma * 16.0f + 0.5f));
	BlitUsingRaster(from, 0.0f, 0.0f, (float)w, (float)h, pass1, 0.0f, 0.0f, (float)w, (float)h, true, sigma16, horizontal, "BlurEffectSource_H");
	BlitUsingRaster(pass1, 0.0f, 0.0f, (float)w, (float)h, pass2, 0.0f, 0.0f, (float)w, (float)h, true, sigma16, vertical, "BlurEffectSource_V");
	return pass2;
}
