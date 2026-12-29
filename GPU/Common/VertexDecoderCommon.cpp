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

#include "ppsspp_config.h"

#include <algorithm>
#include <cmath>
#include <vector>
#include <string>

#include "Common/CommonTypes.h"
#include "Common/Data/Convert/ColorConv.h"
#include "Common/Data/Text/StringWriter.h"
#include "Common/Math/CrossSIMD.h"
#include "Common/Log.h"
#include "Common/LogReporting.h"
#include "Core/ConfigValues.h"
#include "Core/HDRemaster.h"
#include "Core/MIPS/JitCommon/JitCommon.h"
#include "Core/Util/AudioFormat.h"  // for clamp_u8
#include "GPU/Common/ShaderCommon.h"
#include "GPU/Common/VertexReader.h"
#include "GPU/GPUState.h"
#include "GPU/ge_constants.h"
#include "GPU/Math3D.h"
#include "GPU/Common/VertexDecoderCommon.h"
#include "GPU/Common/VertexDecoderHandwritten.h"

static const u8 tcsize[4] = { 0, 2, 4, 8 }, tcalign[4] = { 0, 1, 2, 4 };
static const u8 colsize[8] = { 0, 0, 0, 0, 2, 2, 2, 4 }, colalign[8] = { 0, 0, 0, 0, 2, 2, 2, 4 };
static const u8 nrmsize[4] = { 0, 3, 6, 12 }, nrmalign[4] = { 0, 1, 2, 4 };
static const u8 possize[4] = { 3, 3, 6, 12 }, posalign[4] = { 1, 1, 2, 4 };
static const u8 wtsize[4] = { 0, 1, 2, 4 }, wtalign[4] = { 0, 1, 2, 4 };

static constexpr bool validateJit = false;

// This array might only be used when non-jitted - when jitted, the matrix is kept in registers whenever possible.
alignas(16) static float skinMatrix[12];

inline int align(int n, int align) {
	return (n + (align - 1)) & ~(align - 1);
}

static int DecFmtSize(u8 fmt) {
	switch (fmt) {
	case DEC_NONE: return 0;
	case DEC_FLOAT_1: return 4;
	case DEC_FLOAT_2: return 8;
	case DEC_FLOAT_3: return 12;
	case DEC_FLOAT_4: return 16;
	case DEC_S8_3: return 4;
	case DEC_S16_3: return 8;
	case DEC_U8_1: return 4;
	case DEC_U8_2: return 4;
	case DEC_U8_3: return 4;
	case DEC_U8_4: return 4;
	case DEC_U16_1: return 4;
	case DEC_U16_2: return 4;
	case DEC_U16_3: return 8;
	case DEC_U16_4: return 8;
	default:
		return 0;
	}
}

const char *DecFmtComponentToString(u8 fmt) {
	switch (fmt) {
	case DEC_NONE: return "NONE";
	case DEC_FLOAT_1: return "FLOAT_1";
	case DEC_FLOAT_2: return "FLOAT_2";
	case DEC_FLOAT_3: return "FLOAT_3";
	case DEC_FLOAT_4: return "FLOAT_4";
	case DEC_S8_3: return "S8_3";
	case DEC_S16_3: return "S16_3";
	case DEC_U8_1:  return "U8_1";
	case DEC_U8_2:  return "U8_2";
	case DEC_U8_3:  return "U8_3";
	case DEC_U8_4:  return "U8_4";
	case DEC_U16_1: return "U16_1";
	case DEC_U16_2: return "U16_2";
	case DEC_U16_3: return "U16_3";
	case DEC_U16_4: return "U16_4";
	default: return "UNKNOWN";
	}
}

std::string DecVtxFormat::ToString() const {
	char buf[256];
	StringWriter w(buf, sizeof(buf));
	if (w0fmt) {
		w.F("W0: %s ", DecFmtComponentToString(w0fmt));
	}
	w.F("W1: %s ", DecFmtComponentToString(w1fmt));
	w.F("UV: %s ", DecFmtComponentToString(uvfmt));
	w.F("C0: %s ", DecFmtComponentToString(c0fmt));
	w.F("C1: %s ", DecFmtComponentToString(c1fmt));
	w.F("N: %s", DecFmtComponentToString(nrmfmt));
	if (cpuLit) {
		w.C(" CPU lit");
	}
	return w.as_string();
}

void DecVtxFormat::ComputeID() {
	id = w0fmt | (w1fmt << 4) | (uvfmt << 8) | (c0fmt << 12) | (c1fmt << 16) | (nrmfmt << 20) | ((cpuLit ? 1 : 0) << 24);
}

void DecVtxFormat::InitializeFromID(uint32_t id) {
	this->id = id;
	w0fmt = ((id) & 0xF);
	w1fmt = ((id >> 4) & 0xF);
	uvfmt = ((id >> 8) & 0xF);
	c0fmt = ((id >> 12) & 0xF);
	c1fmt = ((id >> 16) & 0xF);
	nrmfmt = ((id >> 20) & 0xF);
	cpuLit = (id >> 24) & 1;
	w0off = 0;
	w1off = w0off + DecFmtSize(w0fmt);
	uvoff = w1off + DecFmtSize(w1fmt);
	c0off = uvoff + DecFmtSize(uvfmt);
	c1off = c0off + DecFmtSize(c0fmt);
	nrmoff = c1off + DecFmtSize(c1fmt);
	posoff = nrmoff + DecFmtSize(nrmfmt);
	cpuLitOff = 0;
	stride = posoff + DecFmtSize(PosFmt());
}

void GetIndexBounds(const void *inds, int count, u32 vertType, u16 *indexLowerBound, u16 *indexUpperBound) {
	// Find index bounds. Could cache this in display lists.
	// Also, this could be greatly sped up with SSE2/NEON, although rarely a bottleneck, and some compilers
	// autovectorize this just fine. (Though, it should be noted, MSVC generates really crap code here...).
	u32 idx = vertType & GE_VTYPE_IDX_MASK;
	if (idx == GE_VTYPE_IDX_16BIT) {
		uint16_t upperBound = 0;
		uint16_t lowerBound = 0xFFFF;
		const u16_le *ind16 = (const u16_le *)inds;
		for (int i = 0; i < count; i++) {
			const u16 value = ind16[i];
			if (value > upperBound)
				upperBound = value;
			if (value < lowerBound)
				lowerBound = value;
		}
		*indexLowerBound = lowerBound;
		*indexUpperBound = upperBound;
	} else if (idx == GE_VTYPE_IDX_8BIT) {
		uint8_t upperBound = 0;
		uint8_t lowerBound = 0xFF;
		const u8 *ind8 = (const u8 *)inds;
		for (int i = 0; i < count; i++) {
			const u8 value = ind8[i];
			if (value > upperBound)
				upperBound = value;
			if (value < lowerBound)
				lowerBound = value;
		}
		*indexLowerBound = lowerBound;
		*indexUpperBound = upperBound;
	} else if (idx == GE_VTYPE_IDX_32BIT) {
		int lowerBound = 0x7FFFFFFF;
		int upperBound = 0;
		bool oob = false;
		const u32_le *ind32 = (const u32_le *)inds;
		for (int i = 0; i < count; i++) {
			// The PSP ignores the upper 16 bits, so only the low ones count.
			const u16 value = (u16)ind32[i];
			// Games setting the upper bits should be rare, so report them.
			if (ind32[i] != value) {
				oob = true;
			}
			if (value > upperBound)
				upperBound = value;
			if (value < lowerBound)
				lowerBound = value;
		}
		*indexLowerBound = (u16)lowerBound;
		*indexUpperBound = (u16)upperBound;
		if (oob) {
			// Report kind 859. Collecting a lot of these but I think they're mostly noise from bad display lists.
			ERROR_LOG(Log::G3D, "GetIndexBounds: Index outside 16-bit range");
		}
	} else {
		*indexLowerBound = 0;
		if (count > 0) {
			*indexUpperBound = count - 1;
		} else {
			*indexUpperBound = 0;
		}
	}
}

bool IsValidIndexedDrawRange(u32 vertexAddr, u32 indexAddr, int count, u32 vertType, int vertexSize) {
	const u32 idx = vertType & GE_VTYPE_IDX_MASK;
	const int indexShift = (idx >> GE_VTYPE_IDX_SHIFT) - 1;
	if (!Memory::IsValidRange(indexAddr, count << indexShift)) {
		return false;
	}
	// Indices are at most 16 bits, so this usually saves looking at them.
	const u32 maxIndex = idx == GE_VTYPE_IDX_8BIT ? 0xFF : 0xFFFF;
	if (Memory::IsValidRange(vertexAddr, (maxIndex + 1) * vertexSize)) {
		return true;
	}
	if (count <= 0) {
		return true;
	}
	u16 lowerBound, upperBound;
	GetIndexBounds(Memory::GetPointerUnchecked(indexAddr), count, vertType, &lowerBound, &upperBound);
	return Memory::IsValidRange(vertexAddr, (upperBound + 1) * vertexSize);
}

