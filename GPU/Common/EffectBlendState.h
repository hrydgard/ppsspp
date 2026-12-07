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

#pragma once

// The parts of the draw state that "16-bit color rounding" and the effect buffer passes (FramebufferEffects.cpp)
// change: the color rounding the fragment shader does, the dither matrix it uses, and the fixed blend colors
// under Effects opacity.

#include <algorithm>

#include "Core/Config.h"
#include "GPU/GPUState.h"

enum Effect16BitMode : u8 {
	EFFECT_16BIT_OFF = 0,
	EFFECT_16BIT_5551 = 1,
	EFFECT_16BIT_565 = 2,
	EFFECT_16BIT_4444 = 3,
};

inline u8 GetEffect16BitMode() {
	return gstate_c.effect16Bit != EFFECT_16BIT_OFF ? gstate_c.effect16Bit : gstate_c.effect16BitComposite;
}

// The rounding the fragment shader does (FS_BIT_EFFECT_16BIT_LO/HI), after the blend when the shader does it.
inline u8 GetColorRoundingMode() {
	const u8 effect = GetEffect16BitMode();
	return effect != EFFECT_16BIT_OFF ? effect : gstate_c.round16Bit;
}

// Nothing of what's under the draw is left after the blend, so rounding the color before it gives what the PSP
// stores, without reading the framebuffer: no blending, or alpha blending with full alpha. Other draws blend in the
// shader for "16-bit color rounding", and round after that.
inline bool BlendReplacesDst() {
	if (!gstate.isAlphaBlendEnabled() || gstate.isModeClear()) {
		return true;
	}
	if (gstate.getBlendEq() != GE_BLENDMODE_MUL_AND_ADD) {
		return false;
	}
	const GEBlendSrcFactor funcA = gstate.getBlendFuncA();
	const GEBlendDstFactor funcB = gstate.getBlendFuncB();
	const bool keepsNoDst = funcB == GE_DSTBLEND_FIXB && gstate.getFixB() == 0;
	if (funcA == GE_SRCBLEND_FIXA && gstate.getFixA() == 0xFFFFFF && keepsNoDst) {
		return true;
	}
	const bool fullAlpha = gstate_c.vertexFullAlpha && (!gstate.isTextureMapEnabled() || gstate_c.textureSolidAlpha || !gstate.isTextureAlphaUsed());
	return fullAlpha && funcA == GE_SRCBLEND_SRCALPHA && (funcB == GE_DSTBLEND_INVSRCALPHA || keepsNoDst);
}

// The dither matrix for the 16-bit color rounding, 4 bits a value, rows 0-1 in lo and 2-3 in hi. All zero while
// dithering is off. Smooth (GPU_USE_SMOOTH_16BIT_COLOR) only needs its average: lo is the sum of its 16 values.
// How many rendered pixels one of the dither matrix's cells covers across: 1, or with "Dither at PSP resolution" the
// render target's scale, so the pattern is laid over the PSP's pixels as on its screen.
inline float GetDitherScale() {
	if (!g_Config.bRound16BitColorPSPDither || gstate_c.curRTWidth == 0) {
		return 1.0f;
	}
	return std::max(1.0f, (float)gstate_c.curRTRenderWidth / (float)gstate_c.curRTWidth);
}

inline void GetDitherUniform(u32 *lo, u32 *hi) {
	if (!gstate.isDitherEnabled()) {
		*lo = 0;
		*hi = 0;
		return;
	}
	if (gstate_c.Use(GPU_USE_SMOOTH_16BIT_COLOR)) {
		int sum = 0;
		for (int y = 0; y < 4; y++) {
			for (int x = 0; x < 4; x++) {
				sum += gstate.getDitherValue(x, y);
			}
		}
		*lo = (u32)sum;
		*hi = 0;
		return;
	}
	*lo = (gstate.dithmtx[0] & 0xFFFF) | ((gstate.dithmtx[1] & 0xFFFF) << 16);
	*hi = (gstate.dithmtx[2] & 0xFFFF) | ((gstate.dithmtx[3] & 0xFFFF) << 16);
}

