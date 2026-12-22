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
#include "Core/ConfigValues.h"
#include "GPU/Common/StencilCommon.h"
#include "GPU/Common/DrawEngineCommon.h"
#include "GPU/Common/FramebufferManagerCommon.h"
#include "GPU/Common/TextureCacheCommon.h"

static u8 StencilBits5551(const u8 *ptr8, u32 numPixels) {
	const u32 *ptr = (const u32 *)ptr8;

	for (u32 i = 0; i < numPixels / 2; ++i) {
		if (ptr[i] & 0x80008000) {
			return 1;
		}
	}
	return 0;
}

static u8 StencilBits4444(const u8 *ptr8, u32 numPixels) {
	const u32 *ptr = (const u32 *)ptr8;
	u32 bits = 0;

	for (u32 i = 0; i < numPixels / 2; ++i) {
		bits |= ptr[i];
	}

	return ((bits >> 12) & 0xF) | (bits >> 28);
}

static u8 StencilBits8888(const u8 *ptr8, u32 numPixels) {
	const u32 *ptr = (const u32 *)ptr8;
	u32 bits = 0;

	for (u32 i = 0; i < numPixels; ++i) {
		bits |= ptr[i];
	}

	return bits >> 24;
}

static bool CheckStencilBits(const u8 *src, const VirtualFramebuffer *dstBuffer, int &values, u8 &usedBits) {
	switch (dstBuffer->fb_format) {
	case GE_FORMAT_565:
		// Well, this doesn't make much sense.
		return false;
	case GE_FORMAT_5551:
		usedBits = StencilBits5551(src, dstBuffer->fb_stride * dstBuffer->bufferHeight);
		values = 2;
		break;
	case GE_FORMAT_4444:
		usedBits = StencilBits4444(src, dstBuffer->fb_stride * dstBuffer->bufferHeight);
		values = 16;
		break;
	case GE_FORMAT_8888:
		usedBits = StencilBits8888(src, dstBuffer->fb_stride * dstBuffer->bufferHeight);
		values = 256;
		break;
	case GE_FORMAT_INVALID:
	case GE_FORMAT_DEPTH16:
	case GE_FORMAT_CLUT8:
		// Inconceivable.
		_assert_(false);
		return false;
	}

	return true;
}

struct StencilUB {
	float stencilValue;
};

const UniformBufferDesc stencilUBDesc { sizeof(StencilUB), {
	{ "stencilValue", -1, 0, UniformType::FLOAT1, 0 },
} };

// TODO: Merge this with UniformBufferDesc
static const UniformDef uniforms[1] = {
	{ "float", "stencilValue", 0 },
};

static const InputDef inputs[1] = {
	{ "vec2", "a_position", Draw::SEM_POSITION, }
};

static const VaryingDef varyings[1] = {
	{ "vec2", "v_texcoord", Draw::SEM_TEXCOORD0, 0, "highp" },
};

static const SamplerDef samplers[1] = {
	{ 0, "tex" },
};

void GenerateStencilFs(char *buffer, const ShaderLanguageDesc &lang, const Draw::Bugs &bugs, bool useExport) {
	std::vector<const char *> extensions;
	if (useExport)
		extensions.push_back("#extension GL_ARB_shader_stencil_export : require");

	ShaderWriter writer(buffer, lang, ShaderStage::Fragment, extensions);
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);

	if (bugs.Has(Draw::Bugs::NO_DEPTH_CANNOT_DISCARD_STENCIL_MALI) || bugs.Has(Draw::Bugs::NO_DEPTH_CANNOT_DISCARD_STENCIL_ADRENO) || bugs.Has(Draw::Bugs::NO_DEPTH_CANNOT_DISCARD_STENCIL_PVR)) {
		writer.C("layout (depth_unchanged) out float gl_FragDepth;\n");
	}

	writer.C("float roundAndScaleTo255f(in float x) { return floor(x * 255.99); }\n");

	writer.BeginFSMain(uniforms, varyings);

	writer.C("  vec4 index = ").SampleTexture2D("tex", "v_texcoord.xy").C(";\n");
	writer.C("  vec4 outColor = index.aaaa;\n");  // Only care about a.
	if (useExport) {
		writer.C("  gl_FragStencilRefARB = int(roundAndScaleTo255f(index.a));\n");
	} else {
		writer.C("  float shifted = roundAndScaleTo255f(index.a) / roundAndScaleTo255f(stencilValue);\n");
		// Bitwise operations on floats, ugh.
		writer.C("  if (mod(floor(shifted), 2.0) < 0.99) DISCARD;\n");
	}

	if (bugs.Has(Draw::Bugs::NO_DEPTH_CANNOT_DISCARD_STENCIL_MALI) || bugs.Has(Draw::Bugs::NO_DEPTH_CANNOT_DISCARD_STENCIL_ADRENO) || bugs.Has(Draw::Bugs::NO_DEPTH_CANNOT_DISCARD_STENCIL_PVR)) {
		writer.C("  gl_FragDepth = gl_FragCoord.z;\n");
	}

	writer.EndFSMain("outColor");
}

