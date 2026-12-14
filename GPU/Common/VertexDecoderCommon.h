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

#pragma once

#include <cmath>

#include <cstring>

#include "ppsspp_config.h"

#include "Common/CommonTypes.h"
#include "Common/Data/Collections/Hashmaps.h"
#include "Common/Log.h"
#include "Common/LogReporting.h"
#include "Core/MemMap.h"
#include "GPU/ge_constants.h"
#include "GPU/Common/ShaderCommon.h"
#include "GPU/GPUState.h"

#if PPSSPP_ARCH(ARM)
#include "Common/ArmEmitter.h"
#elif PPSSPP_ARCH(ARM64)
#include "Common/Arm64Emitter.h"
#elif PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64)
#include "Common/x64Emitter.h"
#elif PPSSPP_ARCH(RISCV64)
#include "Common/RiscVEmitter.h"
#elif PPSSPP_ARCH(LOONGARCH64)
#include "Common/LoongArch64Emitter.h"
#endif

// Keep this in 4 bits.
enum {
	DEC_NONE = 0,
	DEC_FLOAT_1,
	DEC_FLOAT_2,
	DEC_FLOAT_3,
	DEC_FLOAT_4,
	DEC_S8_3,
	DEC_S16_3,
	DEC_U8_1,
	DEC_U8_2,
	DEC_U8_3,
	DEC_U8_4,
	DEC_U16_1,
	DEC_U16_2,
	DEC_U16_3,
	DEC_U16_4,
};

const char *DecFmtComponentToString(u8 fmt);

// DecVtxFormat - vertex formats for PC
// Kind of like a D3D VertexDeclaration.
// No morph support, that is taken care of by the VertexDecoder.
struct DecVtxFormat {
	u8 w0fmt; u8 w0off;  // first 4 weights
	u8 w1fmt; u8 w1off;  // second 4 weights
	u8 uvfmt; u8 uvoff;
	u8 c0fmt; u8 c0off;  // First color
	u8 c1fmt; u8 c1off;
	u8 nrmfmt; u8 nrmoff;
	u8 posoff;  // Output position format is always DEC_FLOAT_3.
	// Colors lit on the CPU come in a second vertex stream, 8 bytes a vertex: color0, and color1 with 255 in its
	// alpha where they are to be used instead of the shader's lighting, both DEC_U8_4, at cpuLitOff in it. Only set by
	// DrawEngineCommon, never by a decoder.
	u8 cpuLit; u8 cpuLitOff;
	u8 stride;

	uint32_t id;
	void ComputeID();
	void InitializeFromID(uint32_t id);

	static u8 PosFmt() { return DEC_FLOAT_3; }

	std::string ToString() const;
};

void GetIndexBounds(const void *inds, int count, u32 vertType, u16 *indexLowerBound, u16 *indexUpperBound);

bool IsValidIndexedDrawRange(u32 vertexAddr, u32 indexAddr, int count, u32 vertType, int vertexSize);

// Checks that the indices of a draw, and every vertex they can reach, are in valid memory.
// Inline since it runs on every draw, and nearly all of them are non-indexed.
// 32-bit ARM faults on misaligned float loads, and the PSP can't read them either (a float vertex
// is 4-aligned), so only a game that has gone off the rails sends one. Not a problem elsewhere.
inline bool IsMisalignedFloatVertexData(u32 vertexAddr, u32 vertType) {
#if PPSSPP_ARCH(ARM)
	// Each component's format is 2 bits, with float as 3: TC, normal, position and weight.
	const u32 floatFields = vertType & (vertType >> 1) & ((1 << 0) | (1 << 5) | (1 << 7) | (1 << 9));
	return floatFields != 0 && (vertexAddr & 3) != 0;
#else
	return false;
#endif
}

inline bool IsValidDrawRange(u32 vertexAddr, u32 indexAddr, int count, u32 vertType, int vertexSize) {
	if (IsMisalignedFloatVertexData(vertexAddr, vertType)) {
		return false;
	}
	if ((vertType & GE_VTYPE_IDX_MASK) == GE_VTYPE_IDX_NONE) {
		return Memory::IsValidRange(vertexAddr, count * vertexSize);
	}
	return IsValidIndexedDrawRange(vertexAddr, indexAddr, count, vertType, vertexSize);
}