// Whether "16-bit color rounding" blends translucent draws in the shader and rounds after that. Without framebuffer
// fetch that takes a copy of the framebuffer for each (ColorRoundingDrawsAlone()), which is slow at high
// resolutions, so it's only done with "Exact 16-bit blending". Otherwise their color is rounded before the blend,
// which the blend then scales by alpha: close, and it leaves transparent parts of particles alone.
inline bool RoundsAfterBlend() {
	return gstate_c.round16BitExact || gstate_c.Use(GPU_USE_FRAMEBUFFER_FETCH);
}

// Without framebuffer fetch, a draw that blends in the shader reads a copy of the framebuffer made before it, so
// overlapping primitives in one draw don't see each other: a burst of Syphon Filter's smoke particles would leave
// hard rectangles where each quad, transparent parts included, overwrites the ones under it. So for "16-bit color
// rounding" a draw that may blend in the shader is drawn a primitive at a time (rectangle lists a rectangle at a
// time), each with its own copy. Whether it does also depends on the alpha, which isn't known yet here, so this
// leaves that out: draws that turn out to have full alpha just aren't merged with others.
// Experimental, for Exact 16-bit blending without framebuffer fetch: translucent draws share one copy of the screen,
// as long as no more than this many of them stack on the same pixels (0: off), up to 64 draws. Each draw's shader blends and rounds against the copy and outputs the change, which the
// hardware blend applies to the framebuffer as it is: exact where nothing was drawn since the copy, and close where
// draws sharing it overlap (the change is the one from what the copy has). Needs dual source blending. With one
// layer the draws sharing it don't overlap: exact, they just blend against it.
inline int ColorRoundingShareDraws() {
	if (gstate_c.round16Bit == EFFECT_16BIT_OFF || !gstate_c.round16BitExact || gstate_c.Use(GPU_USE_FRAMEBUFFER_FETCH) ||
		gstate_c.Use(GPU_USE_FRAMEBUFFER_FEEDBACK) || g_Config.iRound16BitColorExactShare <= 0) {
		return 0;
	}
	if (!gstate_c.Use(GPU_USE_DUALSOURCE_BLEND)) {
		return 1;
	}
	return 1 << (std::min(g_Config.iRound16BitColorExactShare, 6) - 1);
}

// Whether a draw that reads the framebuffer for the rounding goes through the shared copy: not one for an effect,
// a logic op or a write mask, which read it for more than that.
inline bool ColorRoundingUsesSharedCopy() {
	return ColorRoundingShareDraws() > 0 && gstate_c.effect16Bit == EFFECT_16BIT_OFF && gstate_c.effect16BitComposite == EFFECT_16BIT_OFF &&
		(gstate.getColorMask() & 0xFFFFFF) == 0 && !(gstate.isLogicOpEnabled() && gstate.getLogicOp() != GE_LOGIC_COPY);
}

inline bool ColorRoundingDrawsAlone() {
	// With a shared copy too: each primitive's change is its rounded blend's from the copy, so primitives stacking on
	// one copy add up their rounding (a heavy haze of particles in one draw came out in colored noise). Alone, at
	// most the draws sharing a copy stack that way.
	if (gstate_c.round16Bit == EFFECT_16BIT_OFF || gstate_c.Use(GPU_USE_FRAMEBUFFER_FETCH) || !gstate_c.round16BitExact || !gstate.isAlphaBlendEnabled() || gstate.isModeClear()) {
		return false;
	}
	const bool replaces = gstate.getBlendEq() == GE_BLENDMODE_MUL_AND_ADD && gstate.getBlendFuncA() == GE_SRCBLEND_FIXA &&
		gstate.getFixA() == 0xFFFFFF && gstate.getBlendFuncB() == GE_DSTBLEND_FIXB && gstate.getFixB() == 0;
	return !replaces;
}