// Writes the stencil reference everywhere, and no color. The same interface as the stencil write shader.
static void GenerateStencilClearFs(char *buffer, const ShaderLanguageDesc &lang) {
	ShaderWriter writer(buffer, lang, ShaderStage::Fragment);
	writer.HighPrecisionFloat();
	writer.DeclareSamplers(samplers);
	writer.BeginFSMain(uniforms, varyings);
	writer.C("  vec4 outColor = vec4(0.0, 0.0, 0.0, 0.0);\n");
	writer.EndFSMain("outColor");
}

// This can probably be shared with some other shaders, like reinterpret or the future depth upload.
void GenerateStencilVs(char *buffer, const ShaderLanguageDesc &lang) {
	ShaderWriter writer(buffer, lang, ShaderStage::Vertex);

	writer.BeginVSMain(lang.vertexIndex ? Slice<InputDef>::empty() : inputs, Slice<UniformDef>::empty(), varyings);

	if (lang.vertexIndex) {
		writer.C("  float x = float((gl_VertexIndex & 1) << 1);\n");
		writer.C("  float y = float(gl_VertexIndex & 2);\n");
		writer.C("  v_texcoord = vec2(x, y);\n");
	} else {
		writer.C("  v_texcoord = a_position * 2.0;\n");    // yes, this should be right. Should be 2.0 in the far corners.
	}
	writer.C("  gl_Position = vec4(v_texcoord * 2.0 - vec2(1.0, 1.0), 0.0, 1.0);\n");

	writer.EndVSMain(varyings);
}

