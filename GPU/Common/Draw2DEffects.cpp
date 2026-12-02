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

// The Draw2D shaders of the effect passes in FramebufferEffects.cpp: blurs, blended and scaled copies,
// cel outlines and the soft stencil.

#include <cstring>

#include "Common/GPU/Shader.h"
#include "Common/GPU/ShaderWriter.h"
#include "Common/GPU/thin3d.h"
#include "Common/StringUtils.h"
#include "GPU/Common/Draw2D.h"
#include "GPU/Common/FramebufferManagerCommon.h"

// The same as in Draw2D.cpp.
static const VaryingDef varyings[1] = {
	{ "vec2", "v_texcoord", Draw::SEM_TEXCOORD0, 0, "highp" },
};

static const SamplerDef samplers[1] = {
	{ 0, "tex", SamplerFlags::ARRAY_ON_VULKAN },
};

// For samples in a loop whose count depends on a uniform, or under a condition that varies per pixel, where the
// implicit level of detail (gradients) is undefined, and D3D11's compiler refuses it. The effect buffers have no
// mipmaps, so it's level 0 anyway. Not on OpenGL ES 2.0, which has no explicit level in fragment shaders.
static ShaderWriter &SampleLevel0(ShaderWriter &writer, const char *texName, const char *uv) {
	const ShaderLanguageDesc &lang = writer.Lang();
	if (lang.shaderLanguage == HLSL_D3D11) {
		return writer.F("%s.SampleLevel(%sSamp, %s, 0.0)", texName, texName, uv);
	} else if (lang.shaderLanguage == GLSL_VULKAN) {
		// All of these are ARRAY_ON_VULKAN.
		return writer.F("textureLod(%s, vec3(%s, 0.0), 0.0)", texName, uv);
	} else if (!strcmp(lang.texture, "texture")) {
		return writer.F("textureLod(%s, %s, 0.0)", texName, uv);
	}
	return writer.SampleTexture2D(texName, uv);
}

// Nine taps 0.75 sigma apart, which reach 3 sigma. The weights are exp(-x*x/2) at those offsets, normalized.
static void GenerateDraw2DGaussianFs(ShaderWriter &writer, bool vertical) {
	static const float weights[5] = { 0.29937f, 0.22596f, 0.09720f, 0.02383f, 0.00332f };
	// The tap offsets are fractions of a texel.
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	if (vertical) {
		writer.C("  vec2 tapStep = vec2(0.0, scaleFactor * (0.75 / 16.0) / texSize.y);\n");
	} else {
		writer.C("  vec2 tapStep = vec2(scaleFactor * (0.75 / 16.0) / texSize.x, 0.0);\n");
	}
	writer.F("  vec4 outColor = %f * ", weights[0]).SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	for (int i = 1; i < 5; i++) {
		char plus[64], minus[64];
		snprintf(plus, sizeof(plus), "v_texcoord.xy + tapStep * %d.0", i);
		snprintf(minus, sizeof(minus), "v_texcoord.xy - tapStep * %d.0", i);
		writer.F("  outColor += %f * (", weights[i]).SampleTexture2D("tex", plus).C(" + ").SampleTexture2D("tex", minus).C(");\n");
	}
	writer.EndFSMain("outColor");
}

Draw2DPipelineInfo GenerateDraw2DGaussianHFs(ShaderWriter &writer) {
	GenerateDraw2DGaussianFs(writer, false);
	return Draw2DPipelineInfo{
		"draw2d_gaussian_h",
		RASTER_COLOR,
		RASTER_COLOR,
	};
}

Draw2DPipelineInfo GenerateDraw2DGaussianVFs(ShaderWriter &writer) {
	GenerateDraw2DGaussianFs(writer, true);
	return Draw2DPipelineInfo{
		"draw2d_gaussian_v",
		RASTER_COLOR,
		RASTER_COLOR,
	};
}

