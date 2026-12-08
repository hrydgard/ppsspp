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

#include <cstdio>
#include <sstream>

#include "Common/Log.h"
#include "Common/StringUtils.h"
#include "Common/GPU/OpenGL/GLFeatures.h"
#include "Common/GPU/ShaderWriter.h"
#include "Common/GPU/thin3d.h"
#include "Core/Compatibility.h"
#include "Core/Config.h"
#include "Core/System.h"
#include "GPU/Common/EffectBlendState.h"
#include "GPU/Common/GPUStateUtils.h"
#include "GPU/Common/ShaderId.h"
#include "GPU/Common/ShaderUniforms.h"
#include "GPU/Common/FragmentShaderGenerator.h"
#include "GPU/Vulkan/DrawEngineVulkan.h"
#include "GPU/ge_constants.h"
#include "GPU/GPUState.h"

#define WRITE(p, ...) p.F(__VA_ARGS__)

static const SamplerDef samplersMono[3] = {
	{ 0, "tex" },
	{ 1, "fbotex", SamplerFlags::ARRAY_ON_VULKAN },
	{ 2, "pal" },
};

static const SamplerDef samplersStereo[3] = {
	{ 0, "tex", SamplerFlags::ARRAY_ON_VULKAN },
	{ 1, "fbotex", SamplerFlags::ARRAY_ON_VULKAN },
	{ 2, "pal" },
};