void FramebufferManagerCommon::EnsureStencilWritePipeline(bool useExportShader) {
	if (stencilWritePipeline_) {
		return;
	}

	using namespace Draw;
	const ShaderLanguageDesc &shaderLanguageDesc = draw_->GetShaderLanguageDesc();

	char *fsCode = new char[8192];
	char *vsCode = new char[8192];
	GenerateStencilFs(fsCode, shaderLanguageDesc, draw_->GetBugs(), useExportShader);
	GenerateStencilVs(vsCode, shaderLanguageDesc);

	_assert_msg_(strlen(fsCode) < 8192, "StenFS length error: %d", (int)strlen(fsCode));
	_assert_msg_(strlen(vsCode) < 8192, "StenVS length error: %d", (int)strlen(vsCode));

	ShaderModule *stencilUploadFs = draw_->CreateShaderModule(ShaderStage::Fragment, shaderLanguageDesc.shaderLanguage, (const uint8_t *)fsCode, strlen(fsCode), "stencil_fs");
	ShaderModule *stencilUploadVs = draw_->CreateShaderModule(ShaderStage::Vertex, shaderLanguageDesc.shaderLanguage, (const uint8_t *)vsCode, strlen(vsCode), "stencil_vs");

	_assert_(stencilUploadFs && stencilUploadVs);

	InputLayoutDesc desc = {
		8,
		{
			{ SEM_POSITION, DataFormat::R32G32_FLOAT, 0 },
		},
	};
	InputLayout *inputLayout = draw_->CreateInputLayout(desc);

	BlendState *blendOff = draw_->CreateBlendState({ false, 0x8 });
	DepthStencilStateDesc dsDesc{};
	dsDesc.stencilEnabled = true;
	dsDesc.stencil.compareOp = Comparison::ALWAYS;
	dsDesc.stencil.depthFailOp = StencilOp::REPLACE;
	dsDesc.stencil.failOp = StencilOp::REPLACE;
	dsDesc.stencil.passOp = StencilOp::REPLACE;
	DepthStencilState *stencilWrite = draw_->CreateDepthStencilState(dsDesc);
	RasterState *rasterNoCull = draw_->CreateRasterState({});

	PipelineDesc stencilWriteDesc{
		Primitive::TRIANGLE_LIST,
		{ stencilUploadVs, stencilUploadFs },
		inputLayout, stencilWrite, blendOff, rasterNoCull, &stencilUBDesc,
	};
	stencilWritePipeline_ = draw_->CreateGraphicsPipeline(stencilWriteDesc, "stencil_upload");
	_assert_(stencilWritePipeline_);

	if (!useExportShader) {
		// The bit by bit passes only set bits, so a partial rebuild zeroes its part with this first.
		GenerateStencilClearFs(fsCode, shaderLanguageDesc);
		ShaderModule *stencilClearFs = draw_->CreateShaderModule(ShaderStage::Fragment, shaderLanguageDesc.shaderLanguage, (const uint8_t *)fsCode, strlen(fsCode), "stencil_clear_fs");
		_assert_(stencilClearFs);
		BlendState *blendNoWrite = draw_->CreateBlendState({ false, 0x0 });
		PipelineDesc stencilClearDesc{
			Primitive::TRIANGLE_LIST,
			{ stencilUploadVs, stencilClearFs },
			inputLayout, stencilWrite, blendNoWrite, rasterNoCull, &stencilUBDesc,
		};
		stencilClearPipeline_ = draw_->CreateGraphicsPipeline(stencilClearDesc, "stencil_clear");
		_assert_(stencilClearPipeline_);
		blendNoWrite->Release();
		stencilClearFs->Release();
	}

	delete[] fsCode;
	delete[] vsCode;

	rasterNoCull->Release();
	blendOff->Release();
	stencilWrite->Release();
	inputLayout->Release();

	stencilUploadFs->Release();
	stencilUploadVs->Release();

	SamplerStateDesc descNearest{};
	stencilWriteSampler_ = draw_->CreateSamplerState(descNearest);
}

// Fullscreen triangle coordinates.
static const float stencilPositions[6] = {
	0.0, 0.0,
	1.0, 0.0,
	0.0, 1.0,
};

// Draws the stencil write pipeline over the whole target, with the source's alpha bound as the texture.
void FramebufferManagerCommon::DrawStencilWritePasses(GEBufferFormat format, int values, u8 usedBits, bool useExportShader) {
	if (useExportShader) {
		// We only need to do one pass if using an export shader.
		StencilUB ub{};
		draw_->SetStencilParams(0xFF, 0xFF, 0xFF);
		draw_->UpdateDynamicUniformBuffer(&ub, sizeof(ub));
		draw_->DrawUP(stencilPositions, 3);
		return;
	}

	for (int i = 1; i < values; i += i) {
		if (!(usedBits & i)) {
			// It's already zero, let's skip it.
			continue;
		}
		StencilUB ub{};
		if (format == GE_FORMAT_4444) {
			draw_->SetStencilParams(0xFF, (i << 4) | i, 0xFF);
			ub.stencilValue = i * (16.0f / 255.0f);
		} else if (format == GE_FORMAT_5551) {
			draw_->SetStencilParams(0xFF, 0xFF, 0xFF);
			ub.stencilValue = i * (128.0f / 255.0f);
		} else {
			draw_->SetStencilParams(0xFF, i, 0xFF);
			ub.stencilValue = i * (1.0f / 255.0f);
		}
		draw_->UpdateDynamicUniformBuffer(&ub, sizeof(ub));
		draw_->DrawUP(stencilPositions, 3);
	}
}