void PrintDecodedVertex(const VertexReader &vtx) {
	if (vtx.hasNormal()) {
		float nrm[3];
		vtx.ReadNrm(nrm);
		printf("N: %f %f %f\n", nrm[0], nrm[1], nrm[2]);
	}
	if (vtx.hasUV()) {
		float uv[2];
		vtx.ReadUV(uv);
		printf("TC: %f %f\n", uv[0], uv[1]);
	}
	if (vtx.hasColor0()) {
		float col0[4];
		vtx.ReadColor0(col0);
		printf("C0: %f %f %f %f\n", col0[0], col0[1], col0[2], col0[3]);
	}
	if (vtx.hasColor1()) {
		float col1[3];
		vtx.ReadColor1(col1);
		printf("C1: %f %f %f\n", col1[0], col1[1], col1[2]);
	}
	// Etc..
	float pos[3];
	vtx.ReadPosAuto(pos);
	printf("P: %f %f %f\n", pos[0], pos[1], pos[2]);
}

void VertexDecoder::ComputeSkinMatrix(const float weights[8]) const {
	const int count = nweights;
#if PPSSPP_ARCH(SSE2)
	__m128 skin0 = _mm_setzero_ps();
	__m128 skin1 = _mm_setzero_ps();
	__m128 skin2 = _mm_setzero_ps();
	for (int j = 0; j < count; j++) {
		const float *bone = &gstate.boneMatrix[j * 12];
		if (weights[j] != 0.0f) {
			__m128 w = _mm_set1_ps(weights[j]);
			skin0 = _mm_add_ps(skin0, _mm_mul_ps(_mm_loadu_ps(bone), w));
			skin1 = _mm_add_ps(skin1, _mm_mul_ps(_mm_loadu_ps(bone + 4), w));
			skin2 = _mm_add_ps(skin2, _mm_mul_ps(_mm_loadu_ps(bone + 8), w));
		}
	}
	_mm_store_ps(skinMatrix, skin0);
	_mm_store_ps(skinMatrix + 4, skin1);
	_mm_store_ps(skinMatrix + 8, skin2);
#elif PPSSPP_ARCH(ARM_NEON)
	float32x4_t skin0 = vdupq_n_f32(0.0f);
	float32x4_t skin1 = vdupq_n_f32(0.0f);
	float32x4_t skin2 = vdupq_n_f32(0.0f);
	for (int j = 0; j < count; j++) {
		const float *bone = &gstate.boneMatrix[j * 12];
#if PPSSPP_ARCH(ARM64_NEON)
		// Every weight, fused, like the vertex JIT (and no branch on varying weights).
		const float32x4_t w = vdupq_n_f32(weights[j]);
		skin0 = vfmaq_f32(skin0, vld1q_f32(bone), w);
		skin1 = vfmaq_f32(skin1, vld1q_f32(bone + 4), w);
		skin2 = vfmaq_f32(skin2, vld1q_f32(bone + 8), w);
#else
		if (weights[j] != 0.0f) {
			float32x4_t w = vdupq_n_f32(weights[j]);
			skin0 = vaddq_f32(skin0, vmulq_f32(vld1q_f32(bone), w));
			skin1 = vaddq_f32(skin1, vmulq_f32(vld1q_f32(bone + 4), w));
			skin2 = vaddq_f32(skin2, vmulq_f32(vld1q_f32(bone + 8), w));
		}
#endif
	}
	vst1q_f32(skinMatrix, skin0);
	vst1q_f32(skinMatrix + 4, skin1);
	vst1q_f32(skinMatrix + 8, skin2);
#else
	memset(skinMatrix, 0, sizeof(skinMatrix));
	for (int j = 0; j < count; j++) {
		const float *bone = &gstate.boneMatrix[j * 12];
		if (weights[j] != 0.0f) {
			for (int i = 0; i < 12; i++) {
				skinMatrix[i] += weights[j] * bone[i];
			}
		}
	}
#endif
}

void VertexDecoder::Step_WeightsU8Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	const u8 *wdata = (const u8*)(ptr);
	float weights[8];
	const int nweights = dec->nweights;
	for (int j = 0; j < nweights; j++)
		weights[j] = wdata[j] * (1.0f / 128.0f);
	dec->ComputeSkinMatrix(weights);
}

void VertexDecoder::Step_WeightsU16Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	const u16_le *wdata = (const u16_le *)(ptr);
	float weights[8];
	const int nweights = dec->nweights;
	for (int j = 0; j < nweights; j++)
		weights[j] = wdata[j] * (1.0f / 32768.0f);
	dec->ComputeSkinMatrix(weights);
}

void VertexDecoder::Step_WeightsFloatSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	const float_le *wdata = (const float_le *)(ptr);
	dec->ComputeSkinMatrix(wdata);
}

void VertexDecoder::Step_TcU8ToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	// u32 to write two bytes of zeroes for free.
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const u8 *uvdata = (const u8*)(ptr + dec->tcoff);
	uv[0] = uvdata[0] * (1.0f / 128.0f);
	uv[1] = uvdata[1] * (1.0f / 128.0f);
}

void VertexDecoder::Step_TcU16ToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const u16_le *uvdata = (const u16_le *)(ptr + dec->tcoff);
	uv[0] = uvdata[0] * (1.0f / 32768.0f);
	uv[1] = uvdata[1] * (1.0f / 32768.0f);
}

void VertexDecoder::Step_TcU16DoubleToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float*)(decoded + dec->decFmt.uvoff);
	const u16_le *uvdata = (const u16_le *)(ptr + dec->tcoff);
	uv[0] = uvdata[0] * (1.0f / 16384.0f);
	uv[1] = uvdata[1] * (1.0f / 16384.0f);
}

void VertexDecoder::Step_TcU16ThroughToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const u16_le *uvdata = (const u16_le *)(ptr + dec->tcoff);
	uv[0] = uvdata[0];
	uv[1] = uvdata[1];

	gstate_c.vertBounds.minU = std::min(gstate_c.vertBounds.minU, (u16)uvdata[0]);
	gstate_c.vertBounds.maxU = std::max(gstate_c.vertBounds.maxU, (u16)uvdata[0]);
	gstate_c.vertBounds.minV = std::min(gstate_c.vertBounds.minV, (u16)uvdata[1]);
	gstate_c.vertBounds.maxV = std::max(gstate_c.vertBounds.maxV, (u16)uvdata[1]);
}

void VertexDecoder::Step_TcU16ThroughDoubleToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const u16_le *uvdata = (const u16_le *)(ptr + dec->tcoff);
	uv[0] = uvdata[0] * 2;
	uv[1] = uvdata[1] * 2;
}

void VertexDecoder::Step_TcFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const float_le *uvdata = (const float_le *)(ptr + dec->tcoff);
	uv[0] = uvdata[0];
	uv[1] = uvdata[1];
}

void VertexDecoder::Step_TcFloatThrough(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const float_le *uvdata = (const float_le *)(ptr + dec->tcoff);
	uv[0] = uvdata[0];
	uv[1] = uvdata[1];
}

// The steps track the bounds of 16-bit through-mode UVs. For float ones, this does it after decoding instead, so
// it doesn't need code in every JIT. Reads the source, since the decoded vertices can be in write-combined memory.
void VertexDecoder::UpdateFloatThroughBounds(const u8 *startPtr, int count) const {
	float minU = 65535.0f, minV = 65535.0f;
	float maxU = 0.0f, maxV = 0.0f;
	const u8 *ptr = startPtr + tcoff;
	for (int i = 0; i < count; i++, ptr += size) {
		const float_le *uvdata = (const float_le *)ptr;
		const float u = uvdata[0];
		const float v = uvdata[1];
		// In this order, NaNs are ignored.
		minU = std::min(minU, u);
		maxU = std::max(maxU, u);
		minV = std::min(minV, v);
		maxV = std::max(maxV, v);
	}
	KnownVertexBounds &bounds = gstate_c.vertBounds;
	bounds.minU = std::min(bounds.minU, (u16)std::max(minU, 0.0f));
	bounds.minV = std::min(bounds.minV, (u16)std::max(minV, 0.0f));
	bounds.maxU = std::max(bounds.maxU, (u16)ceilf(std::min(maxU, 65535.0f)));
	bounds.maxV = std::max(bounds.maxV, (u16)ceilf(std::min(maxV, 65535.0f)));
}

void VertexDecoder::Step_TcU8Prescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const u8 *uvdata = (const u8 *)(ptr + dec->tcoff);
	uv[0] = PrescaleUV((float)uvdata[0] * (1.f / 128.f), dec->prescaleUV_->uScale, dec->prescaleUV_->uOff);
	uv[1] = PrescaleUV((float)uvdata[1] * (1.f / 128.f), dec->prescaleUV_->vScale, dec->prescaleUV_->vOff);
}

void VertexDecoder::Step_TcU16Prescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const u16_le *uvdata = (const u16_le *)(ptr + dec->tcoff);
	uv[0] = PrescaleUV((float)uvdata[0] * (1.f / 32768.f), dec->prescaleUV_->uScale, dec->prescaleUV_->uOff);
	uv[1] = PrescaleUV((float)uvdata[1] * (1.f / 32768.f), dec->prescaleUV_->vScale, dec->prescaleUV_->vOff);
}

void VertexDecoder::Step_TcU16DoublePrescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const u16_le *uvdata = (const u16_le *)(ptr + dec->tcoff);
	uv[0] = PrescaleUV((float)uvdata[0] * (1.f / 16384.f), dec->prescaleUV_->uScale, dec->prescaleUV_->uOff);
	uv[1] = PrescaleUV((float)uvdata[1] * (1.f / 16384.f), dec->prescaleUV_->vScale, dec->prescaleUV_->vOff);
}

