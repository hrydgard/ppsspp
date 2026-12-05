// Copyright (C) 2003 Dolphin Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official SVN repository and contact information can be found at
// http://code.google.com/p/dolphin-emu/


// This header contains type definitions that are shared between the Dolphin core and
// other parts of the code. Any definitions that are only used by the core should be
// placed in "Common.h" instead.

#pragma once

#if defined(_MSC_VER)

#define NO_INLINE __declspec(noinline)

typedef unsigned __int8 u8;
typedef unsigned __int16 u16;
typedef unsigned __int32 u32;
typedef unsigned __int64 u64;

typedef signed __int8 s8;
typedef signed __int16 s16;
typedef signed __int32 s32;
typedef signed __int64 s64;

#else

#define NO_INLINE __attribute__((noinline))

#ifdef __SWITCH__
// Other conflicts
#define Event _Event
#define Framebuffer _Framebuffer
#define Waitable _Waitable
#define ThreadContext _ThreadContext
#define BreakReason _BreakReason
#ifdef __SWITCH2__
// libounce's dlfcn needs newlib's <elf.h>, whose names are ours too (Core/ELF/PSPElfTypes.h)
#define Elf32_Addr _nx_Elf32_Addr
#define Elf32_Half _nx_Elf32_Half
#define Elf32_Off _nx_Elf32_Off
#define Elf32_Sword _nx_Elf32_Sword
#define Elf32_Word _nx_Elf32_Word
#define Elf32_Ehdr _nx_Elf32_Ehdr
#define Elf32_Shdr _nx_Elf32_Shdr
#define Elf32_Phdr _nx_Elf32_Phdr
#define Elf32_Sym _nx_Elf32_Sym
#define Elf32_Rel _nx_Elf32_Rel
#define Elf32_Rela _nx_Elf32_Rela
#define Elf32_Dyn _nx_Elf32_Dyn
#include <elf.h>
#undef Elf32_Addr
#undef R_MIPS_NONE
#undef R_MIPS_16
#undef R_MIPS_32
#undef R_MIPS_REL32
#undef R_MIPS_26
#undef R_MIPS_HI16
#undef R_MIPS_LO16
#undef R_MIPS_GPREL16
#undef R_MIPS_LITERAL
#undef R_MIPS_GOT16
#undef R_MIPS_PC16
#undef R_MIPS_CALL16
#undef R_MIPS_GPREL32
#undef Elf32_Half
#undef Elf32_Off
#undef Elf32_Sword
#undef Elf32_Word
#undef Elf32_Ehdr
#undef Elf32_Shdr
#undef Elf32_Phdr
#undef Elf32_Sym
#undef Elf32_Rel
#undef Elf32_Rela
#undef Elf32_Dyn
#undef ET_NONE
#undef ET_REL
#undef ET_EXEC
#undef ET_DYN
#undef ET_CORE
#undef ET_LOPROC
#undef ET_HIPROC
#undef ET_PSP_PRX
#undef EM_NONE
#undef EM_M32
#undef EM_SPARC
#undef EM_386
#undef EM_68K
#undef EM_88K
#undef EM_860
#undef EM_MIPS
#undef SHF_WRITE
#undef SHF_ALLOC
#undef SHF_EXECINSTR
#undef SHF_MERGE
#undef SHF_STRINGS
#undef SHF_MASKPROC
#undef EV_NONE
#undef EV_CURRENT
#undef EI_MAG0
#undef EI_MAG1
#undef EI_MAG2
#undef EI_MAG3
#undef EI_CLASS
#undef EI_DATA
#undef EI_VERSION
#undef EI_PAD
#undef EI_NIDENT
#undef ELFMAG0
#undef ELFMAG1
#undef ELFMAG2
#undef ELFMAG3
#undef ELFCLASSNONE
#undef ELFCLASS32
#undef ELFCLASS64
#undef ELFDATANONE
#undef ELFDATA2LSB
#undef ELFDATA2MSB
#undef EF_MIPS_NOREORDER
#undef EF_MIPS_PIC
#undef EF_MIPS_CPIC
#undef EF_MIPS_XGOT
#undef EF_MIPS_UCODE
#undef EF_MIPS_ABI2
#undef EF_MIPS_DYNAMIC
#undef EF_MIPS_32BITMODE
#undef EF_MIPS_ABI_MASK
#undef EF_MIPS_ABI_O32
#undef EF_MIPS_ABI_O64
#undef E_MIPS_ABI_EABI32
#undef E_MIPS_ABI_EABI64
#undef EF_MIPS_MACH_MASK
#undef EF_MIPS_MACH_PSP
#undef EF_MIPS_ARCH_MASK
#undef EF_MIPS_ARCH_1
#undef EF_MIPS_ARCH_2
#undef EF_MIPS_ARCH_3
#undef EF_MIPS_ARCH_4
#undef EF_MIPS_ARCH_5
#undef EF_MIPS_ARCH_32
#undef EF_MIPS_ARCH_64
#undef EF_MIPS_ARCH_32R2
#undef EF_MIPS_ARCH_64R2
#undef SHN_UNDEF
#undef SHN_LORESERVE
#undef SHN_LOPROC
#undef SHN_HIPROC
#undef SHN_ABS
#undef SHN_COMMON
#undef SHN_HIRESERVE
#undef SHT_NULL
#undef SHT_PROGBITS
#undef SHT_SYMTAB
#undef SHT_STRTAB
#undef SHT_RELA
#undef SHT_HASH
#undef SHT_DYNAMIC
#undef SHT_NOTE
#undef SHT_NOBITS
#undef SHT_REL
#undef SHT_SHLIB
#undef SHT_DYNSYM
#undef SHT_LOPROC
#undef SHT_HIPROC
#undef SHT_LOUSER
#undef SHT_HIUSER
#undef SHT_PSPREL
#undef SHT_MIPS_ABIFLAGS
#undef STB_LOCAL
#undef STB_GLOBAL
#undef STB_WEAK
#undef STB_LOPROC
#undef STB_HIPROC
#undef STT_NOTYPE
#undef STT_OBJECT
#undef STT_FUNC
#undef STT_SECTION
#undef STT_FILE
#undef STT_LOPROC
#undef STT_HIPROC
#undef STN_UNDEF
#undef R_386_NONE
#undef R_386_32
#undef R_386_PC32
#undef R_386_GOT32
#undef R_386_PLT32
#undef R_386_COPY
#undef R_386_GLOB_DAT
#undef R_386_JMP_SLOT
#undef R_386_RELATIVE
#undef R_386_GOTOFF
#undef R_386_GOTPC
#undef PT_NULL
#undef PT_LOAD
#undef PT_DYNAMIC
#undef PT_INTERP
#undef PT_NOTE
#undef PT_SHLIB
#undef PT_PHDR
#undef PT_LOPROC
#undef PT_HIPROC
#undef PT_PSPREL1
#undef PT_PSPREL2
#undef PF_X
#undef PF_W
#undef PF_R
#undef DT_NULL
#undef DT_NEEDED
#undef DT_PLTRELSZ
#undef DT_PLTGOT
#undef DT_HASH
#undef DT_STRTAB
#undef DT_SYMTAB
#undef DT_RELA
#undef DT_RELASZ
#undef DT_RELAENT
#undef DT_STRSZ
#undef DT_SYMENT
#undef DT_INIT
#undef DT_FINI
#undef DT_SONAME
#undef DT_RPATH
#undef DT_SYMBOLIC
#undef DT_REL
#undef DT_RELSZ
#undef DT_RELENT
#undef DT_PLTREL
#undef DT_DEBUG
#undef DT_TEXTREL
#undef DT_JMPREL
#undef DT_LOPROC
#undef DT_HIPROC
#undef ELF32_ST_BIND
#undef ELF32_ST_TYPE
#undef ELF32_ST_INFO
#undef ELF32_R_SYM
#undef ELF32_R_TYPE
#undef ELF32_R_INFO
#endif
#include <switch.h>
// Cleanup
#undef Event
#undef Framebuffer
#undef Waitable
#undef ThreadContext
#undef BreakReason

// Conflicting types with libnx
#ifndef _u64
#define u64 _u64
#endif // _u64

#ifndef s64
#define s64 _s64
#endif // _s64

#undef BIT // Conflicting declarations for Arm64Emitter

typedef unsigned char   u_char;
typedef unsigned short  u_short;
typedef unsigned int    u_int;
typedef unsigned long   u_long;
#endif // __SWITCH__

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

typedef signed char s8;
typedef signed short s16;
typedef signed int s32;
typedef signed long long s64;

#endif // _WIN32