// On the PSP the stencil is the alpha bits, so after reinterpreting the colors of another format into a buffer, its
// stencil has to follow the new alpha (Ultimate Ghosts 'n Goblins sets 5551 alpha through a masked 565 blue write,
// then stencil tests on it).
void FramebufferManagerCommon::WriteStencilFromFramebufferAlpha(VirtualFramebuffer *dst) {
	using namespace Draw;

	int values = 0;
	switch (dst->fb_format) {
	case GE_FORMAT_5551: values = 2; break;
	case GE_FORMAT_4444: values = 16; break;
	case GE_FORMAT_8888: values = 256; break;
	default: return;
	}
	if (!dst->fbo) {
		return;
	}

	const bool useExportShader = draw_->GetDeviceCaps().fragmentShaderStencilWriteSupported;
	EnsureStencilWritePipeline(useExportShader);

	// Only the part the reinterprets changed: the rest of the stencil still matches its alpha.
	const int w = dst->renderWidth;
	const int h = dst->renderHeight;
	const int scale = dst->renderScaleFactor;
	const int x1 = std::clamp(dst->stencilPendingX1 * scale, 0, w);
	const int y1 = std::clamp(dst->stencilPendingY1 * scale, 0, h);
	const int x2 = std::clamp(dst->stencilPendingX2 * scale, 0, w);
	const int y2 = std::clamp(dst->stencilPendingY2 * scale, 0, h);
	if (x1 >= x2 || y1 >= y2) {
		return;
	}
	const bool whole = x1 == 0 && y1 == 0 && x2 == w && y2 == h;

	// The source can't be the target, so read the alpha from a copy.
	Framebuffer *copy = GetTempFBO(TempFBO::COPY, w, h);
	if (!copy) {
		return;
	}
	BlitUsingRaster(dst->fbo, (float)x1, (float)y1, (float)x2, (float)y2, copy, (float)x1, (float)y1, (float)x2, (float)y2, false, scale, Get2DPipeline(DRAW2D_COPY_COLOR), "StencilFromAlpha_Copy");

	draw_->BindFramebufferAsRenderTarget(dst->fbo, { RPAction::KEEP, RPAction::KEEP, whole ? RPAction::CLEAR : RPAction::KEEP }, "StencilFromAlpha");
	Viewport viewport = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
	draw_->SetViewport(viewport);
	draw_->SetScissorRect(x1, y1, x2 - x1, y2 - y1);
	draw_->BindFramebufferAsTexture(copy, TEX_SLOT_PSP_TEXTURE, Aspect::COLOR_BIT, 0);
	draw_->BindSamplerStates(TEX_SLOT_PSP_TEXTURE, 1, &stencilWriteSampler_);
	if (!whole && !useExportShader) {
		// What the pass's clear does for the whole buffer.
		StencilUB ub{};
		draw_->BindPipeline(stencilClearPipeline_);
		draw_->SetStencilParams(0x00, 0xFF, 0xFF);
		draw_->UpdateDynamicUniformBuffer(&ub, sizeof(ub));
		draw_->DrawUP(stencilPositions, 3);
	}
	draw_->BindPipeline(stencilWritePipeline_);
	DrawStencilWritePasses(dst->fb_format, values, 0xFF, useExportShader);

	textureCache_->ForgetLastTexture();
	draw_->Invalidate(InvalidationFlags::CACHED_RENDER_STATE);
	gstate_c.Dirty(DIRTY_ALL_RENDER_STATE);
}

