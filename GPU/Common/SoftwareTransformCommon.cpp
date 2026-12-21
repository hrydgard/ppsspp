// Copyright (c) 2013- PPSSPP Project.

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

#include <algorithm>
#include <cmath>
#include <vector>

#include "Common/CPUDetect.h"
#include "Common/Math/math_util.h"
#include "Common/GPU/OpenGL/GLFeatures.h"
#include "Common/Math/CrossSIMD.h"
#include "Core/Config.h"
#include "Core/System.h"
#include "GPU/GPUState.h"
#include "GPU/Math3D.h"
#include "GPU/GPUDefinitions.h"
#include "GPU/GPUStateSIMDUtil.h"
#include "GPU/Common/FramebufferManagerCommon.h"
#include "GPU/Common/GPUStateUtils.h"
#include "GPU/Common/SoftwareTransformCommon.h"
#include "GPU/Common/ShaderUniforms.h"
#include "GPU/Common/TransformCommon.h"
#include "GPU/Common/VertexDecoderCommon.h"
#include "GPU/Common/VertexReader.h"
#include "GPU/Common/DrawEngineCommon.h"
#include "GPU/Software/Clipper.h"
#include "GPU/Software/GEMath.h"

static bool ExpandRectangles(int vertexCount, int &numDecodedVerts, int vertsSize, u16 *&inds, int indsSize, const TransformedVertex *transformed, TransformedVertex *transformedExpanded, int *drawIndexCount, bool throughmode, bool *pixelMappedExactly);

// TransformedVertex::texclamp for vertices that aren't clamped. Within mediump's range.
static inline void SetNoTexClamp(float texclamp[4]) {
	texclamp[0] = -16000.0f;
	texclamp[1] = -16000.0f;
	texclamp[2] = 16000.0f;
	texclamp[3] = 16000.0f;
}
static void ThroughTrianglesTexClamp(TransformedVertex *verts, int numVerts, const u16 *inds, int indexCount);
static void SnapTrianglesToPixels(TransformedVertex *verts, int numVerts, const u16 *inds, int indexCount, float offX, float offY, bool sameW);
static bool ExpandLines(int vertexCount, int &numDecodedVerts, int vertsSize, u16 *&inds, int indsSize, const TransformedVertex *transformed, TransformedVertex *transformedExpanded, int *drawIndexCount, bool throughmode);
static bool ExpandPoints(int vertexCount, int &maxIndex, int vertsSize, u16 *&inds, int indsSize, const TransformedVertex *transformed, TransformedVertex *transformedExpanded, int *drawIndexCount, bool throughmode, float pointScale);
static SoftwareTransformAction ProjectClipAndExpand(SoftwareTransformParams &params, int prim, int vertexCount, u32 vertType, u16 *&inds, int indsSize, int numDecodedVerts, int vertsSize, SoftwareTransformResult *result);

// This is the software transform pipeline, which is necessary for supporting RECT
// primitives correctly without geometry shaders, and may be easier to use for
// debugging than the hardware transform pipeline.

// Additionally, it performs some culling, clipping and clamping which it can do more accurately than the normal
// hardware pipeline can.

// There's code here that simply expands transformed RECTANGLES into plain triangles, additionally LINEs and POINTs get expanded
// to produce more PSP-like behavior.

// We're gonna have to keep software transforming RECTANGLES, unless we use a geom shader which we can't on OpenGL ES 2.0.

// The verts are in the order:  BR BL TL TR
// 2   3       3   2        0   3          2   1
//        to           to            or
// 1   0       0   1        1   2          3   0

// Note: 0 is BR and 2 is TL.

// The PSP has a funky mechanism where the UV direction of screen-space rectangles is decided by the relative positioning
// of the two corners defining the rectangle. This all boils down to a simple swap of the UVs of the two middle vertices,
// after a check.
static void RotateUV(TransformedVertex v[4]) {
	const float x1 = v[2].x;
	const float x2 = v[0].x;
	const float y1 = v[2].y;
	const float y2 = v[0].y;
	if ((x1 < x2 && y1 > y2) || (x1 > x2 && y1 < y2)) {
		float tempu = v[1].u;
		float tempv = v[1].v;
		v[1].u = v[3].u;
		v[1].v = v[3].v;
		v[3].u = tempu;
		v[3].v = tempv;
	}
}

static bool ShouldApplySpriteBorderFix(const GEState &gstate) {
	return gstate.isMagnifyFilteringEnabled() && gstate.isAlphaBlendEnabled() && gstate.getBlendFuncA() != GE_SRCBLEND_FIXA && gstate.isTextureAlphaUsed();
}

// Clears on the PSP are best done by drawing a series of vertical strips
// in clear mode. This tries to detect that.
static bool IsReallyAClear(const TransformedVertex *transformed, int numVerts, float x2, float y2) {
	if (transformed[0].x < 0.0f || transformed[0].y < 0.0f || transformed[0].x > 0.5f || transformed[0].y > 0.5f)
		return false;

	const float originY = transformed[0].y;

	// Color and Z are decided by the second vertex, so only need to check those for matching color.
	const u32 matchcolor = transformed[1].color0_32;
	const float matchz = transformed[1].z;

	for (int i = 1; i < numVerts; i++) {
		if ((i & 1) == 0) {
			// Top left of a rectangle
			if (transformed[i].y != originY)
				return false;
			float gap = fabsf(transformed[i].x - transformed[i - 1].x);  // Should probably do some smarter check.
			if (i > 0 && gap > 0.0625)
				return false;
		} else {
			if (transformed[i].color0_32 != matchcolor || transformed[i].z != matchz)
				return false;
			// Bottom right
			if (transformed[i].y < y2)
				return false;
			if (transformed[i].x <= transformed[i - 1].x)
				return false;
		}
	}

	// The last vertical strip often extends outside the drawing area so we don't want an equality check.
	// But make sure it at least fully covers it.
	if (transformed[numVerts - 1].x < x2) {
		return false;
	}

	return true;
}

// At the end, this calls ProjectClipAndExpand which will expand rectangles as necessary, or apply culling.
// Whether a through-mode sprite's u plane falls just short on the GE (GESpriteUPlaneExact), so a pixel center
// exactly on a texel edge reads the texel before. u in texels.
static bool SpriteUPlaneShort(const TransformedVertex &a, const TransformedVertex &b, double texW) {
	// A sprite drawn bottom left to top right (or the reverse) swaps its UV axes.
	if ((a.x < b.x) != (a.y < b.y))
		return false;
	const TransformedVertex &left = a.x <= b.x ? a : b;
	const TransformedVertex &right = a.x <= b.x ? b : a;
	const int64_t top = (int64_t)(std::min(a.y, b.y) * 16.0f), bottom = (int64_t)(std::max(a.y, b.y) * 16.0f);
	return !GESpriteUPlaneExact((int64_t)(left.x * 16.0f), top, (int64_t)(right.x * 16.0f), bottom, left.u / texW, right.u / texW);
}

// For a CLUT8 depal, which byte of each framebuffer pixel a through-mode sprite reads, or -1 if that varies across
// it. It's the same everywhere when u steps by a whole number of pixels per pixel. Worked out like the shader does,
// at a pixel center (u in texels, which are bytes).
static int SpriteDepalByte(const TransformedVertex &a, const TransformedVertex &b, float uNudge, int bytesPerPixel, int xOffset) {
	if ((a.x < b.x) != (a.y < b.y))
		return -1;
	const TransformedVertex &left = a.x <= b.x ? a : b;
	const TransformedVertex &right = a.x <= b.x ? b : a;
	const double width = (double)right.x - (double)left.x;
	if (width <= 0.0)
		return -1;
	const double dudx = ((double)right.u - (double)left.u) / width;
	if (dudx != floor(dudx) || fmod(dudx, (double)bytesPerPixel) != 0.0)
		return -1;
	const double centerX = floor((double)left.x) + 0.5;
	const double u = (double)left.u + (centerX - (double)left.x) * dudx - (double)uNudge;
	const int64_t byte = (int64_t)floor(floor(u * 16.0 + 0.015) / 16.0) + xOffset;
	return (int)(((byte % bytesPerPixel) + bytesPerPixel) % bytesPerPixel);
}

