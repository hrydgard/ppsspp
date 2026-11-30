// Copyright (c) 2014- PPSSPP Project.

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

#include "Common/GPU/Shader.h"
#include "Common/GPU/ShaderWriter.h"
#include "Common/GPU/thin3d.h"
#include "GPU/Common/Draw2D.h"
#include "GPU/Common/DrawEngineCommon.h"
#include "GPU/Common/FramebufferManagerCommon.h"
#include "GPU/Common/GPUStateUtils.h"

static const InputDef inputs[2] = {
	{ "vec2", "a_position", Draw::SEM_POSITION },
	{ "vec2", "a_texcoord0", Draw::SEM_TEXCOORD0 },
};

static const VaryingDef varyings[1] = {
	{ "vec2", "v_texcoord", Draw::SEM_TEXCOORD0, 0, "highp" },
};

static const SamplerDef samplers[1] = {
	{ 0, "tex", SamplerFlags::ARRAY_ON_VULKAN },
};

// the size is also specified in the header.
const UniformDef g_draw2Duniforms[2] = {
	{ "vec2", "texSize", 0 },
	{ "float", "scaleFactor", 1},
};

struct Draw2DUB {
	float texSizeX;
	float texSizeY;
	float scaleFactor;
	float zScale;
	float zScaleInv;
	float zOffset;
};

const UniformBufferDesc draw2DUBDesc{ sizeof(Draw2DUB), {
	{ "texSize", -1, 0, UniformType::FLOAT2, 0 },
	{ "scaleFactor", -1, 1, UniformType::FLOAT1, 8 },
} };