void FramebufferManagerCommon::RebuildPendingStencil(VirtualFramebuffer *vfb) {
	// Without the stencil test, draws don't write the stencil. Clears do, but often only part of it.
	if (!gstate.isStencilTestEnabled() || gstate.isModeClear()) {
		return;
	}
	// A draw that writes the stencil without reading it, where it also writes the alpha, keeps the two in step,
	// so the rebuild can wait for a draw that reads it (God of War zeroes it every frame). It can't wait past
	// a stencil write where the color isn't written: a failed stencil or depth test. Nor past one under a partial
	// write mask, which the alpha can't follow outside 5551 (Silent Hill: Shattered Memories writes bit 0x40 of
	// the stencil that way, then tests it).
	const GEComparison func = gstate.getStencilTestFunction();
	const GEStencilOp sFail = gstate.getStencilOpSFail();
	const GEStencilOp zFail = gstate.getStencilOpZFail();
	const GEStencilOp zPass = gstate.getStencilOpZPass();
	const bool readsStencil = (func != GE_COMP_ALWAYS && func != GE_COMP_NEVER) ||
		sFail >= GE_STENCILOP_INVERT || zFail >= GE_STENCILOP_INVERT || zPass >= GE_STENCILOP_INVERT;
	const bool writesWithoutColor = (func == GE_COMP_NEVER && sFail != GE_STENCILOP_KEEP) ||
		(func != GE_COMP_NEVER && gstate.isDepthTestEnabled() && zFail != GE_STENCILOP_KEEP);
	const u8 writeMask = gstate.getStencilWriteMask();
	const bool writesStencil = sFail != GE_STENCILOP_KEEP || zFail != GE_STENCILOP_KEEP || zPass != GE_STENCILOP_KEEP;
	const bool writesPartially = writesStencil && writeMask != 0 && writeMask != 0xFF && vfb->fb_format != GE_FORMAT_5551;
	if (!readsStencil && !writesWithoutColor && !writesPartially) {
		return;
	}
	vfb->stencilFromAlphaPending = false;
	drawEngine_->Flush();
	WriteStencilFromFramebufferAlpha(vfb);
	// It reused the temp buffer a self-texturing copy is kept in.
	DiscardFramebufferCopy();
}