SoftwareTransformAction RunSoftwareTransform(SoftwareTransformParams &params, int prim, u32 vertType, const DecVtxFormat &decVtxFormat, int numDecodedVerts, int vertsSize, int vertexCount, u16 *&inds, int indsSize, SoftwareTransformResult *result) {
	// These primitive are not handled.
	_dbg_assert_(prim != GE_PRIM_KEEP_PREVIOUS && prim != GE_PRIM_TRIANGLE_FAN && prim != GE_PRIM_TRIANGLE_STRIP && prim != GE_PRIM_LINE_STRIP);

	const bool throughmode = (vertType & GE_VTYPE_THROUGH_MASK) != 0;
	const bool lmode = gstate.isUsingSecondaryColor() && gstate.isLightingEnabled();
	// Only ExpandRectangles sets this, for the draw it expands.
	gstate_c.nextDepalLockedByte = 0;

	TransformedVertex *transformed = params.transformed;
	VertexReader reader(params.decoded, decVtxFormat, vertType);
	if (throughmode) {
		const u32 materialAmbientRGBA = gstate.getMaterialAmbientRGBA();
		const bool hasColor = reader.hasColor0();
		const bool hasUV = reader.hasUV();

		float uscale = 1.0f;
		float vscale = 1.0f;
		if (prim != GE_PRIM_RECTANGLES) {
			// For through rectangles, we do this scaling in Expand.
			uscale /= gstate_c.curTextureWidth;
			vscale /= gstate_c.curTextureHeight;
		}

		for (int index = 0; index < numDecodedVerts; index++) {
			// Do not touch the coordinates or the colors. No lighting.
			reader.Goto(index);
			TransformedVertex &vert = transformed[index];
			reader.ReadPosThrough(vert.pos);
			vert.pos_w = 1.0f;

			if (hasColor) {
				vert.color0_32 = reader.ReadColor0_8888();
			} else {
				vert.color0_32 = materialAmbientRGBA;
			}

			if (hasUV) {
				reader.ReadUV(vert.uv);

				vert.u *= uscale;
				vert.v *= vscale;
			} else {
				vert.u = 0.0f;
				vert.v = 0.0f;
			}
			vert.uv_w = 1.0f;
			// Rectangles and triangles get their own below. Points and lines aren't clamped.
			SetNoTexClamp(vert.texclamp);

			// Ignore color1 and fog, never used in throughmode anyway.
			// The w of uv is also never used (hardcoded to 1.0.)
		}

		// Here's the best opportunity to try to detect rectangles used to clear the screen, and
		// replace them with real clears. This can provide a speedup on certain mobile chips.
		//
		// An alternative option is to simply ditch all the verts except the first and last to create a single
		// rectangle out of many. Quite a small optimization though.
		// TODO: This bleeds outside the play area in non-buffered mode. Big deal? Probably not.
		// TODO: Allow creating a depth clear and a color draw.
		bool reallyAClear = false;
		if (numDecodedVerts > 1 && prim == GE_PRIM_RECTANGLES && gstate.isModeClear() && throughmode) {
			int scissorX2 = gstate.getScissorX2() + 1;
			int scissorY2 = gstate.getScissorY2() + 1;
			reallyAClear = IsReallyAClear(transformed, numDecodedVerts, scissorX2, scissorY2);
		}
		if (params.allowClear && reallyAClear && gl_extensions.gpuVendor != GPU_VENDOR_IMGTEC) {
			// If alpha is not allowed to be separate, it must match for both depth/stencil and color.  Vulkan requires this.
			bool alphaMatchesColor = gstate.isClearModeColorMask() == gstate.isClearModeAlphaMask();
			bool depthMatchesStencil = gstate.isClearModeAlphaMask() == gstate.isClearModeDepthMask();
			bool matchingComponents = params.allowSeparateAlphaClear || (alphaMatchesColor && depthMatchesStencil);
			bool stencilNotMasked = !gstate.isClearModeAlphaMask() || gstate.getStencilWriteMask() == 0x00;
			// The color mask applies to clears too (gpu/stencil/writemask), which a hardware clear can't do.
			bool colorNotMasked = !gstate.isClearModeColorMask() || (gstate.pmskc & 0xFFFFFF) == 0;
			if (matchingComponents && stencilNotMasked && colorNotMasked) {
				float depth = std::clamp(transformed[1].z, 0.0f, 65535.0f) / 65535.0f;
				// Non-zero depth clears are unusual, but some drivers don't match drawn depth values to cleared values.
				// Games sometimes expect exact matches (see #12626, for example) for equal comparisons.
				if (!(params.everUsedEqualDepth && gstate.isClearModeDepthMask() && depth > 0.0f && depth < 1.0f)) {
					result->color = transformed[1].color0_32;
					result->depth = depth;
					gpuStats.perFrame.numClears++;
					return SW_CLEAR;
				}
			}
		}
	} else {
		Lighter lighter(vertType);
		float fogVal[2];
		UpdateFogCoef(gstate, fogVal);
		const float fog_end = fogVal[0];
		const float fog_slope = fogVal[1];

		const int texW = gstate.getTextureWidth(0);
		const int texH = gstate.getTextureHeight(0);
		const float widthFactor = (float)texW / (float)gstate_c.curTextureWidth;
		const float heightFactor = (float)texH / (float)gstate_c.curTextureHeight;

		const Vec4f materialAmbientRGBA = Vec4f::FromRGBA(gstate.getMaterialAmbientRGBA());

		// A rectangle's depth is flat, so when it's right at a depth range limit, rounding can drop or keep
		// all of it (Mana Khemia 2 draws a background at screen Z 1 with minz 1, and we computed 0).
		// There, check the depth the GE would compute, and if it disagrees about the range, use it.
		// Otherwise keep ours, which matches the hardware-transformed draws the rectangle might be tested against.
		const int minZ = gstate.getDepthRangeMin();
		const int maxZ = gstate.getDepthRangeMax();
		const bool checkGEDepth = prim == GE_PRIM_RECTANGLES && (minZ > 0 || maxZ < 65535);
		// Like the clip planes in the vertex shader.
		auto inDepthRange = [=](float z) {
			if (minZ > 0 && floorf(z * 0.5f + 0.5f) * 2.0f < minZ)
				return false;
			if (maxZ < 65535 && floorf(z * 0.5f) * 2.0f > maxZ)
				return false;
			return true;
		};
		const float zScale = gstate.getViewportZScale();
		const float zCenter = gstate.getViewportZCenter();
		float projTemp[16];
		const float *projMatrix = GetRenderProjMatrix(projTemp);
		float viewTemp[12];
		const float *viewMatrix = GetRenderViewMatrix(viewTemp);
		float geMatrix[16];
		if (checkGEDepth) {
			float world[16], view[16], worldView[16];
			ConvertMatrix4x3To4x4(world, gstate.worldMatrix);
			ConvertMatrix4x3To4x4(view, gstate.viewMatrix);
			GECombineMatrices(worldView, world, view);
			GECombineMatrices(geMatrix, worldView, gstate.projMatrix);
		}

		// Okay, need to actually perform the full transform.
		for (int index = 0; index < numDecodedVerts; index++) {
			reader.Goto(index);

			float v[3] = {0, 0, 0};
			Vec4f c0 = Vec4f(1, 1, 1, 1);
			Vec4f c1 = Vec4f(0, 0, 0, 0);
			float uv[3] = {0, 0, 1};
			float fogCoef = 1.0f;

			float out[3];
			float pos[3];
			Vec3f normal(0, 0, 1);
			Vec3f worldnormal(0, 0, 1);
			reader.ReadPosNonThrough(pos);

			float ruv[2];
			if (reader.hasUV())
				reader.ReadUV(ruv);
			else {
				ruv[0] = 0.0f;
				ruv[1] = 0.0f;
			}

			Vec4f unlitColor;
			if (reader.hasColor0())
				reader.ReadColor0(unlitColor.AsArray());
			else
				unlitColor = materialAmbientRGBA;
			if (reader.hasNormal())
				reader.ReadNrm(normal.AsArray());

			Vec3ByMatrix43(out, pos, gstate.worldMatrix);
			if (reader.hasNormal()) {
				if (gstate.areNormalsReversed()) {
					normal = -normal;
				}
				Norm3ByMatrix43(worldnormal.AsArray(), normal.AsArray(), gstate.worldMatrix);
				worldnormal = worldnormal.NormalizedOr001(cpu_info.bSSE4_1);
			}

			// Perform lighting here if enabled.
			if (gstate.isLightingEnabled()) {
				float litColor0[4];
				float litColor1[4];
				lighter.Light(litColor0, litColor1, unlitColor.AsArray(), out, worldnormal);

				// Don't ignore gstate.lmode - we should send two colors in that case
				for (int j = 0; j < 4; j++) {
					c0[j] = litColor0[j];
				}
				if (lmode) {
					// Separate colors
					for (int j = 0; j < 4; j++) {
						c1[j] = litColor1[j];
					}
				} else {
					// Summed color into c0 (will clamp in ToRGBA().)
					for (int j = 0; j < 4; j++) {
						c0[j] += litColor1[j];
					}
				}
			} else {
				for (int j = 0; j < 4; j++) {
					c0[j] = unlitColor[j];
				}
				if (lmode) {
					// c1 is already 0.
				}
			}

			// Perform texture coordinate generation after the transform and lighting - one style of UV depends on lights.
			switch (gstate.getUVGenMode()) {
			case GE_TEXMAP_TEXTURE_COORDS:	// UV mapping
			case GE_TEXMAP_UNKNOWN: // Seen in Riviera.  Unsure of meaning, but this works.
				// We always prescale in the vertex decoder now.
				uv[0] = ruv[0];
				uv[1] = ruv[1];
				uv[2] = 1.0f;
				break;

			case GE_TEXMAP_TEXTURE_MATRIX:
				{
					// Projection mapping
					Vec3f source(0.0f, 0.0f, 1.0f);
					switch (gstate.getUVProjMode())	{
					case GE_PROJMAP_POSITION: // Use model space XYZ as source
						source = pos;
						break;

					case GE_PROJMAP_UV: // Use unscaled UV as source
						source = Vec3f(ruv[0], ruv[1], 0.0f);
						break;

					case GE_PROJMAP_NORMALIZED_NORMAL: // Use normalized normal as source
						source = normal.Normalized(cpu_info.bSSE4_1);
						break;

					case GE_PROJMAP_NORMAL: // Use non-normalized normal as source!
						source = normal;
						break;
					}

					float uvw[3];
					Vec3ByMatrix43(uvw, &source.x, gstate.tgenMatrix);
					uv[0] = uvw[0];
					uv[1] = uvw[1];
					uv[2] = uvw[2];
				}
				break;

			case GE_TEXMAP_ENVIRONMENT_MAP:
				// Shade mapping - use two light sources to generate U and V.
				{
					// Might not have lighting enabled, so don't use lighter.
					const Vec3f viewDir = PSPViewDirection(gstate.viewMatrix);
					const Vec3f worldpos(out[0], out[1], out[2]);
					uv[0] = PSPShadeMapCoord(gstate.getUVLS0(), worldpos, worldnormal, viewDir);
					uv[1] = PSPShadeMapCoord(gstate.getUVLS1(), worldpos, worldnormal, viewDir);
					uv[2] = 1.0f;
				}
				break;
			default:
				break;
			}

			uv[0] = uv[0] * widthFactor;
			uv[1] = uv[1] * heightFactor;

			// Transform the coord by the view matrix.
			Vec3ByMatrix43(v, out, viewMatrix);
			fogCoef = (v[2] + fog_end) * fog_slope;

			// Then transform by the projection.
			Vec3ByMatrix44(transformed[index].pos, v, projMatrix);
			if (checkGEDepth) {
				TransformedVertex &t = transformed[index];
				const Vec3f modelPos(pos[0], pos[1], pos[2]);
				const float geZ = GEScreenZ(GEClipComponent(modelPos, geMatrix, 2), GEClipComponent(modelPos, geMatrix, 3), zScale, zCenter);
				if (inDepthRange(geZ) != inDepthRange(t.z * zScale / t.pos_w + zCenter)) {
					// Set clip Z so the projection lands on it.
					t.z = (geZ - zCenter) * t.pos_w / zScale;
				}
			}

			transformed[index].fog = fogCoef;
			memcpy(&transformed[index].uv, uv, 3 * sizeof(float));
			transformed[index].color0_32 = c0.ToRGBA();
			transformed[index].color1_32 = c1.ToRGBA();

			// Projection happens later in ProjectClipAndExpand.

			// Vertex depth rounding is done in the shader if enabled, to simulate the 16-bit depth buffer.
		}
	}

	return ProjectClipAndExpand(params, prim, vertexCount, vertType, inds, indsSize, numDecodedVerts, vertsSize, result);
}

// Modifies the vertices in-place. Applies viewport and projection.
// TODO: SIMD.
static void ProjectVertices(const GEState &gstate, TransformedVertex *transformed, int vertexCount) {
#if 0
	Lin::Vec3 vpOffset(gstate.getViewportXCenter(), gstate.getViewportYCenter(), gstate.getViewportZCenter());
	Lin::Vec3 vpScale(gstate.getViewportXScale(), gstate.getViewportYScale(), gstate.getViewportZScale());

	for (int i = 0; i < vertexCount; i++) {
		const float w = transformed[i].pos_w;
		const float recip = 1.0f / w;
		Lin::Vec3 xyz = vpOffset + vpScale.scaledBy(Lin::Vec3(transformed[i].x, transformed[i].y, transformed[i].z)) * recip;
		transformed[i].x = xyz.x;
		transformed[i].y = xyz.y;
		transformed[i].z = xyz.z;
	}
#else
	const Vec4F32 vpOffset = LoadViewportOffsetVec(gstate);
	const Vec4F32 vpScale = LoadViewportScaleVec(gstate);
	// CrossSIMD implementation.
	for (int i = 0; i < vertexCount; i++) {
		Vec4F32 xyzw = Vec4F32::Load(&transformed[i].x);
		Vec4F32 wRecip = Vec4F32::Splat(1.0f / transformed[i].pos_w);
		Vec4F32 projected = (xyzw * vpScale) * wRecip + vpOffset;
		// Now, we need to restore the W value as we'll still need it later.
		projected.WithLane3From(xyzw).Store(&transformed[i].x);
	}
#endif
}

// Helper to check if a vertex is inside the near plane (z >= -w).
// TODO: Should this somehow match the cull plane, which is at -3F8000FF (-1.0 minus an epsilon seemingly derived from a 15-bit mantissa).
inline bool IsInsideNearPlane(const TransformedVertex& v) {
	return v.z >= -v.pos_w;
}

// With the same epsilon as the cull distances in the vertex shader (z/w up to 0x3F8000XX counts as 1.0).
inline bool IsInsideFarPlane(const TransformedVertex& v) {
	return v.z <= v.pos_w + 0.0000304f / v.pos_w;
}

// TODO: Use CrossSIMD, should help.
inline void LerpTransformedVertex(TransformedVertex *dest, TransformedVertex &a, TransformedVertex &b, float t) {
	dest->x = a.x + (b.x - a.x) * t;
	dest->y = a.y + (b.y - a.y) * t;
	dest->z = a.z + (b.z - a.z) * t;
	dest->pos_w = a.pos_w + (b.pos_w - a.pos_w) * t;
	dest->u = a.u + (b.u - a.u) * t;
	dest->v = a.v + (b.v - a.v) * t;
	dest->uv_w = a.uv_w + (b.uv_w - a.uv_w) * t;
	dest->fog = a.fog + (b.fog - a.fog) * t;

	// note: colorBlend is backwards.
	dest->color0_32 = colorBlend(b.color0_32, a.color0_32, t);
	dest->color1_32 = colorBlend(b.color1_32, a.color1_32, t);
}