Draw2DPipelineInfo GenerateDraw2DCopyColorBlendFs(ShaderWriter &writer) {
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 outColor = vec4(").SampleTexture2D("tex", "v_texcoord.xy").C(".rgb, scaleFactor / 256.0);\n");
	writer.EndFSMain("outColor");

	Draw2DPipelineInfo info{
		"draw2d_copy_color_blend",
		RASTER_COLOR,
		RASTER_COLOR,
	};
	info.blend = true;
	return info;
}

Draw2DPipelineInfo GenerateDraw2DCopyColorMinFs(ShaderWriter &writer) {
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(Slice<UniformDef>::empty(), varyings);
	writer.C("  vec4 outColor = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	writer.EndFSMain("outColor");

	Draw2DPipelineInfo info{
		"draw2d_copy_color_min",
		RASTER_COLOR,
		RASTER_COLOR,
	};
	info.blend = true;
	info.blendMin = true;
	return info;
}

static void GenerateDraw2DCopyScaleFs(ShaderWriter &writer, bool alpha) {
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 outColor = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	if (alpha) {
		writer.C("  outColor.a = min(outColor.a * scaleFactor / 100.0, 1.0);\n");
	} else {
		writer.C("  outColor.rgb = min(outColor.rgb * (scaleFactor / 100.0), vec3(1.0, 1.0, 1.0));\n");
	}
	writer.EndFSMain("outColor");
}

Draw2DPipelineInfo GenerateDraw2DCopyScaleRGBFs(ShaderWriter &writer) {
	GenerateDraw2DCopyScaleFs(writer, false);
	return Draw2DPipelineInfo{
		"draw2d_copy_scale_rgb",
		RASTER_COLOR,
		RASTER_COLOR,
	};
}

Draw2DPipelineInfo GenerateDraw2DCopyScaleAlphaFs(ShaderWriter &writer) {
	GenerateDraw2DCopyScaleFs(writer, true);
	return Draw2DPipelineInfo{
		"draw2d_copy_scale_alpha",
		RASTER_COLOR,
		RASTER_COLOR,
	};
}

// Auto (smooth)'s outlines (FramebufferManagerCommon::DrawCelOutline). The scene's depth is read as farness (0 near, 1 far) whichever way the game's depth test
// goes: the scale factor's sign says which (positive where nearer is greater). Farness travels between the passes
// in 16 bits of red and green, the line's darkness in blue; 1.0 in all of them is nothing.
static const SamplerDef celSamplers[3] = {
	{ 0, "tex", SamplerFlags::ARRAY_ON_VULKAN },
	{ 1, "tex1", SamplerFlags::ARRAY_ON_VULKAN },
	{ 2, "tex2", SamplerFlags::ARRAY_ON_VULKAN },
};

static void WriteCelEncode(ShaderWriter &writer, const char *farness, const char *darkness) {
	writer.F("  float celCode = floor(clamp(%s, 0.0, 1.0) * 65535.0 + 0.5);\n", farness);
	writer.C("  float celHi = floor(celCode / 256.0);\n");
	writer.F("  vec4 outColor = vec4(celHi / 255.0, (celCode - celHi * 256.0) / 255.0, %s, 1.0);\n", darkness);
}

// A pixel at the edge of something in front: one of its four neighbors belongs to something else (another value in
// the alpha, where DBZ Tenkaichi Tag Team keeps its characters' IDs) and is further away. Its darkness is the game's
// own outline (tex, the factor it multiplies the scene by) around it, so only edges the game outlines get one.
// tex1 is the scene's color, tex2 its depth. The scale factor is the render scale, with the depth's sign.
Draw2DPipelineInfo GenerateDraw2DCelEdgesFs(ShaderWriter &writer) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(celSamplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec2 px = vec2(1.0 / texSize.x, 1.0 / texSize.y);\n");
	writer.C("  float s = abs(scaleFactor);\n");
	writer.C("  float a = ").SampleTexture2D("tex1", "v_texcoord.xy").C(".a;\n");
	writer.C("  float d = ").SampleTexture2D("tex2", "v_texcoord.xy").C(".x;\n");
	writer.C("  if (scaleFactor > 0.0) { d = 1.0 - d; }\n");
	writer.C("  bool front = false;\n");
	const char *dirs[4] = { "vec2(1.0, 0.0)", "vec2(-1.0, 0.0)", "vec2(0.0, 1.0)", "vec2(0.0, -1.0)" };
	for (const char *dir : dirs) {
		char q[96];
		snprintf(q, sizeof(q), "v_texcoord.xy + %s * px", dir);
		writer.C("  {\n");
		writer.C("    float an = ").SampleTexture2D("tex1", q).C(".a;\n");
		writer.C("    float dn = ").SampleTexture2D("tex2", q).C(".x;\n");
		writer.C("    if (scaleFactor > 0.0) { dn = 1.0 - dn; }\n");
		writer.C("    if (abs(an - a) > 0.002 && dn > d + 0.0005) { front = true; }\n");
		writer.C("  }\n");
	}
	// The game's line is a pixel or two wide (in PSP pixels), on either side of the edge, and can be thinner than a
	// PSP pixel at the render resolution: so every pixel out to two PSP pixels along eight directions, not just a
	// few of them (which above 4x step over a thin line, leaving gaps in the outline). Only at edges.
	writer.C("  float g = 1.0;\n");
	writer.C("  if (front) {\n");
	writer.C("    float reach = min(2.0 * s, 64.0);\n");
	writer.C("    for (int i = 0; i < 8; i++) {\n");
	writer.C("      float ang = float(i) * 0.7854;\n");
	writer.C("      vec2 dir = vec2(cos(ang), sin(ang)) * px;\n");
	writer.C("      for (int k = 0; k <= 64; k++) {\n");
	writer.C("        if (float(k) > reach) { break; }\n");
	writer.C("        vec3 c = ");
	SampleLevel0(writer, "tex", "v_texcoord.xy + dir * float(k)").C(".rgb;\n");
	writer.C("        g = min(g, min(c.r, min(c.g, c.b)));\n");
	writer.C("      }\n");
	writer.C("    }\n");
	writer.C("  } else {\n");
	writer.C("    d = 1.0;\n");
	writer.C("  }\n");
	WriteCelEncode(writer, "d", "g");
	writer.EndFSMain("outColor");

	Draw2DPipelineInfo info{ "draw2d_cel_edges", RASTER_COLOR, RASTER_COLOR, celSamplers };
	return info;
}

// The nearest edge and darkest line within the scale factor's steps along a direction. Along x and y, then the two
// diagonals, that's an octagon around each pixel. Each edge only reaches as far as its own width: the full one up
// close, and thinner further away, by the square of its depth (DBZ Tenkaichi Tag Team's characters are about 0.1
// of the depth range away when they fill a good part of the screen, and under a tenth of that when they're a few
// PSP pixels tall: the full width from 0.06), down to one pixel, and fainter below that (see the outline pass). A
// distant character's line then stays as thin as it looks, where it pops out of sight when the game stops
// outlining it.
static void WriteCelMin(ShaderWriter &writer, const char *step) {
	writer.C("  float r = min(abs(scaleFactor), 64.0);\n");
	writer.F("  vec2 stepUV = %s / texSize;\n", step);
	writer.C("  float fmin = 1.0;\n");
	writer.C("  float gmin = 1.0;\n");
	writer.C("  for (int i = 0; i < 129; i++) {\n");
	writer.C("    float o = float(i) - r;\n");
	writer.C("    if (o > r) { break; }\n");
	writer.C("    vec4 c = ");
	SampleLevel0(writer, "tex", "v_texcoord.xy + stepUV * o").C(";\n");
	writer.C("    float f = (floor(c.r * 255.0 + 0.5) * 256.0 + floor(c.g * 255.0 + 0.5)) / 65535.0;\n");
	writer.C("    float near = clamp((1.0 - f) / 0.06, 0.0, 1.0);\n");
	writer.C("    float reach = max(r * near * near, 1.0);\n");
	writer.C("    if (abs(o) <= reach + 0.001) {\n");
	writer.C("      fmin = min(fmin, f);\n");
	writer.C("      gmin = min(gmin, c.b);\n");
	writer.C("    }\n");
	writer.C("  }\n");
}

static const char *const celSteps[4] = { "vec2(1.0, 0.0)", "vec2(0.0, 1.0)", "vec2(1.0, 1.0)", "vec2(1.0, -1.0)" };

static Draw2DPipelineInfo GenerateDraw2DCelMinFs(ShaderWriter &writer, int dir, const char *tag) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	WriteCelMin(writer, celSteps[dir]);
	WriteCelEncode(writer, "fmin", "gmin");
	writer.EndFSMain("outColor");
	return Draw2DPipelineInfo{ tag, RASTER_COLOR, RASTER_COLOR };
}