void VertexDecoder::Step_TcFloatPrescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *uv = (float *)(decoded + dec->decFmt.uvoff);
	const float_le *uvdata = (const float_le *)(ptr + dec->tcoff);
	uv[0] = PrescaleUV(uvdata[0], dec->prescaleUV_->uScale, dec->prescaleUV_->uOff);
	uv[1] = PrescaleUV(uvdata[1], dec->prescaleUV_->vScale, dec->prescaleUV_->vOff);
}

void VertexDecoder::Step_TcU8MorphToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	const u8 *uvdata = (const u8 *)(ptr + dec->tcoff);

	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];

		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;

		uvdata += onesize;
	}

	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0] * (1.f / 128.f);
	out[1] = uv[1] * (1.f / 128.f);
}

// Just two channels, barely worth SIMD.
void VertexDecoder::Step_TcU16MorphToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	const u8 *b_uvdata = ptr + dec->tcoff;

	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];
		const u16 *uvdata = (const u16 *)(b_uvdata);
		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;
		b_uvdata += onesize;
	}

	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0] * (1.f / 32768.f);
	out[1] = uv[1] * (1.f / 32768.f);
}

void VertexDecoder::Step_TcU16DoubleMorphToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];
		const u16_le *uvdata = (const u16_le *)(ptr + onesize * n + dec->tcoff);

		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;
	}

	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0] * (1.f / 16384.f);
	out[1] = uv[1] * (1.f / 16384.f);
}

void VertexDecoder::Step_TcFloatMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];
		const float_le *uvdata = (const float_le *)(ptr + onesize*n + dec->tcoff);

		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;
	}

	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0];
	out[1] = uv[1];
}

void VertexDecoder::Step_TcU8PrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	const u8 *uvdata = (const u8 *)(ptr + dec->tcoff);
	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];

		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;

		uvdata += onesize;
	}
	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0] * dec->prescaleUV_->uScale * (1.f / 128.f) + dec->prescaleUV_->uOff;
	out[1] = uv[1] * dec->prescaleUV_->vScale * (1.f / 128.f) + dec->prescaleUV_->vOff;
}

void VertexDecoder::Step_TcU16PrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	const u8 *b_uvdata = ptr + dec->tcoff;
	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];
		const u16_le *uvdata = (const u16_le *)(b_uvdata);

		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;

		b_uvdata += onesize;
	}

	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0] * dec->prescaleUV_->uScale * (1.f / 32768.f) + dec->prescaleUV_->uOff;
	out[1] = uv[1] * dec->prescaleUV_->vScale * (1.f / 32768.f) + dec->prescaleUV_->vOff;
}

void VertexDecoder::Step_TcU16DoublePrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];
		const u16_le *uvdata = (const u16_le *)(ptr + onesize * n + dec->tcoff);

		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;
	}

	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0] * dec->prescaleUV_->uScale * (1.f / 16384.f) + dec->prescaleUV_->uOff;
	out[1] = uv[1] * dec->prescaleUV_->vScale * (1.f / 16384.f) + dec->prescaleUV_->vOff;
}

void VertexDecoder::Step_TcFloatPrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float uv[2] = { 0, 0 };
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];
		const float_le *uvdata = (const float_le *)(ptr + onesize * n + dec->tcoff);

		uv[0] += (float)uvdata[0] * w;
		uv[1] += (float)uvdata[1] * w;
	}

	float *out = (float *)(decoded + dec->decFmt.uvoff);
	out[0] = uv[0] * dec->prescaleUV_->uScale + dec->prescaleUV_->uOff;
	out[1] = uv[1] * dec->prescaleUV_->vScale + dec->prescaleUV_->vOff;
}

void VertexDecoder::Step_ColorInvalid(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	// Do nothing.  This is only here to prevent crashes.
}

void VertexDecoder::Step_Color565(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	u16 cdata = *(const u16_le *)(ptr + dec->coloff);
	u32 *c = (u32 *)(decoded + dec->decFmt.c0off);
	*c = RGB565ToRGBA8888(cdata);
}

void VertexDecoder::Step_Color5551(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	u16 cdata = *(const u16_le *)(ptr + dec->coloff);
	int alpha = (cdata >> 15);
	if (!alpha) {
		gstate_c.vertexFullAlpha = false;
	}
	u32 *c = (u32 *)(decoded + dec->decFmt.c0off);
	*c = RGBA5551ToRGBA8888(cdata);
}

void VertexDecoder::Step_Color4444(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	u16 cdata = *(const u16_le *)(ptr + dec->coloff);
	if ((cdata >> 12) != 0xF) {
		gstate_c.vertexFullAlpha = false;
	}
	u32 *c = (u32 *)(decoded + dec->decFmt.c0off);
	*c = RGBA4444ToRGBA8888(cdata);
}

void VertexDecoder::Step_Color8888(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	const u8 *cdata = (const u8*)(ptr + dec->coloff);
	if (cdata[3] != 255) {
		gstate_c.vertexFullAlpha = false;
	}
	u8 *c = decoded + dec->decFmt.c0off;
	memcpy(c, cdata, sizeof(u8) * 4);
}

void VertexDecoder::Step_Color565Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float col[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		float w = gstate_c.morphWeights[n];
		u16 cdata = *(const u16_le *)(ptr + onesize * n + dec->coloff);
		col[0] += w * (cdata & 0x1f) * (255.0f / 31.0f);
		col[1] += w * ((cdata >> 5) & 0x3f) * (255.0f / 63.0f);
		col[2] += w * ((cdata >> 11) & 0x1f) * (255.0f / 31.0f);
	}
	u8 *c = decoded + dec->decFmt.c0off;
	for (int i = 0; i < 3; i++) {
		c[i] = clamp_u8((int)col[i]);
	}
	c[3] = 255;
	// Always full alpha. (Is this true??)
}

void VertexDecoder::Step_Color5551Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float col[4]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		float w = gstate_c.morphWeights[n];
		u16 cdata = *(const u16_le *)(ptr + onesize * n + dec->coloff);
		col[0] += w * (cdata & 0x1f) * (255.0f / 31.0f);
		col[1] += w * ((cdata >> 5) & 0x1f) * (255.0f / 31.0f);
		col[2] += w * ((cdata >> 10) & 0x1f) * (255.0f / 31.0f);
		col[3] += w * ((cdata >> 15) ? 255.0f : 0.0f);
	}
	u8 *c = decoded + dec->decFmt.c0off;
	for (int i = 0; i < 4; i++) {
		c[i] = clamp_u8((int)col[i]);
	}
	gstate_c.vertexFullAlpha = gstate_c.vertexFullAlpha && col[3] >= 255.0f;
}

void VertexDecoder::Step_Color4444Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float col[4]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		float w = gstate_c.morphWeights[n];
		u16 cdata = *(const u16_le *)(ptr + onesize * n + dec->coloff);
		for (int j = 0; j < 4; j++)
			col[j] += w * ((cdata >> (j * 4)) & 0xF) * (255.0f / 15.0f);
	}
	u8 *c = decoded + dec->decFmt.c0off;
	for (int i = 0; i < 4; i++) {
		c[i] = clamp_u8((int)col[i]);
	}
	gstate_c.vertexFullAlpha = gstate_c.vertexFullAlpha && col[3] >= 255.0f;
}

void VertexDecoder::Step_Color8888Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	const int onesize = dec->onesize_;
	const int morphcount = dec->morphcount;
	const int coloff = dec->coloff;
	const u8 *cdata = (const u8*)(ptr + coloff);
#ifdef CROSSSIMD_SLOW
	float col[4]{};
	for (int n = 0; n < morphcount; n++) {
		const float w = gstate_c.morphWeights[n];
		for (int j = 0; j < 4; j++)
			col[j] += (float)cdata[j] * w;
		cdata += onesize;
	}
	u8 *c = decoded + dec->decFmt.c0off;
	for (int i = 0; i < 4; i++) {
		c[i] = clamp_u8((int)col[i]);
	}
	gstate_c.vertexFullAlpha = gstate_c.vertexFullAlpha && (int)col[3] >= 255;
#else
	const float *weights = gstate_c.morphWeights;
	Vec4F32 sum = Vec4F32::Zero();
	for (int n = 0; n < morphcount; n++) {
		sum += Vec4F32::LoadConvertU8(cdata) * weights[n];
		cdata += onesize;
	}

	u8 *c = decoded + dec->decFmt.c0off;
	sum.StoreConvertToU8(c);

	gstate_c.vertexFullAlpha = gstate_c.vertexFullAlpha && sum.GetLane<3>() >= 255.0f;
#endif
}

void VertexDecoder::Step_NormalS8(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	s8 *normal = (s8 *)(decoded + dec->decFmt.nrmoff);
	const s8 *sv = (const s8*)(ptr + dec->nrmoff);
	for (int j = 0; j < 3; j++)
		normal[j] = sv[j];
	normal[3] = 0;
}

void VertexDecoder::Step_NormalS8ToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	const s8 *sv = (const s8*)(ptr + dec->nrmoff);
	normal[0] = (float)sv[0] * (1.0f / 128.0f);
	normal[1] = (float)sv[1] * (1.0f / 128.0f);
	normal[2] = (float)sv[2] * (1.0f / 128.0f);
}