// Generated by Gemini, and adapted to fit.
static void ClipTrianglesAgainstNearPlane(
	TransformedVertex *transformed, int &transformedCount, int maxTransformed,
	u16 *indicesIn, int numIndicesIn,
	u16 *indicesOut, int &numIndicesOut, int maxIndicesOut, bool reversed, TransformStats *stats
) {
	// Process one triangle (3 indices) at a time
	for (size_t i = 0; i < numIndicesIn; i += 3) {
		const u16 idx0 = indicesIn[i];
		const u16 idx1 = indicesIn[i + 1];
		const u16 idx2 = indicesIn[i + 2];

		TransformedVertex& v0 = transformed[idx0];
		TransformedVertex& v1 = transformed[idx1];
		TransformedVertex& v2 = transformed[idx2];

		bool in0 = IsInsideNearPlane(v0);
		bool in1 = IsInsideNearPlane(v1);
		bool in2 = IsInsideNearPlane(v2);

		bool inFar0 = IsInsideFarPlane(v0);
		bool inFar1 = IsInsideFarPlane(v1);
		bool inFar2 = IsInsideFarPlane(v2);

		int insideCount = (in0 ? 1 : 0) + (in1 ? 1 : 0) + (in2 ? 1 : 0);
		int insideFarCount = (inFar0 ? 1 : 0) + (inFar1 ? 1 : 0) + (inFar2 ? 1 : 0);

		// Case 1: Entirely beyond far plane
		if (insideFarCount == 0) {
			// All are beyond the far plane. Cull.
			stats->culledTrianglesFar++;
			continue;
		}
		// Case 2: Entirely visible
		else if (insideCount == 3) {
			if (numIndicesOut + 3 > maxIndicesOut) {
				continue;
			}
			indicesOut[numIndicesOut++] = idx0;
			indicesOut[numIndicesOut++] = idx1;
			indicesOut[numIndicesOut++] = idx2;
		}
		// Case 3: Entirely clipped / behind near plane
		else if (insideCount == 0) {
			// Cull, no clipping needed.
			stats->culledTrianglesNear++;
			continue;
		}
		// Case 4: Partially clipped
		else {
			// Clipping adds two vertices and up to two triangles. Drop the triangle if they don't fit.
			if (transformedCount + 2 > maxTransformed || numIndicesOut + 6 > maxIndicesOut) {
				continue;
			}
			stats->clippedTriangles++;

			// We need to organize vertices cleanly to calculate intersections.
			// We will create a local polygon array of the inside/outside states.
			u16 triIdx[3] = {idx0, idx1, idx2};
			bool triIn[3] = {in0, in1, in2};

			// Output generated vertex indices for this clipped polygon
			u16 polyIndices[4];
			int polyLength = 0;

			for (int j = 0; j < 3; ++j) {
				int next = j + 1;
				if (next >= 3) next = 0;

				u16 currIdx = triIdx[j];
				u16 nextIdx = triIdx[next];

				// If current vertex is inside, it stays a part of the output polygon
				if (triIn[j]) {
					polyIndices[polyLength++] = currIdx;
				}

				// If we cross the clipping plane line (inside->outside or outside->inside)
				if (triIn[j] != triIn[next]) {
					// Interpolate from the inside vertex, like the GE.
					/* const */ TransformedVertex& a = transformed[triIn[j] ? currIdx : nextIdx];
					/* const */ TransformedVertex& b = transformed[triIn[j] ? nextIdx : currIdx];

					// Find interpolation factor 't' where: z_interpolated = -w_interpolated
					// Lerp formulation:
					// z = a.z + t*(b.z - a.z)
					// w = a.w + t*(b.w - a.w)
					// Set z = -w => a.z + t*(b.z - a.z) = -(a.pos_w + t*(b.pos_w - a.pos_w))
					// Solve for t:
					float denominator = (b.z - a.z) + (b.pos_w - a.pos_w);
					float t = 0.0f;
					if (fabsf(denominator) > 0.000001f) {
						t = (-a.z - a.pos_w) / denominator;
					}
					// Clamp safely due to float precision
					if (t < 0.0f) t = 0.0f;
					if (t > 1.0f) t = 1.0f;

					// Generate new vertex at the intersection point
					TransformedVertex newVertex;
					LerpTransformedVertex(&newVertex, const_cast<TransformedVertex&>(a), const_cast<TransformedVertex&>(b), t);

					// Force exact intersection to eliminate precision creeping down the pipeline
					newVertex.z = -newVertex.pos_w;

					// These can be used for debugging.
					// newVertex.color0_32 = 0xFFFF00FF;
					// a.color0_32 = 0xFFFF00FF;
					// b.color0_32 = 0xFFFF00FF;

					// Append to global vertex buffer
					transformed[transformedCount++] = newVertex;
					u16 newIdx = static_cast<u16>(transformedCount - 1);
					polyIndices[polyLength++] = newIdx;
				}
			}

			// Triangulate the resulting polygon array (will be either 3 or 4 vertices)
			if (polyLength == 3) {
				indicesOut[numIndicesOut++] = polyIndices[0];
				indicesOut[numIndicesOut++] = polyIndices[1];
				indicesOut[numIndicesOut++] = polyIndices[2];
			} else if (polyLength == 4) {
				// One vertex (o) was outside. The GE splits the quad from the vertex before it (p), giving
				// (p, a, b) and (p, b, n), which matters when a new vertex fails the range check
				// (gpu/probe exp43, exp44; see Clipper.cpp). Rotate p to the front.
				const int o = !in0 ? 0 : (!in1 ? 1 : 2);
				const u16 p = triIdx[reversed ? (o + 1) % 3 : (o + 2) % 3];
				while (polyIndices[0] != p) {
					const u16 first = polyIndices[0];
					polyIndices[0] = polyIndices[1];
					polyIndices[1] = polyIndices[2];
					polyIndices[2] = polyIndices[3];
					polyIndices[3] = first;
				}
				// Triangle 1
				indicesOut[numIndicesOut++] = polyIndices[0];
				indicesOut[numIndicesOut++] = polyIndices[1];
				indicesOut[numIndicesOut++] = polyIndices[2];
				// Triangle 2
				indicesOut[numIndicesOut++] = polyIndices[0];
				indicesOut[numIndicesOut++] = polyIndices[2];
				indicesOut[numIndicesOut++] = polyIndices[3];
			}
		}
	}

	gpuStats.perFrame.numSoftClippedTriangles++;
}

// Note: This modifies the U/V coordinates of transformed.
static void ApplySpriteBorderFixTriangles(TransformedVertex *transformed, const u16 *quad, float uScale, float vScale, float spriteBorderFix) {
	// We have two triangles, but the vertex order can really be anything. We just need to find the shared edge, and then check the opposite vertices.

	// sharedA and sharedB are indices into transformed, picked from the quad array.
	// We find shared indices between the two triangles through a double loop.
	int sharedA = -1;
	int sharedB = -1;
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			if (quad[i] == quad[3 + j]) {
				if (sharedA == -1) {
					sharedA = quad[i];
				} else if (quad[i] != sharedA) {
					sharedB = quad[i];
				}
			}
		}
	}

	if (sharedA == -1 || sharedB == -1) {
		// For this detection method, we require two vertices to be shared between the two triangles.
		// We'll miss sprites made from pure triangle lists, but let's look into that later.
		return;
	}

	// Now, search for the two other corners.
	int cornerA = -1;
	int cornerB = -1;
	for (int i = 0; i < 6; i++) {
		if (quad[i] != sharedA && quad[i] != sharedB) {
			if (cornerA == -1) {
				cornerA = quad[i];
			} else {
				cornerB = quad[i];
				break;
			}
		}
	}

	if (cornerA == cornerB) {
		_dbg_assert_(false);
		// This should never happen, but just in case.
		return;
	}
	_dbg_assert_(cornerA != -1 && cornerB != -1 && sharedA != sharedB && sharedA != cornerA && sharedA != cornerB && sharedB != cornerA && sharedB != cornerB);

	//  SharedA ---------------- CornerA
	//      |   \                   |
	//      |       \               |
	//      |           \           |
	//      |               \       |
	//      |                   \   |
	//  CornerB ---------------- SharedB

	// The border fix will be to slightly move the UVs inward (and XY by a corresponding amount), so that on upscaled resolutions we can avoid unexpected filtering artifacts. They will
	// be moved inward by `spriteBorderFix` texels.
	// Now, how can we make that general... Probably should figure out a UV gradient.

	TransformedVertex &vSharedA = transformed[sharedA];
	TransformedVertex &vCornerA = transformed[cornerA];
	TransformedVertex &vSharedB = transformed[sharedB];
	TransformedVertex &vCornerB = transformed[cornerB];

	bool validSprite = false;

	// Now there's two possible orientations for the X/Y coordinates. Either the second corners shares the Y axis with the opposite vertices, or the X axis.
	if (vSharedA.y == vCornerA.y && vSharedB.y == vCornerB.y) {
		// Shared Y axis. Check that the X axis is correct.
		if (vSharedA.x == vCornerB.x && vSharedB.x == vCornerA.x) {
			validSprite = vSharedA.u == vCornerB.u && vSharedB.u == vCornerA.u &&
				vSharedA.v == vCornerA.v && vSharedB.v == vCornerB.v;
		}
	} else if (vSharedA.x == vCornerA.x && vSharedB.x == vCornerB.x) {
		// Shared X axis. Check that the Y axis is correct.
		if (vSharedB.y == vCornerA.y && vSharedA.y == vCornerB.y) {
			// validSprite = vSharedA.u == vCornerA.u && vSharedA.v == vCornerA.v &&
			// 	vSharedB.u == vCornerB.u && vSharedB.v == vCornerB.v;
		}
	}

	const float invUScale = 1.0f / uScale;
	const float invVScale = 1.0f / vScale;
	if (validSprite) {
		// We have a valid sprite! Apply the border fix if needed.
		if (spriteBorderFix != 0.0f) {
			const bool topleft = spriteBorderFix < 0.0f;
			spriteBorderFix = fabsf(spriteBorderFix);

			//spriteBorderFix *= 10.0f;
			const float uBorderFix = spriteBorderFix * invUScale;
			const float vBorderFix = spriteBorderFix * invVScale;
			// Move the UVs inward by the border fix. We can just move them both in the same direction, since that will still keep them pixel aligned.
			// Wait, this doesn't work. What if the corners are flipped? We need to figure out the direction of the gradient, and then apply the border fix in the correct direction.
			const float dx = (vSharedB.x - vSharedA.x);
			const float dy = (vSharedB.y - vSharedA.y);
			// Avoid messing with full screen sprites.
			const float du = (vSharedB.u - vSharedA.u);
			const float dv = (vSharedB.v - vSharedA.v);
			if (du != 0.0f && fabsf(dx) != 480.0f) {
				const float uSign = (du > 0.0f ? 1.0f : -1.0f);
				const float uAmount = uBorderFix * uSign;
				if (topleft) {
					vSharedA.u += uAmount;
					vCornerB.u += uAmount;
				}
				vCornerA.u -= uAmount;
				vSharedB.u -= uAmount;
			}
			if (dv != 0.0f && fabsf(dy) != 272.0f) {
				const float vSign = (dv > 0.0f ? 1.0f : -1.0f);
				const float vAmount = vBorderFix * vSign;
				if (topleft) {
					vSharedA.v += vAmount;
					vCornerA.v += vAmount;
				}
				vCornerB.v -= vAmount;
				vSharedB.v -= vAmount;
			}
		}
	}
}

