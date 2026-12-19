// Copyright (c) 2023- PPSSPP Project.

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

#include "ppsspp_config.h"
// In other words, PPSSPP_ARCH(ARM64) || DISASM_ALL.
#if PPSSPP_ARCH(ARM64) || (PPSSPP_PLATFORM(WINDOWS) && !defined(__LIBRETRO__))

#include <string>
#include <vector>
#include "Common/Arm64Emitter.h"
#include "Core/MIPS/IR/IRJit.h"
#include "Core/MIPS/IR/IRNativeCommon.h"
#include "Core/MIPS/JitCommon/JitState.h"
#include "Core/MIPS/JitCommon/JitCommon.h"
#include "Core/MIPS/ARM64/Arm64IRRegCache.h"

namespace MIPSComp {

class Arm64JitBackend : public Arm64Gen::ARM64CodeBlock, public IRNativeBackend {
public:
	Arm64JitBackend(JitOptions &jo);
	~Arm64JitBackend();

	bool DescribeCodePtr(const u8 *ptr, std::string &name) const override;

	void GenerateFixedCode(MIPSState *mipsState) override;
	bool CompileBlock(int block_num, u32 startPC, const IRInst *instructions, int count) override;
	void ClearAllBlocks() override;
	void InvalidateBlock(int block_num) override;
	void FlushPendingIcache() override;

	void UpdateFCR31(MIPSState *mipsState) override;

protected:
	void GetFixedCodeLabels(std::vector<IRNativeFixedCodeLabel> &labels) const override;

	const CodeBlockCommon &CodeBlock() const override {
		return *this;
	}

private:
	// Windows unwind info, so that profilers and debuggers can walk the stack through jitted code.
	// Writes the .xdata of unwind_, and of blockFrame for the blocks, which start after it.
	void EmitUnwindInfo(const Arm64Gen::Arm64UnwindInfo &blockFrame);
	void RegisterUnwindInfo();
	void UnregisterUnwindInfo();

	void RestoreRoundingMode(bool force = false);
	void ApplyRoundingMode(bool force = false);
	void UpdateRoundingMode(bool force = false);
	void MovFromPC(Arm64Gen::ARM64Reg r);
	void MovToPC(Arm64Gen::ARM64Reg r);
	// Destroys SCRATCH2.
	void WriteDebugPC(uint32_t pc);
	void WriteDebugPC(Arm64Gen::ARM64Reg r);
	// Destroys SCRATCH2.
	void WriteDebugProfilerStatus(IRProfilerStatus status);

	void SaveStaticRegisters();
	void LoadStaticRegisters();
	// Calls the multi-dot routine for terms terms, keeping the guest state in the registers it clobbers.
	void CallVfpuMultiDot(int terms);

	// Note: destroys SCRATCH1.
	void FlushAll();

	void WriteConstExit(uint32_t pc);
	void OverwriteExit(int srcOffset, int len, int block_num) override;

	void CompIR_Arith(IRInst inst) override;
	void CompIR_Assign(IRInst inst) override;
	void CompIR_Basic(IRInst inst) override;
	void CompIR_Bits(IRInst inst) override;
	void CompIR_Breakpoint(IRInst inst) override;
	void CompIR_Compare(IRInst inst) override;
	void CompIR_CondAssign(IRInst inst) override;
	void CompIR_CondStore(IRInst inst) override;
	void CompIR_Div(IRInst inst) override;
	void CompIR_Exit(IRInst inst) override;
	void CompIR_ExitIf(IRInst inst) override;
	void CompIR_FArith(IRInst inst) override;
	void CompIR_FAssign(IRInst inst) override;
	void CompIR_FCompare(IRInst inst) override;
	void CompIR_FCondAssign(IRInst inst) override;
	void CompIR_FCvt(IRInst inst) override;
	void CompIR_FLoad(IRInst inst) override;
	void CompIR_FRound(IRInst inst) override;
	void CompIR_FSat(IRInst inst) override;
	void CompIR_FSpecial(IRInst inst) override;
	void CompIR_FStore(IRInst inst) override;
	void CompIR_Generic(IRInst inst) override;
	void CompIR_HiLo(IRInst inst) override;
	void CompIR_Interpret(IRInst inst) override;
	void CompIR_Load(IRInst inst) override;
	void CompIR_LoadShift(IRInst inst) override;
	void CompIR_Logic(IRInst inst) override;
	void CompIR_Mult(IRInst inst) override;
	void CompIR_RoundingMode(IRInst inst) override;
	void CompIR_Shift(IRInst inst) override;
	void CompIR_Store(IRInst inst) override;
	void CompIR_StoreShift(IRInst inst) override;
	void CompIR_System(IRInst inst) override;
	void CompIR_Transfer(IRInst inst) override;
	void CompIR_VecArith(IRInst inst) override;
	void CompIR_VecAssign(IRInst inst) override;
	void CompIR_VecHoriz(IRInst inst) override;
	void CompIR_VecLoad(IRInst inst) override;
	void CompIR_VecPack(IRInst inst) override;
	void CompIR_VecStore(IRInst inst) override;
	void CompIR_ValidateAddress(IRInst inst) override;
	void CompIR_KernelLoadStore(IRInst inst) override;