Draw2DPipelineInfo GenerateDraw2DCelMinHFs(ShaderWriter &writer) {
	return GenerateDraw2DCelMinFs(writer, 0, "draw2d_cel_min_h");
}
Draw2DPipelineInfo GenerateDraw2DCelMinVFs(ShaderWriter &writer) {
	return GenerateDraw2DCelMinFs(writer, 1, "draw2d_cel_min_v");
}
Draw2DPipelineInfo GenerateDraw2DCelMinDFs(ShaderWriter &writer) {
	return GenerateDraw2DCelMinFs(writer, 2, "draw2d_cel_min_d");
}

// The line: where there's an edge of something nearer within reach, and this pixel is further than that (so it's
// outside it, never on it). Where the PSP's taps overlap, the line is about its darkness cubed. tex1 is the scene's
// depth.
Draw2DPipelineInfo GenerateDraw2DCelOutlineFs(ShaderWriter &writer) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(celSamplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	WriteCelMin(writer, celSteps[3]);
	writer.C("  float d = ").SampleTexture2D("tex1", "v_texcoord.xy").C(".x;\n");
	writer.C("  if (scaleFactor > 0.0) { d = 1.0 - d; }\n");
	// Under a pixel's width (the diagonal's reach is 0.293 of it), the line fades by how much of the pixel it covers.
	writer.C("  float near = clamp((1.0 - fmin) / 0.06, 0.0, 1.0);\n");
	writer.C("  float cover = clamp(abs(scaleFactor) / 0.293 * near * near, 0.0, 1.0);\n");
	writer.C("  float outline = d > fmin + 0.0005 ? mix(1.0, gmin * gmin * gmin, cover) : 1.0;\n");
	writer.C("  vec4 outColor = vec4(outline, outline, outline, 1.0);\n");
	writer.EndFSMain("outColor");
	return Draw2DPipelineInfo{ "draw2d_cel_outline", RASTER_COLOR, RASTER_COLOR, celSamplers };
}