static SoftwareTransformAction ProjectClipAndExpand(SoftwareTransformParams &params, int prim, int vertexCount, u32 vertType, u16 *&inds, int indsSize, int numDecodedVerts, int vertsSize, SoftwareTransformResult *result) {
	TransformedVertex *transformed = params.transformed;
	TransformedVertex *transformedExpanded = params.transformedExpanded;
	bool throughmode = (vertType & GE_VTYPE_THROUGH_MASK) != 0;

	// Step 2: expand and process primitives.
	int drawIndexCount = 0;

	// NOTE: ExpandRectanges/lines/etc should do clipping while they're at it.
	if (prim == GE_PRIM_RECTANGLES) {
		// TODO: We should cull rectangles outzide -W<Z<W here if *both* points are outside in the same direction,
		// like we do with triangles.

		if (!throughmode) {
			ProjectVertices(gstate, transformed, numDecodedVerts);
		}

		if (!ExpandRectangles(vertexCount, numDecodedVerts, vertsSize, inds, indsSize, transformed, transformedExpanded, &drawIndexCount, throughmode, &result->pixelMapped)) {
			result->drawVertexCount = 0;
			result->drawIndexCount = 0;
			result->pixelMapped = false;
			result->drawBuffer = nullptr;
			return SW_CULLED;
		}
		result->drawBuffer = transformedExpanded;

		// We don't know the color until here, so we have to do it now, instead of in StateMapping.
		// Might want to reconsider the order of things later...
		if (gstate.isModeClear() && gstate.isClearModeAlphaMask()) {
			result->setStencil = true;
			if (vertexCount > 1) {
				// Take the bottom right alpha value of the first rect as the stencil value.
				// Technically, each rect could individually fill its stencil, but most of the
				// time they use the same one.
				result->stencilValue = (u8)(transformed[inds[1]].color0_32 >> 24);
			} else {
				result->stencilValue = 0;
			}
		}
	} else if (prim == GE_PRIM_POINTS) {
		// TODO: We should cull points here if they are outside -W<Z<W.

		if (!throughmode) {
			ProjectVertices(gstate, transformed, numDecodedVerts);
		}

		result->pixelMapped = false;
		if (!ExpandPoints(vertexCount, numDecodedVerts, vertsSize, inds, indsSize, transformed, transformedExpanded, &drawIndexCount, throughmode, params.pointScale)) {
			result->drawVertexCount = 0;
			result->drawIndexCount = 0;
			result->drawBuffer = nullptr;
			return SW_CULLED;
		}
		result->drawBuffer = transformedExpanded;
	} else if (prim == GE_PRIM_LINES) {
		// TODO: We should cull rectangles outzide -W<Z<W here if *both* points are outside in the same direction,
		// like we do with triangles.

		if (!throughmode) {
			ProjectVertices(gstate, transformed, numDecodedVerts);
		}

		result->pixelMapped = false;
		if (!ExpandLines(vertexCount, numDecodedVerts, vertsSize, inds, indsSize, transformed, transformedExpanded, &drawIndexCount, throughmode)) {
			result->drawVertexCount = 0;
			result->drawIndexCount = 0;
			result->drawBuffer = nullptr;
			return SW_CULLED;
		}
		result->drawBuffer = transformedExpanded;
	} else if (prim == GE_PRIM_TRIANGLES) {
		// Triangles. We can simply draw the unexpanded buffer, although we do also take the opportunity to perform culling.
		result->drawBuffer = transformed;
		if (throughmode && UseVertexTexClamp()) {
			ThroughTrianglesTexClamp(transformed, numDecodedVerts, (const u16 *)inds, vertexCount);
		}
		// We might actually write more vertics at the end of transformed.

		drawIndexCount = vertexCount;

		result->pixelMapped = false;

		// Let's go look for pixel mapping.
		const bool flat = ((u32)params.clipInfoFlags & ((u32)(ClipInfoFlags::Valid | ClipInfoFlags::FlatZ))) == (u32)(ClipInfoFlags::Valid | ClipInfoFlags::FlatZ);
		const bool lookForPixelMapping = flat && gstate.isMagnifyFilteringEnabled() && g_Config.bSmart2DTexFiltering;

		// TODO: We should probably take uv scale into account?
		const float uScale = gstate_c.curTextureWidth;
		const float vScale = gstate_c.curTextureHeight;
		bool pixelMapped = true;
		if (lookForPixelMapping && !gstate_c.textureIsVideo) {
			// We check some common cases for pixel mapping.
			//
			// It's enough to check UV deltas vs pos deltas between vertex pairs:
			// 0-1 1-3 3-2 2-0. Maybe can even skip the last one. Probably some simple math can get us that sequence.
			// Unfortunately we need to reverse the previous UV scaling operation. Fortunately these are powers of two
			// so the operations are exact.
			//
			// Additionally, we check for sprite lists. These are used for example in GTA.
			const u16 *indsIn = (const u16 *)inds;
			for (int t = 0; t < vertexCount; t += 3) {
				struct { int a; int b; } pairs[] = {{0, 1}, {1, 2}, {2, 0}};
				for (int i = 0; i < ARRAY_SIZE(pairs); i++) {
					const int a = indsIn[t + pairs[i].a];
					const int b = indsIn[t + pairs[i].b];
					const float du = fabsf((transformed[a].u - transformed[b].u) * uScale);
					const float dv = fabsf((transformed[a].v - transformed[b].v) * vScale);
					const float dx = fabsf(transformed[a].x - transformed[b].x);
					const float dy = fabsf(transformed[a].y - transformed[b].y);
					if (du != dx || dv != dy) {
						pixelMapped = false;
					}
				}
				if (!pixelMapped) {
					// Early out. Later add an early out for sprite border fix too.
					break;
				}
			}
			result->pixelMapped = pixelMapped;
		}

		// Apply the sprite border fix, but only if pixel mapping was not detected!
		if (flat) {
			const float spriteBorderFix = ShouldApplySpriteBorderFix(gstate) ? PSP_CoreParameter().compat.flags().SpriteBorderFix : 0.0f;  // if != 0.0, apply border fix.
			if (spriteBorderFix != 0.0f) {
				// This assumes that we have a list of two-triangle sprites. If not the position checks will fail anyway.
				const u16 *indsIn = (const u16 *)inds;
				for (int t = 0; t < vertexCount - 5; t += 6) {
					// The previous triangle started three vertices ago. Now, let's do some disgustingly hacky checks,
					// to identify the type of sprite (if any) and move the UV coordinates inwards a bit.
					const u16 *quad = indsIn + t;
					ApplySpriteBorderFixTriangles(transformed, quad, uScale, vScale, spriteBorderFix);
				}
			}
		}

		if (!throughmode) {
			// Culling and clipping needs to be done here, it doesn't happen in the shader in the case of software transform.
			// However, fast culling should already have taken care of the Z<-W and Z>W culling, but we check for it on a per-triangle
			// basis here anyway.
			const u16 *indsIn = (const u16 *)inds;
			u16 *origInds = inds;

			// TODO: We should either merge the two loops, or avoid the second loop if no culling is needed.

			// Now, for each triangle, throw away the indices if:
			//  - Depth clip/clamp on, and ALL verts are outside *in the same direction*.
			//  - Depth clip/clamp off, and ANY vert is outside.

			u16 *newInds = inds + vertexCount;
			u16 *indsOut = newInds;

			if (gstate.isDepthClipEnabled()) {
				const u16 *indsIn = (const u16 *)inds;
				int newIndexCount = 0;
				ClipTrianglesAgainstNearPlane(transformed, numDecodedVerts, std::min(vertsSize, 65536), inds, vertexCount, indsOut, newIndexCount, indsSize - vertexCount, params.trianglesReversed, &result->stats);
				drawIndexCount = newIndexCount;
			} else {
				std::vector<int> outsideZ;
				outsideZ.resize(vertexCount);

				// First, check each index. Without depth clip, a vertex is outside when its screen Z is beyond
				// 0..65535 or it's behind the camera, as in the software renderer's ClipToScreen and ProcessTriangle.
				// The viewport's own Z range can be narrower: Yu-Gi-Oh GX Tag Force's backdrop has 10000..50000 and
				// vertices past it, which the PSP draws (the replay of 7124 ULES00600_0003 in ppsspp-framedumps).
				// TODO: This is so cheap now that we can probably avoid the buffer and just do the work below.
				const float zScale = gstate.getViewportZScale();
				const float zCenter = gstate.getViewportZCenter();
				for (int i = 0; i < vertexCount; ++i) {
					float z = transformed[indsIn[i]].z;
					float w = transformed[indsIn[i]].pos_w;
					float screenZ = z * zScale / w + zCenter;
					outsideZ[i] = (w > 0.0f && screenZ >= 0.0f && screenZ < 65536.0f) ? 0 : 1;
				}

				drawIndexCount = 0;
				for (int i = 0; i < vertexCount - 2; i += 3) {
					if (outsideZ[i + 0] != 0 || outsideZ[i + 1] != 0 || outsideZ[i + 2] != 0) {
						// Even one outside, and we cull.
						continue;
					}

					memcpy(indsOut, indsIn + i, 3 * sizeof(uint16_t));
					indsOut += 3;
					drawIndexCount += 3;
				}
			}

			inds = newInds;

			// Now that we're done culling and generating clipped vertices if needed (not yet implemented), we go ahead and project.
			ProjectVertices(gstate, transformed, numDecodedVerts);

#if 0
			// NOTE! This code is effectively obsolete now that we have implemented depth clamp in the fragment shader,
			// However, this can be an alternate partial solution for low-performance hardware in the future.

			// Alright! Now, we can approximate Z-clamping, if the hardware lacks support for doing it for us.
			// Now, this can only be done exactly if all vertices in a triangle are beyond the far plane.
			// If not we technically need to cut it in two parts to clamp accurately.

			// However, in most cases that matter (such as missing skies, etc), this is fine.
			// We could be aggressive and clamp every individual vertex, but this takes the safer (but not 100% safe) route and only clamps vertices
			// that are part of a triangle where all three are beyond the same plane.

			const int maxZInt = gstate.getDepthRangeMax();
			// float maxZ = maxZInt / 65535.0f;
			const int minZInt = gstate.getDepthRangeMin();
			// float minZ = minZInt / 65535.0f;
			// We only need to clamp if minZ and maxZ aren't at the extreme in each direction, as otherwise
			// minZ and maxZ will cut things off.

			if (gstate.isDepthClipEnabled() && (minZInt == 0 || maxZInt == 65535)) {
				for (int i = 0; i < drawIndexCount - 2; i += 3) {
					TransformedVertex &v0 = transformed[newInds[i]];
					TransformedVertex &v1 = transformed[newInds[i + 1]];
					TransformedVertex &v2 = transformed[newInds[i + 2]];
					if (v0.x < 0.0f || v0.x > 4096.0f ||
						v1.x < 0.0f || v1.y > 4096.0f ||
						v2.x < 0.0f || v2.y > 4096.0f) {
						// If it's outside the viewport, we might as well skip the clamping, as it won't be visible anyway.
						// continue;
					}

					if (minZInt == 0) {
						bool v0InFront = v0.z < 0.0f;
						bool v1InFront = v1.z < 0.0f;
						bool v2InFront = v2.z < 0.0f;
						if (v0InFront && v1InFront && v2InFront) {
							v0.z = 0.0f;
							v1.z = 0.0f;
							v2.z = 0.0f;
						}
					}

					if (maxZInt == 65535) {
						bool v0Beyond = v0.z >= 65535.0f;
						bool v1Beyond = v1.z >= 65535.0f;
						bool v2Beyond = v2.z >= 65535.0f;

						if (v0Beyond && v1Beyond && v2Beyond) {
							v0.z = 65535.0f;
							v1.z = 65535.0f;
							v2.z = 65535.0f;
						}
					}
				}
			}
#endif
		}

		const bool flatDraw = ((u32)params.clipInfoFlags & ((u32)(ClipInfoFlags::Valid | ClipInfoFlags::FlatZ))) == (u32)(ClipInfoFlags::Valid | ClipInfoFlags::FlatZ);
		if (g_Config.iInternalResolution != 1 && (throughmode || flatDraw) && PSP_CoreParameter().compat.flags().MatchFlat2DEdges) {
			const float offX = throughmode ? 0.0f : gstate.getOffsetX16() * (1.0f / 16.0f);
			const float offY = throughmode ? 0.0f : gstate.getOffsetY16() * (1.0f / 16.0f);
			SnapTrianglesToPixels(transformed, numDecodedVerts, inds, drawIndexCount, offX, offY, !throughmode);
		}
	} else {
		_dbg_assert_(false);
	}

	if (gstate.isModeClear()) {
		gpuStats.perFrame.numClears++;
	}

	result->drawIndexCount = drawIndexCount;
	result->drawVertexCount = numDecodedVerts;
	return SW_DRAW_INDEXED;
}

// Through mode rectangles above 1x: an edge on or next to a pixel center (x.4375 to x.5625) moves to the
// boundary of the pixels the rectangle covers at 1x (whose centers it contains), with the texture coordinates
// moved along. That draws the same at 1x. Above, games' strips like x 0.5 to 32.4375 then 32.5 to 64.4375
// leave a gap at 8x (stripes in Assassin's Creed: Bloodlines' bloom), and a full screen effect starting at 0.5
// leaves its first column out. Edges elsewhere stay: moving those would cut the soft edge off text placed
// between pixels.
static bool NearPixelCenter(float f) {
	const float frac = f - floorf(f);
	return frac >= 7.0f / 16.0f - 1.0f / 256.0f && frac <= 9.0f / 16.0f + 1.0f / 256.0f;
}

static void SnapRectToPixels(TransformedVertex v[4]) {
	// After RotateUV: v[2] is the top left corner, v[1] along x from it and v[3] along y.
	const float dx = v[1].x - v[2].x;
	const float dy = v[3].y - v[2].y;
	if (dx == 0.0f || dy == 0.0f) {
		return;
	}
	const float dudx = (v[1].u - v[2].u) / dx, dvdx = (v[1].v - v[2].v) / dx;
	const float dudy = (v[3].u - v[2].u) / dy, dvdy = (v[3].v - v[2].v) / dy;
	for (int c = 0; c < 4; c++) {
		const float sx = NearPixelCenter(v[c].x) ? ceilf(v[c].x - 0.5f) - v[c].x : 0.0f;
		const float sy = NearPixelCenter(v[c].y) ? ceilf(v[c].y - 0.5f) - v[c].y : 0.0f;
		if (sx == 0.0f && sy == 0.0f) {
			continue;
		}
		v[c].x += sx;
		v[c].y += sy;
		v[c].u += dudx * sx + dudy * sy;
		v[c].v += dvdx * sx + dvdy * sy;
	}
}

// A sprite with its corners on pixel centers (x.5), as the PS1 emulator draws them. Above 1x it covers
// half a pixel more on the right and bottom and reads its neighbours' texels (seams between tiles).
// Moved back half a pixel, with its texture coordinates, it draws the same at 1x.
static bool IsHalfPixelSprite(const TransformedVertex &tl, const TransformedVertex &br) {
	auto onCenter = [](float f) {
		const float frac = f - floorf(f);
		return frac > 0.49f && frac < 0.51f;
	};
	if (!onCenter(tl.x) || !onCenter(tl.y) || !onCenter(br.x) || !onCenter(br.y)) {
		return false;
	}
	return br.x > tl.x && br.y > tl.y;
}