inline constexpr int RoundUp4(int x) {
	return (x + 3) & ~3;
}

class IndexConverter {
private:
	union {
		const void *indices;
		const u8 *indices8;
		const u16_le *indices16;
		const u32_le *indices32;
	};
	u32 indexType;

public:
	IndexConverter(u32 vertType, const void *indices)
		: indices(indices), indexType(vertType & GE_VTYPE_IDX_MASK) {
	}

	u32 operator() (u32 index) const {
		switch (indexType) {
		case GE_VTYPE_IDX_8BIT:
			return indices8[index];
		case GE_VTYPE_IDX_16BIT:
			return indices16[index];
		case GE_VTYPE_IDX_32BIT:
			// The PSP supports 32-bit indices in name only: it ignores the upper 16 bits.
			return indices32[index] & 0xFFFF;
		default:
			return index;
		}
	}
};

class VertexDecoder;
class VertexDecoderJitCache;

typedef void (*StepFunction)(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
typedef void (VertexDecoderJitCache::*JitStepFunction)();

struct JitLookup {
	StepFunction func;
	JitStepFunction jitFunc;
};

typedef void (*JittedVertexDecoder)(const u8 *src, u8 *dst, int count, const UVScale *uvScaleOffset);

struct VertexDecoderOptions {
	bool expand8BitNormalsToFloat;
	// Weighted vertices outside through mode get no position or normal, only room for them as floats: the
	// software renderer skins them itself, as the GE does.
	bool callerSkins;
};

// The arm64 JIT and the NEON handwritten decoders fuse the UV prescale (FMLA), the x86 ones don't
// (MULPS + ADDPS). Spell out which one happens here instead of leaving it to the compiler's
// contraction setting: clang contracts this by default and MSVC doesn't, so relying on it makes the
// steps disagree with the JIT on Windows on ARM only.
inline float PrescaleUV(float value, float scale, float offset) {
#if PPSSPP_ARCH(ARM64_NEON) || PPSSPP_ARCH(RISCV64) || PPSSPP_ARCH(LOONGARCH64)
	// The riscv64 and loongarch64 JITs fuse this too - and on those the compiler would contract
	// the plain expression below into an FMA anyway, so say so rather than leaving it to chance.
	return fmaf(value, scale, offset);
#else
	// Safe as long as x86 stays on the SSE2 baseline, which has nothing to contract into. A build
	// targeting FMA would need this spelled out too, the other way around from the arm64 one.
	return value * scale + offset;
#endif
}

inline uint32_t GetVertTypeID(uint32_t vertType, int uvGenMode) {
	// As the decoder depends on the UVGenMode when we use UV prescale, we simply mash it
	// into the top of the verttype where there are unused bits.
	return (vertType & 0xFFFFFF) | (uvGenMode << 24);
}

inline GETexMapMode VertTypeIDUVGenMode(uint32_t vertType) {
	return (GETexMapMode)((vertType >> 24) & 3);
}

std::string DecFmtIdToString(u32 id);

class VertexDecoder {
public:
	// A jit cache is not mandatory.
	void SetVertexType(u32 vtype, const VertexDecoderOptions &options, VertexDecoderJitCache *jitCache = nullptr);

	u32 VertexType() const { return fmt_; }

	const DecVtxFormat &GetDecVtxFmt() const { return decFmt; }

	// WARNING: This may write up to a full extra vertex plus 16 bytes (in practice less, but let's define it that way to be future proof) extra bytes after
	// the end of the buffer, so make sure you have some extra space there (that you can safely overwrite after Decode).
	// In VulkanPushBuffer / GLPushBuffer, use the slack parameter. Why not 256, that should cover every case.
	void DecodeVerts(u8 *decoded, const u8 *startPtr, const UVScale *uvScaleOffset, int count) const;

	int VertexSize() const { return size; }  // PSP format size

	std::string GetString(DebugShaderStringType stringType) const;

	void ComputeSkinMatrix(const float weights[8]) const;

	static void Step_WeightsU8Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_WeightsU16Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_WeightsFloatSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_TcU8ToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16ToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_TcU8Prescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16Prescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16DoublePrescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcFloatPrescale(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_TcU16DoubleToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16ThroughToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16ThroughDoubleToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcFloatThrough(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	void UpdateFloatThroughBounds(const u8 *startPtr, int count) const;

	static void Step_TcU8MorphToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16MorphToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16DoubleMorphToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcFloatMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU8PrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16PrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcU16DoublePrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_TcFloatPrescaleMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_ColorInvalid(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_Color4444(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_Color565(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_Color5551(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_Color8888(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_Color4444Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_Color565Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_Color5551Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_Color8888Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_NormalS8(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalS8ToFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalS16(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_NormalS8Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalS16Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalFloatSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_NormalS8Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalS16Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalFloatMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_NormalS8MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalS16MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_NormalFloatMorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_PosS8(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosS16(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosFloat(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_PosS8Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosS16Skin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosFloatSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_PosS8Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosS16Morph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosFloatMorph(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_PosS8MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosS16MorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosFloatMorphSkin(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	static void Step_PosInvalid(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosS8Through(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosS16Through(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);
	static void Step_PosFloatThrough(const VertexDecoder *dec, const u8 *ptr, u8 *decoded);

	// output must be big for safety.
	// Returns number of chars written.
	// Ugly for speed.
	int ToString(char *buf, int bufSize, bool spaces) const;

	bool IsInSpace(const uint8_t *ptr) const {
		return ptr >= (const uint8_t *)jitted_ && ptr < ((const uint8_t *)jitted_ + jittedSize_);
	}

	// Mutable decoder state
	mutable const UVScale *prescaleUV_ = nullptr;
	JittedVertexDecoder jitted_ = 0;
	int32_t jittedSize_ = 0;

	// "Immutable" state, set at startup

	// The decoding steps. Never more than 5 (weight, texcoord, color, normal, pos)
	StepFunction steps_[5]{};
	int numSteps_;

	u32 fmt_;
	DecVtxFormat decFmt;

	bool throughmode;
	bool skinInDecode;
	// With morph and weights, this can be more than 256 bytes.
	u16 size;
	u8 onesize_;

	u8 weightoff;
	u8 tcoff;
	u8 coloff;
	u8 nrmoff;
	u8 posoff;

	u8 tc;
	u8 col;
	u8 nrm;
	u8 pos;
	u8 weighttype;
	u8 idx;
	u8 morphcount;
	u8 nweights;

	u8 biggest;  // in practice, alignment.

#ifdef _DEBUG
	mutable u64 decodedCount = 0;
#endif

	friend class VertexDecoderJitCache;

private:
	void CompareToJit(const u8 *startPtr, u8 *decodedptr, int count, const UVScale *uvScaleOffset) const;
};

const char *GetStepFunctionName(StepFunction func);

// A compiled vertex decoder takes the following arguments (C calling convention):
// u8 *src, u8 *dst, int count
//
// x86:
//   src is placed in esi and dst in edi
//   for every vertex, we step esi and edi forwards by the two vertex sizes
//   all movs are done relative to esi and edi
//
// that's it!

#if PPSSPP_ARCH(ARM)
#define VERTEXDECODER_JIT_BACKEND ArmGen::ARMXCodeBlock
#elif PPSSPP_ARCH(ARM64)
#define VERTEXDECODER_JIT_BACKEND Arm64Gen::ARM64CodeBlock
#elif PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64)
#define VERTEXDECODER_JIT_BACKEND Gen::XCodeBlock
#elif PPSSPP_ARCH(RISCV64)
#define VERTEXDECODER_JIT_BACKEND RiscVGen::RiscVCodeBlock
#elif PPSSPP_ARCH(LOONGARCH64)
#define VERTEXDECODER_JIT_BACKEND LoongArch64Gen::LoongArch64CodeBlock
#endif


#ifdef VERTEXDECODER_JIT_BACKEND
class VertexDecoderJitCache : public VERTEXDECODER_JIT_BACKEND {
public:
	VertexDecoderJitCache();

	// Returns a pointer to the code to run.
	JittedVertexDecoder Compile(const VertexDecoder &dec, int32_t *jittedSize);
	void Clear();

	void Jit_WeightsU8Skin();
	void Jit_WeightsU16Skin();
	void Jit_WeightsFloatSkin();

	void Jit_TcU8ToFloat();
	void Jit_TcU16ToFloat();
	void Jit_TcFloat();

	void Jit_TcU8Prescale();
	void Jit_TcU16Prescale();
	void Jit_TcFloatPrescale();

	void Jit_TcAnyMorph(int bits);
	void Jit_TcU8MorphToFloat();
	void Jit_TcU16MorphToFloat();
	void Jit_TcFloatMorph();
	void Jit_TcU8PrescaleMorph();
	void Jit_TcU16PrescaleMorph();
	void Jit_TcFloatPrescaleMorph();

	void Jit_TcU16ThroughToFloat();
	void Jit_TcFloatThrough();

	void Jit_Color8888();
	void Jit_Color4444();
	void Jit_Color565();
	void Jit_Color5551();

	void Jit_NormalS8();
	void Jit_NormalS8ToFloat();
	void Jit_NormalS16();
	void Jit_NormalFloat();

	void Jit_NormalS8Skin();
	void Jit_NormalS16Skin();
	void Jit_NormalFloatSkin();

	void Jit_PosS8();
	void Jit_PosS16();
	void Jit_PosFloat();
	void Jit_PosS8Through();
	void Jit_PosS16Through();
	void Jit_PosFloatThrough();

	void Jit_PosS8Skin();
	void Jit_PosS16Skin();
	void Jit_PosFloatSkin();

	void Jit_NormalS8Morph();
	void Jit_NormalS16Morph();
	void Jit_NormalFloatMorph();

	void Jit_NormalS8MorphSkin();
	void Jit_NormalS16MorphSkin();
	void Jit_NormalFloatMorphSkin();

	void Jit_PosS8Morph();
	void Jit_PosS16Morph();
	void Jit_PosFloatMorph();

	void Jit_PosS8MorphSkin();
	void Jit_PosS16MorphSkin();
	void Jit_PosFloatMorphSkin();

	void Jit_Color8888Morph();
	void Jit_Color4444Morph();
	void Jit_Color565Morph();
	void Jit_Color5551Morph();

private:
	bool CompileStep(const VertexDecoder &dec, int i);
	void Jit_ApplyWeights();
	void Jit_WriteMatrixMul(int outOff, bool pos);
	void Jit_WriteMorphColor(int outOff, bool checkAlpha = true);
	void Jit_AnyS8ToFloat(int srcoff);
	void Jit_AnyS16ToFloat(int srcoff);
	void Jit_AnyU8ToFloat(int srcoff, u32 bits = 32);
	void Jit_AnyU16ToFloat(int srcoff, u32 bits = 64);
	void Jit_AnyS8Morph(int srcoff, int dstoff);
	void Jit_AnyS16Morph(int srcoff, int dstoff);
	void Jit_AnyFloatMorph(int srcoff, int dstoff);

	const VertexDecoder *dec_ = nullptr;
#if PPSSPP_ARCH(ARM64)
	enum class MorphInput { S8x3, S16x3, U8x2, U16x2, U8x4, F32x2, F32x3 };
	void Jit_MorphSum(MorphInput input, int srcoff, int fracBits, bool fused);
	void Jit_ColorMorph16(const void *constants, bool fullAlpha);
	void Jit_WriteMorphColorArm64(bool checkAlpha, bool forceFullAlpha);
	Arm64Gen::ARM64FloatEmitter fp;
#endif
};
#else
// No vertex decoder JIT for this architecture.
class VertexDecoderJitCache {
public:
	JittedVertexDecoder Compile(const VertexDecoder &dec, int32_t *jittedSize) {
		return nullptr;
	}
	void Clear() {}
	bool IsInSpace(const u8 *ptr) const { return false; }
};
#endif