void VertexDecoder::Step_NormalS16(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	s16 *normal = (s16 *)(decoded + dec->decFmt.nrmoff);
	const s16_le *sv = (const s16_le *)(ptr + dec->nrmoff);
	for (int j = 0; j < 3; j++)
		normal[j] = sv[j];
	normal[3] = 0;
}

void VertexDecoder::Step_NormalFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	u32 *normal = (u32 *)(decoded + dec->decFmt.nrmoff);
	const u32_le *fv = (const u32_le *)(ptr + dec->nrmoff);
	for (int j = 0; j < 3; j++)
		normal[j] = fv[j];
}

void VertexDecoder::Step_NormalS8Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	const s8 *sv = (const s8*)(ptr + dec->nrmoff);
	const float fn[3] = { sv[0] * (1.0f / 128.0f), sv[1] * (1.0f / 128.0f), sv[2] * (1.0f / 128.0f) };
	Norm3ByMatrix43(normal, fn, skinMatrix);
}

void VertexDecoder::Step_NormalS16Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	const s16_le *sv = (const s16_le *)(ptr + dec->nrmoff);
	const float fn[3] = { sv[0] * (1.0f / 32768.0f), sv[1] * (1.0f / 32768.0f), sv[2] * (1.0f / 32768.0f) };
	Norm3ByMatrix43(normal, fn, skinMatrix);
}

void VertexDecoder::Step_NormalFloatSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	const float_le *fn = (const float_le *)(ptr + dec->nrmoff);
	Norm3ByMatrix43(normal, fn, skinMatrix);
}

void VertexDecoder::Step_NormalS8Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
#ifdef CROSSSIMD_SLOW
	float acc[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	const s8 *bv = (const s8 *)(ptr + dec->nrmoff);
	for (int n = 0; n < morphcount; n++) {
		const float multiplier = gstate_c.morphWeights[n] * (1.0f / 128.0f);
		for (int j = 0; j < 3; j++)
			acc[j] += bv[j] * multiplier;
		bv += onesize;
	}
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	memcpy(normal, acc, sizeof(float) * 3);
#else
	Vec4F32 sum = Vec4F32::Zero();
	const float *weights = gstate_c.morphWeights;
	const int morphcount = dec->morphcount;
	const s8 *bv = (const s8*)(ptr + dec->nrmoff);
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		Vec4F32 w = Vec4F32::Splat(weights[n]);
		sum += Vec4F32::LoadConvertS8(bv) * w;
		bv += onesize;
	}
	sum = sum * (1.0f / 128.0f);
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	sum.Store3(normal);
#endif
}

void VertexDecoder::Step_NormalS16Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float acc[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const s16_le *sv = (const s16_le *)(ptr + onesize * n + dec->nrmoff);
		const float multiplier = gstate_c.morphWeights[n] * (1.0f / 32768.0f);
		for (int j = 0; j < 3; j++)
			acc[j] += sv[j] * multiplier;
	}
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	memcpy(normal, acc, sizeof(float) * 3);
}

void VertexDecoder::Step_NormalFloatMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	const int morphcount = dec->morphcount;
#ifdef CROSSSIMD_SLOW
	float acc[3]{};
	for (int n = 0; n < morphcount; n++) {
		float multiplier = gstate_c.morphWeights[n];
		const float_le *fv = (const float_le *)(ptr + dec->onesize_*n + dec->nrmoff);
		for (int j = 0; j < 3; j++)
			acc[j] += fv[j] * multiplier;
	}
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	memcpy(normal, acc, sizeof(float) * 3);
#else
	Vec4F32 sum = Vec4F32::Zero();
	const float *weights = gstate_c.morphWeights;
	const u8 *bv = (ptr + dec->nrmoff);
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		Vec4F32 w = Vec4F32::Splat(weights[n]);
		sum += Vec4F32::Load((float *)bv) * w;
		bv += onesize;
	}
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	sum.Store3(normal);
#endif
}

void VertexDecoder::Step_NormalS8MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float nrm[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const s8 *bv = (const s8*)(ptr + onesize * n + dec->nrmoff);
		const float multiplier = gstate_c.morphWeights[n] * (1.0f / 128.0f);
		for (int j = 0; j < 3; j++)
			nrm[j] += bv[j] * multiplier;
	}
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	Norm3ByMatrix43(normal, nrm, skinMatrix);
}

void VertexDecoder::Step_NormalS16MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float nrm[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const s16_le *sv = (const s16_le *)(ptr + onesize * n + dec->nrmoff);
		const float multiplier = gstate_c.morphWeights[n] * (1.0f / 32768.0f);
		for (int j = 0; j < 3; j++)
			nrm[j] += sv[j] * multiplier;
	}
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	Norm3ByMatrix43(normal, nrm, skinMatrix);
}

void VertexDecoder::Step_NormalFloatMorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float nrm[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		float multiplier = gstate_c.morphWeights[n];
		const float_le *fv = (const float_le *)(ptr + onesize * n + dec->nrmoff);
		for (int j = 0; j < 3; j++)
			nrm[j] += fv[j] * multiplier;
	}
	float *normal = (float *)(decoded + dec->decFmt.nrmoff);
	Norm3ByMatrix43(normal, nrm, skinMatrix);
}

void VertexDecoder::Step_PosS8(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *pos = (float *)(decoded + dec->decFmt.posoff);
	const s8 *sv = (const s8*)(ptr + dec->posoff);
	for (int j = 0; j < 3; j++)
		pos[j] = sv[j] * (1.0f / 128.0f);
}

void VertexDecoder::Step_PosS16(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *pos = (float *)(decoded + dec->decFmt.posoff);
	const s16_le *sv = (const s16_le *)(ptr + dec->posoff);
	for (int j = 0; j < 3; j++)
		pos[j] = sv[j] * (1.0f / 32768.0f);
}

void VertexDecoder::Step_PosFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	Vec4F32 v = Vec4F32::Load((const float *)(ptr + dec->posoff));
	// NaN and infinity only have to come out finite, so that the viewport scale can zero them later
	// like the PSP does (0 * NaN == 0 there). The platforms differ in how (SSE clamps, NEON zeroes),
	// and so do the JITs, which is fine.
	v.CleanNaNInfs().Store((float *)(decoded + dec->decFmt.posoff));
}

void VertexDecoder::Step_PosS8Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *pos = (float *)(decoded + dec->decFmt.posoff);
	const s8 *sv = (const s8*)(ptr + dec->posoff);
	const float fn[3] = { sv[0] * (1.0f / 128.0f), sv[1] * (1.0f / 128.0f), sv[2] * (1.0f / 128.0f) };
	Vec3ByMatrix43(pos, fn, skinMatrix);
}

void VertexDecoder::Step_PosS16Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *pos = (float *)(decoded + dec->decFmt.posoff);
	const s16_le *sv = (const s16_le *)(ptr + dec->posoff);
	const float fn[3] = { sv[0] * (1.0f / 32768.0f), sv[1] * (1.0f / 32768.0f), sv[2] * (1.0f / 32768.0f) };
	Vec3ByMatrix43(pos, fn, skinMatrix);
}

void VertexDecoder::Step_PosFloatSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	// TODO: Clean for NaN/INF here.
	float *pos = (float *)(decoded + dec->decFmt.posoff);
	const float_le *fn = (const float_le *)(ptr + dec->posoff);
	Vec3ByMatrix43(pos, fn, skinMatrix);
}

void VertexDecoder::Step_PosInvalid(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	// Invalid positions are just culled.  Simulate by forcing invalid values.
	float *v = (float *)(decoded + dec->decFmt.posoff);
	v[0] = std::numeric_limits<float>::infinity();
	v[1] = std::numeric_limits<float>::infinity();
	v[2] = std::numeric_limits<float>::infinity();
}

void VertexDecoder::Step_PosS8Through(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	// 8-bit positions in throughmode always decode to 0, depth included.
	float *v = (float *)(decoded + dec->decFmt.posoff);
	v[0] = 0;
	v[1] = 0;
	v[2] = 0;
}

void VertexDecoder::Step_PosS16Through(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *v = (float *)(decoded + dec->decFmt.posoff);
	const s16_le *sv = (const s16_le *)(ptr + dec->posoff);
	const u16_le *uv = (const u16_le *)(ptr + dec->posoff);
	v[0] = sv[0];
	v[1] = sv[1];
	v[2] = uv[2];
}

void VertexDecoder::Step_PosFloatThrough(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float *v = (float *)(decoded + dec->decFmt.posoff);
	const float *fv = (const float *)(ptr + dec->posoff);
	memcpy(v, fv, 8);
	// Depth is an integer in through mode: truncate, and clamp to 16 bits. NaN goes by its sign, like infinity
	// (gpu/depth/transformprecision). The JITs do the same: zero if the sign bit is set, then the minimum.
	const float z = fv[2];
	if (std::signbit(z)) {
		v[2] = 0.0f;
	} else {
		v[2] = z < 65535.0f ? (float)(int)z : 65535.0f;
	}
}

void VertexDecoder::Step_PosS8Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float acc[3]{};
	const int morphcount = dec->morphcount;
	for (int n = 0; n < morphcount; n++) {
		const float multiplier = 1.0f / 128.0f;
		const s8 *sv = (const s8*)(ptr + dec->onesize_*n + dec->posoff);
		for (int j = 0; j < 3; j++)
			acc[j] += (float)sv[j] * (multiplier * gstate_c.morphWeights[n]);
	}
	float *v = (float *)(decoded + dec->decFmt.posoff);
	memcpy(v, acc, 12);
}