bool GenerateFragmentShader(const FShaderID &id, char *buffer, const ShaderLanguageDesc &compat, Draw::Bugs bugs, uint64_t *uniformMask, FragmentShaderFlags *fragmentShaderFlags, std::string *errorString) {
	*uniformMask = 0;
	*fragmentShaderFlags = (FragmentShaderFlags)0;
	errorString->clear();

	bool useStereo = gstate_c.Use(GPU_USE_SINGLE_PASS_STEREO);
	bool highpFog = false;
	bool highpTexcoord = false;
	bool enableFragmentTestCache = gstate_c.Use(GPU_USE_FRAGMENT_TEST_CACHE);

	const bool fsMinmaxDiscard = id.Bit(FS_BIT_MINMAX_DISCARD);
	const bool fsDepthClamp = id.Bit(FS_BIT_DEPTH_CLAMP);

	if (compat.gles) {
		// PowerVR needs highp to do the fog in MHU correctly.
		// Others don't, and some can't handle highp in the fragment shader.
		highpFog = (gl_extensions.bugs & BUG_PVR_SHADER_PRECISION_BAD) ? true : false;
		highpTexcoord = highpFog;
	}

	bool texture3D = id.Bit(FS_BIT_3D_TEXTURE);
	bool arrayTexture = id.Bit(FS_BIT_SAMPLE_ARRAY_TEXTURE);
	bool forceDepthWritesOff = id.Bit(FS_BIT_DEPTH_TEST_NEVER);
	bool useDiscardStencilBugWorkaround = id.Bit(FS_BIT_NO_DEPTH_CANNOT_DISCARD_STENCIL) && !forceDepthWritesOff;

	ReplaceAlphaType stencilToAlpha = static_cast<ReplaceAlphaType>(id.Bits(FS_BIT_STENCIL_TO_ALPHA, 2));
	// Exact 16-bit blending's shared copy (ColorRoundingShareDraws()): the change goes out in two colors.
	const bool roundDelta = static_cast<SimulateLogicOpType>(id.Bits(FS_BIT_SIMULATE_LOGIC_OP_TYPE, 2)) == LOGICOPTYPE_ROUND_DELTA;
	const bool dualSourceOut = stencilToAlpha == REPLACE_ALPHA_DUALSOURCE || roundDelta;

	std::vector<const char*> extensions;
	if (ShaderLanguageIsOpenGL(compat.shaderLanguage)) {
		if (dualSourceOut && gl_extensions.EXT_blend_func_extended) {
			extensions.push_back("#extension GL_EXT_blend_func_extended : require");
		}
		if (gl_extensions.EXT_gpu_shader4) {
			extensions.push_back("#extension GL_EXT_gpu_shader4 : enable");
		}
		if (compat.framebufferFetchExtension) {
			extensions.push_back(compat.framebufferFetchExtension);
		}
		if (gl_extensions.OES_texture_3D && texture3D) {
			extensions.push_back("#extension GL_OES_texture_3D: enable");
		}
		if (useDiscardStencilBugWorkaround) {
			// The only use of layout (depth_...)
			extensions.push_back("#extension GL_ARB_conservative_depth : enable\n");
		}
	} 

	ShaderWriterFlags flags = ShaderWriterFlags::NONE;
	if (useStereo) {
		flags |= ShaderWriterFlags::FS_AUTO_STEREO;
	}

	ShaderWriter p(buffer, compat, ShaderStage::Fragment, extensions, flags);
	p.C("// %").W(id.Description()).endl();

	p.ApplySamplerMetadata(arrayTexture ? samplersStereo : samplersMono);

	bool lmode = id.Bit(FS_BIT_LMODE);
	bool doTexture = id.Bit(FS_BIT_DO_TEXTURE);
	bool enableFog = id.Bit(FS_BIT_ENABLE_FOG);
	bool enableAlphaTest = id.AlphaTest();

	bool alphaTestAgainstZero = id.Bit(FS_BIT_ALPHA_AGAINST_ZERO);
	bool testForceToZero = id.Bit(FS_BIT_TEST_DISCARD_TO_ZERO);
	bool enableColorTest = id.ColorTest();
	bool colorTestAgainstZero = id.Bit(FS_BIT_COLOR_AGAINST_ZERO);
	bool doTextureProjection = id.Bit(FS_BIT_DO_TEXTURE_PROJ);

	bool ubershader = true;

	if (texture3D && arrayTexture) {
		*errorString = "Invalid combination of 3D texture and array texture, shouldn't happen";
		return false;
	}
	if (compat.shaderLanguage != ShaderLanguage::GLSL_VULKAN && arrayTexture) {
		*errorString = "We only do array textures for framebuffers in Vulkan.";
		return false;
	}

	bool flatBug = bugs.Has(Draw::Bugs::BROKEN_FLAT_IN_SHADER) && g_Config.bVendorBugChecksEnabled;

	bool doFlatShading = id.Bit(FS_BIT_FLATSHADE) && !flatBug;
	if (doFlatShading) {
		*fragmentShaderFlags |= FragmentShaderFlags::USES_FLAT_SHADING;
	}

	ShaderDepalMode shaderDepalMode = (ShaderDepalMode)id.Bits(FS_BIT_SHADER_DEPAL_MODE, 2);
	if (shaderDepalMode == ShaderDepalMode::CLUT8 && gstate_c.Use(GPU_USE_FULL_PRECISION_IN_FRAGMENT)) {
		// The byte coordinate is u * up to 2048: a mediump texcoord (fp16 on Adreno) picks the wrong byte for half
		// of them past 512, striping SOCOM's night vision. Vulkan always uses highp here.
		highpTexcoord = true;
		if (compat.gles) {
			// Picking the byte also needs more than the default lowp in the rest of the shader: on PowerVR,
			// SOCOM's night vision came out far too bright.
			WRITE(p, "precision highp float;\n");
		}
	}
	GEBufferFormat shaderDepalFmt = (GEBufferFormat)(id.Bits(FS_BIT_SHADER_DEPAL_FORMAT, 3));
	if (texture3D) {
		shaderDepalMode = ShaderDepalMode::OFF;
	}
	if (!compat.bitwiseOps && shaderDepalMode != ShaderDepalMode::OFF) {
		*errorString = "depal requires bitwise ops";
		return false;
	}
	bool colorWriteMask = id.Bit(FS_BIT_COLOR_WRITEMASK) && compat.bitwiseOps;

	GEComparison alphaTestFunc = id.AlphaTestFunc();
	GEComparison colorTestFunc = id.ColorTestFunc();
	bool needShaderTexClamp = id.Bit(FS_BIT_SHADER_TEX_CLAMP);

	GETexFunc texFunc = (GETexFunc)id.Bits(FS_BIT_TEXFUNC, 3);

	ReplaceBlendType replaceBlend = static_cast<ReplaceBlendType>(id.Bits(FS_BIT_REPLACE_BLEND, 3));

	const bool blueToAlpha = replaceBlend == ReplaceBlendType::REPLACE_BLEND_BLUE_TO_ALPHA;

	bool isModeClear = id.Bit(FS_BIT_CLEARMODE);

	const char *shading = "";
	if (compat.glslES30 || compat.shaderLanguage == ShaderLanguage::GLSL_VULKAN) {
		shading = doFlatShading ? "flat" : "";
	}
	// With GPU_USE_SCREEN_LINEAR_COLOR, colors and fog come scaled by w, with w in v_fogdepth.y (see the vertex
	// shader generator). In GLSL, the varyings can't be overwritten, so the unscaled values go in these.
	const bool screenLinear = gstate_c.Use(GPU_USE_SCREEN_LINEAR_COLOR);
	const bool unscaleLocals = screenLinear && compat.shaderLanguage != HLSL_D3D11;
	const char *color0Name = unscaleLocals ? "vcolor0" : "v_color0";
	const char *color1Name = unscaleLocals ? "vcolor1" : "v_color1";
	const char *fogName = unscaleLocals ? "vfogdepth" : "v_fogdepth";


	GEBlendSrcFactor replaceBlendFuncA = (GEBlendSrcFactor)id.Bits(FS_BIT_BLENDFUNC_A, 4);
	GEBlendDstFactor replaceBlendFuncB = (GEBlendDstFactor)id.Bits(FS_BIT_BLENDFUNC_B, 4);
	GEBlendMode replaceBlendEq = (GEBlendMode)id.Bits(FS_BIT_BLENDEQ, 3);
	StencilValueType replaceAlphaWithStencilType = (StencilValueType)id.Bits(FS_BIT_REPLACE_ALPHA_WITH_STENCIL_TYPE, 4);

	// Distinct from the logic op simulation support.
	GELogicOp replaceLogicOpType = isModeClear ? GE_LOGIC_COPY : (GELogicOp)id.Bits(FS_BIT_REPLACE_LOGIC_OP, 4);
	bool replaceLogicOp = replaceLogicOpType != GE_LOGIC_COPY && compat.bitwiseOps;

	bool needFramebufferRead = replaceBlend == REPLACE_BLEND_READ_FRAMEBUFFER || colorWriteMask || replaceLogicOp;

	bool fetchFramebuffer = needFramebufferRead && id.Bit(FS_BIT_USE_FRAMEBUFFER_FETCH);
	bool readFramebufferTex = needFramebufferRead && !id.Bit(FS_BIT_USE_FRAMEBUFFER_FETCH);
	// Only Vulkan sets it (Bugs::EQUAL_DEPTH_TEST_BROKEN), and never with a framebuffer read, which takes the binding.
	const bool shaderDepthEqual = id.Bit(FS_BIT_SHADER_DEPTH_EQUAL) && compat.shaderLanguage == GLSL_VULKAN && !needFramebufferRead;

	// Vulkan GLSL reads the framebuffer through an input attachment. Only the Metal backend uses that, where
	// SPIRV-Cross turns it into programmable blending ([[color(0)]]).
	if (fetchFramebuffer && compat.shaderLanguage != GLSL_VULKAN && (compat.shaderLanguage != GLSL_3xx || !compat.lastFragData)) {
		*errorString = "framebuffer fetch requires GLSL 3xx or Vulkan GLSL";
		return false;
	}

	// Rounding to 16-bit color (see FS_BIT_EFFECT_16BIT_LO), dithered where the shader language has the bitwise ops for it.
	const int effect16Bit = (id.Bit(FS_BIT_EFFECT_16BIT_LO) ? 1 : 0) | (id.Bit(FS_BIT_EFFECT_16BIT_HI) ? 2 : 0);
	const bool effect16BitDither = effect16Bit != 0 && compat.bitwiseOps;
	// Rounded to 16 bits like the PSP (not smoothly): the texture filter's sample point, the texture function and,
	// where the shader blends, the blend follow the GE's integer math. Each is a fraction of a level, but a level
	// is what the rounding keeps or drops, and effects run many passes.
	const bool geExactColor = effect16Bit != 0 && !gstate_c.Use(GPU_USE_SMOOTH_16BIT_COLOR);
	const bool geExactBlend = geExactColor && replaceBlend == REPLACE_BLEND_READ_FRAMEBUFFER;
	bool needFragCoord = readFramebufferTex || gstate_c.Use(GPU_ROUND_FRAGMENT_DEPTH_TO_16BIT) || shaderDepalMode == ShaderDepalMode::CLUT8 || effect16BitDither;
	bool writeDepth = (gstate_c.Use(GPU_ROUND_FRAGMENT_DEPTH_TO_16BIT) || fsDepthClamp) && !forceDepthWritesOff && !id.Bit(FS_BIT_NO_DEPTH_WRITE);

	// TODO: We could have a separate mechanism to support more ops using the shader blending mechanism,
// on hardware that can do proper bit math in fragment shaders.
	SimulateLogicOpType simulateLogicOpType = (SimulateLogicOpType)id.Bits(FS_BIT_SIMULATE_LOGIC_OP_TYPE, 2);

	if (shaderDepalMode != ShaderDepalMode::OFF && !doTexture) {
		*errorString = "depal requires a texture";
		return false;
	}

	// Currently only used by Vulkan.
	std::vector<SamplerDef> samplers;

	if (compat.shaderLanguage == ShaderLanguage::GLSL_VULKAN) {
		if (useDiscardStencilBugWorkaround && !writeDepth) {
			WRITE(p, "layout (depth_unchanged) out float gl_FragDepth;\n");
		}

		WRITE(p, "layout (std140, set = 0, binding = %d) uniform baseUBO {\n%s};\n", DRAW_BINDING_DYNUBO_BASE, ub_baseStr);
		if (doTexture) {
			WRITE(p, "layout (set = 0, binding = %d) uniform %s%s tex;\n", DRAW_BINDING_TEXTURE, texture3D ? "sampler3D" : "sampler2D", arrayTexture ? "Array" : "");
		}

		if (readFramebufferTex) {
			// The framebuffer texture is always bound as an array.
			p.F("layout (set = 0, binding = %d) uniform sampler2DArray fbotex;\n", DRAW_BINDING_2ND_TEXTURE);
		} else if (shaderDepthEqual) {
			p.F("layout (set = 0, binding = %d) uniform sampler2DArray depthCopy;\n", DRAW_BINDING_2ND_TEXTURE);
		} else if (fetchFramebuffer) {
			p.F("layout (input_attachment_index = 0, set = 0, binding = %d) uniform subpassInput inputColor;\n", DRAW_BINDING_INPUT_ATTACHMENT);
		}

		if (shaderDepalMode != ShaderDepalMode::OFF) {
			WRITE(p, "layout (set = 0, binding = %d) uniform sampler2D pal;\n", DRAW_BINDING_DEPAL_TEXTURE);
		}

		// Note: the precision qualifiers must match the vertex shader!
		// Centroid, matching the vertex shader.
		const char *colorQualifier = *shading ? shading : "centroid";
		const char *colorPrecision = screenLinear ? "highp" : "lowp";
		WRITE(p, "layout (location = 1) %s in %s vec4 v_color0;\n", colorQualifier, colorPrecision);
		if (lmode) {
			WRITE(p, "layout (location = 2) %s in %s vec3 v_color1;\n", colorQualifier, colorPrecision);
		}
		WRITE(p, "layout (location = 3) in highp %s v_fogdepth;\n", screenLinear ? "vec2" : "float");
		if (doTexture) {
			WRITE(p, "layout (location = 0) centroid in highp vec3 v_texcoord;\n");
		}
		if (fsMinmaxDiscard || fsDepthClamp) {
			WRITE(p, "layout (location = 4) in highp vec2 v_zw;\n");
		}

		if (enableAlphaTest && !alphaTestAgainstZero) {
			WRITE(p, "int roundAndScaleTo255i(in highp float x) { return int(floor(x * 255.0 + 0.5)); }\n");
		}
		if (enableColorTest && !colorTestAgainstZero) {
			WRITE(p, "uint roundAndScaleTo8x4(in highp vec3 x) { uvec3 u = uvec3(floor(x * 255.0 + 0.5)); return u.r | (u.g << 8) | (u.b << 16); }\n");
		}

		WRITE(p, "layout (location = 0, index = 0) out vec4 fragColor0;\n");
		if (dualSourceOut) {
			WRITE(p, "layout (location = 0, index = 1) out vec4 fragColor1;\n");
		}
	} else if (compat.shaderLanguage == HLSL_D3D11) {
		{
			WRITE(p, "SamplerState texSamp : register(s0);\n");
			if (texture3D) {
				WRITE(p, "Texture3D<vec4> tex : register(t0);\n");
			} else {
				WRITE(p, "Texture2D<vec4> tex : register(t0);\n");
			}
			if (readFramebufferTex) {
				// No sampler required, we Load
				WRITE(p, "Texture2D<vec4> fbotex : register(t1);\n");
			}

			if (shaderDepalMode != ShaderDepalMode::OFF) {
				WRITE(p, "SamplerState palSamp : register(s3);\n");
				WRITE(p, "Texture2D<vec4> pal : register(t3);\n");
				WRITE(p, "float2 textureSize(Texture2D<float4> tex, int mip) { float2 size; tex.GetDimensions(size.x, size.y); return size; }\n");
			}

			WRITE(p, "cbuffer base : register(b0) {\n%s};\n", ub_baseStr);
		}

		if (enableAlphaTest) {
			if (compat.shaderLanguage == HLSL_D3D11) {
				WRITE(p, "int roundAndScaleTo255i(float x) { return int(floor(x * 255.0f + 0.5f)); }\n");
			} else {
				// D3D11 level 9 gets to take this path.
				WRITE(p, "float roundAndScaleTo255f(float x) { return floor(x * 255.0f + 0.5f); }\n");
			}
		}
		if (enableColorTest) {
			if (compat.shaderLanguage == HLSL_D3D11) {
				WRITE(p, "uint roundAndScaleTo8x4(float3 x) { uvec3 u = (floor(x * 255.0f + 0.5f)); return u.r | (u.g << 8) | (u.b << 16); }\n");
			} else {
				WRITE(p, "vec3 roundAndScaleTo255v(float3 x) { return floor(x * 255.0f + 0.5f); }\n");
			}
		}

		WRITE(p, "struct PS_IN {\n");
		if (doTexture || compat.shaderLanguage == HLSL_D3D11) {
			// In D3D11, if we always have a texcoord in the VS, we always need it in the PS too for the structs to match.
			WRITE(p, "  vec3 v_texcoord: TEXCOORD0;\n");
		}
		const char *colorInterpolation = doFlatShading && compat.shaderLanguage == HLSL_D3D11 ? "nointerpolation " : "";
		WRITE(p, "  %svec4 v_color0: COLOR0;\n", colorInterpolation);
		if (lmode) {
			WRITE(p, "  vec3 v_color1: COLOR1;\n");
		}
		WRITE(p, "  %s v_fogdepth: TEXCOORD1;\n", screenLinear ? "vec2" : "float");
		// D3D11 links the stages by order: this matches the vertex shader's gl_Position, which comes right before the
		// ones after it here. Always there, so what comes after it is always in the same place.
		WRITE(p, "  vec4 pixelPos : SV_POSITION;\n");
		if (fsMinmaxDiscard || fsDepthClamp) {
			WRITE(p, "  vec2 v_zw : TEXCOORD2;\n");
		}
		WRITE(p, "};\n");

		if (compat.shaderLanguage == HLSL_D3D11) {
			WRITE(p, "struct PS_OUT {\n");
			if (dualSourceOut) {
				WRITE(p, "  vec4 target : SV_Target0;\n");
				WRITE(p, "  vec4 target1 : SV_Target1;\n");
			} else {
				WRITE(p, "  vec4 target : SV_Target;\n");
			}
			if (writeDepth) {
				WRITE(p, "  float depth : SV_Depth;\n");
			}
			WRITE(p, "};\n");
		}
	} else if (ShaderLanguageIsOpenGL(compat.shaderLanguage)) {
		if ((shaderDepalMode != ShaderDepalMode::OFF || colorWriteMask) && gl_extensions.IsGLES) {
			WRITE(p, "precision highp int;\n");
		}

		if (doTexture) {
			if (texture3D) {
				// For whatever reason, a precision specifier is required here.
				WRITE(p, "uniform lowp sampler3D tex;\n");
			} else {
				WRITE(p, "uniform sampler2D tex;\n");
			}
			*uniformMask |= DIRTY_TEX_ALPHA_MUL;
			WRITE(p, "uniform vec2 u_texNoAlphaMul;\n");
		}

		if (readFramebufferTex) {
			if (!compat.texelFetch) {
				WRITE(p, "uniform vec2 u_fbotexSize;\n");
			}
			WRITE(p, "uniform sampler2D fbotex;\n");
		}

		if (!isModeClear && replaceBlend > REPLACE_BLEND_STANDARD) {
			*uniformMask |= DIRTY_SHADERBLEND;
			if (replaceBlendFuncA >= GE_SRCBLEND_FIXA) {
				WRITE(p, "uniform vec3 u_blendFixA;\n");
			}
			if (replaceBlendFuncB >= GE_DSTBLEND_FIXB) {
				WRITE(p, "uniform vec3 u_blendFixB;\n");
			}
		}

		if (needShaderTexClamp && doTexture) {
			*uniformMask |= DIRTY_TEXCLAMP;
			WRITE(p, "uniform vec4 u_texclamp;\n");
			WRITE(p, "uniform vec2 u_texclampoff;\n");
		}

		// TODO: Can get rid of some of this in the != 0 cases.
		if (enableAlphaTest || enableColorTest) {
			if (enableFragmentTestCache) {
				WRITE(p, "uniform sampler2D testtex;\n");
			} else {
				*uniformMask |= DIRTY_ALPHACOLORREF;
				if (compat.bitwiseOps) {
					WRITE(p, "uniform uint u_alphacolorref;\n");
				} else {
					WRITE(p, "uniform vec4 u_alphacolorref;\n");
				}
				if (compat.bitwiseOps && ((enableColorTest && !colorTestAgainstZero) || (enableAlphaTest && !alphaTestAgainstZero))) {
					*uniformMask |= DIRTY_ALPHACOLORMASK;
					WRITE(p, "uniform uint u_alphacolormask;\n");
				}
			}
		}

		if (shaderDepalMode != ShaderDepalMode::OFF) {
			WRITE(p, "uniform sampler2D pal;\n");
			WRITE(p, "uniform uint u_depal_mask_shift_off_fmt;\n");
			*uniformMask |= DIRTY_DEPAL;
		}

		if (effect16BitDither) {
			WRITE(p, "uniform uint u_ditherLo;\n");
			WRITE(p, "uniform uint u_ditherHi;\n");
			WRITE(p, "uniform float u_ditherScale;\n");
			*uniformMask |= DIRTY_SHADERBLEND | DIRTY_FRAMEBUFFER_DIM;
		}

		if (colorWriteMask) {
			WRITE(p, "uniform uint u_colorWriteMask;\n");
			*uniformMask |= DIRTY_COLORWRITEMASK;
		}

		if (stencilToAlpha && replaceAlphaWithStencilType == STENCIL_VALUE_UNIFORM) {
			*uniformMask |= DIRTY_STENCILREPLACEVALUE;
			WRITE(p, "uniform float u_stencilReplaceValue;\n");
		}
		if (doTexture && texFunc == GE_TEXFUNC_BLEND) {
			*uniformMask |= DIRTY_TEXENV;
			WRITE(p, "uniform vec3 u_texenv;\n");
		}

		if (texture3D) {
			*uniformMask |= DIRTY_MIPBIAS;
			WRITE(p, "uniform float u_mipBias;\n");
		} else if (doTexture && gstate_c.Use(GPU_USE_SHADER_LOD_BIAS)) {
			*uniformMask |= DIRTY_MIPBIAS;
			WRITE(p, "uniform float u_texLodBias;\n");
		}

		if (fsMinmaxDiscard) {
			*uniformMask |= DIRTY_RASTER_OFFSET;  // they're updated together
			// The same precision as in the vertex shader, or PowerVR fails to link the program.
			WRITE(p, "uniform highp vec2 u_minZmaxZ;\n");
		}

		// Varyings

		const char *colorPrecision = screenLinear ? "highp" : "lowp";
		WRITE(p, "%s %s %s vec4 v_color0;\n", shading, compat.varying_fs, colorPrecision);
		if (lmode) {
			WRITE(p, "%s %s %s vec3 v_color1;\n", shading, compat.varying_fs, colorPrecision);
		}
		if (enableFog) {
			*uniformMask |= DIRTY_FOGCOLOR;
			WRITE(p, "uniform vec3 u_fogcolor;\n");
		}
		if (screenLinear) {
			WRITE(p, "%s highp vec2 v_fogdepth;\n", compat.varying_fs);
		} else {
			WRITE(p, "%s %s float v_fogdepth;\n", compat.varying_fs, highpFog ? "highp" : "mediump");
		}
		if (doTexture) {
			WRITE(p, "%s %s vec3 v_texcoord;\n", compat.varying_fs, highpTexcoord ? "highp" : "mediump");
		}
		if (fsMinmaxDiscard || fsDepthClamp) {
			WRITE(p, "%s highp vec2 v_zw;\n", compat.varying_fs);
		}

		if (!enableFragmentTestCache) {
			if (enableAlphaTest && !alphaTestAgainstZero) {
				if (compat.bitwiseOps) {
					WRITE(p, "int roundAndScaleTo255i(in float x) { return int(floor(x * 255.0 + 0.5)); }\n");
				} else if (gl_extensions.gpuVendor == GPU_VENDOR_IMGTEC) {
					WRITE(p, "float roundTo255thf(in mediump float x) { mediump float y = x + (0.5/255.0); return y - fract(y * 255.0) * (1.0 / 255.0); }\n");
				} else {
					WRITE(p, "float roundAndScaleTo255f(in float x) { return floor(x * 255.0 + 0.5); }\n");
				}
			}
			if (enableColorTest && !colorTestAgainstZero) {
				if (compat.bitwiseOps) {
					WRITE(p, "uint roundAndScaleTo8x4(in vec3 x) { uvec3 u = uvec3(floor(x * 255.92)); return u.r | (u.g << 0x8u) | (u.b << 0x10u); }\n");
				} else if (gl_extensions.gpuVendor == GPU_VENDOR_IMGTEC) {
					WRITE(p, "vec3 roundTo255thv(in vec3 x) { vec3 y = x + (0.5/255.0); return y - fract(y * 255.0) * (1.0 / 255.0); }\n");
				} else {
					WRITE(p, "vec3 roundAndScaleTo255v(in vec3 x) { return floor(x * 255.0 + 0.5); }\n");
				}
			}
		}

		if (!strcmp(compat.fragColor0, "fragColor0")) {
			const char *qualifierColor0 = "out";
			if (fetchFramebuffer && compat.lastFragData && !strcmp(compat.lastFragData, compat.fragColor0)) {
				qualifierColor0 = "inout";
			}
			// Output the output color definitions.
			if (dualSourceOut) {
				WRITE(p, "%s vec4 fragColor0;\n", qualifierColor0);
				WRITE(p, "out vec4 fragColor1;\n");
			} else {
				WRITE(p, "%s vec4 fragColor0;\n", qualifierColor0);
			}
		}
	}

	bool hasPackUnorm4x8 = false;
	if (compat.shaderLanguage == GLSL_VULKAN) {
		hasPackUnorm4x8 = true;
	} else if (ShaderLanguageIsOpenGL(compat.shaderLanguage)) {
		if (compat.gles) {
			hasPackUnorm4x8 = compat.glslVersionNumber >= 310;
		} else {
			hasPackUnorm4x8 = compat.glslVersionNumber >= 400;
		}
	}

	const char *packSuffix = "";
	if (!hasPackUnorm4x8) {
		packSuffix = "R";
	}

	// Provide implementations of packUnorm4x8 and unpackUnorm4x8 if not available.
	if ((colorWriteMask || replaceLogicOp) && !hasPackUnorm4x8) {
		WRITE(p, "uint packUnorm4x8%s(%svec4 v) {\n", packSuffix, compat.shaderLanguage == GLSL_VULKAN ? "highp " : "");
		WRITE(p, "  highp vec4 f = clamp(v, 0.0, 1.0);\n");
		WRITE(p, "  uvec4 u = uvec4(255.0 * f);\n");
		WRITE(p, "  return u.x | (u.y << 0x8u) | (u.z << 0x10u) | (u.w << 0x18u);\n");
		WRITE(p, "}\n");

		WRITE(p, "vec4 unpackUnorm4x8%s(highp uint x) {\n", packSuffix);
		WRITE(p, "  highp uvec4 u = uvec4(x & 0xFFu, (x >> 0x8u) & 0xFFu, (x >> 0x10u) & 0xFFu, (x >> 0x18u) & 0xFFu);\n");
		WRITE(p, "  highp vec4 f = vec4(u);\n");
		WRITE(p, "  return f * (1.0 / 255.0);\n");
		WRITE(p, "}\n");
	}

	// PowerVR needs a custom modulo function. For some reason, this has far higher precision than the builtin one.
	if ((gl_extensions.bugs & BUG_PVR_SHADER_PRECISION_BAD) && needShaderTexClamp) {
		WRITE(p, "float mymod(float a, float b) { return a - b * floor(a / b); }\n");
	}

	if (compat.shaderLanguage == HLSL_D3D11) {
		WRITE(p, "PS_OUT main( PS_IN In ) {\n");
		WRITE(p, "  PS_OUT outfragment;\n");
		if (needFragCoord) {
			WRITE(p, "  vec4 gl_FragCoord = In.pixelPos;\n");
		}
		if (writeDepth) {
			WRITE(p, "  float gl_FragDepth;\n");
		}
	} else {
		WRITE(p, "void main() {\n");
	}

	if (screenLinear) {
		// w is 1 where the vertex shader didn't scale.
		const char *in = compat.shaderLanguage == HLSL_D3D11 ? "In." : "";
		const char *scale = doFlatShading ? "" : " * invW";
		WRITE(p, "  highp float invW = 1.0 / %sv_fogdepth.y;\n", in);
		WRITE(p, "  lowp vec4 %s = %sv_color0%s;\n", color0Name, in, scale);
		if (lmode) {
			WRITE(p, "  lowp vec3 %s = %sv_color1%s;\n", color1Name, in, scale);
		}
		if (enableFog) {
			WRITE(p, "  highp float %s = %sv_fogdepth.x * invW;\n", fogName, in);
		}
	} else if (compat.shaderLanguage == HLSL_D3D11) {
		WRITE(p, "  vec4 v_color0 = In.v_color0;\n");
		if (lmode) {
			WRITE(p, "  vec3 v_color1 = In.v_color1;\n");
		}
		if (enableFog) {
			WRITE(p, "  float v_fogdepth = In.v_fogdepth;\n");
		}
	}

	if (compat.shaderLanguage == HLSL_D3D11) {
		if (doTexture) {
			WRITE(p, "  vec3 v_texcoord = In.v_texcoord;\n");
		}
		if (fsMinmaxDiscard || fsDepthClamp) {
			WRITE(p, "  vec2 v_zw = In.v_zw;\n");
		}
	}

	// Two things read from the old framebuffer - shader replacement blending and bit-level masking.
	if (readFramebufferTex) {
		if (compat.shaderLanguage == HLSL_D3D11) {
			WRITE(p, "  vec4 destColor = fbotex.Load(int3((int)gl_FragCoord.x, (int)gl_FragCoord.y, 0));\n");
		} else if (compat.shaderLanguage == GLSL_VULKAN) {
			WRITE(p, "  lowp vec4 destColor = %s(fbotex, ivec3(gl_FragCoord.x, gl_FragCoord.y, %s), 0);\n", compat.texelFetch, useStereo ? "float(gl_ViewIndex)" : "0");
		} else if (!compat.texelFetch) {
			WRITE(p, "  lowp vec4 destColor = %s(fbotex, gl_FragCoord.xy * u_fbotexSize.xy);\n", compat.texture);
		} else {
			WRITE(p, "  lowp vec4 destColor = %s(fbotex, ivec2(gl_FragCoord.x, gl_FragCoord.y), 0);\n", compat.texelFetch);
		}
	} else if (fetchFramebuffer) {
		// If we have EXT_shader_framebuffer_fetch / ARM_shader_framebuffer_fetch, we skip the blit.
		// We can just read the prev value more directly.
		if (compat.shaderLanguage == GLSL_3xx) {
			WRITE(p, "  lowp vec4 destColor = %s;\n", compat.lastFragData);
		} else if (compat.shaderLanguage == GLSL_VULKAN) {
			WRITE(p, "  lowp vec4 destColor = subpassLoad(inputColor);\n");
		} else {
			_assert_msg_(false, "Need fetch destColor, but not a compatible language");
		}
	}

	if (isModeClear) {
		// Clear mode does not allow any fancy shading.
		WRITE(p, "  vec4 v = %s;\n", color0Name);
	} else {
		const char *secondary = "";
		// Secondary color for specular on top of texture
		if (lmode) {
			WRITE(p, "  vec4 s = vec4(%s, 0.0);\n", color1Name);
			secondary = " + s";
		}

		if (doTexture) {
			char texcoord[64] = "v_texcoord";
			if (doTextureProjection) {
				// Where q isn't positive, the GE samples the last texel instead of dividing (gpu/texmtx/negq, and
				// GE_NONPOSITIVE_Q_UV in the software renderer). Dividing by a negative q mirrors the texture behind the
				// projector: Fate/Extra's projected shadows ran up the walls (#18667).
				WRITE(p, "  vec3 projTexcoord = v_texcoord.z > 0.0 ? v_texcoord : vec3(0.99998474, 0.99998474, 1.0);\n");
				truncate_cpy(texcoord, "projTexcoord");
			}
			// TODO: Not sure the right way to do this for projection.
			// This path destroys resolution on older PowerVR no matter what I do if projection is needed,
			// so we disable it on SGX 540 and lesser, and live with the consequences.
			bool terriblePrecision = (gl_extensions.bugs & BUG_PVR_SHADER_PRECISION_TERRIBLE) != 0;
			bool clampDisabled = doTextureProjection && terriblePrecision;
			// Also with terrible precision we can't do wrapping without destroying the image. See #9189
			if (terriblePrecision && (!id.Bit(FS_BIT_CLAMP_S) || !id.Bit(FS_BIT_CLAMP_T))) {
				clampDisabled = true;
			}
			if (needShaderTexClamp && !clampDisabled) {
				// We may be clamping inside a larger surface (tex = 64x64, buffer=480x272).
				// We may also be wrapping in such a surface, or either one in a too-small surface.
				// Obviously, clamping to a smaller surface won't work.  But better to clamp to something.
				std::string ucoord = "v_texcoord.x";
				std::string vcoord = "v_texcoord.y";
				if (doTextureProjection) {
					ucoord = "(projTexcoord.x / projTexcoord.z)";
					vcoord = "(projTexcoord.y / projTexcoord.z)";
				}

				std::string modulo = (gl_extensions.bugs & BUG_PVR_SHADER_PRECISION_BAD) ? "mymod" : "mod";

				if (id.Bit(FS_BIT_CLAMP_S)) {
					ucoord = "clamp(" + ucoord + ", u_texclamp.z, u_texclamp.x - u_texclamp.z)";
				} else {
					ucoord = modulo + "(" + ucoord + ", u_texclamp.x)";
				}
				if (id.Bit(FS_BIT_CLAMP_T)) {
					vcoord = "clamp(" + vcoord + ", u_texclamp.w, u_texclamp.y - u_texclamp.w)";
				} else {
					vcoord = modulo + "(" + vcoord + ", u_texclamp.y)";
				}
				ucoord = "(" + ucoord + " + u_texclampoff.x)";
				vcoord = "(" + vcoord + " + u_texclampoff.y)";

				WRITE(p, "  vec2 fixedcoord = vec2(%s, %s);\n", ucoord.c_str(), vcoord.c_str());
				truncate_cpy(texcoord, "fixedcoord");
				// We already projected it.
				doTextureProjection = false;
			}

			// Rounded like the PSP (geExactColor), the texture is filtered like the GE does it too: its interpolated
			// texture coordinates come out a hair below the exact ones, its bilinear filter weighs texels in truncated
			// 1/16ths, and each of its lerps truncates. So a point exactly halfway between two texels gets 7/16 of the
			// far one, not half. That's what keeps a blur from spreading: Syphon Filter: Logan's Shadow blurs its
			// bloom with four taps half a texel off each way, a dozen times, and with the GPU's filter its glow grew
			// well past where the PSP's ends. FS_BIT_TRUNCATE_BILINEAR says the filter is linear here.
			// Only where the texture isn't drawn smaller: there the GPU's mip levels and filter stay.
			const bool geFilter = geExactColor && shaderDepalMode == ShaderDepalMode::OFF && !texture3D && !arrayTexture && !doTextureProjection && (compat.shaderLanguage == HLSL_D3D11 || compat.texelFetch);

			switch (shaderDepalMode) {
			case ShaderDepalMode::OFF:
				if (compat.shaderLanguage == HLSL_D3D11) {
					if (texture3D) {
						if (doTextureProjection) {
							WRITE(p, "  vec4 t = tex.Sample(texSamp, vec3(%s.xy / %s.z, u_mipBias));\n", texcoord, texcoord);
						} else {
							WRITE(p, "  vec4 t = tex.Sample(texSamp, vec3(%s.xy, u_mipBias));\n", texcoord);
						}
					} else {
						if (doTextureProjection) {
							WRITE(p, "  vec4 t = tex.Sample(texSamp, %s.xy / %s.z);\n", texcoord, texcoord);
						} else {
							WRITE(p, "  vec4 t = tex.Sample(texSamp, %s.xy);\n", texcoord);
						}
					}
				} else {
					// Note that here we're relying on the filter to be linear. We would have to otherwise to do two samples and manually filter in Z.
					// Let's add that if we run into a case...
					if (texture3D) {
						if (doTextureProjection) {
							WRITE(p, "  vec4 t = %sProj(tex, vec4(%s.xy, u_mipBias, %s.z));\n", compat.texture3D, texcoord, texcoord);
						} else {
							WRITE(p, "  vec4 t = %s(tex, vec3(%s.xy, u_mipBias));\n", compat.texture3D, texcoord);
						}
					} else if (arrayTexture) {
						_dbg_assert_(compat.shaderLanguage == GLSL_VULKAN);
						// Used for stereo rendering.
						const char *arrayIndex = useStereo ? "float(gl_ViewIndex)" : "0.0";
						if (doTextureProjection) {
							// There's no textureProj for array textures, so we need to emulate it.
							// Should be fine on any Vulkan-compatible hardware.
							WRITE(p, "  vec2 uv_proj = (%s.xy) / (%s.z);\n", texcoord, texcoord);
							WRITE(p, "  vec4 t = %s(tex, vec3(uv_proj, %s));\n", compat.texture, texcoord, arrayIndex);
						} else {
							WRITE(p, "  vec4 t = %s(tex, vec3(%s.xy, %s));\n", compat.texture, texcoord, arrayIndex);
						}
					} else {
						const char *lodBias = gstate_c.Use(GPU_USE_SHADER_LOD_BIAS) ? ", u_texLodBias" : "";
						if (doTextureProjection) {
							WRITE(p, "  vec4 t = %sProj(tex, %s%s);\n", compat.texture, texcoord, lodBias);
						} else {
							WRITE(p, "  vec4 t = %s(tex, %s.xy%s);\n", compat.texture, texcoord, lodBias);
						}
					}
				}
				if (geFilter) {
					const bool hlsl = compat.shaderLanguage == HLSL_D3D11;
					auto fetch = [&](const char *uv) {
						return hlsl ? StringFromFormat("tex.SampleLevel(texSamp, %s, 0.0)", uv) : StringFromFormat("textureLod(tex, %s, 0.0)", uv);
					};
					if (hlsl) {
						WRITE(p, "  float2 geSize; tex.GetDimensions(geSize.x, geSize.y);\n");
					} else {
						WRITE(p, "  highp vec2 geSize = vec2(textureSize(tex, 0));\n");
					}
					WRITE(p, "  highp vec2 geTexel = %s.xy * geSize;\n", texcoord);
					WRITE(p, "  highp vec2 geStep = fwidth(geTexel);\n");
					WRITE(p, "  if (max(geStep.x, geStep.y) <= 1.01) {\n");
					// The GPU's own interpolation is off by a few 1/1000ths of a texel either way, as much as decides which
					// side of a 1/16th it lands on, so it's first rounded to 1/32nds, then taken just below.
					WRITE(p, "    highp vec2 geQ = floor(geTexel * 32.0 + 0.5) * 0.5;\n");
					if (id.Bit(FS_BIT_TRUNCATE_BILINEAR)) {
						WRITE(p, "    highp vec2 geB = floor(geQ - 8.01);\n");
						WRITE(p, "    highp vec2 geI = floor(geB * (1.0 / 16.0));\n");
						WRITE(p, "    highp vec2 geF = geB - geI * 16.0;\n");
						WRITE(p, "    highp vec2 geC = (geI + 0.5) / geSize;\n");
						WRITE(p, "    highp vec2 geD = 1.0 / geSize;\n");
						WRITE(p, "    highp vec4 geTL = floor(%s * 255.0 + 0.5);\n", fetch("geC").c_str());
						WRITE(p, "    highp vec4 geTR = floor(%s * 255.0 + 0.5);\n", fetch("geC + vec2(geD.x, 0.0)").c_str());
						WRITE(p, "    highp vec4 geBL = floor(%s * 255.0 + 0.5);\n", fetch("geC + vec2(0.0, geD.y)").c_str());
						WRITE(p, "    highp vec4 geBR = floor(%s * 255.0 + 0.5);\n", fetch("geC + geD").c_str());
						WRITE(p, "    highp vec4 geTop = floor((geTL * (16.0 - geF.x) + geTR * geF.x) * (1.0 / 16.0));\n");
						WRITE(p, "    highp vec4 geBot = floor((geBL * (16.0 - geF.x) + geBR * geF.x) * (1.0 / 16.0));\n");
						WRITE(p, "    t = floor((geTop * (16.0 - geF.y) + geBot * geF.y) * (1.0 / 16.0)) * (1.0 / 255.0);\n");
					} else {
						// Nearest: the texel the point is in, without the half texel the filter takes off.
						WRITE(p, "    t = %s;\n", fetch("(floor((geQ - 0.01) * (1.0 / 16.0)) + 0.5) / geSize").c_str());
					}
					WRITE(p, "  }\n");
				} else if (id.Bit(FS_BIT_TRUNCATE_BILINEAR)) {
					// The PSP's bilinear filter weighs the texels in 1/16ths and truncates each lerp to 8 bits (see SampleLinear
					// in GPU/Software/Sampler.cpp), while the GPU keeps the fraction, which the output then rounds to nearest.
					// Rounding down here makes them agree on all but a few pixels, though not bit for bit: the two truncations
					// can lose more than one step between them. The small offset keeps a value that's exactly on a step, as
					// when all four texels are the same, from dropping a step through float error.
					WRITE(p, "  t = floor(t * 255.0 + 0.01) * (1.0 / 255.0);\n");
				}
				break;
			case ShaderDepalMode::SMOOTHED:
				// Specific mode for Test Drive. Fixes the banding.
				if (doTextureProjection) {
					// We don't use textureProj because we need better control and it's probably not much of a savings anyway.
					// However it is good for precision on older hardware like PowerVR.
					p.F("  vec2 uv = %s.xy/%s.z;\n  vec2 uv_round;\n", texcoord, texcoord);
				} else {
					p.F("  vec2 uv = %s.xy;\n  vec2 uv_round;\n", texcoord);
				}
				// Restrictions on this are checked before setting the smoothed flag.
				// Only RGB565 and RGBA5551 are supported, and only the specific shifts hitting the
				// channels directly.
				// Also, since we know the CLUT is smooth, we do not need to do the bilinear filter manually, we can just
				// lookup with the filtered value once.
				p.F("  vec4 t = ").SampleTexture2D("tex", "uv").C(";\n");
				p.C("  uint depalShift = (u_depal_mask_shift_off_fmt >> 0x8u) & 0xFFu;\n");
				p.C("  uint depalOffset = ((u_depal_mask_shift_off_fmt >> 0x10u) & 0xFFu) << 0x4u;\n");
				p.C("  uint depalFmt = (u_depal_mask_shift_off_fmt >> 0x18u) & 0x3u;\n");
				p.C("  float index0 = t.r;\n");
				p.C("  float factor = 31.0 / 256.0;\n");
				p.C("  if (depalFmt == 0x0u) {\n");  // yes, different versions of Test Drive use different formats. Could do compile time by adding more compat flags but meh.
				p.C("    if (depalShift == 0x5u) { index0 = t.g; factor = 63.0 / 256.0; }\n");
				p.C("    else if (depalShift == 0xBu) { index0 = t.b; }\n");
				p.C("  } else {\n");
				p.C("    if (depalShift == 0x5u) { index0 = t.g; }\n");
				p.C("    else if (depalShift == 0xAu) { index0 = t.b; }\n");
				p.C("  }\n");
				p.C("  float offset = float(depalOffset) / 256.0;\n");
				p.F("  t = ").SampleTexture2D("pal", "vec2((index0 * factor + offset) * 0.5 + 0.5 / 512.0, 0.0)").C(";\n");  // 0.5 for 512-entry CLUT.
				break;
			case ShaderDepalMode::NORMAL:
				if (doTextureProjection) {
					// We don't use textureProj because we need better control and it's probably not much of a savings anyway.
					// However it is good for precision on older hardware like PowerVR.
					WRITE(p, "  vec2 uv = %s.xy/%s.z;\n  vec2 uv_round;\n", texcoord, texcoord);
				} else {
					WRITE(p, "  vec2 uv = %s.xy;\n  vec2 uv_round;\n", texcoord);
				}
				WRITE(p, "  vec2 tsize = vec2(textureSize(tex, 0).xy);\n");
				WRITE(p, "  vec2 fraction;\n");
				WRITE(p, "  bool bilinear = (u_depal_mask_shift_off_fmt >> 0x1Fu) != 0x0u;\n");
				WRITE(p, "  if (bilinear) {\n");
				WRITE(p, "    uv_round = uv * tsize - vec2(0.5, 0.5);\n");
				WRITE(p, "    fraction = fract(uv_round);\n");
				WRITE(p, "    uv_round = (uv_round - fraction + vec2(0.5, 0.5)) / tsize;\n");  // We want to take our four point samples at pixel centers.
				WRITE(p, "  } else {\n");
				WRITE(p, "    uv_round = uv;\n");
				WRITE(p, "  }\n");

				// TODO: Use fetch here when possible.
				p.C("  highp vec4 t = ").SampleTexture2D("tex", "uv_round").C(";\n");
				p.C("  highp vec4 t1 = ").SampleTexture2DOffset("tex", "uv_round", 1, 0).C(";\n");
				p.C("  highp vec4 t2 = ").SampleTexture2DOffset("tex", "uv_round", 0, 1).C(";\n");
				p.C("  highp vec4 t3 = ").SampleTexture2DOffset("tex", "uv_round", 1, 1).C(";\n");

				WRITE(p, "  uint depalMask = (u_depal_mask_shift_off_fmt & 0xFFu);\n");
				WRITE(p, "  uint depalShift = (u_depal_mask_shift_off_fmt >> 0x8u) & 0xFFu;\n");
				WRITE(p, "  uint depalOffset = ((u_depal_mask_shift_off_fmt >> 0x10u) & 0xFFu) << 0x4u;\n");
				WRITE(p, "  uint depalFmt = (u_depal_mask_shift_off_fmt >> 0x18u) & 0x3u;\n");
				WRITE(p, "  uvec4 col; uint index0; uint index1; uint index2; uint index3;\n");

				switch (shaderDepalFmt) {
				case GE_FORMAT_565:
					WRITE(p, "  col = uvec4(t.rgb * vec3(31.99, 63.99, 31.99), 0);\n");
					WRITE(p, "  index0 = (col.b << 0xBu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "  if (bilinear) {\n");
					WRITE(p, "    col = uvec4(t1.rgb * vec3(31.99, 63.99, 31.99), 0);\n");
					WRITE(p, "    index1 = (col.b << 0xBu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t2.rgb * vec3(31.99, 63.99, 31.99), 0);\n");
					WRITE(p, "    index2 = (col.b << 0xBu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t3.rgb * vec3(31.99, 63.99, 31.99), 0);\n");
					WRITE(p, "    index3 = (col.b << 0xBu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "  }\n");
					break;
				case GE_FORMAT_5551:
					WRITE(p, "  col = uvec4(t.rgba * vec4(31.99, 31.99, 31.99, 1.0));\n");
					WRITE(p, "  index0 = (col.a << 0xFu) | (col.b << 0xAu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "  if (bilinear) {\n");
					WRITE(p, "    col = uvec4(t1.rgba * vec4(31.99, 31.99, 31.99, 1.0));\n");
					WRITE(p, "    index1 = (col.a << 0xFu) | (col.b << 0xAu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t2.rgba * vec4(31.99, 31.99, 31.99, 1.0));\n");
					WRITE(p, "    index2 = (col.a << 0xFu) | (col.b << 0xAu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t3.rgba * vec4(31.99, 31.99, 31.99, 1.0));\n");
					WRITE(p, "    index3 = (col.a << 0xFu) | (col.b << 0xAu) | (col.g << 0x5u) | (col.r);\n");
					WRITE(p, "  }\n");
					break;
				case GE_FORMAT_4444:
					WRITE(p, "  col = uvec4(t.rgba * 15.99);\n");
					WRITE(p, "  index0 = (col.a << 0xCu) | (col.b << 0x8u) | (col.g << 0x4u) | (col.r);\n");
					WRITE(p, "  if (bilinear) {\n");
					WRITE(p, "    col = uvec4(t1.rgba * 15.99);\n");
					WRITE(p, "    index1 = (col.a << 0xCu) | (col.b << 0x8u) | (col.g << 0x4u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t2.rgba * 15.99);\n");
					WRITE(p, "    index2 = (col.a << 0xCu) | (col.b << 0x8u) | (col.g << 0x4u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t3.rgba * 15.99);\n");
					WRITE(p, "    index3 = (col.a << 0xCu) | (col.b << 0x8u) | (col.g << 0x4u) | (col.r);\n");
					WRITE(p, "  }\n");
					break;
				case GE_FORMAT_8888:
					WRITE(p, "  col = uvec4(t.rgba * 255.99);\n");
					WRITE(p, "  index0 = (col.a << 0x18u) | (col.b << 0x10u) | (col.g << 0x8u) | (col.r);\n");
					WRITE(p, "  if (bilinear) {\n");
					WRITE(p, "    col = uvec4(t1.rgba * 255.99);\n");
					WRITE(p, "    index1 = (col.a << 0x18u) | (col.b << 0x10u) | (col.g << 0x8u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t2.rgba * 255.99);\n");
					WRITE(p, "    index2 = (col.a << 0x18u) | (col.b << 0x10u) | (col.g << 0x8u) | (col.r);\n");
					WRITE(p, "    col = uvec4(t3.rgba * 255.99);\n");
					WRITE(p, "    index3 = (col.a << 0x18u) | (col.b << 0x10u) | (col.g << 0x8u) | (col.r);\n");
					WRITE(p, "  }\n");
					break;
				case GE_FORMAT_CLUT8:
					WRITE(p, "  index0 = uint(t.r * 255.99);\n");
					WRITE(p, "  if (bilinear) {\n");
					WRITE(p, "    index1 = uint(t1.r * 255.99);\n");
					WRITE(p, "    index2 = uint(t2.r * 255.99);\n");
					WRITE(p, "    index3 = uint(t3.r * 255.99);\n");
					WRITE(p, "  }\n");
					break;
				case GE_FORMAT_DEPTH16:
					WRITE(p, "  index0 = uint(t.r * 65535.99);\n");
					WRITE(p, "  if (bilinear) {\n");
					WRITE(p, "    index1 = uint(t1.r * 65535.99);\n");
					WRITE(p, "    index2 = uint(t2.r * 65535.99);\n");
					WRITE(p, "    index3 = uint(t3.r * 65535.99);\n");
					WRITE(p, "  }\n");
					break;
				default:
					// Invalid, but the unit test can produce this inadvertently.
					WRITE(p, "  index0 = 0u;\n");
					WRITE(p, "  index1 = 0u;\n");
					WRITE(p, "  index2 = 0u;\n");
					WRITE(p, "  index3 = 0u;\n");
					break;
				}
				WRITE(p, "  index0 = ((index0 >> depalShift) & depalMask) | depalOffset;\n");
				p.C("  t = ").LoadTexture2D("pal", "ivec2(index0, 0)", 0).C(";\n");
				WRITE(p, "  if (bilinear && !(index0 == index1 && index1 == index2 && index2 == index3)) {\n");
				WRITE(p, "    index1 = ((index1 >> depalShift) & depalMask) | depalOffset;\n");
				WRITE(p, "    index2 = ((index2 >> depalShift) & depalMask) | depalOffset;\n");
				WRITE(p, "    index3 = ((index3 >> depalShift) & depalMask) | depalOffset;\n");
				p.C("    t1 = ").LoadTexture2D("pal", "ivec2(index1, 0)", 0).C(";\n");
				p.C("    t2 = ").LoadTexture2D("pal", "ivec2(index2, 0)", 0).C(";\n");
				p.C("    t3 = ").LoadTexture2D("pal", "ivec2(index3, 0)", 0).C(";\n");
				WRITE(p, "    t = mix(t, t1, fraction.x);\n");
				WRITE(p, "    t2 = mix(t2, t3, fraction.x);\n");
				WRITE(p, "    t = mix(t, t2, fraction.y);\n");
				WRITE(p, "  }\n");
				break;
			case ShaderDepalMode::CLUT8:
			{
				// Byte coordinates reach the thousands, past what fp16 (which NVIDIA's Vulkan driver uses for the
				// default lowp) holds to a fraction, so use the best precision there is (#22481).
				const char *prec = gstate_c.Use(GPU_USE_FULL_PRECISION_IN_FRAGMENT) ? "highp" : "mediump";
				if (doTextureProjection) {
					// We don't use textureProj because we need better control and it's probably not much of a savings anyway.
					// However it is good for precision on older hardware like PowerVR.
					p.F("  %s vec2 uv = %s.xy/%s.z;\n  %s vec2 uv_round;\n", prec, texcoord, texcoord, prec);
				} else {
					p.F("  %s vec2 uv = %s.xy;\n  %s vec2 uv_round;\n", prec, texcoord, prec);
				}
				// The texture size in PSP pixels (u counts bytes), not the scaled framebuffer's.
				p.F("  %s vec2 tsize = 0.5 / u_texclamp.zw;\n", prec);
				// The GE samples at the pixel center, and all the render pixels of a PSP pixel must read what its one
				// sample does, so move to the PSP pixel's center along x (which picks the byte). scale is render pixels
				// per PSP pixel.
				p.F("  %s float scale = float(textureSize(tex, 0).x) * 2.0 * u_texclamp.z;\n", prec);
				p.F("  uv.x += (0.5 * scale - mod(gl_FragCoord.x, scale)) * %s(uv.x);\n", compat.shaderLanguage == HLSL_D3D11 ? "ddx" : "dFdx");
				// The GE truncates to 1/16 texel (gpu/probe exp57). A center exactly on a byte edge (u = 1 + 2x reading a
				// 16-bit framebuffer) lands on it only when the sprite's u gradient is exact (exp256). For the others the
				// CPU nudged u down 0.03 of a step (SoftwareTransformCommon's ExpandRectangles); half that covers float error.
				p.C("  uv_round = floor(floor(uv * tsize * 16.0 + 0.015) * 0.0625);\n");
				if (shaderDepalFmt == GE_FORMAT_8888) {
					p.C("  int component = int(uv_round.x) & 3;\n");
					p.C("  uv_round.x = floor(uv_round.x * 0.25);\n");
				} else {
					p.C("  int component = int(uv_round.x) & 1;\n");
					p.C("  uv_round.x = floor(uv_round.x * 0.5);\n");
				}
				// When the CPU found that every pixel of the draw reads the same byte, use that. A center that error moves
				// across the byte edge then reads the neighboring pixel's byte, which looks the same, not another channel.
				p.C("  if ((u_depal_mask_shift_off_fmt & 0x08000000u) != 0u) {\n");
				p.C("    component = int((u_depal_mask_shift_off_fmt >> 28u) & 3u);\n");
				p.C("  }\n");
				p.C("  uv_round = (uv_round + 0.5) / tsize;\n");
				// The byte decodes below are exact in fp32, but the product rounding in fp16 makes 16 of 256 bytes come out one low.
				p.F("  %s vec4 t = ", prec).SampleTexture2D("tex", "uv_round").C(";\n");
				p.C("  int index;\n");
				switch (shaderDepalFmt) {
				case GE_FORMAT_8888:
					p.C("  switch (component) {\n");
					p.C("  case 0: index = int(t.x * 255.99); break;\n");
					p.C("  case 1: index = int(t.y * 255.99); break;\n");
					p.C("  case 2: index = int(t.z * 255.99); break;\n");
					p.C("  case 3: index = int(t.w * 255.99); break;\n");
					p.C("  }\n");
					break;
				default:
					// Rebuild the 16-bit pixel, truncating like the GE stores it, then take its low or high byte.
					switch (shaderDepalFmt) {
					case GE_FORMAT_565:
						p.C("  int pixel = int(t.x * 31.99) | (int(t.y * 63.99) << 5) | (int(t.z * 31.99) << 11);\n");
						break;
					case GE_FORMAT_5551:
						p.C("  int pixel = int(t.x * 31.99) | (int(t.y * 31.99) << 5) | (int(t.z * 31.99) << 10) | (int(t.w) << 15);\n");
						break;
					default:
						p.C("  int pixel = int(t.x * 15.99) | (int(t.y * 15.99) << 4) | (int(t.z * 15.99) << 8) | (int(t.w * 15.99) << 12);\n");
						break;
					}
					p.C("  index = (pixel >> (component * 8)) & 0xFF;\n");
					break;
				}
				p.C("  index = int(((uint(index) >> ((u_depal_mask_shift_off_fmt >> 0x8u) & 0xFFu)) & (u_depal_mask_shift_off_fmt & 0xFFu)) | (((u_depal_mask_shift_off_fmt >> 0x10u) & 0xFFu) << 0x4u));\n");
				if (shaderDepalFmt == GE_FORMAT_565 || shaderDepalFmt == GE_FORMAT_5551) {
					// The CPU checked that the CLUT is a ramp over the high byte's indices and that the index is the
					// byte itself. Look it up at the byte's average value under dithering, blue on top of green's top
					// bits: each truncated field comes out half a step below its exact value on average.
					p.C("  if ((u_depal_mask_shift_off_fmt & 0x40000000u) != 0u && component == 1) {\n");
					if (shaderDepalFmt == GE_FORMAT_565) {
						// 8 * (blue / 8 - 0.5) + (green / 32 - 0.5), with the channels in 0-255.
						p.F("    %s float smoothIndex = clamp(t.z * 255.0 + t.y * (255.0 / 32.0) - 4.5, 0.0, 255.0);\n", prec);
						p.C("    int rampBase = 0;\n");
						p.C("    int rampTop = 255;\n");
					} else {
						// 4 * (blue / 8 - 0.5) + (green / 64 - 0.5).
						p.F("    %s float smoothIndex = clamp(t.z * 127.5 + t.y * (255.0 / 64.0) - 2.5, 0.0, 127.0);\n", prec);
						p.C("    int rampBase = index & 0x80;\n");
						p.C("    int rampTop = 127;\n");
					}
					p.C("    int index0 = int(smoothIndex);\n");
					p.C("    int index1 = min(index0 + 1, rampTop);\n");
					p.C("    vec4 c0 = ").LoadTexture2D("pal", "ivec2(rampBase + index0, 0)", 0).C(";\n");
					p.C("    vec4 c1 = ").LoadTexture2D("pal", "ivec2(rampBase + index1, 0)", 0).C(";\n");
					p.C("    t = mix(c0, c1, smoothIndex - float(index0));\n");
					p.C("  } else {\n");
					p.C("    t = ").LoadTexture2D("pal", "ivec2(index, 0)", 0).C(";\n");
					p.C("  }\n");
				} else {
					p.C("  t = ").LoadTexture2D("pal", "ivec2(index, 0)", 0).C(";\n");
				}
				if (id.Bit(FS_BIT_TRUNCATE_BILINEAR)) {
					// This mode samples one texel even when the game asks for bilinear filtering. The PSP's filter
					// truncates (see the OFF case above), so over a smooth texture it comes out at about the nearest
					// texel's color less a step. Taking that step off makes a game that compares the result exactly
					// agree with the PSP nearly everywhere, without four lookups. Alpha is left alone, so that opaque
					// stays opaque.
					p.C("  t.rgb = max(t.rgb - splat3(1.0 / 255.0), splat3(0.0));\n");
				}
				break;
			}
			}

			WRITE(p, "  vec4 p = %s;\n", color0Name);

			if (texFunc != GE_TEXFUNC_REPLACE) {
				WRITE(p, "  t.a = max(t.a, u_texNoAlphaMul.x);\n");
			}

			switch (texFunc) {
			case GE_TEXFUNC_MODULATE:
				if (geExactColor) {
					// The GE's: floor((c + 1) * t / 256), with t doubled for color doubling, from a texel its bilinear
					// filter truncated. In float, a glow's faint edge gained most of a level at each pass that
					// doubles it, and a blur over a few such passes kept it where the PSP's faded out.
					const char *prec = gstate_c.Use(GPU_USE_FULL_PRECISION_IN_FRAGMENT) ? "highp" : "mediump";
					WRITE(p, "  %s vec3 tex8 = floor(t.rgb * 255.0 + 0.01) * u_texNoAlphaMul.y;\n", prec);
					WRITE(p, "  %s vec3 prim8 = floor(clamp(p.rgb, 0.0, 1.0) * 255.0 + 0.5) + 1.0;\n", prec);
					WRITE(p, "  vec4 v = vec4(floor(prim8 * tex8 / 256.0) / 255.0, p.a * t.a)%s;\n", secondary);
				} else {
					WRITE(p, "  vec4 v = p * t%s;\n", secondary);
				}
				break;
			case GE_TEXFUNC_DECAL:
				WRITE(p, "  vec4 v = vec4(mix(p.rgb, t.rgb, t.a), p.a)%s;\n", secondary);
				break;
			case GE_TEXFUNC_BLEND:
				WRITE(p, "  vec4 v = vec4(mix(p.rgb, u_texenv.rgb, t.rgb), p.a * t.a)%s;\n", secondary);
				break;
			case GE_TEXFUNC_REPLACE:
				WRITE(p, "  vec4 r = t;\n");
				WRITE(p, "  r.a = mix(r.a, p.a, u_texNoAlphaMul.x);\n");
				WRITE(p, "  vec4 v = r%s;\n", secondary);
				break;
			case GE_TEXFUNC_ADD:
			case GE_TEXFUNC_UNKNOWN1:
			case GE_TEXFUNC_UNKNOWN2:
			case GE_TEXFUNC_UNKNOWN3:
				WRITE(p, "  vec4 v = vec4(p.rgb + t.rgb, p.a * t.a)%s;\n", secondary);
				break;
			default:
				// Doesn't happen
				WRITE(p, "  vec4 v = p%s;\n", secondary); break;
				break;
			}

			// This happens before fog is applied.
			*uniformMask |= DIRTY_TEX_ALPHA_MUL;

			// We only need a clamp if the color will be further processed directly in the shader.
			// Otherwise the hardware color conversion will clamp for us (unless we start using FP formats for fake HDR but then we probably don't want the clamp...)
			if (geExactColor && texFunc == GE_TEXFUNC_MODULATE) {
				// Doubled above.
				WRITE(p, "  v.rgb = clamp(v.rgb, 0.0, 1.0);\n");
			} else if (enableFog || enableColorTest || replaceBlend != REPLACE_BLEND_NO || simulateLogicOpType != LOGICOPTYPE_NORMAL || colorWriteMask || blueToAlpha) {
				WRITE(p, "  v.rgb = clamp(v.rgb * u_texNoAlphaMul.y, 0.0, 1.0);\n");
			} else {
				WRITE(p, "  v.rgb *= u_texNoAlphaMul.y;\n");
			}
		} else {
			// No texture mapping
			WRITE(p, "  vec4 v = %s%s;\n", color0Name, secondary);
		}

		if (enableFog) {
			WRITE(p, "  float fogCoef = clamp(%s, 0.0, 1.0);\n", fogName);
			WRITE(p, "  v.rgb = mix(u_fogcolor, v.rgb, fogCoef);\n");
		}

		// Texture access is at half texels [0.5/256, 255.5/256], but colors are normalized [0, 255].
		// So we have to scale to account for the difference.
		char alphaTestXCoord[64] = "0";
		if (enableFragmentTestCache) {
			if (enableColorTest && !colorTestAgainstZero) {
				WRITE(p, "  vec4 vScale256 = v * %f + %f;\n", 255.0 / 256.0, 0.5 / 256.0);
				truncate_cpy(alphaTestXCoord, "vScale256.a");
			} else if (enableAlphaTest && !alphaTestAgainstZero) {
				snprintf(alphaTestXCoord, sizeof(alphaTestXCoord), "v.a * %f + %f", 255.0 / 256.0, 0.5 / 256.0);
			}
		}

		const char *discardStatement = testForceToZero ? "v.a = 0.0;" : "DISCARD;";
		if (enableAlphaTest) {
			*fragmentShaderFlags |= FragmentShaderFlags::USES_DISCARD;

			if (alphaTestAgainstZero) {
				// When testing against 0 (extremely common), we can avoid some math.
				// 0.002 is approximately half of 1.0 / 255.0.
				if (alphaTestFunc == GE_COMP_NOTEQUAL || alphaTestFunc == GE_COMP_GREATER) {
					WRITE(p, "  if (v.a < 0.002) %s\n", discardStatement);
				} else if (alphaTestFunc != GE_COMP_NEVER) {
					// Anything else is a test for == 0.  Happens sometimes, actually...
					WRITE(p, "  if (v.a > 0.002) %s\n", discardStatement);
				} else {
					// NEVER has been logged as used by games, although it makes little sense - statically failing.
					// Maybe we could discard the drawcall, but it's pretty rare.  Let's just statically discard here.
					WRITE(p, "  %s\n", discardStatement);
				}
			} else if (enableFragmentTestCache) {
				WRITE(p, "  float aResult = %s(testtex, vec2(%s, 0)).a;\n", compat.texture, alphaTestXCoord);
				WRITE(p, "  if (aResult < 0.5) %s\n", discardStatement);
			} else {
				const char *alphaTestFuncs[] = { "#", "#", " != ", " == ", " >= ", " > ", " <= ", " < " };
				if (alphaTestFuncs[alphaTestFunc][0] != '#') {
					if (compat.bitwiseOps) {
						WRITE(p, "  if ((roundAndScaleTo255i(v.a) & int(u_alphacolormask >> 0x18u)) %s int(u_alphacolorref >> 0x18u)) %s\n", alphaTestFuncs[alphaTestFunc], discardStatement);
					} else if (gl_extensions.gpuVendor == GPU_VENDOR_IMGTEC) {
						// Work around bad PVR driver problem where equality check + discard just doesn't work.
						if (alphaTestFunc != GE_COMP_NOTEQUAL) {
							WRITE(p, "  if (roundTo255thf(v.a) %s u_alphacolorref.a) %s\n", alphaTestFuncs[alphaTestFunc], discardStatement);
						}
					} else {
						WRITE(p, "  if (roundAndScaleTo255f(v.a) %s u_alphacolorref.a) %s\n", alphaTestFuncs[alphaTestFunc], discardStatement);
					}
				} else {
					// This means NEVER.  See above.
					WRITE(p, "  %s\n", discardStatement);
				}
			}
		}

		if (enableColorTest) {
			*fragmentShaderFlags |= FragmentShaderFlags::USES_DISCARD;

			if (colorTestAgainstZero) {
				// When testing against 0 (common), we can avoid some math.
				// 0.002 is approximately half of 1.0 / 255.0.
				if (colorTestFunc == GE_COMP_NOTEQUAL) {
					if (compat.shaderLanguage == GLSL_VULKAN) {
						// Old workaround for Adreno driver bug. We could make this the main path actually
						// since the math is roughly equivalent given the non-negative inputs.
						WRITE(p, "  if (v.r + v.g + v.b < 0.002) %s\n", discardStatement);
					} else {
						WRITE(p, "  if (v.r < 0.002 && v.g < 0.002 && v.b < 0.002) %s\n", discardStatement);
					}
				} else if (colorTestFunc != GE_COMP_NEVER) {
					if (compat.shaderLanguage == GLSL_VULKAN) {
						// See the GE_COMP_NOTEQUAL case.
						WRITE(p, "  if (v.r + v.g + v.b > 0.002) %s\n", discardStatement);
					} else {
						// Anything else is a test for == 0.
						WRITE(p, "  if (v.r > 0.002 || v.g > 0.002 || v.b > 0.002) %s\n", discardStatement);
					}
				} else {
					// NEVER has been logged as used by games, although it makes little sense - statically failing.
					// Maybe we could discard the drawcall, but it's pretty rare.  Let's just statically discard here.
					WRITE(p, "  %s\n", discardStatement);
				}
			} else if (enableFragmentTestCache) {
				WRITE(p, "  float rResult = %s(testtex, vec2(vScale256.r, 0)).r;\n", compat.texture);
				WRITE(p, "  float gResult = %s(testtex, vec2(vScale256.g, 0)).g;\n", compat.texture);
				WRITE(p, "  float bResult = %s(testtex, vec2(vScale256.b, 0)).b;\n", compat.texture);
				if (colorTestFunc == GE_COMP_EQUAL) {
					// Equal means all parts must be equal (so discard if any is not.)
					WRITE(p, "  if (rResult < 0.5 || gResult < 0.5 || bResult < 0.5) %s\n", discardStatement);
				} else {
					// Not equal means any part must be not equal.
					WRITE(p, "  if (rResult < 0.5 && gResult < 0.5 && bResult < 0.5) %s\n", discardStatement);
				}
			} else {
				const char *colorTestFuncs[] = { "#", "#", " != ", " == " };
				const char *test = colorTestFuncs[colorTestFunc];
				if (test[0] != '#') {
					// TODO: Unify these paths better.
					if (compat.bitwiseOps) {
						WRITE(p, "  uint v_uint = roundAndScaleTo8x4(v.rgb);\n");
						WRITE(p, "  uint v_masked = v_uint & u_alphacolormask;\n");
						WRITE(p, "  uint colorTestRef = (u_alphacolorref & u_alphacolormask) & 0xFFFFFFu;\n");
						WRITE(p, "  if (v_masked %s colorTestRef) %s\n", test, discardStatement);
					} else if (gl_extensions.gpuVendor == GPU_VENDOR_IMGTEC) {
						WRITE(p, "  if (roundTo255thv(v.rgb) %s u_alphacolorref.rgb) %s\n", test, discardStatement);
					} else {
						WRITE(p, "  if (roundAndScaleTo255v(v.rgb) %s u_alphacolorref.rgb) %s\n", test, discardStatement);
					}
				} else {
					WRITE(p, "  %s\n", discardStatement);
				}
			}
		}

		if (replaceBlend == REPLACE_BLEND_2X_SRC) {
			WRITE(p, "  v.rgb = v.rgb * 2.0;\n");
		}

		// In some cases we need to replicate the first half of the blend equation here.
		// In case of blue-to-alpha, it's since we overwrite alpha with blue before the actual blend equation runs.
		if (replaceBlend == REPLACE_BLEND_PRE_SRC || replaceBlend == REPLACE_BLEND_PRE_SRC_2X_ALPHA || replaceBlend == REPLACE_BLEND_BLUE_TO_ALPHA) {
			const char *srcFactor = "ERROR";
			switch (replaceBlendFuncA) {
			case GE_SRCBLEND_DSTCOLOR:          srcFactor = "ERROR"; break;
			case GE_SRCBLEND_INVDSTCOLOR:       srcFactor = "ERROR"; break;
			case GE_SRCBLEND_SRCALPHA:          srcFactor = "splat3(v.a)"; break;
			case GE_SRCBLEND_INVSRCALPHA:       srcFactor = "splat3(1.0 - v.a)"; break;
			case GE_SRCBLEND_DSTALPHA:          srcFactor = "ERROR"; break;
			case GE_SRCBLEND_INVDSTALPHA:       srcFactor = "ERROR"; break;
			case GE_SRCBLEND_DOUBLESRCALPHA:    srcFactor = "splat3(v.a * 2.0)"; break;
			case GE_SRCBLEND_DOUBLEINVSRCALPHA: srcFactor = "splat3(1.0 - v.a * 2.0)"; break;
			// PRE_SRC for REPLACE_BLEND_PRE_SRC_2X_ALPHA means "double the src."
			// It's close to the same, but clamping can still be an issue.
			case GE_SRCBLEND_DOUBLEDSTALPHA:    srcFactor = "splat3(2.0)"; break;
			case GE_SRCBLEND_DOUBLEINVDSTALPHA: srcFactor = "ERROR"; break;
			case GE_SRCBLEND_FIXA:              srcFactor = "u_blendFixA"; break;
			default:                            srcFactor = "u_blendFixA"; break;
			}

			if (!strcmp(srcFactor, "ERROR")) {
				*errorString = "Bad replaceblend src factor";
				return false;
			}

			if (replaceBlend == REPLACE_BLEND_PRE_SRC && replaceBlendFuncA == GE_SRCBLEND_FIXA && IsGEExactFixedBlend(replaceBlendFuncB, replaceBlendEq)) {
				// The GE's product of a color and a factor is floor((2c+1)(2f+1)/1024), and the hardware blend multiplies
				// the dst by (2B+1)/512 (see ConvertBlendState). Lowering the src term by 0.5 - (2B+1)/1024 turns the
				// rounding of the sum into the GE's floor, except where that would go below zero.
				// The color is truncated too: the GE's bilinear filter truncates (4-bit weights, see the software
				// Sampler), and rounding the GPU's finer filtered value instead makes each texel about a level
				// brighter. That doubles God Eater Burst's faint bloom, which feeds back into itself pass after pass.
				// The 0.01 keeps an unfiltered texel's exact integer from flooring a level down on float error.
				// The product is computed as (c+0.5) * (2f+1)/512 to stay within fp16's range. That's exact in fp32,
				// while in fp16 about 3% of results come out a level too bright, so use highp where we have it.
				// The default precision is lowp, which can be fixed point, and NVIDIA's Vulkan driver runs it as fp16.
				const char *prec = gstate_c.Use(GPU_USE_FULL_PRECISION_IN_FRAGMENT) ? "highp" : "mediump";
				WRITE(p, "  %s vec3 fixA2 = u_blendFixA;\n", prec);
				WRITE(p, "  %s vec3 fixB2 = u_blendFixB;\n", prec);
				WRITE(p, "  %s vec3 srcTerm = v.rgb;\n", prec);
				WRITE(p, "  fixA2 = floor(fixA2 * 510.0 + 0.5) + 1.0;\n");
				WRITE(p, "  fixB2 = floor(fixB2 * 510.0 + 0.5) + 1.0;\n");
				WRITE(p, "  srcTerm = floor((floor(srcTerm * 255.0 + 0.01) + 0.5) * (fixA2 / 512.0));\n");
				WRITE(p, "  v.rgb = (srcTerm - 0.5 + fixB2 / 1024.0) / 255.0;\n");
			} else {
				WRITE(p, "  v.rgb = v.rgb * %s;\n", srcFactor);
			}
		}

		if (replaceBlend == REPLACE_BLEND_READ_FRAMEBUFFER) {
			const char *srcFactor = nullptr;
			const char *dstFactor = nullptr;

			switch (replaceBlendFuncA) {
			case GE_SRCBLEND_DSTCOLOR:          srcFactor = "destColor.rgb"; break;
			case GE_SRCBLEND_INVDSTCOLOR:       srcFactor = "(splat3(1.0) - destColor.rgb)"; break;
			case GE_SRCBLEND_SRCALPHA:          srcFactor = "v.aaa"; break;
			case GE_SRCBLEND_INVSRCALPHA:       srcFactor = "splat3(1.0 - v.a)"; break;
			case GE_SRCBLEND_DSTALPHA:          srcFactor = "destColor.aaa"; break;
			case GE_SRCBLEND_INVDSTALPHA:       srcFactor = "(splat3(1.0) - destColor.aaa)"; break;
			case GE_SRCBLEND_DOUBLESRCALPHA:    srcFactor = "v.aaa * 2.0"; break;
			case GE_SRCBLEND_DOUBLEINVSRCALPHA: srcFactor = "(splat3(1.0) - v.aaa * 2.0)"; break;
			case GE_SRCBLEND_DOUBLEDSTALPHA:    srcFactor = "destColor.aaa * 2.0"; break;
			case GE_SRCBLEND_DOUBLEINVDSTALPHA: srcFactor = "(splat3(1.0) - destColor.aaa * 2.0)"; break;
			case GE_SRCBLEND_FIXA:              srcFactor = "u_blendFixA"; break;
			default:                            srcFactor = "u_blendFixA"; break;
			}
			switch (replaceBlendFuncB) {
			case GE_DSTBLEND_SRCCOLOR:          dstFactor = "v.rgb"; break;
			case GE_DSTBLEND_INVSRCCOLOR:       dstFactor = "(splat3(1.0) - v.rgb)"; break;
			case GE_DSTBLEND_SRCALPHA:          dstFactor = "v.aaa"; break;
			case GE_DSTBLEND_INVSRCALPHA:       dstFactor = "(splat3(1.0) - v.aaa)"; break;
			case GE_DSTBLEND_DSTALPHA:          dstFactor = "destColor.aaa"; break;
			case GE_DSTBLEND_INVDSTALPHA:       dstFactor = "(splat3(1.0) - destColor.aaa)"; break;
			case GE_DSTBLEND_DOUBLESRCALPHA:    dstFactor = "v.aaa * 2.0"; break;
			case GE_DSTBLEND_DOUBLEINVSRCALPHA: dstFactor = "(splat3(1.0) - v.aaa * 2.0)"; break;
			case GE_DSTBLEND_DOUBLEDSTALPHA:    dstFactor = "destColor.aaa * 2.0"; break;
			case GE_DSTBLEND_DOUBLEINVDSTALPHA: dstFactor = "(splat3(1.0) - destColor.aaa * 2.0)"; break;
			case GE_DSTBLEND_FIXB:              dstFactor = "u_blendFixB"; break;
			default:                            dstFactor = "u_blendFixB"; break;
			}

			if (roundDelta) {
				// How much of the framebuffer the hardware blend carries through (see roundDelta below): what the GE's
				// blend multiplies the dst by, as far as that's linear in it.
				switch (replaceBlendEq) {
				case GE_BLENDMODE_MUL_AND_ADD:
				case GE_BLENDMODE_MUL_AND_SUBTRACT_REVERSE:
					WRITE(p, "  vec3 roundCarry = clamp(%s, 0.0, 1.0);\n", dstFactor);
					break;
				case GE_BLENDMODE_MUL_AND_SUBTRACT:
					WRITE(p, "  vec3 roundCarry = vec3(0.0, 0.0, 0.0);\n");
					break;
				default:
					WRITE(p, "  vec3 roundCarry = vec3(1.0, 1.0, 1.0);\n");
					break;
				}
			}
			// Rounded to 16 bits like the PSP (not smoothly), the blend has to be the GE's own integer math too: each
			// product of a color and a factor is floor((2c+1)(2f+1)/1024), and the color going in is truncated
			// (its bilinear filter truncates, see the software Sampler). Done in float, each blend comes out about
			// half a level brighter, which the rounding after it then often keeps. A glow blurred over a dozen
			// passes, with color doubling between them, kept spreading where the PSP's faded out: Syphon Filter:
			// Logan's Shadow's bloom around a lit face grew well past the face.
			if (geExactBlend) {
				const char *prec = gstate_c.Use(GPU_USE_FULL_PRECISION_IN_FRAGMENT) ? "highp" : "mediump";
				WRITE(p, "  %s vec3 srcF = floor((%s) * 255.0 + 0.5);\n", prec, srcFactor);
				WRITE(p, "  %s vec3 dstF = floor((%s) * 255.0 + 0.5);\n", prec, dstFactor);
				WRITE(p, "  %s vec3 src8 = floor(clamp(v.rgb, 0.0, 1.0) * 255.0 + 0.01);\n", prec);
				WRITE(p, "  %s vec3 dst8 = floor(clamp(destColor.rgb, 0.0, 1.0) * 255.0 + 0.5);\n", prec);
				// Factors below zero (the doubled inverses) subtract their term.
				WRITE(p, "  %s vec3 srcT = sign(srcF) * floor((src8 * 2.0 + 1.0) * (abs(srcF) * 2.0 + 1.0) / 1024.0);\n", prec);
				WRITE(p, "  %s vec3 dstT = sign(dstF) * floor((dst8 * 2.0 + 1.0) * (abs(dstF) * 2.0 + 1.0) / 1024.0);\n", prec);
				switch (replaceBlendEq) {
				case GE_BLENDMODE_MUL_AND_ADD: WRITE(p, "  v.rgb = (srcT + dstT) / 255.0;\n"); break;
				case GE_BLENDMODE_MUL_AND_SUBTRACT: WRITE(p, "  v.rgb = (srcT - dstT) / 255.0;\n"); break;
				case GE_BLENDMODE_MUL_AND_SUBTRACT_REVERSE: WRITE(p, "  v.rgb = (dstT - srcT) / 255.0;\n"); break;
				case GE_BLENDMODE_MIN: WRITE(p, "  v.rgb = min(src8, dst8) / 255.0;\n"); break;
				case GE_BLENDMODE_MAX: WRITE(p, "  v.rgb = max(src8, dst8) / 255.0;\n"); break;
				case GE_BLENDMODE_ABSDIFF: WRITE(p, "  v.rgb = abs(src8 - dst8) / 255.0;\n"); break;
				default:
					*errorString = StringFromFormat("Bad replace blend eq: %d", (int)replaceBlendEq);
					return false;
				}
			} else switch (replaceBlendEq) {
			case GE_BLENDMODE_MUL_AND_ADD:
				WRITE(p, "  v.rgb = v.rgb * %s + destColor.rgb * %s;\n", srcFactor, dstFactor);
				break;
			case GE_BLENDMODE_MUL_AND_SUBTRACT:
				WRITE(p, "  v.rgb = v.rgb * %s - destColor.rgb * %s;\n", srcFactor, dstFactor);
				break;
			case GE_BLENDMODE_MUL_AND_SUBTRACT_REVERSE:
				WRITE(p, "  v.rgb = destColor.rgb * %s - v.rgb * %s;\n", dstFactor, srcFactor);
				break;
			case GE_BLENDMODE_MIN:
				WRITE(p, "  v.rgb = min(v.rgb, destColor.rgb);\n");
				break;
			case GE_BLENDMODE_MAX:
				WRITE(p, "  v.rgb = max(v.rgb, destColor.rgb);\n");
				break;
			case GE_BLENDMODE_ABSDIFF:
				WRITE(p, "  v.rgb = abs(v.rgb - destColor.rgb);\n");
				break;
			default:
				*errorString = StringFromFormat("Bad replace blend eq: %d", (int)replaceBlendEq);
				return false;
			}
		}

		if (replaceBlend == REPLACE_BLEND_2X_ALPHA || replaceBlend == REPLACE_BLEND_PRE_SRC_2X_ALPHA) {
			WRITE(p, "  v.a *= 2.0;\n");
		}

		// A 16-bit render target (an effect buffer, or any with "16-bit color rounding"): the PSP keeps the top bits
		// of each channel, so what's built over several passes loses its small channels (Syphon Filter: Logan's
		// Shadow's red night vision stays red, its scene isn't washed out). Read back, they're expanded like the
		// PSP's 16-bit colors are everywhere else.
		if (roundDelta) {
			WRITE(p, "  vec3 roundBlended = v.rgb;\n");
		}
		if (effect16Bit != EFFECT_16BIT_OFF) {
			const char *step = "vec3(8.0, 8.0, 8.0)";
			const char *spread = "vec3(4.0, 4.0, 4.0)";
			if (effect16Bit == EFFECT_16BIT_565) {
				step = "vec3(8.0, 4.0, 8.0)";
				spread = "vec3(4.0, 16.0, 4.0)";
			} else if (effect16Bit == EFFECT_16BIT_4444) {
				step = "vec3(16.0, 16.0, 16.0)";
				spread = "vec3(1.0, 1.0, 1.0)";
			}
			WRITE(p, "  {\n");
			if (gstate_c.Use(GPU_USE_SMOOTH_16BIT_COLOR)) {
				// Smooth: no rounding, so no banding, just what it takes off on average. Dropping the low bits loses
				// (step - 1) / 2 on average (less the dither's average), and expanding the result back gives the top
				// of the range back: 255 stays 255. So the color is mapped from [loss, 255] to [0, 255].
				WRITE(p, "    vec3 loss = (%s - 1.0) * 0.5;\n", step);
				if (effect16BitDither) {
					WRITE(p, "    loss -= float(int(u_ditherLo)) / 16.0;\n");
				}
				if (replaceBlend == REPLACE_BLEND_READ_FRAMEBUFFER) {
					// Rounding what's already stored doesn't change it, so a blend loses only as far as it changes the
					// color: a mostly transparent quad (smoke) would otherwise darken all of its rectangle.
					WRITE(p, "    loss *= clamp(abs(v.rgb - destColor.rgb) * 255.0 / %s, 0.0, 1.0);\n", step);
				}
				WRITE(p, "    vec3 color8 = clamp(v.rgb, 0.0, 1.0) * 255.0;\n");
				WRITE(p, "    v.rgb = clamp((color8 - loss) / (255.0 - loss), 0.0, 1.0);\n");
				WRITE(p, "  }\n");
			} else {
				WRITE(p, "    vec3 color8 = floor(clamp(v.rgb, 0.0, 1.0) * 255.0 + 0.001);\n");
				if (effect16BitDither) {
					// The PSP adds the game's dither matrix before it drops the low bits. Here it's laid over the rendered
					// pixels rather than the PSP's, which keeps it fine at higher resolutions: the bands the rounding would
					// leave become a pattern that mostly averages out, like on the PSP's own screen. "Dither at PSP
					// resolution" lays it over the PSP's pixels instead (GetDitherScale()), and blends the four nearest
					// PSP pixels' results bilinearly, the way the PSP's image looks stretched to the screen: hard blocks
					// of the pattern were much harsher than that.
					const char *ditherScale = compat.shaderLanguage == GLSL_VULKAN || compat.shaderLanguage == HLSL_D3D11 ? "u_vpOffset.w" : "u_ditherScale";
					WRITE(p, "    vec3 rounded = vec3(0.0, 0.0, 0.0);\n");
					WRITE(p, "    vec2 ditherPos = gl_FragCoord.xy / %s - 0.5;\n", ditherScale);
					WRITE(p, "    vec2 ditherBase = floor(ditherPos);\n");
					WRITE(p, "    vec2 ditherFrac = %s > 1.0 ? ditherPos - ditherBase : vec2(0.0, 0.0);\n", ditherScale);
					WRITE(p, "    if (%s <= 1.0) ditherBase = floor(gl_FragCoord.xy);\n", ditherScale);
					WRITE(p, "    for (int k = 0; k < 4; k++) {\n");
					WRITE(p, "      int dx = k & 1;\n");
					WRITE(p, "      int dy = k >> 1;\n");
					WRITE(p, "      float w = (dx == 1 ? ditherFrac.x : 1.0 - ditherFrac.x) * (dy == 1 ? ditherFrac.y : 1.0 - ditherFrac.y);\n");
					WRITE(p, "      if (w <= 0.0) continue;\n");
					WRITE(p, "      uint ditherIndex = uint(((int(ditherBase.y) + dy) & 3) * 4 + ((int(ditherBase.x) + dx) & 3));\n");
					WRITE(p, "      uint ditherWord = ditherIndex < 8u ? u_ditherLo : u_ditherHi;\n");
					WRITE(p, "      int ditherRaw = int((ditherWord >> ((ditherIndex & 7u) * 4u)) & 15u);\n");
					WRITE(p, "      vec3 dithered = clamp(color8 + float(ditherRaw >= 8 ? ditherRaw - 16 : ditherRaw), 0.0, 255.0);\n");
					WRITE(p, "      vec3 top = floor(dithered / %s);\n", step);
					WRITE(p, "      rounded += (top * %s + floor(top / %s)) * w;\n", step, spread);
					WRITE(p, "    }\n");
					WRITE(p, "    v.rgb = rounded / 255.0;\n");
				} else {
					WRITE(p, "    vec3 top = floor(color8 / %s);\n", step);
					WRITE(p, "    v.rgb = (top * %s + floor(top / %s)) / 255.0;\n", step, spread);
				}
				WRITE(p, "  }\n");
			}
		}
	}

	char replacedAlpha[64] = "0.0";
	if (stencilToAlpha != REPLACE_ALPHA_NO) {
		switch (replaceAlphaWithStencilType) {
		case STENCIL_VALUE_UNIFORM:
			truncate_cpy(replacedAlpha, "u_stencilReplaceValue");
			break;

		case STENCIL_VALUE_ZERO:
			truncate_cpy(replacedAlpha, "0.0");
			break;

		case STENCIL_VALUE_ONE:
		case STENCIL_VALUE_INVERT:
			// In invert, we subtract by one, but we want to output one here.
			truncate_cpy(replacedAlpha, "1.0");
			break;

		case STENCIL_VALUE_INCR_4BIT:
		case STENCIL_VALUE_DECR_4BIT:
			// We're adding/subtracting, just by the smallest value in 4-bit.
			// We have to set the blend mode to match elsewhere.
			snprintf(replacedAlpha, sizeof(replacedAlpha), "%f", 1.0 / 15.0);
			break;

		case STENCIL_VALUE_INCR_8BIT:
		case STENCIL_VALUE_DECR_8BIT:
			// We're adding/subtracting, just by the smallest value in 8-bit.
			// We have to set the blend mode to match elsewhere.
			snprintf(replacedAlpha, sizeof(replacedAlpha), "%f", 1.0 / 255.0);
			break;

		case STENCIL_VALUE_KEEP:
			// Do nothing. We'll mask out the alpha using color mask (could also be done with a blend mode).
			break;
		}
	}

	// With EXT_shader_framebuffer_fetch, fragColor0 is inout. Adreno 506 (driver V@145) reads it back wrong once
	// the shader has written it (packing it for the write mask came out black), so build the color in a local.
	const char *fragColor0 = compat.fragColor0;
	if (fetchFramebuffer && compat.lastFragData && !strcmp(compat.lastFragData, fragColor0)) {
		WRITE(p, "  vec4 outColor0;\n");
		fragColor0 = "outColor0";
	}

	if (roundDelta) {
		// The rounded blend against the shared copy, as an addition to the framebuffer scaled by the blend's dst factor
		// (ONE, SRC1_COLOR): what it adds over the copy times that factor, and where that's below zero the factor
		// lowered by it. Exact where the framebuffer is still what was copied. Where draws sharing the copy overlap,
		// the hardware blend still carries the one under through like the GE's does, so only the rounding is off,
		// not the whole blend (a puff of smoke over another one sharing its copy came out lighter, its edges hard).
		// Where the blend leaves the color as it was (a transparent texel), nothing: the copy may not be on the 16-bit
		// grid where draws sharing it stacked, and rounding it there drew each quad's whole rectangle.
		WRITE(p, "  vec3 roundSame = abs(roundBlended - destColor.rgb);\n");
		WRITE(p, "  if (max(max(roundSame.r, roundSame.g), roundSame.b) < 0.5 / 255.0) discard;\n");
		// The factor goes out in 8 bits (some GPUs keep no more of it), and what's added makes up for that: below
		// zero, it's the blend's ratio to the copy, rounded down.
		WRITE(p, "  vec3 roundScale = floor(clamp(roundCarry, 0.0, 1.0) * 255.0 + 0.5) / 255.0;\n");
		WRITE(p, "  vec3 roundRatio = floor(clamp(v.rgb / max(destColor.rgb, vec3(0.5 / 255.0, 0.5 / 255.0, 0.5 / 255.0)), 0.0, 1.0) * 255.0) / 255.0;\n");
		WRITE(p, "  roundScale = mix(roundRatio, roundScale, step(roundScale * destColor.rgb, v.rgb));\n");
		WRITE(p, "  v.rgb = max(v.rgb - roundScale * destColor.rgb, vec3(0.0, 0.0, 0.0));\n");
	}

	switch (stencilToAlpha) {
	case REPLACE_ALPHA_DUALSOURCE:
		WRITE(p, "  %s = vec4(v.rgb, %s);\n", fragColor0, replacedAlpha);
		WRITE(p, "  %s = vec4(0.0, 0.0, 0.0, v.a);\n", compat.fragColor1);
		break;

	case REPLACE_ALPHA_YES:
		WRITE(p, "  %s = vec4(v.rgb, %s);\n", fragColor0, replacedAlpha);
		break;

	case REPLACE_ALPHA_NO:
		WRITE(p, "  %s = v;\n", fragColor0);
		break;

	default:
		*errorString = "Bad stencil-to-alpha type, corrupt ID?";
		return false;
	}

	if (roundDelta) {
		WRITE(p, "  %s = vec4(roundScale, 1.0);\n", compat.fragColor1);
	}

	switch (simulateLogicOpType) {
	case LOGICOPTYPE_ROUND_DELTA:
		break;
	case LOGICOPTYPE_ONE:
		WRITE(p, "  %s.rgb = splat3(1.0);\n", fragColor0);
		break;
	case LOGICOPTYPE_INVERT:
		WRITE(p, "  %s.rgb = splat3(1.0) - %s.rgb;\n", fragColor0, fragColor0);
		break;
	case LOGICOPTYPE_NORMAL:
		break;

	default:
		*errorString = "Bad logic op type, corrupt ID?";
		return false;
	}

	// Final color computed - apply logic ops and bitwise color write mask, through shader blending, if specified.
	if (colorWriteMask || replaceLogicOp) {
		WRITE(p, "  highp uint v32 = packUnorm4x8%s(%s);\n", packSuffix, fragColor0);
		WRITE(p, "  highp uint d32 = packUnorm4x8%s(destColor);\n", packSuffix);

		// v32 is both the "s" to the logical operation, and the value that we'll merge to the destination with masking later.
		// d32 is the "d" to the logical operation.
		// NOTE: Alpha of v32 needs to be preserved. Same equations as in the software renderer.
		switch (replaceLogicOpType) {
		case GE_LOGIC_CLEAR:         p.C("  v32 &= 0xFF000000u;\n"); break;
		case GE_LOGIC_AND:           p.C("  v32 = v32 & (d32 | 0xFF000000u);\n"); break;
		case GE_LOGIC_AND_REVERSE:   p.C("  v32 = v32 & (~d32 | 0xFF000000u);\n"); break;
		case GE_LOGIC_COPY: break;  // source to dest, do nothing. Will be set to this, if not used.
		case GE_LOGIC_AND_INVERTED:  p.C("  v32 = (~v32 & (d32 & 0x00FFFFFFu)) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_NOOP:          p.C("  v32 = (d32 & 0x00FFFFFFu) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_XOR:           p.C("  v32 = v32 ^ (d32 & 0x00FFFFFFu);\n"); break;
		case GE_LOGIC_OR:            p.C("  v32 = v32 | (d32 & 0x00FFFFFFu);\n"); break;
		case GE_LOGIC_NOR:           p.C("  v32 = (~(v32 | d32) & 0x00FFFFFFu) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_EQUIV:         p.C("  v32 = (~(v32 ^ d32) & 0x00FFFFFFu) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_INVERTED:      p.C("  v32 = (~d32 & 0x00FFFFFFu) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_OR_REVERSE:    p.C("  v32 = v32 | (~d32 & 0x00FFFFFFu);\n"); break;
		case GE_LOGIC_COPY_INVERTED: p.C("  v32 = (~v32 & 0x00FFFFFFu) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_OR_INVERTED:   p.C("  v32 = ((~v32 | d32) & 0x00FFFFFFu) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_NAND:          p.C("  v32 = (~(v32 & d32) & 0x00FFFFFFu) | (v32 & 0xFF000000u);\n"); break;
		case GE_LOGIC_SET:           p.C("  v32 |= 0x00FFFFFFu;\n"); break;
		}

		// Note that the mask has already been flipped to the PC way - 1 means write.
		if (colorWriteMask) {
			if (stencilToAlpha != REPLACE_ALPHA_NO)
				WRITE(p, "  v32 = (v32 & u_colorWriteMask) | (d32 & ~u_colorWriteMask);\n");
			else
				WRITE(p, "  v32 = (v32 & u_colorWriteMask & 0x00FFFFFFu) | (d32 & (~u_colorWriteMask | 0xFF000000u));\n");
		}
		WRITE(p, "  %s = unpackUnorm4x8%s(v32);\n", fragColor0, packSuffix);
	}

	if (blueToAlpha) {
		WRITE(p, "  %s = vec4(0.0, 0.0, 0.0, %s.z);  // blue to alpha\n", fragColor0, fragColor0);
	}
	if (fragColor0 != compat.fragColor0) {
		WRITE(p, "  %s = %s;\n", compat.fragColor0, fragColor0);
	}

	if (fsDepthClamp || fsMinmaxDiscard) {
		WRITE(p, "  highp float projZ = v_zw.x / v_zw.y;\n");
	}

	if (fsMinmaxDiscard) {
		// See the vertex shader generator for the explanation for this - and don't forget to update both
		// places if you change this.
		WRITE(p, "  float clipZNear = floor(projZ * 0.5 + 0.5) * 2.0;\n");
		WRITE(p, "  float clipZFar = floor(projZ * 0.5) * 2.0;\n");
		WRITE(p, "  if (u_minZmaxZ.x > 0.0 && clipZNear < u_minZmaxZ.x) DISCARD;\n");
		WRITE(p, "  if (u_minZmaxZ.y < 65535.0 && clipZFar > u_minZmaxZ.y) DISCARD;\n");
	}

	if (writeDepth) {
		if (gstate_c.Use(GPU_ROUND_FRAGMENT_DEPTH_TO_16BIT)) {
			if (fsDepthClamp) {
				WRITE(p, "  gl_FragDepth = clamp(floor(projZ), 0.0, 65535.0) / 65535.0;\n");
			} else {
				// gl_FragCoord.z is the PSP's Z / 65536. Flat draws land exactly on an integer Z, so floor with some
				// room for float error, which differs with W (Patlabor's HUD redraws an icon with GEQUAL). Then store
				// Z / 65535 like clears and the clamp path above.
				WRITE(p, "  gl_FragDepth = floor(gl_FragCoord.z * 65536.0 + 0.01) / 65535.0;\n");
			}
		} else if (fsDepthClamp) {
			// What the vertex shader's Z / 65536 gives with hardware depth clamp.
			WRITE(p, "  gl_FragDepth = clamp(projZ * (1.0 / 65536.0), 0.0, 1.0);\n");
		}
	} else if (useDiscardStencilBugWorkaround) {
		// Adreno and some Mali drivers apply early frag tests even with discard in the shader,
		// when only stencil is used. The exact situation seems to vary by driver.
		// Writing depth prevents the bug for both vendors, even with depth_unchanged specified.
		// This doesn't make a ton of sense, but empirically does work.
		WRITE(p, "  gl_FragDepth = gl_FragCoord.z;\n");
	}

	if (shaderDepthEqual) {
		// The other half of the EQUAL test, which the hardware does as GEQUAL: what's in front of the depth fails.
		// With some slack, far less than a step of the PSP's 16-bit Z.
		WRITE(p, "  if (%s > texelFetch(depthCopy, ivec3(ivec2(gl_FragCoord.xy), 0), 0).x + (0.125 / 65536.0)) DISCARD;\n",
			writeDepth ? "gl_FragDepth" : "gl_FragCoord.z");
	}

	if (compat.shaderLanguage == HLSL_D3D11) {
		if (writeDepth) {
			WRITE(p, "  outfragment.depth = gl_FragDepth;\n");
		}
		WRITE(p, "  return outfragment;\n");
	}

	WRITE(p, "}\n");

	return true;
}

