// tinygen as one translation unit: every other .c file is included here, in dependency
// order, so everything that is not public API is static. The stages, in the order a
// procedure goes through them, are the IR builder (ir.c, build.c, call.c, args.c), the
// passes and the register allocator (analysis.c, regalloc.c), a lowering (x64_lower.c,
// a64_lower.c), the module (module.c) and an object writer with its debug info, or the C
// output (cgen.c) instead of lowering.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS // the Windows CRT deprecates fopen and friends
#endif
#include "tg_ir.h"       // and tg_base.h: the primitives, the IR, the ABI description, procedures, the module

// Machine code
#include "asm.c"         // the code buffer both encoders write into, with its relocations
#include "x64_encode.c"  // x86-64 instruction encoder
#include "a64_encode.c"  // arm64 instruction encoder

// Types and calling conventions
#include "types.c"       // the public types, signatures and debug types
#include "a64_abi.c"     // arm64: Apple and AAPCS64
#include "x64_abi.c"     // x86-64: System V

// Passes, register allocation and lowering
#include "analysis.c"    // the passes over a procedure's IR, and the IR walks they share
#include "regalloc.c"    // register allocation, shared by both lowerings
#include "x64_lower.c"   // IR -> x86-64 machine code
#include "a64_lower.c"   // IR -> arm64 machine code
#include "x64_win64.c"   // x86-64: Win64 calling convention, prologue and epilogue

// The module and the object writers
#include "module.c"      // symbols, sections, relocations, debug files, appending lowered code
#include "dwarf.c"       // DWARF debug info, for ELF and Mach-O
#include "elf.c"         // ELF object writer
#include "macho.c"       // Mach-O object writer
#include "coff.c"        // COFF object writer
#include "codeview.c"    // CodeView debug info, for COFF

// The IR builder and the public API
#include "dump.c"        // a text dump of the IR, for debugging
#include "ir.c"          // building the IR: vregs, instructions, folding, failure
#include "cgen.c"        // C output: the module as a C translation unit; after dump.c and ir.c, it names the ops and fails procedures
#include "args.c"        // the ABI side of calls, returns and parameters
#include "build.c"       // the public procedure builder, tyg_proc_begin to tyg_proc_end
#include "call.c"        // the public calls, and C varargs
#include "api.c"         // the public module calls: targets, symbols, data, writing the object