	struct LoadStoreArg {
		Arm64Gen::ARM64Reg base = Arm64Gen::INVALID_REG;
		Arm64Gen::ARM64Reg regOffset = Arm64Gen::INVALID_REG;
		int immOffset = 0;
		bool useUnscaled = false;
		bool useRegisterOffset = false;
		bool signExtendRegOffset = false;
	};
	LoadStoreArg PrepareSrc1Address(IRInst inst);
	// Compiles inst together with the next instruction as one LDP/STP when they access adjacent
	// words through the same base. The next instruction is then skipped.
	bool TryCompileLoadStorePair(IRInst inst);

	JitOptions &jo;
	Arm64IRRegCache regs_;
	Arm64Gen::ARM64FloatEmitter fp_;

	// Code written since the last FlushPendingIcache(): the block, and the exits linked to and from it.
	// Each flush ends with barriers, which cost more than the cache lines themselves.
	void AddPendingIcacheFlush(const u8 *start, const u8 *end);
	static constexpr int MAX_PENDING_ICACHE_FLUSHES = 16;
	const u8 *pendingFlushStarts_[MAX_PENDING_ICACHE_FLUSHES]{};
	const u8 *pendingFlushEnds_[MAX_PENDING_ICACHE_FLUSHES]{};
	int numPendingFlushes_ = 0;

	const u8 *outerLoop_ = nullptr;
	const u8 *outerLoopPCInSCRATCH1_ = nullptr;
	const u8 *dispatcherCheckCoreState_ = nullptr;
	const u8 *dispatcherPCInSCRATCH1_ = nullptr;
	const u8 *dispatcherNoCheck_ = nullptr;
	const u8 *restoreRoundingMode_ = nullptr;
	const u8 *applyRoundingMode_ = nullptr;
	const u8 *updateRoundingMode_ = nullptr;

	const u8 *saveStaticRegisters_ = nullptr;
	const u8 *loadStaticRegisters_ = nullptr;

	// Indexed by FPCR FZ:RN bits for convenience.  Uses SCRATCH2.
	const u8 *convertS0ToSCRATCH1_[8];
	// See GenerateArm64VfpuDotSpecial().
	const u8 *vfpuDotSpecial_ = nullptr;
	// See GenerateArm64VfpuDotCall().
	const u8 *vfpuDot_ = nullptr;
	// See GenerateArm64VfpuMultiDot(), by the number of terms.
	const u8 *vfpuMultiDot_[5]{};
	// LoadKernel8 to StoreKernel32 on a hardware register: address in SCRATCH1, a store's value in
	// SCRATCH2, a load's result back in SCRATCH1. Every other register is kept.
	const u8 *kernelLoadStore_[8]{};

	// Note: mutable state used at runtime.
	const u8 *currentRoundingFunc_ = nullptr;

	// Functions in the fixed code that aren't leaves, in address order.
	std::vector<Arm64Gen::Arm64UnwindInfo> unwind_;
	// RUNTIME_FUNCTION entries: start and .xdata offsets from the base pointer.
	std::vector<uint32_t> unwindTableData_;
	void *unwindTable_ = nullptr;

	int jitStartOffset_ = 0;
	int compilingBlockNum_ = -1;
	// The block's instructions while compiling, for looking at the next one.
	const IRInst *compilingInsts_ = nullptr;
	int compilingIndex_ = 0;
	int compilingCount_ = 0;
	bool skipNextInst_ = false;
	int logBlocks_ = 0;
	// Only useful in breakpoints, where it's set immediately prior.
	uint32_t lastConstPC_ = 0;
};

class Arm64IRJit : public IRNativeJit {
public:
	Arm64IRJit(MIPSState *mipsState)
		: IRNativeJit(mipsState), arm64Backend_(jo) {
		Init(arm64Backend_);
	}

private:
	Arm64JitBackend arm64Backend_;
};

} // namespace MIPSComp

#endif