// TODO: If we want to squeeze a little more performance here, we can specialize this
// for some low morph counts, MotorStorm likes to use 1 and 2 (1 is almost nonsensical as a morph count,
// but it will multiply the vertices with the morphweight[0]... So we could check that morphweight[0] == 1.0
// and if so use the normal path, although not sure how expensive that check would be). Or just assume
// that it's 1.0 in that case, but that seems dangerous.
void VertexDecoder::Step_PosS16Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	const int onesize = dec->onesize_;
#ifdef CROSSSIMD_SLOW
	float acc[3]{};
	const int morphcount = dec->morphcount;
	for (int n = 0; n < morphcount; n++) {
		const float multiplier = 1.0f / 32768.0f;
		const s16_le *sv = (const s16_le *)(ptr + onesize * n + dec->posoff);
		for (int j = 0; j < 3; j++)
			acc[j] += (float)sv[j] * (multiplier * gstate_c.morphWeights[n]);
	}
	float *v = (float *)(decoded + dec->decFmt.posoff);
	memcpy(v, acc, 12);
#else
	Vec4F32 sum = Vec4F32::Zero();
	const float *weights = gstate_c.morphWeights;
	const int morphcount = dec->morphcount;
	const s8 *bv = (const s8 *)(ptr + dec->posoff);
	for (int n = 0; n < morphcount; n++) {
		Vec4F32 w = Vec4F32::Splat(weights[n]);
		sum += Vec4F32::LoadConvertS16((s16_le *)bv) * w;  // ARM could bake the 1/32768 factor in here.
		bv += onesize;
	}
	sum *= (1.0f / 32768.0f);  // Could bake this factor into the weights, but perf gain would probably be meaningless.
	float *v = (float *)(decoded + dec->decFmt.posoff);
	// It would be fine to "Store4" here actually as the last component will end up being overwritten.
	sum.Store3(v);
#endif
}

void VertexDecoder::Step_PosFloatMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float acc[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float_le *fv = (const float_le *)(ptr + onesize * n + dec->posoff);
		for (int j = 0; j < 3; j++)
			acc[j] += fv[j] * gstate_c.morphWeights[n];
	}
	float *v = (float *)(decoded + dec->decFmt.posoff);
	memcpy(v, acc, 12);
}

void VertexDecoder::Step_PosS8MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float pos[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float multiplier = 1.0f / 128.0f;
		const s8 *sv = (const s8*)(ptr + onesize * n + dec->posoff);
		for (int j = 0; j < 3; j++)
			pos[j] += (float)sv[j] * (multiplier * gstate_c.morphWeights[n]);
	}
	float *v = (float *)(decoded + dec->decFmt.posoff);
	Vec3ByMatrix43(v, pos, skinMatrix);
}

void VertexDecoder::Step_PosS16MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float pos[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float multiplier = 1.0f / 32768.0f;
		const s16_le *sv = (const s16_le *)(ptr + onesize * n + dec->posoff);
		for (int j = 0; j < 3; j++)
			pos[j] += (float)sv[j] * (multiplier * gstate_c.morphWeights[n]);
	}
	float *v = (float *)(decoded + dec->decFmt.posoff);
	Vec3ByMatrix43(v, pos, skinMatrix);
}

void VertexDecoder::Step_PosFloatMorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded) {
	float pos[3]{};
	const int morphcount = dec->morphcount;
	const int onesize = dec->onesize_;
	for (int n = 0; n < morphcount; n++) {
		const float_le *fv = (const float_le *)(ptr + onesize * n + dec->posoff);
		for (int j = 0; j < 3; j++)
			pos[j] += fv[j] * gstate_c.morphWeights[n];
	}
	float *v = (float *)(decoded + dec->decFmt.posoff);
	Vec3ByMatrix43(v, pos, skinMatrix);
}

// TODO: Morph weights correctly! This is missing. Not sure if any game actually
// use this functionality at all.

static const StepFunction wtstep_skin[4] = {
	0,
	&VertexDecoder::Step_WeightsU8Skin,
	&VertexDecoder::Step_WeightsU16Skin,
	&VertexDecoder::Step_WeightsFloatSkin,
};

static const StepFunction tcstepToFloat[4] = {
	0,
	&VertexDecoder::Step_TcU8ToFloat,
	&VertexDecoder::Step_TcU16ToFloat,
	&VertexDecoder::Step_TcFloat,
};

static const StepFunction tcstep_prescale[4] = {
	0,
	&VertexDecoder::Step_TcU8Prescale,
	&VertexDecoder::Step_TcU16Prescale,
	&VertexDecoder::Step_TcFloatPrescale,
};

static const StepFunction tcstep_prescale_remaster[4] = {
	0,
	&VertexDecoder::Step_TcU8Prescale,
	&VertexDecoder::Step_TcU16DoublePrescale,
	&VertexDecoder::Step_TcFloatPrescale,
};

static const StepFunction tcstep_prescale_morph[4] = {
	0,
	&VertexDecoder::Step_TcU8PrescaleMorph,
	&VertexDecoder::Step_TcU16PrescaleMorph,
	&VertexDecoder::Step_TcFloatPrescaleMorph,
};

static const StepFunction tcstep_prescale_morph_remaster[4] = {
	0,
	&VertexDecoder::Step_TcU8PrescaleMorph,
	&VertexDecoder::Step_TcU16DoublePrescaleMorph,
	&VertexDecoder::Step_TcFloatPrescaleMorph,
};

static const StepFunction tcstep_morphToFloat[4] = {
	0,
	&VertexDecoder::Step_TcU8MorphToFloat,
	&VertexDecoder::Step_TcU16MorphToFloat,
	&VertexDecoder::Step_TcFloatMorph,
};

static const StepFunction tcstep_morph_remasterToFloat[4] = {
	0,
	&VertexDecoder::Step_TcU8MorphToFloat,
	&VertexDecoder::Step_TcU16DoubleMorphToFloat,
	&VertexDecoder::Step_TcFloatMorph,
};

static const StepFunction tcstep_throughToFloat[4] = {
	0,
	&VertexDecoder::Step_TcU8ToFloat,
	&VertexDecoder::Step_TcU16ThroughToFloat,
	&VertexDecoder::Step_TcFloatThrough,
};

static const StepFunction tcstep_remasterToFloat[4] = {
	0,
	&VertexDecoder::Step_TcU8ToFloat,
	&VertexDecoder::Step_TcU16DoubleToFloat,
	&VertexDecoder::Step_TcFloat,
};

static const StepFunction tcstep_through_remasterToFloat[4] = {
	0,
	&VertexDecoder::Step_TcU8ToFloat,
	&VertexDecoder::Step_TcU16ThroughDoubleToFloat,
	&VertexDecoder::Step_TcFloatThrough,
};

static const StepFunction colstep[8] = {
	0,
	&VertexDecoder::Step_ColorInvalid,
	&VertexDecoder::Step_ColorInvalid,
	&VertexDecoder::Step_ColorInvalid,
	&VertexDecoder::Step_Color565,
	&VertexDecoder::Step_Color5551,
	&VertexDecoder::Step_Color4444,
	&VertexDecoder::Step_Color8888,
};

static const StepFunction colstep_morph[8] = {
	0,
	&VertexDecoder::Step_ColorInvalid,
	&VertexDecoder::Step_ColorInvalid,
	&VertexDecoder::Step_ColorInvalid,
	&VertexDecoder::Step_Color565Morph,
	&VertexDecoder::Step_Color5551Morph,
	&VertexDecoder::Step_Color4444Morph,
	&VertexDecoder::Step_Color8888Morph,
};

static const StepFunction nrmstep[4] = {
	0,
	&VertexDecoder::Step_NormalS8,
	&VertexDecoder::Step_NormalS16,
	&VertexDecoder::Step_NormalFloat,
};

static const StepFunction nrmstep8BitToFloat[4] = {
	0,
	&VertexDecoder::Step_NormalS8ToFloat,
	&VertexDecoder::Step_NormalS16,
	&VertexDecoder::Step_NormalFloat,
};

static const StepFunction nrmstep_skin[4] = {
	0,
	&VertexDecoder::Step_NormalS8Skin,
	&VertexDecoder::Step_NormalS16Skin,
	&VertexDecoder::Step_NormalFloatSkin,
};

static const StepFunction nrmstep_morph[4] = {
	0,
	&VertexDecoder::Step_NormalS8Morph,
	&VertexDecoder::Step_NormalS16Morph,
	&VertexDecoder::Step_NormalFloatMorph,
};

static const StepFunction nrmstep_morphskin[4] = {
	0,
	&VertexDecoder::Step_NormalS8MorphSkin,
	&VertexDecoder::Step_NormalS16MorphSkin,
	&VertexDecoder::Step_NormalFloatMorphSkin,
};

static const StepFunction posstep[4] = {
	&VertexDecoder::Step_PosInvalid,
	&VertexDecoder::Step_PosS8,
	&VertexDecoder::Step_PosS16,
	&VertexDecoder::Step_PosFloat,
};

static const StepFunction posstep_skin[4] = {
	&VertexDecoder::Step_PosInvalid,
	&VertexDecoder::Step_PosS8Skin,
	&VertexDecoder::Step_PosS16Skin,
	&VertexDecoder::Step_PosFloatSkin,
};