// The draw that adds a 16-bit effect to the scene (Effect16BitForComposite) rounds after its blend only where
// that's done right. Without framebuffer fetch the shader reads a copy of the framebuffer made before the draw,
// so a glow built from overlapping sprites in one draw (Metal Gear Solid: Peace Walker's sun) lost all but the
// top one, and its rectangle showed as a darker band with a line at its edge. "Exact 16-bit blending" draws
// those a primitive at a time (ColorRoundingDrawsAlone()). Otherwise the effect's color is rounded before the
// blend, like "16-bit color rounding" does it.
inline bool EffectCompositeRoundsAfterBlend() {
	return gstate_c.Use(GPU_USE_FRAMEBUFFER_FETCH) || (gstate_c.round16Bit != EFFECT_16BIT_OFF && gstate_c.round16BitExact);
}

// Called by the draw engines once they know the vertex alpha, before the draw state is applied.
inline void UpdateColorRoundingBlend() {
	if (gstate_c.round16Bit == EFFECT_16BIT_OFF || !RoundsAfterBlend()) {
		return;
	}
	const bool replaces = BlendReplacesDst();
	if (replaces != gstate_c.roundBlendReplaces) {
		gstate_c.roundBlendReplaces = replaces;
		gstate_c.Dirty(DIRTY_BLEND_STATE | DIRTY_FRAGMENTSHADER_STATE);
	}
}

// The fixed blend colors. While an effect is drawn over the scene with Effects opacity below 100%, a draw that
// adds it with fixed colors (src * A + dst * B) gets A * t and B * t + (1 - t), which fades it towards not
// being drawn at all. Scaling only the effect's color wouldn't: with B below 1, as in God of War's 50/50 mix,
// the scene would still be darkened.
inline bool EffectOpacityOverridesFix() {
	return gstate_c.effectOpacityActive && gstate.isTextureMapEnabled() && gstate.getBlendEq() == GE_BLENDMODE_MUL_AND_ADD &&
		gstate.getBlendFuncA() == GE_SRCBLEND_FIXA && gstate.getBlendFuncB() == GE_DSTBLEND_FIXB;
}
// Where the effect's own term is faded some other way (its color or alpha scaled by t, see
// FramebufferManagerCommon::GetEffectOpacityMode), a fixed B still gets B * t + (1 - t), or a draw that
// multiplies the scene by the effect (DBZ Tenkaichi Tag Team's outlines, dst * src + dst * 0) would darken it
// all towards black instead of fading the effect out.
inline bool EffectOpacityFadesFixB() {
	return gstate_c.effectOpacityActive && gstate.isTextureMapEnabled() && gstate.getBlendEq() == GE_BLENDMODE_MUL_AND_ADD &&
		gstate.getBlendFuncB() == GE_DSTBLEND_FIXB;
}
inline u32 FadeFixColor(u32 color, float t, bool towardOne) {
	u32 result = 0;
	for (int shift = 0; shift < 24; shift += 8) {
		const float c = (float)((color >> shift) & 0xFF) * t + (towardOne ? 255.0f * (1.0f - t) : 0.0f);
		result |= (u32)std::min(std::max((int)(c + 0.5f), 0), 255) << shift;
	}
	return result;
}
inline u32 GetBlendFixA() {
	return EffectOpacityOverridesFix() ? FadeFixColor(gstate.getFixA(), gstate_c.effectOpacity, false) : gstate.getFixA();
}
inline u32 GetBlendFixB() {
	return EffectOpacityFadesFixB() ? FadeFixColor(gstate.getFixB(), gstate_c.effectOpacity, true) : gstate.getFixB();
}

// Where a texture is applied, before the effect buffer passes look at it (FramebufferManagerCommon::NotifyEffectTextureBound).
inline void ClearEffectTextureState() {
	if (gstate_c.effectOpacityActive) {
		gstate_c.effectOpacityActive = false;
		gstate_c.Dirty(DIRTY_BLEND_STATE | DIRTY_FRAGMENTSHADER_STATE | DIRTY_SHADERBLEND);
	}
	if (gstate_c.effect16BitComposite != EFFECT_16BIT_OFF) {
		gstate_c.effect16BitComposite = EFFECT_16BIT_OFF;
		gstate_c.Dirty(DIRTY_BLEND_STATE | DIRTY_FRAGMENTSHADER_STATE);
	}
}