// The PSP keeps the stencil in the color's alpha. stencilPass() is 1 where it passes the test packed in param
// (ref | mask << 8 | func << 16 | render scale << 20), in floats for GLSL ES 1.0.
static void WriteStencilPassFunction(ShaderWriter &writer) {
	writer.C("float stencilPass(float alpha, float param) {\n");
	writer.C("  float s = floor(alpha * 255.0 + 0.5);\n");
	writer.C("  float func = mod(floor(param / 65536.0), 16.0);\n");
	writer.C("  float mask = mod(floor(param / 256.0), 256.0);\n");
	writer.C("  float ref = mod(param, 256.0);\n");
	writer.C("  float rm = 0.0;\n");
	writer.C("  float sm = 0.0;\n");
	writer.C("  float bit = 1.0;\n");
	writer.C("  for (int i = 0; i < 8; i++) {\n");
	writer.C("    float m = mod(floor(mask / bit), 2.0);\n");
	writer.C("    rm += m * mod(floor(ref / bit), 2.0) * bit;\n");
	writer.C("    sm += m * mod(floor(s / bit), 2.0) * bit;\n");
	writer.C("    bit *= 2.0;\n");
	writer.C("  }\n");
	writer.C("  bool ok = func == 1.0;\n");
	writer.C("  if (func == 2.0) { ok = rm == sm; }\n");
	writer.C("  if (func == 3.0) { ok = rm != sm; }\n");
	writer.C("  if (func == 4.0) { ok = rm < sm; }\n");
	writer.C("  if (func == 5.0) { ok = rm <= sm; }\n");
	writer.C("  if (func == 6.0) { ok = rm > sm; }\n");
	writer.C("  if (func == 7.0) { ok = rm >= sm; }\n");
	writer.C("  return ok ? 1.0 : 0.0;\n");
	writer.C("}\n");
}