static const StepFunction posstep_morph[4] = {
	&VertexDecoder::Step_PosInvalid,
	&VertexDecoder::Step_PosS8Morph,
	&VertexDecoder::Step_PosS16Morph,
	&VertexDecoder::Step_PosFloatMorph,
};

static const StepFunction posstep_morph_skin[4] = {
	&VertexDecoder::Step_PosInvalid,
	&VertexDecoder::Step_PosS8MorphSkin,
	&VertexDecoder::Step_PosS16MorphSkin,
	&VertexDecoder::Step_PosFloatMorphSkin,
};

static const StepFunction posstep_through[4] = {
	&VertexDecoder::Step_PosInvalid,
	&VertexDecoder::Step_PosS8Through,
	&VertexDecoder::Step_PosS16Through,
	&VertexDecoder::Step_PosFloatThrough,
};

void VertexDecoder::SetVertexType(u32 fmt, const VertexDecoderOptions &options, VertexDecoderJitCache *jitCache) {
	fmt_ = fmt;
	throughmode = (fmt & GE_VTYPE_THROUGH) != 0;
	numSteps_ = 0;

	biggest = 0;
	size = 0;

	tc = fmt & 0x3;
	col = (fmt >> 2) & 0x7;
	nrm = (fmt >> 5) & 0x3;
	pos = (fmt >> 7) & 0x3;
	weighttype = (fmt >> 9) & 0x3;
	idx = (fmt >> 11) & 0x3;
	morphcount = ((fmt >> 18) & 0x7) + 1;
	nweights = ((fmt >> 14) & 0x7) + 1;

	int decOff = 0;
	memset(&decFmt, 0, sizeof(decFmt));

	if (morphcount > 1) {
		DEBUG_LOG(Log::G3D, "VTYPE with morph used: THRU=%i TC=%i COL=%i POS=%i NRM=%i WT=%i NW=%i IDX=%i MC=%i", (int)throughmode, tc, col, pos, nrm, weighttype, nweights, idx, morphcount);
	} else {
		DEBUG_LOG(Log::G3D, "VTYPE: THRU=%i TC=%i COL=%i POS=%i NRM=%i WT=%i NW=%i IDX=%i MC=%i", (int)throughmode, tc, col, pos, nrm, weighttype, nweights, idx, morphcount);
	}

	const bool callerSkins = weighttype != 0 && !throughmode && options.callerSkins;
	skinInDecode = weighttype != 0 && !callerSkins;
	if (weighttype) { // && nweights?
		weightoff = size;
		//size = align(size, wtalign[weighttype]);	unnecessary
		size += wtsize[weighttype] * nweights;
		if (wtalign[weighttype] > biggest)
			biggest = wtalign[weighttype];

		// No visible output, computes a matrix that is passed through the skinMatrix variable
		// to the "nrm" and "pos" steps.
		if (skinInDecode)
			steps_[numSteps_++] = wtstep_skin[weighttype];
	}

	if (tc) {
		size = align(size, tcalign[tc]);
		tcoff = size;
		size += tcsize[tc];
		if (tcalign[tc] > biggest)
			biggest = tcalign[tc];

		// NOTE: That we check getUVGenMode here means that we must include it in the decoder ID!
		// throughmode is automatically included though, because it's part of the vertType.
		GETexMapMode mode = VertTypeIDUVGenMode(fmt);
		if (!throughmode && (mode == GE_TEXMAP_TEXTURE_COORDS || mode == GE_TEXMAP_UNKNOWN)) {
			if (g_DoubleTextureCoordinates)
				steps_[numSteps_++] = morphcount == 1 ? tcstep_prescale_remaster[tc] : tcstep_prescale_morph_remaster[tc];
			else
				steps_[numSteps_++] = morphcount == 1 ? tcstep_prescale[tc] : tcstep_prescale_morph[tc];
			decFmt.uvfmt = DEC_FLOAT_2;
		} else {
			// We now always expand UV to float.
			if (morphcount != 1 && !throughmode)
				steps_[numSteps_++] = g_DoubleTextureCoordinates ? tcstep_morph_remasterToFloat[tc] : tcstep_morphToFloat[tc];
			else if (g_DoubleTextureCoordinates)
				steps_[numSteps_++] = throughmode ? tcstep_through_remasterToFloat[tc] : tcstep_remasterToFloat[tc];
			else
				steps_[numSteps_++] = throughmode ? tcstep_throughToFloat[tc] : tcstepToFloat[tc];
			decFmt.uvfmt = DEC_FLOAT_2;
		}

		decFmt.uvoff = decOff;
		decOff += DecFmtSize(decFmt.uvfmt);
	}

	if (col) {
		size = align(size, colalign[col]);
		coloff = size;
		size += colsize[col];
		if (colalign[col] > biggest)
			biggest = colalign[col];

		steps_[numSteps_++] = morphcount == 1 ? colstep[col] : colstep_morph[col];

		// All color formats decode to DEC_U8_4.
		// They can become floats later during transform though.
		decFmt.c0fmt = DEC_U8_4;
		decFmt.c0off = decOff;
		decOff += DecFmtSize(decFmt.c0fmt);
	} else {
		coloff = 0;
	}

	if (nrm) {
		size = align(size, nrmalign[nrm]);
		nrmoff = size;
		size += nrmsize[nrm];
		if (nrmalign[nrm] > biggest)
			biggest = nrmalign[nrm];

		if (callerSkins) {
			decFmt.nrmfmt = DEC_FLOAT_3;
		} else if (skinInDecode) {
			steps_[numSteps_++] = morphcount == 1 ? nrmstep_skin[nrm] : nrmstep_morphskin[nrm];
			// After skinning, we always have three floats.
			decFmt.nrmfmt = DEC_FLOAT_3;
		} else {
			if (morphcount == 1) {
				// The 8-bit and 16-bit normal formats match GL formats nicely, and the 16-bit normal format matches a D3D format so let's use them where possible.
				switch (nrm) {
				case GE_VTYPE_NRM_8BIT >> GE_VTYPE_NRM_SHIFT:
					if (options.expand8BitNormalsToFloat) {
						decFmt.nrmfmt = DEC_FLOAT_3;
						steps_[numSteps_++] = nrmstep8BitToFloat[nrm];
					} else {
						decFmt.nrmfmt = DEC_S8_3;
						steps_[numSteps_++] = nrmstep[nrm];
					}
					break;
				case GE_VTYPE_NRM_16BIT >> GE_VTYPE_NRM_SHIFT:
					decFmt.nrmfmt = DEC_S16_3;
					steps_[numSteps_++] = nrmstep[nrm];
					break;
				case GE_VTYPE_NRM_FLOAT >> GE_VTYPE_NRM_SHIFT:
					decFmt.nrmfmt = DEC_FLOAT_3;
					steps_[numSteps_++] = nrmstep[nrm];
					break;
				}
			} else {
				decFmt.nrmfmt = DEC_FLOAT_3;
				steps_[numSteps_++] = nrmstep_morph[nrm];
			}
		}
		decFmt.nrmoff = decOff;
		decOff += DecFmtSize(decFmt.nrmfmt);
	}

	bool reportNoPos = false;
	if (!pos) {
		reportNoPos = true;
	}
	if (pos >= 0) { // there's always a position
		size = align(size, posalign[pos]);
		posoff = size;
		size += possize[pos];
		if (posalign[pos] > biggest)
			biggest = posalign[pos];

		// We don't set posfmt because it's always DEC_FLOAT_3.
		if (throughmode) {
			steps_[numSteps_++] = posstep_through[pos];
		} else if (!callerSkins) {
			if (skinInDecode) {
				steps_[numSteps_++] = morphcount == 1 ? posstep_skin[pos] : posstep_morph_skin[pos];
			} else {
				steps_[numSteps_++] = morphcount == 1 ? posstep[pos] : posstep_morph[pos];
			}
		}
		decFmt.posoff = decOff;
		decOff += DecFmtSize(DecVtxFormat::PosFmt());
	}

	decFmt.stride = align(decOff, 4);

	decFmt.ComputeID();

	size = align(size, biggest);
	onesize_ = size;
	size *= morphcount;
	DEBUG_LOG(Log::G3D, "SVT : size = %i, aligned to biggest %i", size, biggest);

	if (reportNoPos) {
		char temp[256]{};
		ToString(temp, sizeof(temp), true);
		ERROR_LOG(Log::G3D, "Vertices without position found (and ignored): (%08x) %s", fmt_, temp);
	}

	_assert_msg_(decFmt.uvfmt == DEC_FLOAT_2 || decFmt.uvfmt == DEC_NONE, "Reader only supports float UV");

	// Only use the handwritten decoders if we have SSE or NEON. Don't want to use these on RISC-V, probably?
#if PPSSPP_ARCH(ARM_NEON) || PPSSPP_ARCH(SSE2)
	// See GetVertTypeID. The UV generation modes that don't prescale UV convert it the same way with a
	// scale of 1 and no offset, which the NoPrescale versions pass.
	const uint32_t vtype = fmt_ & 0x00FFFFFF;
	const GETexMapMode uvGenMode = VertTypeIDUVGenMode(fmt_);
	const bool prescale = uvGenMode == GE_TEXMAP_TEXTURE_COORDS || uvGenMode == GE_TEXMAP_UNKNOWN;
	if (vtype == (GE_VTYPE_TC_8BIT | GE_VTYPE_COL_5551 | GE_VTYPE_POS_16BIT)) {
		// Can skip looking up in the JIT.
		jitted_ = prescale ? &VtxDec_Tu8_C5551_Ps16 : &VtxDec_Tu8_C5551_Ps16_NoPrescale;
		return;
	} else if (!options.expand8BitNormalsToFloat && vtype == (GE_VTYPE_TC_16BIT | GE_VTYPE_NRM_8BIT | GE_VTYPE_COL_8888 | GE_VTYPE_POS_FLOAT)) {
		jitted_ = prescale ? &VtxDec_Tu16_C8888_Pfloat : &VtxDec_Tu16_C8888_Pfloat_NoPrescale;
		return;
	}
	// These are slower than the JIT's, but much faster than the steps.
	if (!jitCache) {
		if (vtype == (GE_VTYPE_TC_8BIT | GE_VTYPE_COL_565 | GE_VTYPE_NRM_16BIT | GE_VTYPE_POS_FLOAT)) {
			jitted_ = prescale ? &VtxDec_Tu8_C565_Ns16_Pfloat : &VtxDec_Tu8_C565_Ns16_Pfloat_NoPrescale;
			return;
		} else if (!options.expand8BitNormalsToFloat && vtype == (GE_VTYPE_TC_FLOAT | GE_VTYPE_COL_8888 | GE_VTYPE_NRM_8BIT | GE_VTYPE_POS_16BIT)) {
			jitted_ = prescale ? &VtxDec_Tfloat_C8888_Ns8_Ps16 : &VtxDec_Tfloat_C8888_Ns8_Ps16_NoPrescale;
			return;
		} else if (vtype == (GE_VTYPE_TC_16BIT | GE_VTYPE_COL_4444 | GE_VTYPE_POS_16BIT)) {
			jitted_ = prescale ? &VtxDec_Tu16_C4444_Ps16 : &VtxDec_Tu16_C4444_Ps16_NoPrescale;
			return;
		} else if (skinInDecode && vtype == (GE_VTYPE_WEIGHT_FLOAT | GE_VTYPE_TC_8BIT | GE_VTYPE_COL_4444 | GE_VTYPE_NRM_8BIT | GE_VTYPE_POS_FLOAT)) {
			jitted_ = prescale ? &VtxDec_W1float_Tu8_C4444_Ns8_Pfloat : &VtxDec_W1float_Tu8_C4444_Ns8_Pfloat_NoPrescale;
			return;
		}
	}
#endif

	// Attempt to JIT as well. But only do that if the main CPU JIT is enabled, in order to aid
	// debugging attempts - if the main JIT doesn't work, this one won't do any better, probably.
	if (jitCache) {
		// Compile doesn't check for space. We can't clear the cache here since other decoders point into it,
		// so when it's full (only seen with garbage display lists), new decoders use the interpreter.
		if (jitCache->GetSpaceLeft() < 4096) {
			WARN_LOG(Log::G3D, "Vertex decoder JIT cache full, using the interpreter for %08x", fmt_);
			return;
		}
		jitted_ = jitCache->Compile(*this, &jittedSize_);
		if (!jitted_) {
			WARN_LOG(Log::G3D, "Vertex decoder JIT failed! fmt = %08x (%s)", fmt_, GetString(SHADER_STRING_SHORT_DESC).c_str());
		}
	}
}