// MatchFlat2DEdges in compat.ini, for 2D drawn with triangles, in through mode or flat (screen Z and W the same
// everywhere): HUDs drawn as quads in 3D mode, like Assassin's Creed: Bloodlines', put together from pieces
// whose edges miss each other by a fraction of a pixel. A piece ending at x 418.93 and the next starting at 419.2 meet at 1x, as do one
// ending at 38.15 and the next starting at 37.69: both edges are on the same 1x pixel boundary, so each pixel
// center is in one of them. Above 1x the first pair left a line of the scene between them, and the second a
// darker line where both are blended. So an edge on the same 1x pixel boundary as an edge of a piece drawn
// before it, facing it, along the same stretch, moves onto that edge, and they meet exactly at any resolution.
// Only pieces at least 16 pixels each way: letters next to a bar's edge changed shape from one row to the next
// (and the game's 32 pixel tall bars overlap each other where they're transparent, so how pieces overlap says
// nothing). A compat flag, since other games' HUDs may be put together differently. Nothing else moves:
// snapping every edge to the 1x boundary cut the soft edges off text placed between pixels.
// The texture coordinates stay, stretching the texture imperceptibly, so it never reads past its edge. Only
// where every triangle is half of a rectangle along the screen's axes, maps the texture's axes to the screen's,
// and each vertex has one mapping (in quads), so rotated, slanted or warped 2D keeps its shape. offX and offY:
// the screen offset the pixel grid starts at.
struct Snap2DEdge {
	bool vertical;  // An edge along y, at x = pos.
	int side;  // -1: the low (left or top) edge of its piece, 1: the high one.
	int boundary;  // The 1x pixel boundary it's on.
	float pos;
	float lo, hi;  // The stretch along it.
};

// This frame's edges to this framebuffer, by which way they face and their 1x pixel boundary, so a lookup only
// goes through the few on the same boundary.
static constexpr int SNAP_2D_BUCKETS = 1024;
static std::vector<Snap2DEdge> snap2DEdges[SNAP_2D_BUCKETS];
static std::vector<u16> snap2DUsedBuckets;
static int snap2DEdgeCount;
static u32 snap2DEdgesFb;
static int snap2DEdgesFlip;

static inline int Snap2DBucket(bool vertical, int side, int boundary) {
	return ((boundary & (SNAP_2D_BUCKETS / 4 - 1)) << 2) | ((int)vertical << 1) | (side > 0 ? 1 : 0);
}

static void SnapTrianglesToPixels(TransformedVertex *verts, int numVerts, const u16 *inds, int indexCount, float offX, float offY, bool sameW) {
	if (indexCount < 3 || numVerts <= 0 || numVerts > 4096) {
		return;
	}
	// Most draws aren't rectangles along the axes. Find out before anything else.
	const float w0 = verts[inds[0]].pos_w;
	for (int i = 0; i + 2 < indexCount; i += 3) {
		const TransformedVertex &a = verts[inds[i]], &b = verts[inds[i + 1]], &c = verts[inds[i + 2]];
		if (sameW && (a.pos_w != w0 || b.pos_w != w0 || c.pos_w != w0)) {
			return;
		}
		// Half of a rectangle along the axes: two of the vertices share x, two share y. Not a slanted piece, like
		// the ends of Syphon Filter's health bar, whose constant texture coordinate says nothing of its shape.
		if (!((a.x == b.x || a.x == c.x || b.x == c.x) && (a.y == b.y || a.y == c.y || b.y == c.y))) {
			return;
		}
	}
	// The edges are of this frame's draws to this framebuffer.
	if (snap2DEdgesFb != gstate.getFrameBufAddress() || snap2DEdgesFlip != (int)gpuStats.totals.numFlips) {
		for (u16 bucket : snap2DUsedBuckets) {
			snap2DEdges[bucket].clear();
		}
		snap2DUsedBuckets.clear();
		snap2DEdgeCount = 0;
		snap2DEdgesFb = gstate.getFrameBufAddress();
		snap2DEdgesFlip = (int)gpuStats.totals.numFlips;
	}

	// Per vertex: its triangle's mapping, its bounds, and which side of it the vertex is on (-1 at the low x or
	// y, 1 at the high one, 0 in between). Kept between draws, with set cleared for the vertices used.
	struct Mapping { float dudx, dudy, dvdx, dvdy; float minX, maxX, minY, maxY; int sideX, sideY; bool set; };
	static std::vector<Mapping> map;
	static std::vector<u16> used;
	if ((int)map.size() < numVerts) {
		map.resize(numVerts, Mapping{});
	}
	used.clear();
	auto done = [&]() {
		for (u16 i : used) {
			map[i].set = false;
		}
	};

	constexpr float eps = 1.0f / 1024.0f;
	auto same = [](float a, float b) { return fabsf(a - b) <= 1.0f / 4096.0f * std::max(1.0f, std::max(fabsf(a), fabsf(b))); };
	for (int i = 0; i + 2 < indexCount; i += 3) {
		const TransformedVertex &a = verts[inds[i]], &b = verts[inds[i + 1]], &c = verts[inds[i + 2]];
		const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
		if (fabsf(det) < 1.0f / 256.0f) {
			continue;
		}
		const float inv = 1.0f / det;
		Mapping m{};
		m.dudx = ((b.u - a.u) * (c.y - a.y) - (c.u - a.u) * (b.y - a.y)) * inv;
		m.dudy = ((b.x - a.x) * (c.u - a.u) - (c.x - a.x) * (b.u - a.u)) * inv;
		m.dvdx = ((b.v - a.v) * (c.y - a.y) - (c.v - a.v) * (b.y - a.y)) * inv;
		m.dvdy = ((b.x - a.x) * (c.v - a.v) - (c.x - a.x) * (b.v - a.v)) * inv;
		m.set = true;
		// Relative to the texture's size, u and v being normalized here.
		const float su = std::max(fabsf(m.dudx), fabsf(m.dudy)), sv = std::max(fabsf(m.dvdx), fabsf(m.dvdy));
		const bool alongAxes = (fabsf(m.dudy) <= eps * su && fabsf(m.dvdx) <= eps * sv) || (fabsf(m.dudx) <= eps * su && fabsf(m.dvdy) <= eps * sv);
		if (!alongAxes) {
			done();
			return;
		}
		m.minX = std::min({ a.x, b.x, c.x });
		m.maxX = std::max({ a.x, b.x, c.x });
		m.minY = std::min({ a.y, b.y, c.y });
		m.maxY = std::max({ a.y, b.y, c.y });
		if (m.maxX - m.minX < 16.0f || m.maxY - m.minY < 16.0f) {
			// Small, like a letter: not a piece of the HUD. Its vertices stay, and it isn't added below.
			continue;
		}
		for (int k = 0; k < 3; k++) {
			const u16 index = inds[i + k];
			Mapping &vm = map[index];
			const TransformedVertex &tv = verts[index];
			const int sideX = tv.x == m.minX ? -1 : (tv.x == m.maxX ? 1 : 0);
			const int sideY = tv.y == m.minY ? -1 : (tv.y == m.maxY ? 1 : 0);
			if (!vm.set) {
				vm = m;
				vm.sideX = sideX;
				vm.sideY = sideY;
				used.push_back(index);
			} else if (!same(vm.dudx, m.dudx) || !same(vm.dudy, m.dudy) || !same(vm.dvdx, m.dvdx) || !same(vm.dvdy, m.dvdy)) {
				done();
				return;
			} else if (vm.sideX != sideX || vm.sideY != sideY) {
				// Its triangles disagree on which way is out. Leave it.
				vm.sideX = 0;
				vm.sideY = 0;
			}
		}
	}

	auto boundaryX = [&](float x) { return (int)ceilf(x - offX - 0.5f); };
	auto boundaryY = [&](float y) { return (int)ceilf(y - offY - 0.5f); };
	// The facing edge of an earlier piece on the same boundary, along an overlapping stretch, closest first.
	auto match = [&](bool vertical, int side, float pos, int boundary, float lo, float hi, float *out) {
		float best = 2.0f;
		for (const Snap2DEdge &e : snap2DEdges[Snap2DBucket(vertical, -side, boundary)]) {
			if (e.vertical == vertical && e.side == -side && e.boundary == boundary && e.lo < hi && e.hi > lo && fabsf(e.pos - pos) < best) {
				best = fabsf(e.pos - pos);
				*out = e.pos;
			}
		}
		return best < 2.0f;
	};
	if (snap2DEdgeCount != 0) {
		for (u16 i : used) {
			const Mapping &m = map[i];
			TransformedVertex &v = verts[i];
			float to;
			if (m.sideX != 0 && match(true, m.sideX, v.x, boundaryX(v.x), m.minY, m.maxY, &to)) {
				v.x = to;
			}
			if (m.sideY != 0 && match(false, m.sideY, v.y, boundaryY(v.y), m.minX, m.maxX, &to)) {
				v.y = to;
			}
		}
	}

	// This draw's pieces, for the ones after it.
	constexpr int maxEdges = 4096;
	auto add = [&](bool vertical, int side, int boundary, float pos, float lo, float hi) {
		const int bucket = Snap2DBucket(vertical, side, boundary);
		if (snap2DEdges[bucket].empty()) {
			snap2DUsedBuckets.push_back((u16)bucket);
		}
		snap2DEdges[bucket].push_back({ vertical, side, boundary, pos, lo, hi });
		snap2DEdgeCount++;
	};
	for (int i = 0; i + 2 < indexCount && snap2DEdgeCount + 4 <= maxEdges; i += 3) {
		const TransformedVertex &a = verts[inds[i]], &b = verts[inds[i + 1]], &c = verts[inds[i + 2]];
		if (!map[inds[i]].set) {
			continue;
		}
		const float minX = std::min({ a.x, b.x, c.x }), maxX = std::max({ a.x, b.x, c.x });
		const float minY = std::min({ a.y, b.y, c.y }), maxY = std::max({ a.y, b.y, c.y });
		add(true, -1, boundaryX(minX), minX, minY, maxY);
		add(true, 1, boundaryX(maxX), maxX, minY, maxY);
		add(false, -1, boundaryY(minY), minY, minX, maxX);
		add(false, 1, boundaryY(maxY), maxY, minX, maxX);
	}
	done();
}

// The texture coordinates a through mode rectangle samples at 1x, from the first to the last pixel center it
// covers, normalized with uScale and vScale. a and b are its two vertices, with texture coordinates in texels.
static void ThroughRectTexClamp(const TransformedVertex &a, const TransformedVertex &b, float uScale, float vScale, float texclamp[4]) {
	const float dx = b.x - a.x, dy = b.y - a.y;
	const float cx1 = ceilf(std::min(a.x, b.x) - 0.5f) + 0.5f, cx2 = ceilf(std::max(a.x, b.x) - 0.5f) - 0.5f;
	const float cy1 = ceilf(std::min(a.y, b.y) - 0.5f) + 0.5f, cy2 = ceilf(std::max(a.y, b.y) - 0.5f) - 0.5f;
	if (dx == 0.0f || dy == 0.0f || cx1 > cx2 || cy1 > cy2) {
		SetNoTexClamp(texclamp);
		return;
	}
	// Like RotateUV: with these corners, u follows y and v follows x.
	const bool rotated = (dx > 0.0f) != (dy > 0.0f);
	auto at = [](float t0, float t1, float p0, float p1, float p) { return t0 + (t1 - t0) * (p - p0) / (p1 - p0); };
	const float u1 = rotated ? at(a.u, b.u, a.y, b.y, cy1) : at(a.u, b.u, a.x, b.x, cx1);
	const float u2 = rotated ? at(a.u, b.u, a.y, b.y, cy2) : at(a.u, b.u, a.x, b.x, cx2);
	const float v1 = rotated ? at(a.v, b.v, a.x, b.x, cx1) : at(a.v, b.v, a.y, b.y, cy1);
	const float v2 = rotated ? at(a.v, b.v, a.x, b.x, cx2) : at(a.v, b.v, a.y, b.y, cy2);
	texclamp[0] = std::min(u1, u2) * uScale;
	texclamp[1] = std::min(v1, v2) * vScale;
	texclamp[2] = std::max(u1, u2) * uScale;
	texclamp[3] = std::max(v1, v2) * vScale;
}