static const SamplerDef softStencilSamplers[2] = {
	{ 0, "tex", SamplerFlags::ARRAY_ON_VULKAN },
	{ 1, "tex1", SamplerFlags::ARRAY_ON_VULKAN },
};

// At 1x (texSize). Red is where the stencil test passes. Green is where its edge is something's outline: the depth
// (tex1) steps or bends right there. A surface's depth changes linearly across the screen, so where the stencil's
// edge is just the side of a sprite's square over it, it doesn't.
Draw2DPipelineInfo GenerateDraw2DStencilMaskFs(ShaderWriter &writer) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(softStencilSamplers);
	WriteStencilPassFunction(writer);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  float param = floor(scaleFactor + 0.5);\n");
	writer.C("  vec2 px = 1.0 / texSize;\n");
	writer.C("  float v = stencilPass(").SampleTexture2D("tex", "v_texcoord.xy").C(".a, param);\n");
	writer.C("  float d = ").SampleTexture2D("tex1", "v_texcoord.xy").C(".x;\n");
	writer.C("  float bend = 0.0;\n");
	writer.C("  for (int i = 0; i < 4; i++) {\n");
	writer.C("    vec2 o = (i == 0 ? vec2(1.0, 0.0) : i == 1 ? vec2(-1.0, 0.0) : i == 2 ? vec2(0.0, 1.0) : vec2(0.0, -1.0)) * px;\n");
	writer.C("    if (stencilPass(");
	SampleLevel0(writer, "tex", "v_texcoord.xy + o").C(".a, param) != v) {\n");
	writer.C("      float dq = ");
	SampleLevel0(writer, "tex1", "v_texcoord.xy + o").C(".x;\n");
	writer.C("      float dq2 = ");
	SampleLevel0(writer, "tex1", "v_texcoord.xy + 2.0 * o").C(".x;\n");
	writer.C("      float dm = ");
	SampleLevel0(writer, "tex1", "v_texcoord.xy - o").C(".x;\n");
	writer.C("      bend = max(bend, max(abs(dq + dm - 2.0 * d), abs(dq2 + d - 2.0 * dq)));\n");
	writer.C("    }\n");
	writer.C("  }\n");
	writer.C("  float hard = clamp(bend * 1000.0 - 1.0, 0.0, 1.0);\n");
	writer.C("  vec4 outColor = vec4(v, hard, 0.0, 1.0);\n");
	writer.EndFSMain("outColor");
	return Draw2DPipelineInfo{ "draw2d_stencil_mask", RASTER_COLOR, RASTER_COLOR, softStencilSamplers };
}

// tex is the scene from before the draws, tex1 the blurred mask: the scene goes back over them as the mask fades.
Draw2DPipelineInfo GenerateDraw2DSoftStencilRestoreFs(ShaderWriter &writer) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(softStencilSamplers);
	WriteStencilPassFunction(writer);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 scene = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	writer.C("  vec2 mg = ").SampleTexture2D("tex1", "v_texcoord.xy").C(".rg;\n");
	// The mask is blurred both ways from the edge: inside it, it's 0.5 there and 1 a radius in. Stretched to go
	// from 0 at the edge. Near an outline (green, blurred from the edge), the stencil as it is.
	writer.C("  float k = clamp(mg.r * 2.0 - 1.0, 0.0, 1.0);\n");
	writer.C("  float v = stencilPass(scene.a, floor(scaleFactor + 0.5));\n");
	writer.C("  float keep = mix(k * k * (3.0 - 2.0 * k), v, clamp(mg.g * 4.0, 0.0, 1.0));\n");
	writer.C("  vec4 outColor = vec4(scene.rgb, 1.0 - keep);\n");
	writer.EndFSMain("outColor");
	Draw2DPipelineInfo info{ "draw2d_soft_stencil_restore", RASTER_COLOR, RASTER_COLOR, softStencilSamplers };
	info.blend = true;
	return info;
}