void VertexDecoder::DecodeVerts(u8 *decodedptr, const u8 *startPtr, const UVScale *uvScaleOffset, int count) const {
	// Decode the vertices within the found bounds, once each
	// decoded_ and ptr_ are used in the steps, so can't be turned into locals for speed.
	int stride = decFmt.stride;

#ifdef _DEBUG
	decodedCount += count;
#endif

	// Check alignment before running the decoder, as we may crash if it's bad (as should the real PSP but doesn't always)
	if (((uintptr_t)startPtr & (biggest - 1)) != 0) {
		// Bad alignment. Not really sure what to do here... zero the verts to be safe?
		memset(decodedptr, 0, count * stride);
		return;
	}

	if (throughmode && morphcount == 1 && tc == (GE_VTYPE_TC_FLOAT >> GE_VTYPE_TC_SHIFT)) {
		UpdateFloatThroughBounds(startPtr, count);
	}

	if (jitted_ && !validateJit) {
		// We've compiled the steps into optimized machine code, so just jump!
		jitted_(startPtr, decodedptr, count, uvScaleOffset);
	} else {
		const u8 *ptr = startPtr;
		u8 *decoded = decodedptr;
		prescaleUV_ = uvScaleOffset;
		// Interpret the decode steps
		const int steps = numSteps_;
		for (; count; count--) {
			for (int i = 0; i < steps; i++) {
				steps_[i](this, ptr, decoded);
			}
			ptr += size;
			decoded += stride;
		}
		if (jitted_ && validateJit) {
			CompareToJit(startPtr, decodedptr, count, uvScaleOffset);
		}
	}
}

static float LargestAbsDiff(Vec4f a, Vec4f b, int n) {
	Vec4f delta = a - b;
	float largest = 0;
	for (int i = 0; i < n; ++ i) {
		largest = std::max(largest, fabsf(delta[i]));
	}
	return largest;
}

static bool DecodedVertsAreSimilar(const VertexReader &vtx1, const VertexReader &vtx2) {
	Vec4f vec1{}, vec2{};
	if (vtx1.hasNormal()) {
		vtx1.ReadNrm(vec1.AsArray());
		vtx2.ReadNrm(vec2.AsArray());
		float diff = LargestAbsDiff(vec1, vec2, 3);
		if (diff >= 1.0 / 512.0f) {
			WARN_LOG(Log::G3D, "Normal diff %f", diff);
			return false;
		}
	}
	if (vtx1.hasUV()) {
		vtx1.ReadUV(vec1.AsArray());
		vtx2.ReadUV(vec2.AsArray());
		float diff = LargestAbsDiff(vec1, vec2, 2);
		if (diff >= 1.0 / 512.0f) {
			WARN_LOG(Log::G3D, "UV diff %f", diff);
			return false;
		}
	}
	if (vtx1.hasColor0()) {
		vtx1.ReadColor0(vec1.AsArray());
		vtx2.ReadColor0(vec2.AsArray());
		float diff = LargestAbsDiff(vec1, vec2, 4);
		if (diff >= 1.0 / 255.0f) {
			WARN_LOG(Log::G3D, "Color0 diff %f", diff);
			return false;
		}
	}
	if (vtx1.hasColor1()) {
		vtx1.ReadColor1(vec1.AsArray());
		vtx2.ReadColor1(vec2.AsArray());
		float diff = LargestAbsDiff(vec1, vec2, 4);
		if (diff >= 1.0 / 255.0f) {
			WARN_LOG(Log::G3D, "Color1 diff %f", diff);
			return false;
		}
	}
	vtx1.ReadPosAuto(vec1.AsArray());
	vtx2.ReadPosAuto(vec2.AsArray());
	float diff = LargestAbsDiff(vec1, vec2, 3);
	if (diff >= 1.0 / 512.0f) {
		WARN_LOG(Log::G3D, "Pos diff %f", diff);
		return false;
	}

	return true;
}

void VertexDecoder::CompareToJit(const u8 *startPtr, u8 *decodedptr, int count, const UVScale *uvScaleOffset) const {
	std::vector<uint8_t> jittedBuffer(decFmt.stride * count);
	jitted_(startPtr, &jittedBuffer[0], count, uvScaleOffset);

	VertexReader controlReader(decodedptr, GetDecVtxFmt(), fmt_);
	VertexReader jittedReader(&jittedBuffer[0], GetDecVtxFmt(), fmt_);
	for (int i = 0; i < count; ++i) {
		int off = decFmt.stride * i;
		controlReader.Goto(i);
		jittedReader.Goto(i);
		if (!DecodedVertsAreSimilar(controlReader, jittedReader)) {
			char name[256]{};
			ToString(name, sizeof(name), true);
			ERROR_LOG(Log::G3D, "Encountered vertexjit mismatch at %d/%d for %s", i, count, name);
			if (morphcount > 1) {
				printf("Morph:\n");
				for (int j = 0; j < morphcount; ++j) {
					printf("  %f\n", gstate_c.morphWeights[j]);
				}
			}
			if (weighttype) {
				printf("Bones:\n");
				for (int j = 0; j < nweights; ++j) {
					for (int k = 0; k < 4; ++k) {
						if (k == 0)
							printf(" *");
						else
							printf("  ");
						printf(" %f,%f,%f\n", gstate.boneMatrix[j * 12 + k * 3 + 0], gstate.boneMatrix[j * 12 + k * 3 + 1], gstate.boneMatrix[j * 12 + k * 3 + 2]);
					}
				}
			}
			printf("Src:\n");
			const u8 *s = startPtr + i * size;
			for (int j = 0; j < size; ++j) {
				int oneoffset = j % onesize_;
				if (oneoffset == weightoff && weighttype)
					printf(" W:");
				else if (oneoffset == tcoff && tc)
					printf(" T:");
				else if (oneoffset == coloff && col)
					printf(" C:");
				else if (oneoffset == nrmoff && nrm)
					printf(" N:");
				else if (oneoffset == posoff)
					printf(" P:");
				printf("%02x ", s[j]);
				if (oneoffset == onesize_ - 1)
					printf("\n");
			}
			printf("Interpreted vertex:\n");
			PrintDecodedVertex(controlReader);
			printf("Jit vertex:\n");
			PrintDecodedVertex(jittedReader);
			Crash();
		}
	}
}