bool FramebufferManagerCommon::PerformWriteStencilFromMemory(u32 addr, int size, WriteStencil flags) {
	using namespace Draw;

	addr &= 0x3FFFFFFF;
	if (!MayIntersectFramebufferColor(addr)) {
		return false;
	}

	VirtualFramebuffer *dstBuffer = nullptr;
	for (size_t i = 0; i < vfbs_.size(); ++i) {
		VirtualFramebuffer *vfb = vfbs_[i];
		// TODO: Maybe we should broadcast to all?  Most of the time, there's only one.
		if (vfb->fb_address == addr && (!dstBuffer || dstBuffer->colorBindSeq < vfb->colorBindSeq)) {
			dstBuffer = vfb;
		}
	}
	if (!dstBuffer) {
		return false;
	}

	int values = 0;
	u8 usedBits = 0;
	bool useExportShader = draw_->GetDeviceCaps().fragmentShaderStencilWriteSupported;

	// Both the stencil bit scan and the texture upload read the whole buffer.
	const u32 bufferBytes = dstBuffer->fb_stride * dstBuffer->bufferHeight * BufferFormatBytesPerPixel(dstBuffer->fb_format);
	if (!Memory::IsValidRange(addr, bufferBytes)) {
		return false;
	}
	const u8 *src = Memory::GetPointerOrException(addr);
	if (!src)
		return false;

	// Could skip this when doing useExportShader, but then we couldn't optimize usedBits == 0.
	if (!CheckStencilBits(src, dstBuffer, values, usedBits))
		return false;

	dstBuffer->stencilFromAlphaPending = false;
	dstBuffer->convertedFromSeq = -1;
	textureCache_->InvalidateDepalPasses(dstBuffer);
	DiscardFramebufferCopy();

	if (usedBits == 0) {
		if (flags & WriteStencil::STENCIL_IS_ZERO) {
			// Common when creating buffers, it's already 0.
			// We're done.
			return false;
		}

		// Otherwise, we can skip alpha in many cases, in which case we don't even use a shader.
		if (flags & WriteStencil::IGNORE_ALPHA) {
			if (dstBuffer->fbo) {
				draw_->BindFramebufferAsRenderTarget(dstBuffer->fbo, { Draw::RPAction::KEEP, Draw::RPAction::KEEP, Draw::RPAction::CLEAR }, "WriteStencilFromMemory_Clear");
			}
			return true;
		}
	}

	textureCache_->ForgetLastTexture();

	EnsureStencilWritePipeline(useExportShader);

	bool useBlit = draw_->GetDeviceCaps().framebufferStencilBlitSupported;

	// Our fragment shader (and discard) is slow.  Since the source is 1x, we can stencil to 1x.
	// Then after we're done, we'll just blit it across and stretch it there. Not worth doing
	// if already at 1x size though, of course.
	if (dstBuffer->width == dstBuffer->renderWidth || !dstBuffer->fbo) {
		useBlit = false;
	}
	// The blit path doesn't set alpha, so we can't use it if that's needed.
	if (!(flags & WriteStencil::IGNORE_ALPHA)) {
		useBlit = false;
	}

	// Blitting to (or from) multisampled images is not allowed.
	if (dstBuffer->fbo && dstBuffer->fbo->MultiSampleLevel() != 0) {
		useBlit = false;
	}

	Draw::Framebuffer *blitFBO = nullptr;
	if (useBlit) {
		blitFBO = GetTempFBO(TempFBO::STENCIL, dstBuffer->width, dstBuffer->height);
		if (!blitFBO) {
			useBlit = false;
		}
	}

	u16 w = useBlit ? dstBuffer->width : dstBuffer->renderWidth;
	u16 h = useBlit ? dstBuffer->height : dstBuffer->renderHeight;

	if (useBlit) {
		draw_->BindFramebufferAsRenderTarget(blitFBO, { Draw::RPAction::DONT_CARE, Draw::RPAction::DONT_CARE, Draw::RPAction::CLEAR }, "WriteStencilFromMemory_Blit");
	} else if (dstBuffer->fbo) {
		draw_->BindFramebufferAsRenderTarget(dstBuffer->fbo, { Draw::RPAction::KEEP, Draw::RPAction::KEEP, Draw::RPAction::CLEAR }, "WriteStencilFromMemory_NoBlit");
	}

	Draw::Viewport viewport = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
	draw_->SetViewport(viewport);

	// TODO: Switch the format to a single channel format?
	Draw::Texture *tex = MakePixelTexture(src, dstBuffer->fb_format, dstBuffer->fb_stride, dstBuffer->width, dstBuffer->height);
	if (!tex) {
		// Bad!
		return false;
	}

	draw_->BindTextures(TEX_SLOT_PSP_TEXTURE, 1, &tex);
	draw_->BindSamplerStates(TEX_SLOT_PSP_TEXTURE, 1, &stencilWriteSampler_);

	// We must bind the program after starting the render pass, and set the color mask after clearing.
	draw_->SetScissorRect(0, 0, w, h);
	draw_->BindPipeline(stencilWritePipeline_);

	DrawStencilWritePasses(dstBuffer->fb_format, values, usedBits, useExportShader);

	if (useBlit) {
		// Note that scissors don't affect blits on other APIs than OpenGL, so might want to try to get rid of this.
		draw_->SetScissorRect(0, 0, dstBuffer->renderWidth, dstBuffer->renderHeight);
		draw_->BlitFramebuffer(blitFBO, 0, 0, w, h, dstBuffer->fbo, 0, 0, dstBuffer->renderWidth, dstBuffer->renderHeight, Draw::Aspect::STENCIL_BIT, Draw::FB_BLIT_NEAREST, "WriteStencilFromMemory_Blit");
		RebindFramebuffer("RebindFramebuffer - Stencil");
	} else if (dstBuffer != currentRenderVfb_) {
		// dstBuffer is bound as the target now, and the draws after this don't all rebind the current one: with
		// framebuffer fetch, OutRun 2006's masked draws make no copy of the target that would, and landed in dstBuffer.
		RebindFramebuffer("RebindFramebuffer - Stencil");
	}

	draw_->Invalidate(InvalidationFlags::CACHED_RENDER_STATE);
	gstate_c.Dirty(DIRTY_ALL_RENDER_STATE);
	return true;
}