Draw2DPipelineInfo GenerateDraw2DCopyColorMultiplyFs(ShaderWriter &writer) {
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec3 c = ").SampleTexture2D("tex", "v_texcoord.xy").C(".rgb;\n");
	writer.C("  vec4 outColor = vec4(mix(vec3(1.0, 1.0, 1.0), c, scaleFactor / 100.0), 1.0);\n");
	writer.EndFSMain("outColor");
	Draw2DPipelineInfo info{ "draw2d_copy_color_multiply", RASTER_COLOR, RASTER_COLOR };
	info.blendMultiply = true;
	return info;
}

Draw2DPipelineInfo GenerateDraw2DCopyFadeWhiteFs(ShaderWriter &writer) {
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 c = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	writer.C("  vec4 outColor = vec4(mix(vec3(1.0, 1.0, 1.0), c.rgb, scaleFactor / 100.0), c.a);\n");
	writer.EndFSMain("outColor");
	return Draw2DPipelineInfo{ "draw2d_copy_fade_white", RASTER_COLOR, RASTER_COLOR };
}

// Effects spread under 100%: the brightest of the 4x4 input texels each output texel covers, per channel.
Draw2DPipelineInfo GenerateDraw2DEffectMaxDown4Fs(ShaderWriter &writer) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec2 px = 1.0 / texSize;\n");
	writer.C("  vec4 m = vec4(0.0, 0.0, 0.0, 0.0);\n");
	for (int y = 0; y < 4; y++) {
		for (int x = 0; x < 4; x++) {
			writer.C("  m = max(m, ").SampleTexture2D("tex", StringFromFormat("v_texcoord.xy + vec2(%0.1f, %0.1f) * px", x - 1.5f, y - 1.5f).c_str()).C(");\n");
		}
	}
	writer.EndFSMain("m");
	return Draw2DPipelineInfo{ "draw2d_effect_max_down4", RASTER_COLOR, RASTER_COLOR };
}

// The brightest (scale factor 0) or darkest (1) of the 3x3 texels around, per channel.
Draw2DPipelineInfo GenerateDraw2DEffectMaxMin3x3Fs(ShaderWriter &writer) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec2 px = 1.0 / texSize;\n");
	writer.C("  vec4 c = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	writer.C("  vec4 hi = c;\n");
	writer.C("  vec4 lo = c;\n");
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			if (x == 0 && y == 0)
				continue;
			writer.C("  { vec4 s = ").SampleTexture2D("tex", StringFromFormat("v_texcoord.xy + vec2(%d.0, %d.0) * px", x, y).c_str()).C("; hi = max(hi, s); lo = min(lo, s); }\n");
		}
	}
	writer.C("  vec4 outColor = scaleFactor > 0.5 ? lo : hi;\n");
	writer.EndFSMain("outColor");
	return Draw2DPipelineInfo{ "draw2d_effect_max_min_3x3", RASTER_COLOR, RASTER_COLOR };
}