static const char * const posnames[4] = { "?", "s8", "s16", "f" };
static const char * const nrmnames[4] = { "", "s8", "s16", "f" };
static const char * const tcnames[4] = { "", "u8", "u16", "f" };
static const char * const idxnames[4] = { "-", "u8", "u16", "?" };
static const char * const weightnames[4] = { "-", "u8", "u16", "f" };
static const char * const colnames[8] = { "", "?", "?", "?", "565", "5551", "4444", "8888" };

// There's a direct ToString function for vertex types in the GPU debugger, GeDescribeVertexType.

int VertexDecoder::ToString(char *buf, int bufSize, bool spaces) const {
	StringWriter w(buf, bufSize);

	char *start = buf;
	w.F("[%08x] ", fmt_);
	w.F("P: %s ", posnames[pos]);
	if (nrm)
		w.F("N: %s ", nrmnames[nrm]);
	if (col)
		w.F("C: %s ", colnames[col]);
	if (tc)
		w.F("T: %s ", tcnames[tc]);
	if (weighttype)
		w.F("W: %s (%ix) ", weightnames[weighttype], nweights);
	if (idx)
		w.F("I: %s ", idxnames[idx]);
	if (morphcount > 1)
		w.F("Morph: %i ", morphcount);
	if (throughmode)
		w.F(" (through)");

	w.F(" (%ib)", VertexSize());

	if (!spaces) {
		size_t len = strlen(start);
		for (int i = 0; i < len; i++) {
			if (start[i] == ' ')
				start[i] = '_';
		}
	}

#ifdef _DEBUG
	w.F(" (%llu)", (long long)decodedCount);
#endif
	return (int)w.size();
}

std::string VertexDecoder::GetString(DebugShaderStringType stringType) const {
	char buffer[256];
	switch (stringType) {
	case SHADER_STRING_SHORT_DESC:
		ToString(buffer, sizeof(buffer), true);
		return std::string(buffer);
	case SHADER_STRING_SOURCE_CODE:
		{
			if (!jitted_)
				return "Not compiled";
			std::vector<std::string> lines;
#if PPSSPP_ARCH(ARM64)
			lines = DisassembleArm64((const u8 *)jitted_, jittedSize_);
#elif PPSSPP_ARCH(ARM)
			lines = DisassembleArm2((const u8 *)jitted_, jittedSize_);
#elif PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64)
			lines = DisassembleX86((const u8 *)jitted_, jittedSize_);
#elif PPSSPP_ARCH(RISCV64)
			lines = DisassembleRV64((const u8 *)jitted_, jittedSize_);
#elif PPSSPP_ARCH(LOONGARCH64)
			lines= DisassembleLA64((const u8 *)jitted_, jittedSize_);
#else
			// No disassembler defined
#endif
			std::string buffer;
			for (const auto &line : lines) {
				buffer += line;
				buffer += "\n";
			}
			return buffer;
		}

	default:
		return "N/A";
	}
}

#ifdef VERTEXDECODER_JIT_BACKEND
VertexDecoderJitCache::VertexDecoderJitCache()
#if PPSSPP_ARCH(ARM64)
 : fp(this)
#endif
{
	// 256k should be enough.
	AllocCodeSpace(1024 * 64 * 4);

	// Add some random code to "help" MSVC's buggy disassembler :(
#if defined(_WIN32) && (PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64))
	using namespace Gen;
	for (int i = 0; i < 100; i++) {
		MOV(32, R(EAX), R(EBX));
		RET();
	}
#elif PPSSPP_ARCH(ARM)
	BKPT(0);
	BKPT(0);
#endif
}

void VertexDecoderJitCache::Clear() {
	ClearCodeSpace(0);
}
#endif

struct StepFunctionNameEntry {
	StepFunction func;
	const char *name;
};

static const StepFunctionNameEntry stepFunctionNames[] = {
	{VertexDecoder::Step_WeightsU8Skin, "WeightsU8Skin"},
	{VertexDecoder::Step_WeightsU16Skin, "WeightsU16Skin"},
	{VertexDecoder::Step_WeightsFloatSkin, "WeightsFloatSkin"},

	{VertexDecoder::Step_TcU8ToFloat, "TcU8ToFloat"},
	{VertexDecoder::Step_TcU16ToFloat, "TcU16ToFloat"},
	{VertexDecoder::Step_TcFloat, "TcFloat"},

	{VertexDecoder::Step_TcU8Prescale, "TcU8Prescale"},
	{VertexDecoder::Step_TcU16Prescale, "TcU16Prescale"},
	{VertexDecoder::Step_TcU16DoublePrescale, "TcU16DoublePrescale"},
	{VertexDecoder::Step_TcFloatPrescale, "TcFloatPrescale"},

	{VertexDecoder::Step_TcU16DoubleToFloat, "TcU16DoubleToFloat"},
	{VertexDecoder::Step_TcU16ThroughToFloat, "TcU16ThroughToFloat"},
	{VertexDecoder::Step_TcU16ThroughDoubleToFloat, "TcU16ThroughDoubleToFloat"},
	{VertexDecoder::Step_TcFloatThrough, "TcFloatThrough"},

	{VertexDecoder::Step_TcU8MorphToFloat, "TcU8MorphToFloat"},
	{VertexDecoder::Step_TcU16MorphToFloat, "TcU16MorphToFloat"},
	{VertexDecoder::Step_TcU16DoubleMorphToFloat, "TcU16DoubleMorphToFloat"},
	{VertexDecoder::Step_TcFloatMorph, "TcFloatMorph"},
	{VertexDecoder::Step_TcU8PrescaleMorph, "TcU8PrescaleMorph"},
	{VertexDecoder::Step_TcU16PrescaleMorph, "TcU16PrescaleMorph"},
	{VertexDecoder::Step_TcU16DoublePrescaleMorph, "TcU16DoublePrescaleMorph"},
	{VertexDecoder::Step_TcFloatPrescaleMorph, "TcFloatPrescaleMorph"},

	{VertexDecoder::Step_ColorInvalid, "ColorInvalid"},
	{VertexDecoder::Step_Color4444, "Color4444"},
	{VertexDecoder::Step_Color565, "Color565"},
	{VertexDecoder::Step_Color5551, "Color5551"},
	{VertexDecoder::Step_Color8888, "Color8888"},

	{VertexDecoder::Step_Color4444Morph, "Color4444Morph"},
	{VertexDecoder::Step_Color565Morph, "Color565Morph"},
	{VertexDecoder::Step_Color5551Morph, "Color5551Morph"},
	{VertexDecoder::Step_Color8888Morph, "Color8888Morph"},

	{VertexDecoder::Step_NormalS8, "NormalS8"},
	{VertexDecoder::Step_NormalS8ToFloat, "NormalS8ToFloat"},
	{VertexDecoder::Step_NormalS16, "NormalS16"},
	{VertexDecoder::Step_NormalFloat, "NormalFloat"},

	{VertexDecoder::Step_NormalS8Skin, "NormalS8Skin"},
	{VertexDecoder::Step_NormalS16Skin, "NormalS16Skin"},
	{VertexDecoder::Step_NormalFloatSkin, "NormalFloatSkin"},

	{VertexDecoder::Step_NormalS8Morph, "NormalS8Morph"},
	{VertexDecoder::Step_NormalS16Morph, "NormalS16Morph"},
	{VertexDecoder::Step_NormalFloatMorph, "NormalFloatMorph"},

	{VertexDecoder::Step_NormalS8MorphSkin, "NormalS8MorphSkin"},
	{VertexDecoder::Step_NormalS16MorphSkin, "NormalS16MorphSkin"},
	{VertexDecoder::Step_NormalFloatMorphSkin, "NormalFloatMorphSkin"},

	{VertexDecoder::Step_PosS8, "PosS8"},
	{VertexDecoder::Step_PosS16, "PosS16"},
	{VertexDecoder::Step_PosFloat, "PosFloat"},

	{VertexDecoder::Step_PosS8Skin, "PosS8Skin"},
	{VertexDecoder::Step_PosS16Skin, "PosS16Skin"},
	{VertexDecoder::Step_PosFloatSkin, "PosFloatSkin"},

	{VertexDecoder::Step_PosS8Morph, "PosS8Morph"},
	{VertexDecoder::Step_PosS16Morph, "PosS16Morph"},
	{VertexDecoder::Step_PosFloatMorph, "PosFloatMorph"},

	{VertexDecoder::Step_PosS8MorphSkin, "PosS8MorphSkin"},
	{VertexDecoder::Step_PosS16MorphSkin, "PosS16MorphSkin"},
	{VertexDecoder::Step_PosFloatMorphSkin, "PosFloatMorphSkin"},

	{VertexDecoder::Step_PosInvalid, "PosInvalid"},
	{VertexDecoder::Step_PosS8Through, "PosS8Through"},
	{VertexDecoder::Step_PosS16Through, "PosS16Through"},
	{VertexDecoder::Step_PosFloatThrough, "PosFloatThrough"},
};

const char *GetStepFunctionName(StepFunction func) {
	for (const StepFunctionNameEntry &entry : stepFunctionNames) {
		if (entry.func == func)
			return entry.name;
	}
	return "(unknown)";
}