// The same for through mode triangles, with normalized texture coordinates: each triangle that maps the texture's
// axes to the screen's samples from half a pixel inside its edges (by its texture coordinates per pixel). A vertex
// gets the range of all the triangles it's in, which for a quad is the quad's. One in a rotated or warped triangle
// isn't clamped.
static void ThroughTrianglesTexClamp(TransformedVertex *verts, int numVerts, const u16 *inds, int indexCount) {
	enum : u8 { EMPTY, RANGE, NONE };
	static std::vector<u8> state;
	if ((int)state.size() < numVerts) {
		state.resize(numVerts);
	}
	for (int i = 0; i < indexCount; i++) {
		state[inds[i]] = EMPTY;
	}
	constexpr float eps = 1.0f / 1024.0f;
	for (int i = 0; i + 2 < indexCount; i += 3) {
		TransformedVertex *tri[3] = { &verts[inds[i]], &verts[inds[i + 1]], &verts[inds[i + 2]] };
		const TransformedVertex &a = *tri[0], &b = *tri[1], &c = *tri[2];
		const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
		if (fabsf(det) < 1.0f / 256.0f) {
			continue;
		}
		const float inv = 1.0f / det;
		const float dudx = ((b.u - a.u) * (c.y - a.y) - (c.u - a.u) * (b.y - a.y)) * inv;
		const float dudy = ((b.x - a.x) * (c.u - a.u) - (c.x - a.x) * (b.u - a.u)) * inv;
		const float dvdx = ((b.v - a.v) * (c.y - a.y) - (c.v - a.v) * (b.y - a.y)) * inv;
		const float dvdy = ((b.x - a.x) * (c.v - a.v) - (c.x - a.x) * (b.v - a.v)) * inv;
		const float su = std::max(fabsf(dudx), fabsf(dudy)), sv = std::max(fabsf(dvdx), fabsf(dvdy));
		float ru, rv;
		if (fabsf(dudy) <= eps * su && fabsf(dvdx) <= eps * sv) {
			ru = fabsf(dudx);
			rv = fabsf(dvdy);
		} else if (fabsf(dudx) <= eps * su && fabsf(dvdy) <= eps * sv) {
			ru = fabsf(dudy);
			rv = fabsf(dvdx);
		} else {
			for (int k = 0; k < 3; k++) {
				state[inds[i + k]] = NONE;
			}
			continue;
		}
		float range[4] = {
			std::min({ a.u, b.u, c.u }) + 0.5f * ru, std::min({ a.v, b.v, c.v }) + 0.5f * rv,
			std::max({ a.u, b.u, c.u }) - 0.5f * ru, std::max({ a.v, b.v, c.v }) - 0.5f * rv,
		};
		for (int k = 0; k < 2; k++) {
			if (range[k] > range[k + 2]) {
				range[k] = range[k + 2] = (range[k] + range[k + 2]) * 0.5f;
			}
		}
		for (int k = 0; k < 3; k++) {
			u8 &st = state[inds[i + k]];
			float *tc = tri[k]->texclamp;
			if (st == EMPTY) {
				memcpy(tc, range, sizeof(range));
				st = RANGE;
			} else if (st == RANGE) {
				tc[0] = std::min(tc[0], range[0]);
				tc[1] = std::min(tc[1], range[1]);
				tc[2] = std::max(tc[2], range[2]);
				tc[3] = std::max(tc[3], range[3]);
			}
		}
	}
	for (int i = 0; i < indexCount; i++) {
		if (state[inds[i]] != RANGE) {
			SetNoTexClamp(verts[inds[i]].texclamp);
		}
	}
}

static bool ExpandRectangles(int vertexCount, int &numDecodedVerts, int vertsSize, u16 *&inds, int indsSize, const TransformedVertex *transformed, TransformedVertex *transformedExpanded, int *drawIndexCount, bool throughmode, bool *pixelMappedExactly) {
	// Before we start, do a sanity check - does the output fit?
	// The expanded indices are written after the input ones, at inds + vertexCount.
	if (vertexCount + (vertexCount / 2) * 6 > indsSize) {
		// Won't fit, kill the draw.
		return false;
	}
	if ((vertexCount / 2) * 4 > vertsSize) {
		// Won't fit, kill the draw.
		return false;
	}

	// Rectangles always need 2 vertices, disregard the last one if there's an odd number.

	vertexCount = vertexCount & ~1;
	TransformedVertex *trans = &transformedExpanded[0];

	const u16 *indsIn = (const u16 *)inds;
	u16 *newInds = inds + vertexCount;
	u16 *indsOut = newInds;

	float uScale = 1.0f;
	float vScale = 1.0f;
	if (throughmode) {
		uScale /= gstate_c.curTextureWidth;
		vScale /= gstate_c.curTextureHeight;
	}

	// Look for pixel mapping, two ways at once:
	// - pixelMapped (with smart 2D filtering): each rect is 1:1 in at least one direction. Turns the texture filter
	//   off and the sprite border fix with it. This one can change what's on screen.
	// - exactlyPixelMapped: each rect is 1:1 in both directions at a whole-texel offset, so every pixel center lands
	//   on a texel center and bilinear gives the nearest texel anyway. Shader depal filters by hand, with four
	//   texel and four palette lookups per pixel, a lot for a slow GPU on a full-screen pass (DBZ Tenkaichi Tag
	//   Team has two per frame), so for it this turns the filter off without changing anything. Positions are only
	//   in pixels in through mode.
	bool pixelMapped = g_Config.bSmart2DTexFiltering && !gstate_c.textureIsVideo;
	bool exactlyPixelMapped = throughmode && gstate_c.shaderDepalMode != ShaderDepalMode::OFF;
	for (int i = 0; i < vertexCount && (pixelMapped || exactlyPixelMapped); i += 2) {
		const TransformedVertex &transVtxTL = transformed[indsIn[i + 0]];
		const TransformedVertex &transVtxBR = transformed[indsIn[i + 1]];
		const float dx = transVtxBR.x - transVtxTL.x;
		const float dy = transVtxBR.y - transVtxTL.y;
		const float du = transVtxBR.u - transVtxTL.u;
		const float dv = transVtxBR.v - transVtxTL.v;
		if (dx <= 0 || dy <= 0) {
			pixelMapped = false;
			exactlyPixelMapped = false;
			break;
		}
		// NOTE: We will accept it as pixel mapped if only one dimension is stretched. This fixes dialog frames in FFI.
		// Though, there could be false positives in other games due to this. Let's see if it is a problem...
		if (dx != du && dy != dv) {
			pixelMapped = false;
		}
		const float offsetU = transVtxTL.u - transVtxTL.x;
		const float offsetV = transVtxTL.v - transVtxTL.y;
		if (dx != du || dy != dv || offsetU != floorf(offsetU) || offsetV != floorf(offsetV)) {
			exactlyPixelMapped = false;
		}
	}

	float spriteBorderFixL = 0.0f;
	float spriteBorderFixR = 0.0f;
	float spriteBorderFixT = 0.0f;
	float spriteBorderFixB = 0.0f;
	const float spriteBorderFix = PSP_CoreParameter().compat.flags().SpriteBorderFix;
	if (pixelMapped || (spriteBorderFix && !ShouldApplySpriteBorderFix(gstate))) {
		// Don't apply spriteBorderFix if pixel mapped. 
	} else {
		if (spriteBorderFix < 0.0f) {
			spriteBorderFixL = (-spriteBorderFix / uScale) / gstate_c.curTextureWidth;
			spriteBorderFixT = (-spriteBorderFix / vScale) / gstate_c.curTextureHeight;
			spriteBorderFixR = (-spriteBorderFix / uScale) / gstate_c.curTextureWidth;
			spriteBorderFixB = (-spriteBorderFix / vScale) / gstate_c.curTextureHeight;
		} else if (spriteBorderFix > 0.0f) {
			spriteBorderFixL = 0.0f;
			spriteBorderFixR = (spriteBorderFix / uScale) / gstate_c.curTextureWidth;
			spriteBorderFixT = 0.0f;
			spriteBorderFixB = (spriteBorderFix / vScale) / gstate_c.curTextureHeight;
		}
	}

	// The sprite border fix moves the UVs off the texel centers.
	if (spriteBorderFixL != 0.0f || spriteBorderFixR != 0.0f || spriteBorderFixT != 0.0f || spriteBorderFixB != 0.0f) {
		exactlyPixelMapped = false;
	}

	// Like the software renderer's ProcessRect: rectangles aren't clipped, one with a vertex behind the camera
	// or outside the screen range is dropped whole. With depth clamp, a vertex past the near plane is exempt
	// from the range check (gpu/clipping/guardband).
	const bool depthClamp = gstate.isDepthClipEnabled();
	const float zScale = gstate.getViewportZScale();
	const float zCenter = gstate.getViewportZCenter();
	auto outsideRange = [&](const TransformedVertex &v) {
		constexpr float SCREEN_BOUND = 4095.0f + (15.5f / 16.0f);
		if (!(v.pos_w > 0.0f)) {
			return true;
		}
		if (depthClamp) {
			// The near plane in projected terms: z/w < -1.
			if (zScale != 0.0f && (v.z - zCenter) / zScale < -1.0f) {
				return false;
			}
			return !(v.x < SCREEN_BOUND && v.y < SCREEN_BOUND && v.x >= 0.0f && v.y >= 0.0f);
		}
		return !(v.x <= SCREEN_BOUND && v.y < SCREEN_BOUND && v.x >= 0.0f && v.y >= 0.0f && v.z >= 0.0f && v.z < 65536.0f);
	};

	// The CLUT8 depal picks a byte where a pixel center can sit exactly on a byte edge (u = 1 + 2x over a 16-bit
	// framebuffer). The GE lands on the edge only when the sprite's u gradient is exact; otherwise its plane falls
	// just short and reads the byte before (gpu/probe exp256). Sprite by sprite, nudge the short ones' u down a
	// little, 0.03 of the GE's 1/16 texel step, which the shader's truncation then follows.
	const bool nudgeShortU = throughmode && gstate_c.shaderDepalMode == ShaderDepalMode::CLUT8;
	const double texW = (double)gstate.getTextureWidth(0);
	// Pixel centers on a byte edge also make the shader's byte choice fragile: interpolation error (worse at high
	// render scales and on mobile GPUs) flips some to the other byte, which shows up as lines of wrong CLUT colors.
	// When every pixel of the draw reads the same byte, tell the shader which.
	const int depalBytesPerPixel = gstate_c.depalTextureFormat == GE_FORMAT_8888 ? 4 : 2;
	int lockedByte = nudgeShortU ? -2 : -1;  // -2: no sprite yet.

	const bool vertexTexClamp = throughmode && UseVertexTexClamp();
	const bool snapToPixels = throughmode && g_Config.iInternalResolution != 1;

	int outVerts = 0;
	for (int i = 0; i < vertexCount; i += 2) {
		const TransformedVertex &transVtxTL = transformed[indsIn[i + 0]];
		const TransformedVertex &transVtxBR = transformed[indsIn[i + 1]];
		const float uNudge = nudgeShortU && SpriteUPlaneShort(transVtxTL, transVtxBR, texW) ? 0.03f / 16.0f : 0.0f;
		if (lockedByte != -1) {
			const int spriteByte = SpriteDepalByte(transVtxTL, transVtxBR, uNudge, depalBytesPerPixel, gstate_c.curTextureXOffset);
			lockedByte = (lockedByte == -2 || lockedByte == spriteByte) ? spriteByte : -1;
		}

		if (!throughmode && (outsideRange(transVtxTL) || outsideRange(transVtxBR))) {
			continue;
		}

		float z = transVtxBR.z;
		// Apply Z clamping. It appears clipping/culling does not affect rectangles, see #12058.
		// TODO: We might want to make this 65536.999. Since those will pass, and if a game mixes through and non-through...
		if (z > 65535.0f) {
			z = 65535.0f;
		} else if (z < 0.0f) {
			z = 0.0f;
		}

		// We have to turn the rectangle into two triangles, so 6 points.
		// This is 4 verts + 6 indices.

		// bottom right
		trans[0] = transVtxBR;
		trans[0].u = (transVtxBR.u - spriteBorderFixR - uNudge) * uScale;
		trans[0].v = (transVtxBR.v - spriteBorderFixB) * vScale;
		trans[0].z = z;

		// top right
		trans[1] = transVtxBR;
		trans[1].y = transVtxTL.y;
		trans[1].u = (transVtxBR.u - spriteBorderFixR - uNudge) * uScale;
		trans[1].v = (transVtxTL.v + spriteBorderFixT) * vScale;
		trans[1].z = z;

		// top left
		trans[2] = transVtxBR;
		trans[2].x = transVtxTL.x;
		trans[2].y = transVtxTL.y;
		trans[2].u = (transVtxTL.u + spriteBorderFixL - uNudge) * uScale;
		trans[2].v = (transVtxTL.v + spriteBorderFixT) * vScale;
		trans[2].z = z;

		// bottom left
		trans[3] = transVtxBR;
		trans[3].x = transVtxTL.x;
		trans[3].u = (transVtxTL.u + spriteBorderFixL - uNudge) * uScale;
		trans[3].v = (transVtxBR.v - spriteBorderFixB) * vScale;
		trans[3].z = z;

		if (vertexTexClamp) {
			float texclamp[4];
			ThroughRectTexClamp(transVtxTL, transVtxBR, uScale, vScale, texclamp);
			for (int c = 0; c < 4; c++) {
				memcpy(trans[c].texclamp, texclamp, sizeof(texclamp));
			}
		}

		if (PSP_CoreParameter().compat.flags().SnapHalfPixelSprites && gstate.isTextureMapEnabled()) {
			// In texels for through mode (scaled below), else normalized.
			const float texW = throughmode ? 1.0f : (float)gstate.getTextureWidth(0);
			const float texH = throughmode ? 1.0f : (float)gstate.getTextureHeight(0);
			if (IsHalfPixelSprite(transVtxTL, transVtxBR)) {
				// Half a pixel in texture coordinates. Plus a nudge in: a scaled sprite can sample right on a
				// texel edge, where interpolation here can fall short of the texel the GE reads.
				const float du = 0.5f * (transVtxBR.u - transVtxTL.u) / (transVtxBR.x - transVtxTL.x) * (throughmode ? uScale : 1.0f);
				const float dv = 0.5f * (transVtxBR.v - transVtxTL.v) / (transVtxBR.y - transVtxTL.y) * (throughmode ? vScale : 1.0f);
				const float nudgeU = (1.0f / 64.0f) / texW * (throughmode ? uScale : 1.0f);
				const float nudgeV = (1.0f / 64.0f) / texH * (throughmode ? vScale : 1.0f);
				for (int c = 0; c < 4; c++) {
					trans[c].x -= 0.5f;
					trans[c].y -= 0.5f;
					trans[c].u += nudgeU - du;
					trans[c].v += nudgeV - dv;
				}
			}
		}

		// That's the four corners. Now process UV rotation.
		// TODO: Should we apply the sprite border fix before or after rotation? Likely after, right?
		RotateUV(trans);
		if (snapToPixels) {
			SnapRectToPixels(trans);
		}

		// Triangle: BR-TR-TL
		indsOut[0] = outVerts + 0;
		indsOut[1] = outVerts + 1;
		indsOut[2] = outVerts + 2;
		// Triangle: BL-BR-TL
		indsOut[3] = outVerts + 3;
		indsOut[4] = outVerts + 0;
		indsOut[5] = outVerts + 2;

		trans += 4;
		indsOut += 6;
		outVerts += 4;
	}
	numDecodedVerts = outVerts;
	inds = newInds;
	*pixelMappedExactly = pixelMapped || exactlyPixelMapped;
	*drawIndexCount = indsOut - newInds;
	gstate_c.nextDepalLockedByte = lockedByte >= 0 ? (u8)(lockedByte + 1) : 0;
	return true;
}