Draw2DPipelineInfo GenerateDraw2DCopyColorFs(ShaderWriter &writer) {
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(Slice<UniformDef>::empty(), varyings);
	writer.C("  vec4 outColor = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	writer.EndFSMain("outColor");

	return Draw2DPipelineInfo{
		"draw2d_copy_color",
		RASTER_COLOR,
		RASTER_COLOR,
	};
}

static const SamplerDef samplersMS[1] = {
	{ 0, "tex", SamplerFlags::ARRAY_ON_VULKAN | SamplerFlags::MULTISAMPLE },
};

// Source and destination are the same size, so the fragment coordinate is the texel.
Draw2DPipelineInfo GenerateDraw2DCopyColorSample0Fs(ShaderWriter &writer) {
	writer.DeclareSamplers(samplersMS);
	writer.BeginFSMain(Slice<UniformDef>::empty(), varyings);
	writer.C("  vec4 outColor = texelFetch(tex, ivec3(ivec2(gl_FragCoord.xy), 0), 0);\n");
	writer.EndFSMain("outColor");

	Draw2DPipelineInfo info{
		"draw2d_copy_color_sample0",
		RASTER_COLOR,
		RASTER_COLOR,
		samplersMS,
	};
	info.readSamples = true;
	return info;
}

Draw2DPipelineInfo GenerateDraw2DCopyColorRect2LinFs(ShaderWriter &writer) {
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec2 tSize = texSize / scaleFactor;\n");
	writer.C("  vec2 pixels = v_texcoord * tSize;\n");
	writer.C("  float u = mod(pixels.x, tSize.x);\n");
	writer.C("  float v = floor(pixels.x / tSize.x);\n");
	writer.C("  vec4 outColor = ").SampleTexture2D("tex", "vec2(u, v) / tSize").C(";\n");
	writer.EndFSMain("outColor");

	return Draw2DPipelineInfo{
		"draw2d_copy_color_rect2lin",
		RASTER_COLOR,
		RASTER_COLOR,
	};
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
	// The game's line is a pixel or two wide (in PSP pixels), on either side of the edge.
	writer.C("  float g = 1.0;\n");
	writer.C("  for (int i = 0; i < 17; i++) {\n");
	writer.C("    float ang = float(i) * 0.7854;\n");
	writer.C("    vec2 o = i == 16 ? vec2(0.0, 0.0) : vec2(cos(ang), sin(ang)) * (i < 8 ? s : 2.0 * s);\n");
	writer.C("    vec3 c = ").SampleTexture2D("tex", "v_texcoord.xy + o * px").C(".rgb;\n");
	writer.C("    g = min(g, min(c.r, min(c.g, c.b)));\n");
	writer.C("  }\n");
	writer.C("  if (!front) { d = 1.0; g = 1.0; }\n");
	WriteCelEncode(writer, "d", "g");
	writer.EndFSMain("outColor");

	Draw2DPipelineInfo info{ "draw2d_cel_edges", RASTER_COLOR, RASTER_COLOR, celSamplers };
	return info;
}

// The nearest edge and darkest line within the scale factor's steps along a direction. Along x and y, then the two
// diagonals, that's an octagon around each pixel.
static void WriteCelMin(ShaderWriter &writer, const char *step) {
	writer.C("  float r = min(abs(scaleFactor), 64.0);\n");
	writer.F("  vec2 stepUV = %s / texSize;\n", step);
	writer.C("  float fmin = 1.0;\n");
	writer.C("  float gmin = 1.0;\n");
	writer.C("  for (int i = 0; i < 129; i++) {\n");
	writer.C("    float o = float(i) - r;\n");
	writer.C("    if (o > r) { break; }\n");
	writer.C("    vec4 c = ").SampleTexture2D("tex", "v_texcoord.xy + stepUV * o").C(";\n");
	writer.C("    fmin = min(fmin, (floor(c.r * 255.0 + 0.5) * 256.0 + floor(c.g * 255.0 + 0.5)) / 65535.0);\n");
	writer.C("    gmin = min(gmin, c.b);\n");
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
	writer.C("  float line = d > fmin + 0.0005 ? gmin * gmin * gmin : 1.0;\n");
	writer.C("  vec4 outColor = vec4(line, line, line, 1.0);\n");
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
	writer.C("    if (stencilPass(").SampleTexture2D("tex", "v_texcoord.xy + o").C(".a, param) != v) {\n");
	writer.C("      float dq = ").SampleTexture2D("tex1", "v_texcoord.xy + o").C(".x;\n");
	writer.C("      float dq2 = ").SampleTexture2D("tex1", "v_texcoord.xy + 2.0 * o").C(".x;\n");
	writer.C("      float dm = ").SampleTexture2D("tex1", "v_texcoord.xy - o").C(".x;\n");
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

Draw2DPipelineInfo GenerateDraw2DCopyDepthFs(ShaderWriter &writer) {
	writer.SetFlags(ShaderWriterFlags::FS_WRITE_DEPTH);
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(Slice<UniformDef>::empty(), varyings);
	writer.C("  vec4 outColor = vec4(0.0, 0.0, 0.0, 0.0);\n");
	writer.C("  gl_FragDepth = ").SampleTexture2D("tex", "v_texcoord.xy").C(".x;\n");
	writer.EndFSMain("outColor");

	return Draw2DPipelineInfo{
		"draw2d_copy_depth",
		RASTER_DEPTH,  // Unused in this case, I think.
		RASTER_DEPTH,
	};
}

Draw2DPipelineInfo GenerateDraw2DEncodeDepthFs(ShaderWriter &writer) {
	writer.SetFlags(ShaderWriterFlags::FS_WRITE_DEPTH);
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 outColor = vec4(0.0, 0.0, 0.0, 0.0);\n");
	writer.C("  float depthValue = ").SampleTexture2D("tex", "v_texcoord.xy").C(".x;\n");
	writer.C("  gl_FragDepth = depthValue;\n");
	writer.EndFSMain("outColor");

	return Draw2DPipelineInfo{
		"draw2d_copy_r16_to_depth",
		RASTER_COLOR,
		RASTER_DEPTH,
	};
}

Draw2DPipelineInfo GenerateDraw2D565ToDepthFs(ShaderWriter &writer) {
	writer.SetFlags(ShaderWriterFlags::FS_WRITE_DEPTH);
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 outColor = vec4(0.0, 0.0, 0.0, 0.0);\n");
	// Unlike when just copying a depth buffer, here we're generating new depth values so we'll
	// have to apply the scaling.
	writer.C("  vec3 rgb = ").SampleTexture2D("tex", "v_texcoord.xy").C(".xyz;\n");
	writer.F("  float depthValue = ((floor(rgb.x * 31.99) + floor(rgb.y * 63.99) * 32.0 + floor(rgb.z * 31.99) * 2048.0)); \n");
	writer.C("  gl_FragDepth = depthValue / 65535.0;\n");
	writer.EndFSMain("outColor");

	return Draw2DPipelineInfo{
		"draw2d_565_to_depth",
		RASTER_COLOR,
		RASTER_DEPTH,
	};
}

Draw2DPipelineInfo GenerateDraw2D565ToDepthDeswizzleFs(ShaderWriter &writer) {
	writer.SetFlags(ShaderWriterFlags::FS_WRITE_DEPTH);
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(g_draw2Duniforms, varyings);
	writer.C("  vec4 outColor = vec4(0.0, 0.0, 0.0, 0.0);\n");
	writer.C("  vec2 tsize = texSize;\n");
	writer.C("  vec2 coord = v_texcoord * tsize;\n");
	writer.F("  float strip = 4.0 * scaleFactor;\n");
	writer.C("  float in_strip = mod(coord.y, strip);\n");
	writer.C("  coord.y = coord.y - in_strip + strip - in_strip;\n");
	writer.C("  coord /= tsize;\n");
	writer.C("  highp vec3 rgb = ").SampleTexture2D("tex", "coord").C(".xyz;\n");
	writer.F("  highp float depthValue = floor(rgb.x * 31.99) + floor(rgb.y * 63.99) * 32.0 + floor(rgb.z * 31.99) * 2048.0; \n");
	writer.C("  gl_FragDepth = depthValue / 65535.0;\n");
	writer.EndFSMain("outColor");

	return Draw2DPipelineInfo{
		"draw2d_565_to_depth_deswizzle",
		RASTER_COLOR,
		RASTER_DEPTH
	};
}

void GenerateDraw2DVS(ShaderWriter &writer) {
	writer.BeginVSMain(inputs, Slice<UniformDef>::empty(), varyings);

	writer.C("  v_texcoord = a_texcoord0;\n");    // yes, this should be right. Should be 2.0 in the far corners.
	writer.C("  gl_Position = vec4(a_position, 0.0, 1.0);\n");

	writer.EndVSMain(varyings);
}

template <typename T>
static void DoRelease(T *&obj) {
	if (obj)
		obj->Release();
	obj = nullptr;
}

void Draw2D::DeviceLost() {
	DoRelease(draw2DVs_);
	DoRelease(draw2DSamplerLinear_);
	DoRelease(draw2DSamplerNearest_);
	draw_ = nullptr;
}

void Draw2D::DeviceRestore(Draw::DrawContext *draw) {
	draw_ = draw;
}

void Draw2D::Ensure2DResources() {
	using namespace Draw;

	const ShaderLanguageDesc &shaderLanguageDesc = draw_->GetShaderLanguageDesc();

	if (!draw2DVs_) {
		char *vsCode = new char[8192];
		ShaderWriterFlags flags = ShaderWriterFlags::NONE;
		if (gstate_c.Use(GPU_USE_SINGLE_PASS_STEREO)) {
			// Hm, we're compiling the vertex shader here, probably don't need this...
			flags = ShaderWriterFlags::FS_AUTO_STEREO;
		}
		ShaderWriter writer(vsCode, shaderLanguageDesc, ShaderStage::Vertex);
		GenerateDraw2DVS(writer);
		_assert_msg_(strlen(vsCode) < 8192, "Draw2D VS length error: %d", (int)strlen(vsCode));
		draw2DVs_ = draw_->CreateShaderModule(ShaderStage::Vertex, shaderLanguageDesc.shaderLanguage, (const uint8_t *)vsCode, strlen(vsCode), "draw2d_vs");
		_assert_(draw2DVs_);
		delete[] vsCode;
	}

	if (!draw2DSamplerLinear_) {
		SamplerStateDesc descLinear{};
		descLinear.magFilter = TextureFilter::LINEAR;
		descLinear.minFilter = TextureFilter::LINEAR;
		descLinear.mipFilter = TextureFilter::LINEAR;
		descLinear.wrapU = TextureAddressMode::CLAMP_TO_EDGE;
		descLinear.wrapV = TextureAddressMode::CLAMP_TO_EDGE;
		descLinear.wrapW = TextureAddressMode::CLAMP_TO_EDGE;
		draw2DSamplerLinear_ = draw_->CreateSamplerState(descLinear);
	}

	if (!draw2DSamplerNearest_) {
		SamplerStateDesc descNearest{};
		descNearest.magFilter = TextureFilter::NEAREST;
		descNearest.minFilter = TextureFilter::NEAREST;
		descNearest.mipFilter = TextureFilter::NEAREST;
		descNearest.wrapU = TextureAddressMode::CLAMP_TO_EDGE;
		descNearest.wrapV = TextureAddressMode::CLAMP_TO_EDGE;
		descNearest.wrapW = TextureAddressMode::CLAMP_TO_EDGE;
		draw2DSamplerNearest_ = draw_->CreateSamplerState(descNearest);
	}
}

Draw2DPipeline *Draw2D::Create2DPipeline(std::function<Draw2DPipelineInfo (ShaderWriter &)> generate) {
	Ensure2DResources();

	using namespace Draw;
	const ShaderLanguageDesc &shaderLanguageDesc = draw_->GetShaderLanguageDesc();

	char *fsCode = new char[8192];
	ShaderWriterFlags flags = ShaderWriterFlags::NONE;
	if (gstate_c.Use(GPU_USE_SINGLE_PASS_STEREO)) {
		flags = ShaderWriterFlags::FS_AUTO_STEREO;
	}
	ShaderWriter writer(fsCode, shaderLanguageDesc, ShaderStage::Fragment, Slice<const char *>::empty(), flags);
	Draw2DPipelineInfo info = generate(writer);
	_assert_msg_(strlen(fsCode) < 8192, "Draw2D FS length error: %d", (int)strlen(fsCode));

	ShaderModule *fs = draw_->CreateShaderModule(ShaderStage::Fragment, shaderLanguageDesc.shaderLanguage, (const uint8_t *)fsCode, strlen(fsCode), info.tag);

	_assert_msg_(fs, "Failed to create shader module!\n%s", fsCode);

	// verts have positions in 2D clip coordinates.
	static const InputLayoutDesc desc = {
		16,
		{
			{ SEM_POSITION, DataFormat::R32G32_FLOAT, 0 },
			{ SEM_TEXCOORD0, DataFormat::R32G32_FLOAT, 8 },
		},
	};
	InputLayout *inputLayout = draw_->CreateInputLayout(desc);

	BlendState *blend;
	if (info.blendMin) {
		blend = draw_->CreateBlendState({ true, 0x7, Draw::BlendFactor::ONE, Draw::BlendFactor::ONE, Draw::BlendOp::MIN, Draw::BlendFactor::ONE, Draw::BlendFactor::ZERO, Draw::BlendOp::ADD });
	} else if (info.blendMultiply) {
		blend = draw_->CreateBlendState({ true, 0x7, Draw::BlendFactor::DST_COLOR, Draw::BlendFactor::ZERO, Draw::BlendOp::ADD, Draw::BlendFactor::ONE, Draw::BlendFactor::ZERO, Draw::BlendOp::ADD });
	} else if (info.blend) {
		blend = draw_->CreateBlendState({ true, 0x7, Draw::BlendFactor::SRC_ALPHA, Draw::BlendFactor::ONE_MINUS_SRC_ALPHA, Draw::BlendOp::ADD, Draw::BlendFactor::ONE, Draw::BlendFactor::ZERO, Draw::BlendOp::ADD });
	} else {
		blend = draw_->CreateBlendState({ false, info.writeChannel == RASTER_COLOR ? 0xF : 0x0 });
	}

	DepthStencilStateDesc dsDesc{};
	if (info.writeChannel == RASTER_DEPTH) {
		dsDesc.depthTestEnabled = true;
		dsDesc.depthWriteEnabled = true;
		dsDesc.depthCompare = Draw::Comparison::ALWAYS;
	}

	DepthStencilState *depthStencil = draw_->CreateDepthStencilState(dsDesc);
	RasterState *rasterNoCull = draw_->CreateRasterState({});

	PipelineDesc pipelineDesc{
		Primitive::TRIANGLE_STRIP,
		{ draw2DVs_, fs },
		inputLayout,
		depthStencil,
		blend,
		rasterNoCull,
		&draw2DUBDesc,
		info.samplers.is_empty() ? samplers : info.samplers,
	};

	Draw::Pipeline *pipeline = draw_->CreateGraphicsPipeline(pipelineDesc, info.tag);

	fs->Release();

	rasterNoCull->Release();
	blend->Release();
	depthStencil->Release();
	inputLayout->Release();

	return new Draw2DPipeline {
		pipeline,
		info,
		fsCode,
	};
}

void Draw2D::Blit(Draw2DPipeline *pipeline, float srcX1, float srcY1, float srcX2, float srcY2, float dstX1, float dstY1, float dstX2, float dstY2, float srcWidth, float srcHeight, float dstWidth, float dstHeight, bool linear, int scaleFactor) {
	float dX = 1.0f / (float)dstWidth;
	float dY = 1.0f / (float)dstHeight;
	float sX = 1.0f / (float)srcWidth;
	float sY = 1.0f / (float)srcHeight;
	float xOffset = 0.0f;
	float yOffset = 0.0f;
	if (draw_->GetDeviceCaps().requiresHalfPixelOffset) {
		xOffset = -dX * 0.5f;
		yOffset = -dY * 0.5f;
	}
	Draw2DVertex vtx[4] = {
		{ -1.0f + 2.0f * dX * dstX1 + xOffset, -(1.0f - 2.0f * dY * dstY1) + yOffset, sX * srcX1, sY * srcY1 },
		{ -1.0f + 2.0f * dX * dstX2 + xOffset, -(1.0f - 2.0f * dY * dstY1) + yOffset, sX * srcX2, sY * srcY1 },
		{ -1.0f + 2.0f * dX * dstX1 + xOffset, -(1.0f - 2.0f * dY * dstY2) + yOffset, sX * srcX1, sY * srcY2 },
		{ -1.0f + 2.0f * dX * dstX2 + xOffset, -(1.0f - 2.0f * dY * dstY2) + yOffset, sX * srcX2, sY * srcY2 },
	};

	DrawStrip2D(nullptr, vtx, 4, linear, pipeline, srcWidth, srcHeight, scaleFactor);
}

void Draw2D::DrawStrip2D(Draw::Texture *tex, const Draw2DVertex *verts, int vertexCount, bool linearFilter, Draw2DPipeline *pipeline, float texW, float texH, int scaleFactor) {
	using namespace Draw;

	_dbg_assert_(pipeline);

	if (pipeline->info.writeChannel == RASTER_DEPTH) {
		_dbg_assert_(draw_->GetDeviceCaps().fragmentShaderDepthWriteSupported);

		// We don't filter inputs when writing depth, results will be bad.
		linearFilter = false;
	}

	Draw2DUB ub;
	ub.texSizeX = tex ? tex->Width() : texW;
	ub.texSizeY = tex ? tex->Height() : texH;
	ub.scaleFactor = (float)scaleFactor;

	draw_->BindPipeline(pipeline->pipeline);
	draw_->UpdateDynamicUniformBuffer(&ub, sizeof(ub));

	if (tex) {
		// This won't work since all the shaders above expect array textures on Vulkan.
		draw_->BindTextures(TEX_SLOT_PSP_TEXTURE, 1, &tex);
	}
	draw_->BindSamplerStates(TEX_SLOT_PSP_TEXTURE, 1, linearFilter ? &draw2DSamplerLinear_ : &draw2DSamplerNearest_);
	draw_->DrawUP(verts, vertexCount);

	draw_->Invalidate(InvalidationFlags::CACHED_RENDER_STATE);

	gstate_c.Dirty(DIRTY_FRAGMENTSHADER_STATE | DIRTY_VERTEXSHADER_STATE);
}

Draw2DPipeline *FramebufferManagerCommon::Get2DPipeline(Draw2DShader shader) {
	using namespace Draw;

	const ShaderLanguageDesc &shaderLanguageDesc = draw_->GetShaderLanguageDesc();

	Draw2DPipeline *pipeline = nullptr;

	switch (shader) {
	case DRAW2D_COPY_COLOR:
		if (!draw2DPipelineCopyColor_) {
			draw2DPipelineCopyColor_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyColorFs);
		}
		pipeline = draw2DPipelineCopyColor_;
		break;

	case DRAW2D_COPY_COLOR_RECT2LIN:
		if (!draw2DPipelineColorRect2Lin_) {
			draw2DPipelineColorRect2Lin_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyColorRect2LinFs);
		}
		pipeline = draw2DPipelineColorRect2Lin_;
		break;

	case DRAW2D_COPY_COLOR_SAMPLE0:
		if (!draw_->GetDeviceCaps().framebufferSampleReadSupported) {
			return nullptr;
		}
		if (!draw2DPipelineColorSample0_) {
			draw2DPipelineColorSample0_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyColorSample0Fs);
		}
		pipeline = draw2DPipelineColorSample0_;
		break;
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
	case DRAW2D_COPY_DEPTH:
		if (!draw_->GetDeviceCaps().fragmentShaderDepthWriteSupported) {
			// Can't do it
			return nullptr;
		}
		if (!draw2DPipelineCopyDepth_) {
			draw2DPipelineCopyDepth_ = draw2D_.Create2DPipeline(&GenerateDraw2DCopyDepthFs);
		}
		pipeline = draw2DPipelineCopyDepth_;
		break;

	case DRAW2D_ENCODE_R16_TO_DEPTH:
		if (!draw_->GetDeviceCaps().fragmentShaderDepthWriteSupported) {
			// Can't do it
			return nullptr;
		}
		if (!draw2DPipelineEncodeDepth_) {
			draw2DPipelineEncodeDepth_ = draw2D_.Create2DPipeline(&GenerateDraw2DEncodeDepthFs);
		}
		pipeline = draw2DPipelineEncodeDepth_;
		break;

	case DRAW2D_565_TO_DEPTH:
		if (!draw_->GetDeviceCaps().fragmentShaderDepthWriteSupported) {
			// Can't do it
			return nullptr;
		}
		if (!draw2DPipeline565ToDepth_) {
			draw2DPipeline565ToDepth_ = draw2D_.Create2DPipeline(&GenerateDraw2D565ToDepthFs);
		}
		pipeline = draw2DPipeline565ToDepth_;
		break;

	case DRAW2D_565_TO_DEPTH_DESWIZZLE:
		if (!draw_->GetDeviceCaps().fragmentShaderDepthWriteSupported) {
			// Can't do it
			return nullptr;
		}
		if (!draw2DPipeline565ToDepthDeswizzle_) {
			draw2DPipeline565ToDepthDeswizzle_ = draw2D_.Create2DPipeline(&GenerateDraw2D565ToDepthDeswizzleFs);
		}
		pipeline = draw2DPipeline565ToDepthDeswizzle_;
		break;
	}

	return pipeline;
}