// The effect (tex) times the fraction of the brightest around it (tex1) that tex2 has, to the power minus one.
// tex2 is the effect with its dark lines and gaps filled in, so a dip like the halo a veil has around a dark line
// fades like what's around it instead of deepening into a shadow. By the brightest channel, so the color doesn't
// shift. The scale factor is the power times 100, plus 100000 to do the alpha instead of the color.
Draw2DPipelineInfo GenerateDraw2DEffectTightenFs(ShaderWriter &writer) {
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(celSamplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 g = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	writer.C("  vec4 gc = max(").SampleTexture2D("tex2", "v_texcoord.xy").C(", g);\n");
	writer.C("  vec4 m = max(").SampleTexture2D("tex1", "v_texcoord.xy").C(", gc);\n");
	writer.C("  float alphaMode = floor(scaleFactor / 100000.0);\n");
	writer.C("  float p = (scaleFactor - alphaMode * 100000.0) / 100.0;\n");
	writer.C("  float lg = max(gc.r, max(gc.g, gc.b));\n");
	writer.C("  float lm = max(max(m.r, max(m.g, m.b)), 0.0001);\n");
	writer.C("  vec3 rgb = g.rgb * pow(lg / lm, p - 1.0);\n");
	writer.C("  float a = g.a * pow(gc.a / max(m.a, 0.0001), p - 1.0);\n");
	writer.C("  vec4 outColor = alphaMode > 0.5 ? vec4(g.rgb, a) : vec4(rgb, g.a);\n");
	writer.EndFSMain("outColor");
	return Draw2DPipelineInfo{ "draw2d_effect_tighten", RASTER_COLOR, RASTER_COLOR, celSamplers };
}

Draw2DPipeline *FramebufferManagerCommon::GetEffect2DPipeline(Draw2DShader shader) {
	Draw2DPipeline *pipeline = nullptr;

	switch (shader) {
	case DRAW2D_COPY_COLOR_BLEND:
		if (!draw2DPipelineCopyColorBlend_) {
			draw2DPipelineCopyColorBlend_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyColorBlendFs);
		}
		pipeline = draw2DPipelineCopyColorBlend_;
		break;
	case DRAW2D_COPY_COLOR_MIN:
		if (!draw_->GetDeviceCaps().blendMinMaxSupported) {
			return nullptr;
		}
		if (!draw2DPipelineCopyColorMin_) {
			draw2DPipelineCopyColorMin_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyColorMinFs);
		}
		pipeline = draw2DPipelineCopyColorMin_;
		break;
	case DRAW2D_COPY_SCALE_RGB:
		if (!draw2DPipelineCopyScaleRGB_) {
			draw2DPipelineCopyScaleRGB_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyScaleRGBFs);
		}
		pipeline = draw2DPipelineCopyScaleRGB_;
		break;
	case DRAW2D_COPY_SCALE_ALPHA:
		if (!draw2DPipelineCopyScaleAlpha_) {
			draw2DPipelineCopyScaleAlpha_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyScaleAlphaFs);
		}
		pipeline = draw2DPipelineCopyScaleAlpha_;
		break;
	case DRAW2D_CEL_EDGES:
		if (!draw2DPipelineCelEdges_) {
			draw2DPipelineCelEdges_ = draw2D_.Create2DPipeline(&GenerateDraw2DCelEdgesFs);
		}
		pipeline = draw2DPipelineCelEdges_;
		break;
	case DRAW2D_CEL_MIN_H:
		if (!draw2DPipelineCelMinH_) {
			draw2DPipelineCelMinH_ = draw2D_.Create2DPipeline(&GenerateDraw2DCelMinHFs);
		}
		pipeline = draw2DPipelineCelMinH_;
		break;
	case DRAW2D_CEL_MIN_V:
		if (!draw2DPipelineCelMinV_) {
			draw2DPipelineCelMinV_ = draw2D_.Create2DPipeline(&GenerateDraw2DCelMinVFs);
		}
		pipeline = draw2DPipelineCelMinV_;
		break;
	case DRAW2D_CEL_MIN_D:
		if (!draw2DPipelineCelMinD_) {
			draw2DPipelineCelMinD_ = draw2D_.Create2DPipeline(&GenerateDraw2DCelMinDFs);
		}
		pipeline = draw2DPipelineCelMinD_;
		break;
	case DRAW2D_CEL_OUTLINE:
		if (!draw2DPipelineCelOutline_) {
			draw2DPipelineCelOutline_ = draw2D_.Create2DPipeline(&GenerateDraw2DCelOutlineFs);
		}
		pipeline = draw2DPipelineCelOutline_;
		break;
	case DRAW2D_COPY_COLOR_MULTIPLY:
		if (!draw2DPipelineCopyColorMultiply_) {
			draw2DPipelineCopyColorMultiply_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyColorMultiplyFs);
		}
		pipeline = draw2DPipelineCopyColorMultiply_;
		break;
	case DRAW2D_STENCIL_MASK:
		if (!draw2DPipelineStencilMask_) {
			draw2DPipelineStencilMask_ = draw2D_.Create2DPipeline(&GenerateDraw2DStencilMaskFs);
		}
		pipeline = draw2DPipelineStencilMask_;
		break;
	case DRAW2D_EFFECT_MAX_DOWN4:
		if (!draw2DPipelineEffectMaxDown4_) {
			draw2DPipelineEffectMaxDown4_ = draw2D_.Create2DPipeline(&GenerateDraw2DEffectMaxDown4Fs);
		}
		pipeline = draw2DPipelineEffectMaxDown4_;
		break;
	case DRAW2D_EFFECT_MAX_MIN_3X3:
		if (!draw2DPipelineEffectMaxMin3x3_) {
			draw2DPipelineEffectMaxMin3x3_ = draw2D_.Create2DPipeline(&GenerateDraw2DEffectMaxMin3x3Fs);
		}
		pipeline = draw2DPipelineEffectMaxMin3x3_;
		break;
	case DRAW2D_EFFECT_TIGHTEN:
		if (!draw2DPipelineEffectTighten_) {
			draw2DPipelineEffectTighten_ = draw2D_.Create2DPipeline(&GenerateDraw2DEffectTightenFs);
		}
		pipeline = draw2DPipelineEffectTighten_;
		break;
	case DRAW2D_COPY_FADE_WHITE:
		if (!draw2DPipelineCopyFadeWhite_) {
			draw2DPipelineCopyFadeWhite_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyFadeWhiteFs);
		}
		pipeline = draw2DPipelineCopyFadeWhite_;
		break;
	case DRAW2D_SOFT_STENCIL_RESTORE:
		if (!draw2DPipelineSoftStencilRestore_) {
			draw2DPipelineSoftStencilRestore_ = draw2D_.Create2DPipeline(&GenerateDraw2DSoftStencilRestoreFs);
		}
		pipeline = draw2DPipelineSoftStencilRestore_;
		break;
	case DRAW2D_GAUSSIAN_H:
		if (!draw2DPipelineGaussianH_) {
			draw2DPipelineGaussianH_ = draw2D_.Create2DPipeline(&GenerateDraw2DGaussianHFs);
		}
		pipeline = draw2DPipelineGaussianH_;
		break;
	case DRAW2D_GAUSSIAN_V:
		if (!draw2DPipelineGaussianV_) {
			draw2DPipelineGaussianV_ = draw2D_.Create2DPipeline(&GenerateDraw2DGaussianVFs);
		}
		pipeline = draw2DPipelineGaussianV_;
		break;
	default:
		break;
	}

	return pipeline;
}

void FramebufferManagerCommon::ReleaseEffectPipelines() {
	Draw2DPipeline **pipelines[] = {
		&draw2DPipelineGaussianH_,
		&draw2DPipelineGaussianV_,
		&draw2DPipelineCopyColorBlend_,
		&draw2DPipelineCopyColorMin_,
		&draw2DPipelineCopyScaleRGB_,
		&draw2DPipelineCopyScaleAlpha_,
		&draw2DPipelineCelEdges_,
		&draw2DPipelineCelMinH_,
		&draw2DPipelineCelMinV_,
		&draw2DPipelineCelMinD_,
		&draw2DPipelineCelOutline_,
		&draw2DPipelineCopyColorMultiply_,
		&draw2DPipelineStencilMask_,
		&draw2DPipelineSoftStencilRestore_,
		&draw2DPipelineCopyFadeWhite_,
		&draw2DPipelineEffectMaxDown4_,
		&draw2DPipelineEffectMaxMin3x3_,
		&draw2DPipelineEffectTighten_,
	};
	for (Draw2DPipeline **pipeline : pipelines) {
		if (*pipeline) {
			(*pipeline)->Release();
			*pipeline = nullptr;
		}
	}
}