// In-place. So, better not be doing this on GPU memory!
void IndexBufferProvokingLastToFirst(int prim, u16 *inds, int indsSize) {
	switch (prim) {
	case GE_PRIM_LINES:
		// Swap every two indices.
		for (int i = 0; i < indsSize - 1; i += 2) {
			u16 temp = inds[i];
			inds[i] = inds[i + 1];
			inds[i + 1] = temp;
		}
		break;
	case GE_PRIM_TRIANGLES:
		// Rotate the triangle so the last becomes the first, without changing the winding order.
		// This could be done with a series of pshufb, although with some "interesting"
		// boundary conditions since 16 is not divisible by 3.
		for (int i = 0; i < indsSize - 2; i += 3) {
			u16 temp = inds[i + 2];
			inds[i + 2] = inds[i + 1];
			inds[i + 1] = inds[i];
			inds[i] = temp;
		}
		break;
	case GE_PRIM_POINTS:
		// Nothing to do,
		break;
	case GE_PRIM_RECTANGLES:
		// Nothing to do, already using the 2nd vertex.
		break;
	default:
		_dbg_assert_msg_(false, "IndexBufferProvokingFirstToLast: Only works with plain indexed primitives, no strips or fans")
	}
}

static bool ExpandLines(int vertexCount, int &numDecodedVerts, int vertsSize, u16 *&inds, int indsSize, const TransformedVertex *transformed, TransformedVertex *transformedExpanded, int *drawIndexCount, bool throughmode) {
	// Before we start, do a sanity check - does the output fit?
	// The expanded indices are written after the input ones, at inds + vertexCount.
	if (vertexCount + (vertexCount / 2) * 6 > indsSize) {
		// Won't fit, kill the draw.
		return false;
	}
	if ((vertexCount / 2) * 4 > vertsSize) {
		return false;
	}

	// Lines always need 2 vertices, disregard the last one if there's an odd number.
	vertexCount = vertexCount & ~1;
	TransformedVertex *trans = &transformedExpanded[0];

	const u16 *indsIn = (const u16 *)inds;
	u16 *newInds = inds + vertexCount;
	u16 *indsOut = newInds;

	float dx = 1.0f;
	float dy = 1.0f;
	// UVs are normalized here (only rectangles keep texels until expansion), so this is one texel.
	float du = 1.0f / gstate_c.curTextureWidth;
	float dv = 1.0f / gstate_c.curTextureHeight;

	if (throughmode) {
		dx = 1.0f;
		dy = 1.0f;
	}

	numDecodedVerts = 4 * (vertexCount / 2);

	if (PSP_CoreParameter().compat.flags().CenteredLines) {
		// Lines meant to be pretty in 3D like in Echochrome.

		// We expand them in both directions for symmetry, so we need to halve the expansion.
		dx *= 0.5f;
		dy *= 0.5f;

		for (int i = 0; i < vertexCount; i += 2) {
			const TransformedVertex &transVtx1 = transformed[indsIn[i + 0]];
			const TransformedVertex &transVtx2 = transformed[indsIn[i + 1]];

			// Okay, let's calculate the perpendicular.
			float horizontal = transVtx2.x - transVtx1.x;
			float vertical = transVtx2.y - transVtx1.y;

			Vec2f addWidth = Vec2f(-vertical, horizontal).Normalized();

			float xoff = addWidth.x * dx;
			float yoff = addWidth.y * dy;

			// bottom right
			trans[0].CopyFromWithOffset(transVtx2, xoff, yoff);
			// top right
			trans[1].CopyFromWithOffset(transVtx1, xoff, yoff);
			// top left
			trans[2].CopyFromWithOffset(transVtx1, -xoff, -yoff);
			// bottom left
			trans[3].CopyFromWithOffset(transVtx2, -xoff, -yoff);

			// Triangle: BR-TR-TL
			indsOut[0] = i * 2 + 0;
			indsOut[1] = i * 2 + 1;
			indsOut[2] = i * 2 + 2;
			// Triangle: BL-BR-TL
			indsOut[3] = i * 2 + 3;
			indsOut[4] = i * 2 + 0;
			indsOut[5] = i * 2 + 2;
			trans += 4;
			indsOut += 6;

			*drawIndexCount += 6;
		}
	} else {
		// Lines meant to be as closely compatible with upscaled 2D drawing as possible.
		// We use this as default.

		for (int i = 0; i < vertexCount; i += 2) {
			const TransformedVertex &transVtx1 = transformed[indsIn[i + 0]];
			const TransformedVertex &transVtx2 = transformed[indsIn[i + 1]];

			const TransformedVertex &transVtxT = transVtx1.y <= transVtx2.y ? transVtx1 : transVtx2;
			const TransformedVertex &transVtxB = transVtx1.y <= transVtx2.y ? transVtx2 : transVtx1;
			const TransformedVertex &transVtxL = transVtx1.x <= transVtx2.x ? transVtx1 : transVtx2;
			const TransformedVertex &transVtxR = transVtx1.x <= transVtx2.x ? transVtx2 : transVtx1;

			// Sort the points so our perpendicular will bias the right direction.
			const TransformedVertex &transVtxTL = (transVtxT.y != transVtxB.y || transVtxT.x > transVtxB.x) ? transVtxT : transVtxB;
			const TransformedVertex &transVtxBL = (transVtxT.y != transVtxB.y || transVtxT.x > transVtxB.x) ? transVtxB : transVtxT;

			// Okay, let's calculate the perpendicular.
			float horizontal = transVtxTL.x - transVtxBL.x;
			float vertical = transVtxTL.y - transVtxBL.y;
			Vec2f addWidth = Vec2f(-vertical, horizontal).Normalized();

			// bottom right
			trans[0] = transVtxBL;
			trans[0].x += addWidth.x * dx;
			trans[0].y += addWidth.y * dy;
			trans[0].u += addWidth.x * du * trans[0].uv_w;
			trans[0].v += addWidth.y * dv * trans[0].uv_w;

			// top right
			trans[1] = transVtxTL;
			trans[1].x += addWidth.x * dx;
			trans[1].y += addWidth.y * dy;
			trans[1].u += addWidth.x * du * trans[1].uv_w;
			trans[1].v += addWidth.y * dv * trans[1].uv_w;

			// top left
			trans[2] = transVtxTL;

			// bottom left
			trans[3] = transVtxBL;

			// Triangle: BR-TR-TL
			indsOut[0] = i * 2 + 0;
			indsOut[1] = i * 2 + 1;
			indsOut[2] = i * 2 + 2;
			// Triangle: BL-BR-TL
			indsOut[3] = i * 2 + 3;
			indsOut[4] = i * 2 + 0;
			indsOut[5] = i * 2 + 2;
			trans += 4;
			indsOut += 6;

		}
	}

	*drawIndexCount = indsOut - newInds;
	inds = newInds;
	return true;
}

static bool ExpandPoints(int vertexCount, int &maxIndex, int vertsSize, u16 *&inds, int indsSize, const TransformedVertex *transformed, TransformedVertex *transformedExpanded, int *drawIndexCount, bool throughmode, float pointScale) {
	// Before we start, do a sanity check - does the output fit?
	// The expanded indices are written after the input ones, at inds + vertexCount.
	if (vertexCount + vertexCount * 6 > indsSize) {
		// Won't fit, kill the draw.
		return false;
	}
	if (vertexCount * 4 > vertsSize) {
		// Won't fit, kill the draw.
		return false;
	}

	TransformedVertex *trans = &transformedExpanded[0];

	const u16 *indsIn = (const u16 *)inds;
	u16 *newInds = inds + vertexCount;
	u16 *indsOut = newInds;

	const float offset = pointScale != 1.0f ? -pointScale * 0.5f : 0.0f;

	const float dx = 1.0f * pointScale;
	const float dy = 1.0f * pointScale;

	const float du = 1.0f / gstate_c.curTextureWidth;
	const float dv = 1.0f / gstate_c.curTextureHeight;

	maxIndex = 4 * vertexCount;
	for (int i = 0; i < vertexCount; ++i) {
		TransformedVertex transVtxTL = transformed[indsIn[i]];
		// Centering, if the logic below enables it.
		transVtxTL.x += offset;
		transVtxTL.y += offset;

		// Create the bottom right corner.
		TransformedVertex transVtxBR = transVtxTL;
		transVtxBR.x += dx;
		transVtxBR.y += dy;
		transVtxBR.u += du * transVtxTL.uv_w;
		transVtxBR.v += dv * transVtxTL.uv_w;

		// We have to turn the rectangle into two triangles, so 6 points.
		// This is 4 verts + 6 indices.

		// bottom right
		trans[0] = transVtxBR;

		// top right
		trans[1] = transVtxBR;
		trans[1].y = transVtxTL.y;
		trans[1].v = transVtxTL.v;

		// top left
		trans[2] = transVtxBR;
		trans[2].x = transVtxTL.x;
		trans[2].y = transVtxTL.y;
		trans[2].u = transVtxTL.u;
		trans[2].v = transVtxTL.v;

		// bottom left
		trans[3] = transVtxBR;
		trans[3].x = transVtxTL.x;
		trans[3].u = transVtxTL.u;

		// Triangle: BR-TR-TL
		indsOut[0] = i * 4 + 0;
		indsOut[1] = i * 4 + 1;
		indsOut[2] = i * 4 + 2;
		// Triangle: BL-BR-TL
		indsOut[3] = i * 4 + 3;
		indsOut[4] = i * 4 + 0;
		indsOut[5] = i * 4 + 2;

		trans += 4;
		indsOut += 6;
	}
	inds = newInds;
	*drawIndexCount = indsOut - newInds;
	return true;
}

// This normalizes a set of vertices in any format to SimpleVertex format, by processing away morphing AND skinning.
// The rest of the transform pipeline like lighting will go as normal, either hardware or software.
// The implementation is initially a bit inefficient but shouldn't be a big deal.
// An intermediate buffer of not-easy-to-predict size is stored at bufPtr.
u32 NormalizeVertices(SimpleVertex *sverts, u8 *bufPtr, const u8 *inPtr, int lowerBound, int upperBound, const UVScale &uvScale, const VertexDecoder *dec, u32 vertType) {
	// First, decode the vertices into a GPU compatible format. This step can be eliminated but will need a separate
	// implementation of the vertex decoder.
	// Actually if software transform is off, we could enforce it in the vertex decoder lookup before calling this,
	// avoiding having to implement it again below.
	const int count = upperBound + 1 - lowerBound;
	dec->DecodeVerts(bufPtr, inPtr + lowerBound * dec->VertexSize(), &uvScale, count);

	// The decoder has morphed and skinned them.

	VertexReader reader(bufPtr, dec->GetDecVtxFmt(), vertType);

	const u8 defaultColor[4] = {
		(u8)gstate.getMaterialAmbientR(),
		(u8)gstate.getMaterialAmbientG(),
		(u8)gstate.getMaterialAmbientB(),
		(u8)gstate.getMaterialAmbientA(),
	};

	for (int i = lowerBound; i <= upperBound; i++) {
		reader.Goto(i - lowerBound);
		SimpleVertex &sv = sverts[i];
		if (vertType & GE_VTYPE_TC_MASK) {
			reader.ReadUV(sv.uv);
		} else {
			sv.uv[0] = 0.0f;  // This will get filled in during tessellation
			sv.uv[1] = 0.0f;
		}
		if (vertType & GE_VTYPE_COL_MASK) {
			sv.color_32 = reader.ReadColor0_8888();
		} else {
			memcpy(sv.color, defaultColor, 4);
		}
		if (vertType & GE_VTYPE_NRM_MASK) {
			// Normals are generated during tessellation anyway, not sure if any need to supply
			reader.ReadNrm((float *)&sv.nrm);
		} else {
			sv.nrm.x = 0.0f;
			sv.nrm.y = 0.0f;
			sv.nrm.z = 1.0f;
		}
		reader.ReadPosAuto((float *)&sv.pos);
	}

	// Okay, there we are! Return the new type (but keep the index bits)
	return GE_VTYPE_TC_FLOAT | GE_VTYPE_COL_8888 | GE_VTYPE_NRM_FLOAT | GE_VTYPE_POS_FLOAT | (vertType & (GE_VTYPE_IDX_MASK | GE_VTYPE_THROUGH));
}

