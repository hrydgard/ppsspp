#pragma once

#include "Data/Collections/Slice.h"
#include "GPU/GPU.h"
#include "Common/GPU/Shader.h"
#include "GPU/thin3d.h"

// For framebuffer copies and similar things that just require passthrough.
struct Draw2DVertex {
	float x;
	float y;
	float u;
	float v;
};

enum Draw2DShader {
	DRAW2D_COPY_COLOR,
	DRAW2D_COPY_DEPTH,
	DRAW2D_ENCODE_R16_TO_DEPTH,
	DRAW2D_565_TO_DEPTH,
	DRAW2D_565_TO_DEPTH_DESWIZZLE,
	DRAW2D_COPY_COLOR_RECT2LIN,
	DRAW2D_COPY_COLOR_SAMPLE0,  // From a multisampled framebuffer, its first sample instead of the average. Needs framebufferSampleReadSupported.
	DRAW2D_GAUSSIAN_H,  // Gaussian blur along x, with the scale factor as sigma in sixteenths of a source texel.
	DRAW2D_GAUSSIAN_V,  // The same along y.
	DRAW2D_COPY_COLOR_BLEND,  // Blends the source over the destination by the scale factor / 256.
	DRAW2D_COPY_COLOR_MIN,  // The lower of the source and destination color. Needs blendMinMaxSupported.
	DRAW2D_COPY_SCALE_RGB,  // Copies with the color multiplied by the scale factor / 100.
	DRAW2D_COPY_SCALE_ALPHA,  // Copies with the alpha multiplied by the scale factor / 100.
	// Auto (smooth)'s outlines (see FramebufferManagerCommon::DrawCelOutline), in five passes and a multiply.
	DRAW2D_CEL_EDGES,
	DRAW2D_CEL_MIN_H,
	DRAW2D_CEL_MIN_V,
	DRAW2D_CEL_MIN_D,
	DRAW2D_CEL_OUTLINE,
	DRAW2D_COPY_COLOR_MULTIPLY,  // Multiplies the destination's color by the source's, faded toward white by 100 - the scale factor (%).
	// Auto (smooth)'s soft stencil (see FramebufferManagerCommon::EndSoftStencil).
	DRAW2D_STENCIL_MASK,  // Red where the source's alpha passes the stencil test in the scale factor, green near edges in the depth (tex1).
	DRAW2D_SOFT_STENCIL_RESTORE,  // The source over the destination, where tex1 (the blurred mask) is low. Leaves the alpha.
	DRAW2D_COPY_FADE_WHITE,  // Copies with the color faded toward white, to the scale factor (%) of the way from white.
	// Effects spread under 100% (see FramebufferManagerCommon::SmoothEffectTexture).
	DRAW2D_EFFECT_MAX_DOWN4,  // Each texel: the brightest of the 4x4 source texels it covers, per channel.
	DRAW2D_EFFECT_MAX_MIN_3X3,  // The brightest (scale factor 0) or darkest (1) of the 3x3 texels around, per channel.
	DRAW2D_EFFECT_TIGHTEN,  // The effect faded by how far it is below the brightest around it (tex1), from tex2, to a power.
};

inline RasterChannel Draw2DSourceChannel(Draw2DShader shader) {
	switch (shader) {
	case DRAW2D_COPY_DEPTH:
		return RASTER_DEPTH;
	case DRAW2D_COPY_COLOR:
	case DRAW2D_ENCODE_R16_TO_DEPTH:
	case DRAW2D_565_TO_DEPTH:
	case DRAW2D_565_TO_DEPTH_DESWIZZLE:
	default:
		return RASTER_COLOR;
	}
}

struct Draw2DPipelineInfo {
	const char *tag;
	RasterChannel readChannel;
	RasterChannel writeChannel;
	Slice<SamplerDef> samplers;
	bool readSamples = false;  // Binds the source with BindFramebufferSamplesAsTexture.
	bool blend = false;  // Blends over the destination's color, by the alpha the shader outputs. Leaves its alpha.
	bool blendMin = false;  // Keeps the lower of the source and destination color instead. Leaves the alpha.
	bool blendMultiply = false;  // Multiplies the destination's color by the source's. Leaves the alpha.
};

extern const UniformDef g_draw2Duniforms[2];

struct Draw2DPipeline {
	Draw::Pipeline *pipeline;
	Draw2DPipelineInfo info;
	char *code;
	void Release() {
		if (pipeline) {
			pipeline->Release();
		}
		delete[] code;
		delete this;
	}
};

class ShaderWriter;

class Draw2D {
public:
	Draw2D(Draw::DrawContext *draw) : draw_(draw) {}
	void DeviceLost();
	void DeviceRestore(Draw::DrawContext *draw);

	Draw2DPipeline *Create2DPipeline(std::function<Draw2DPipelineInfo(ShaderWriter &)> generate);

	void DrawStrip2D(Draw::Texture *tex, const Draw2DVertex *verts, int vertexCount, bool linearFilter, Draw2DPipeline *pipeline, float texW = 0.0f, float texH = 0.0f, int scaleFactor = 0);

	void Blit(Draw2DPipeline *pipeline, float srcX1, float srcY1, float srcX2, float srcY2, float dstX1, float dstY1, float dstX2, float dstY2, float srcWidth, float srcHeight, float dstWidth, float dstHeight, bool linear, int scaleFactor);
	void Ensure2DResources();
	// For pipelines that read more than one texture: Blit only sets the first's sampler.
	Draw::SamplerState *NearestSampler() const { return draw2DSamplerNearest_; }
	Draw::SamplerState *LinearSampler() const { return draw2DSamplerLinear_; }

private:
	Draw::DrawContext *draw_;

	Draw::SamplerState *draw2DSamplerLinear_ = nullptr;
	Draw::SamplerState *draw2DSamplerNearest_ = nullptr;
	Draw::ShaderModule *draw2DVs_ = nullptr;
};