// clip space to screen space
static Vec3f ClipToScreen(const Vec4f& coords) {
	float xScale = gstate.getViewportXScale();
	float xCenter = gstate.getViewportXCenter();
	float yScale = gstate.getViewportYScale();
	float yCenter = gstate.getViewportYCenter();
	float zScale = gstate.getViewportZScale();
	float zCenter = gstate.getViewportZCenter();

	float x = coords.x * xScale / coords.w + xCenter;
	float y = coords.y * yScale / coords.w + yCenter;
	float z = coords.z * zScale / coords.w + zCenter;

	// 16 = 0xFFFF / 4095.9375
	return Vec3f(x * 16 - gstate.getOffsetX16(), y * 16 - gstate.getOffsetY16(), z);
}

static Vec3f ScreenToDrawing(const Vec3f& coords) {
	Vec3f ret;
	ret.x = coords.x * (1.0f / 16.0f);
	ret.y = coords.y * (1.0f / 16.0f);
	ret.z = coords.z;
	return ret;
}

// TODO: drawEngine is just for the vertex decoder lookup. See if we can clean that up.
// This is really just for vertex preview in the debugger, not for actual rendering!
// TODO: Support tessellation!! That's currently entirely broken (I guess maybe we'll draw the control points as something).
// count is the input vertex count (describes the draw together with prim).
bool GetCurrentDrawAsDebugVertices(DrawEngineCommon *drawEngine, GECommand cmd, GEPrimitiveType prim, GEPrimitiveType *outPrim, int count, std::vector<GPUDebugVertex> *debugVertices, std::vector<u16> *debugIndices, int *outLowerIndexBound, TransformStats *stats, DebugVertexFlags flags) {
	// This is always for the current vertices.
	u16 indexLowerBound = 0;
	u16 indexUpperBound = count - 1;

	if (!Memory::IsValidAddress(gstate_c.vertexAddr) || count == 0) {
		return false;
	}

	if ((gstate.vertType & GE_VTYPE_IDX_MASK) != GE_VTYPE_IDX_NONE && !Memory::IsValidAddress(gstate_c.indexAddr)) {
		return false;
	}

	const u32 vertTypeID = GetVertTypeID(gstate.vertType, gstate.getUVGenMode());
	const bool throughMode = (vertTypeID & GE_VTYPE_THROUGH) != 0;

	// Two expansions happen in here, and both multiply the input count, so a fixed 65536 wasn't
	// enough: index generation turns strips/fans into up to 3 indices per input index, and then
	// RunSoftwareTransform can expand points/lines/rects to 6 more each, written after those.
	std::vector<u16> indexTemp;
	indexTemp.resize((size_t)count * 3 * 7 + 32);

	// First, inspect the indices to find the range we need to decode.
	const u8 *indsPtr = Memory::GetPointerUnchecked(gstate_c.indexAddr);
	if ((vertTypeID & GE_VTYPE_IDX_MASK) != GE_VTYPE_IDX_NONE) {
		const u16_le *inds16 = (const u16_le *)indsPtr;
		const u32_le *inds32 = (const u32_le *)indsPtr;
		if (indsPtr) {
			GetIndexBounds(indsPtr, count, vertTypeID, &indexLowerBound, &indexUpperBound);
		} else {
			// Bad index buffer.
			return false;
		}
	} else {
		// No indices, so we just use the count as the upper bound.
		indexUpperBound = count - 1;
		indexLowerBound = 0;
	}

	const int verticesToDecode = indexUpperBound + 1 - indexLowerBound;

	const u8 *verts = Memory::GetPointerUnchecked(gstate_c.vertexAddr);

	std::vector<u8> vertsTemp;

	// Next, run the vertex decoder. We enforce software skinning here.
	VertexDecoder *dec = drawEngine->GetVertexDecoder(vertTypeID);
	const int stride = (int)dec->GetDecVtxFmt().stride;
	vertsTemp.resize(stride * verticesToDecode + 32);  // Add some padding bytes for "over-writes".

	const u8 *startPos = verts + indexLowerBound * dec->VertexSize();

	bool savedVertexFullAlpha = gstate_c.vertexFullAlpha;
	const UVScale uvScale = LoadUVScaleOffset(gstate);
	dec->DecodeVerts(vertsTemp.data(), startPos, &uvScale, verticesToDecode);
	gstate_c.vertexFullAlpha = savedVertexFullAlpha;

	int numDecodedVerts = verticesToDecode;
	u16 *inds = indexTemp.data();

	if (!(flags & DebugVertexFlags::Transformed)) {
		// Output the untransformed vertices (although with skinning and morph baked-in from decode),
		// and the original indices. Might be interesting to look at.
		debugVertices->resize(verticesToDecode);
		VertexReader reader(vertsTemp.data(), dec->GetDecVtxFmt(), vertTypeID);

		const u8 defaultColor[4] = {
			(u8)gstate.getMaterialAmbientR(),
			(u8)gstate.getMaterialAmbientG(),
			(u8)gstate.getMaterialAmbientB(),
			(u8)gstate.getMaterialAmbientA(),
		};

		for (int i = 0; i < verticesToDecode; i++) {
			reader.Goto(i);
			GPUDebugVertex &sv = (*debugVertices)[i];
			sv = {};
			if (vertTypeID & GE_VTYPE_TC_MASK) {
				reader.ReadUV(&sv.u);
			} else {
				sv.u = 0.0f;
				sv.v = 0.0f;
			}
			if (vertTypeID & GE_VTYPE_COL_MASK) {
				sv.color0_32 = reader.ReadColor0_8888();
			} else {
				memcpy(sv.c0, defaultColor, 4);
			}

			if (vertTypeID & GE_VTYPE_NRM_MASK) {
				reader.ReadNrm((float *)&sv.nx);
			} else {
				sv.nx = 0.0f;
				sv.ny = 0.0f;
				sv.nz = 1.0f;
			}

			if (vertTypeID & GE_VTYPE_WEIGHT_MASK) {
				reader.ReadWeights(sv.weights);
			}

			reader.ReadPosAuto((float *)&sv.x);
		}

		// One index per vertex of the draw. The decoded vertices start at indexLowerBound.
		switch (vertTypeID & GE_VTYPE_IDX_MASK) {
		case GE_VTYPE_IDX_NONE:
			debugIndices->clear();  // it's just a sequence, effectively.
			break;
		case GE_VTYPE_IDX_8BIT:
			debugIndices->resize(count);
			for (int i = 0; i < count; i++) {
				(*debugIndices)[i] = ((const u8 *)indsPtr)[i];
			}
			break;
		case GE_VTYPE_IDX_16BIT:
			debugIndices->resize(count);
			for (int i = 0; i < count; i++) {
				(*debugIndices)[i] = ((const u16_le *)indsPtr)[i];
			}
			break;
		case GE_VTYPE_IDX_32BIT:
			debugIndices->resize(count);
			for (int i = 0; i < count; i++) {
				(*debugIndices)[i] = ((const u32_le *)indsPtr)[i];
			}
			break;
		}

		*outLowerIndexBound = indexLowerBound;
		*outPrim = prim;  // before it changes.

		if (stats) {
			// We're not running transform, so no stats.
			*stats = {};
		}
		return true;
	}

	IndexGenerator indexGen;
	indexGen.Setup(indexTemp.data());
	const int indexOffset = -indexLowerBound;

	// This corresponds to DecodeInds in DrawEngineCommon.
	const bool clockwise = true;
	switch ((vertTypeID & GE_VTYPE_IDX_MASK)) {
	case GE_VTYPE_IDX_NONE:
		indexGen.AddPrim(prim, count, indexOffset, true);
		break;
	case GE_VTYPE_IDX_8BIT:
		indexGen.TranslatePrim(prim, count, (const u8 *)indsPtr, indexOffset, clockwise);
		break;
	case GE_VTYPE_IDX_16BIT:
		indexGen.TranslatePrim(prim, count, (const u16_le *)indsPtr, indexOffset, clockwise);
		break;
	case GE_VTYPE_IDX_32BIT:
		indexGen.TranslatePrim(prim, count, (const u32_le *)indsPtr, indexOffset, clockwise);
		break;
	}

	// After index generation, strips and fans have been collapsed to triangles.
	switch (prim) {
	case GE_PRIM_LINE_STRIP:
		prim = GE_PRIM_LINES;
		break;
	case GE_PRIM_TRIANGLE_FAN:
	case GE_PRIM_TRIANGLE_STRIP:
		prim = GE_PRIM_TRIANGLES;
		break;
	default:
		break;
	}

	int generatedIndices = indexGen.VertexCount();

	// We need two temp buffers, transformed and transformedExpanded (the latter is only used for non-triangle primitives).
	std::vector<TransformedVertex> transformed(65536);
	std::vector<TransformedVertex> transformedExpanded(65536);
	// OK, time to run the software transform on these.
	SoftwareTransformParams params{};
	SoftwareTransformResult result{};
	params.allowClear = false;
	params.decoded = vertsTemp.data();
	params.transformed = transformed.data();
	params.transformedExpanded = transformedExpanded.data();
	params.pointScale = cmd == GE_CMD_BOUNDINGBOX ? 4.0f : 1.0f;  // Just make them more visible, for eas of debugging.

	RunSoftwareTransform(params, prim, vertTypeID, dec->GetDecVtxFmt(), numDecodedVerts, 65536, generatedIndices, inds, (int)indexTemp.size(), &result);

	// Output of software transform is always an indexed triangle list (or nothing).
	if (result.drawIndexCount == 0) {
		// Not a failure, but everything got culled.
		debugVertices->clear();
		debugIndices->clear();
		if (stats) {
			*stats = result.stats;
		}
		return true;
	}

	prim = GE_PRIM_TRIANGLES;

	if (stats) {
		*stats = result.stats;
	}
	// Convert the transformed outputs.

	gstate_c.vertexFullAlpha = savedVertexFullAlpha;

	// Supply indices in a correctly-sized vector.
	debugIndices->resize(result.drawIndexCount);
	memcpy(debugIndices->data(), inds, result.drawIndexCount * sizeof(u16));

	const bool applyOffset = (flags & DebugVertexFlags::DrawCoords) && !throughMode;
	const float offsetX = applyOffset ? -gstate.getOffsetX() : 0.0f;
	const float offsetY = applyOffset ? -gstate.getOffsetY() : 0.0f;

	// Convert the transformed vertices to the debug vertex format.
	debugVertices->resize(result.drawVertexCount);
	for (int i = 0; i < result.drawVertexCount; i++) {
		const TransformedVertex &vtx = result.drawBuffer[i];
		GPUDebugVertex &dv = (*debugVertices)[i];
		dv.x = vtx.x + offsetX;
		dv.y = vtx.y + offsetY;
		dv.z = vtx.z;
		dv.w = vtx.pos_w;
		dv.u = vtx.u;
		dv.v = vtx.v;
		dv.fog = vtx.fog;
		dv.c0[0] = (vtx.color0_32 >> 24) & 0xFF;
		dv.c0[1] = (vtx.color0_32 >> 16) & 0xFF;
		dv.c0[2] = (vtx.color0_32 >> 8) & 0xFF;
		dv.c0[3] = vtx.color0_32 & 0xFF;
		dv.c1[0] = (vtx.color1_32 >> 24) & 0xFF;
		dv.c1[1] = (vtx.color1_32 >> 16) & 0xFF;
		dv.c1[2] = (vtx.color1_32 >> 8) & 0xFF;
		dv.c1[3] = vtx.color1_32 & 0xFF;
	}
	*outPrim = prim;
	// The index generator already took indexLowerBound off.
	*outLowerIndexBound = 0;
	return true;
}
