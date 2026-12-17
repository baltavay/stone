// x86-64 machine code encoder for the forms the lowering uses.

////////////////////////////////////////////////////////////////
// Registers and operands
////////////////////////////////////////////////////////////////

typedef u8 x64Reg;
enum {
	RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI,
	R8,  R9,  R10, R11, R12, R13, R14, R15,
	X64_RIP = 0xff,
};

typedef u8 x64CC;
enum {
	CC_O  = 0x0, CC_NO = 0x1, CC_B  = 0x2, CC_AE = 0x3,
	CC_E  = 0x4, CC_NE = 0x5, CC_BE = 0x6, CC_A  = 0x7,
	CC_S  = 0x8, CC_NS = 0x9, CC_P  = 0xA, CC_NP = 0xB,
	CC_L  = 0xC, CC_GE = 0xD, CC_LE = 0xE, CC_G  = 0xF,

	// combined with a condition in the ext of x64VecForm_Flags, so in the same enum
	x64VecCond_AndNP = 0x10, // and not unordered
	x64VecCond_OrP   = 0x20, // or unordered
	x64VecCond_Swap  = 0x40, // compares b with a
};

// A machine operand: a register or a memory reference.
typedef struct x64Opnd {
	bool is_mem;
	u8   reg;    // register, or memory base (X64_RIP for rip-relative)
	i32  disp;
	i32  sym;    // rip-relative symbol, -1 if none
	tgRelocKind reloc;
} x64Opnd;

TG_INTERNAL x64Opnd x64_r(u8 reg) {
	x64Opnd o;
	memset(&o, 0, sizeof(o));
	o.reg = reg;
	o.sym = -1;
	return o;
}

TG_INTERNAL x64Opnd x64_m(u8 base, i32 disp) {
	x64Opnd o;
	memset(&o, 0, sizeof(o));
	o.is_mem = true;
	o.reg = base;
	o.disp = disp;
	o.sym = -1;
	return o;
}

// reloc was a default argument of tgReloc_PC32
TG_INTERNAL x64Opnd x64_m_sym(i32 sym, i32 addend, tgRelocKind reloc) {
	x64Opnd o;
	memset(&o, 0, sizeof(o));
	o.is_mem = true;
	o.reg = X64_RIP;
	o.disp = addend;
	o.sym = sym;
	o.reloc = reloc;
	return o;
}

////////////////////////////////////////////////////////////////
// Encoding
////////////////////////////////////////////////////////////////

enum {
	X64_W      = 1<<0, // REX.W
	X64_BYTE   = 1<<1, // 8-bit operation on a gpr (needs REX for sil/dil/spl/bpl)
	X64_P66    = 1<<2,
	X64_PF2    = 1<<3,
	X64_PF3    = 1<<4,
	X64_LOCK   = 1<<5,
	X64_0F     = 1<<6,
	X64_0F38   = 1<<7,
	X64_0F3A   = 1<<8,
};

// modrm [sib] [disp], into room the caller reserved with tg_reserve_instr. EVEX scales an
// 8-bit displacement by `disp8_scale` (1 unless EVEX).
TG_INTERNAL void x64_enc_modrm(tgAsm *a, u8 reg, x64Opnd rm, i32 imm_size, i32 disp8_scale) {
	u8 r = reg & 7;
	if (!rm.is_mem) {
		tg_b_raw(a, (u8)(0xC0 | (r<<3) | (rm.reg & 7)));
		return;
	}
	if (rm.reg == X64_RIP) {
		tg_b_raw(a, (u8)(0x00 | (r<<3) | 5));
		i64 at = tg_pos(a);
		tg_u32_raw(a, 0);
		TG_ASSERT(rm.sym >= 0);
		// rip points past the immediate when there is one
		tg_asm_reloc(a, rm.reloc, at, rm.sym, (i64)rm.disp - 4 - imm_size);
		a->relocs->data[a->relocs->count-1].tail = (u8)imm_size;
		return;
	}
	u8 base = rm.reg & 7;
	i32 disp = rm.disp;
	i32 d8 = disp8_scale == 1 ? disp : disp/disp8_scale;
	u8 mod = 0;
	if (disp == 0 && base != 5) {
		mod = 0;
	} else if (d8*disp8_scale == disp && d8 >= -128 && d8 <= 127) {
		mod = 1;
	} else {
		mod = 2;
	}
	if (base == 4) {
		tg_b_raw(a, (u8)((mod<<6) | (r<<3) | 4));
		tg_b_raw(a, 0x24);
	} else {
		tg_b_raw(a, (u8)((mod<<6) | (r<<3) | base));
	}
	if (mod == 1) {
		tg_b_raw(a, (u8)(i8)d8);
	} else if (mod == 2) {
		tg_u32_raw(a, (u32)disp);
	}
}

// Encodes [prefixes] [REX] opcode modrm [sib] [disp]. `imm_size` is the number of
// immediate bytes the caller writes afterwards, needed for rip-relative addends.
TG_INTERNAL void x64_enc(tgAsm *a, u32 flags, u8 opcode, u8 reg, x64Opnd rm, i32 imm_size) {
	tg_reserve_instr(a);
	if (flags & X64_LOCK) tg_b_raw(a, 0xF0);
	if (flags & X64_P66)  tg_b_raw(a, 0x66);
	if (flags & X64_PF2)  tg_b_raw(a, 0xF2);
	if (flags & X64_PF3)  tg_b_raw(a, 0xF3);

	u8 rex = 0x40;
	if (flags & X64_W) rex |= 0x08;
	if (reg & 8)      rex |= 0x04;
	if (rm.is_mem) {
		if (rm.reg != X64_RIP && (rm.reg & 8)) rex |= 0x01;
	} else {
		if (rm.reg & 8) rex |= 0x01;
	}
	bool need_rex = rex != 0x40;
	if (flags & X64_BYTE) {
		// spl, bpl, sil, dil are only reachable with a REX prefix
		if ((reg >= 4 && reg < 8) || (!rm.is_mem && rm.reg >= 4 && rm.reg < 8)) {
			need_rex = true;
		}
	}
	if (need_rex) tg_b_raw(a, rex);

	if (flags & X64_0F)   tg_b_raw(a, 0x0F);
	if (flags & X64_0F38) { tg_b_raw(a, 0x0F); tg_b_raw(a, 0x38); }
	if (flags & X64_0F3A) { tg_b_raw(a, 0x0F); tg_b_raw(a, 0x3A); }
	tg_b_raw(a, opcode);
	x64_enc_modrm(a, reg, rm, imm_size, 1);
}

// vmovups between ymm (VEX.256) or zmm (EVEX.512) and memory
TG_INTERNAL void x64_vmovups_wide(tgAsm *a, i32 size, bool load, u8 x, x64Opnd m) {
	TG_ASSERT(m.is_mem && x < 16);
	tg_reserve_instr(a);
	u8 not_r = (x & 8) ? 0 : 0x80;
	u8 not_b = (m.reg != X64_RIP && (m.reg & 8)) ? 0 : 0x20;
	if (size == 32) {
		tg_b_raw(a, 0xC4);
		tg_b_raw(a, (u8)(not_r | 0x40 | not_b | 0x01)); // ~R ~X ~B, map 0F
		tg_b_raw(a, 0x7C);                               // W0, no vvvv, L=256, no prefix
		tg_b_raw(a, load ? 0x10 : 0x11);
		x64_enc_modrm(a, x, m, 0, 1);
	} else {
		TG_ASSERT(size == 64);
		tg_b_raw(a, 0x62);
		tg_b_raw(a, (u8)(not_r | 0x40 | not_b | 0x10 | 0x01)); // ~R ~X ~B ~R', map 0F
		tg_b_raw(a, 0x7C);                                      // W0, no vvvv, no prefix
		tg_b_raw(a, 0x48);                                      // L'L=512, ~V'
		tg_b_raw(a, load ? 0x10 : 0x11);
		x64_enc_modrm(a, x, m, 0, 64);
	}
}

TG_INTERNAL u32 x64_size_flags(i32 size) {
	switch (size) {
	case 1: return X64_BYTE;
	case 2: return X64_P66;
	case 4: return 0;
	case 8: return X64_W;
	}
	TG_PANIC("invalid operand size");
	return 0;
}

////////////////////////////////////////////////////////////////
// Moves
////////////////////////////////////////////////////////////////

// mov reg, rm
TG_INTERNAL void x64_mov_r_rm(tgAsm *a, i32 size, u8 reg, x64Opnd rm) {
	x64_enc(a, x64_size_flags(size), size == 1 ? 0x8A : 0x8B, reg, rm, 0);
}
// mov rm, reg
TG_INTERNAL void x64_mov_rm_r(tgAsm *a, i32 size, x64Opnd rm, u8 reg) {
	x64_enc(a, x64_size_flags(size), size == 1 ? 0x88 : 0x89, reg, rm, 0);
}

TG_INTERNAL void x64_mov_r_imm(tgAsm *a, u8 reg, u64 imm) {
	if (imm <= 0xffffffffull) {
		// mov r32, imm32 zero extends
		if (reg & 8) tg_b(a, 0x41);
		tg_b(a, (u8)(0xB8 + (reg & 7)));
		tg_u32(a, (u32)imm);
	} else if ((i64)imm >= -0x80000000ll && (i64)imm < 0) {
		// mov r/m64, simm32
		x64_enc(a, X64_W, 0xC7, 0, x64_r(reg), 0);
		tg_u32(a, (u32)imm);
	} else {
		tg_b(a, (u8)(0x48 | ((reg & 8) ? 1 : 0)));
		tg_b(a, (u8)(0xB8 + (reg & 7)));
		tg_u64(a, imm);
	}
}

// Loads `size` bytes from rm into a 64-bit register, zero or sign extending.
TG_INTERNAL void x64_load_ext(tgAsm *a, i32 size, bool is_signed, u8 reg, x64Opnd rm) {
	switch (size) {
	case 1:
		// X64_BYTE: a REX prefix makes sil and dil reachable as the source
		if (is_signed) x64_enc(a, X64_BYTE|X64_W|X64_0F, 0xBE, reg, rm, 0);
		else           x64_enc(a, X64_BYTE|X64_0F,      0xB6, reg, rm, 0);
		break;
	case 2:
		if (is_signed) x64_enc(a, X64_W|X64_0F, 0xBF, reg, rm, 0);
		else           x64_enc(a, X64_0F,      0xB7, reg, rm, 0);
		break;
	case 4:
		if (is_signed) x64_enc(a, X64_W, 0x63, reg, rm, 0);
		else           x64_enc(a, 0,    0x8B, reg, rm, 0);
		break;
	case 8:
		x64_enc(a, X64_W, 0x8B, reg, rm, 0);
		break;
	default:
		TG_PANIC("invalid load size");
	}
}

TG_INTERNAL void x64_lea(tgAsm *a, u8 reg, x64Opnd m) {
	TG_ASSERT(m.is_mem);
	x64_enc(a, X64_W, 0x8D, reg, m, 0);
}

////////////////////////////////////////////////////////////////
// Arithmetic
////////////////////////////////////////////////////////////////

typedef u8 x64AluOp;
enum {
	ALU_ADD = 0, ALU_OR = 1, ALU_ADC = 2, ALU_SBB = 3, ALU_AND = 4, ALU_SUB = 5, ALU_XOR = 6, ALU_CMP = 7,
};

// alu reg, rm
TG_INTERNAL void x64_alu_r_rm(tgAsm *a, x64AluOp op, i32 size, u8 reg, x64Opnd rm) {
	u8 opc = (u8)((op<<3) | (size == 1 ? 0x02 : 0x03));
	x64_enc(a, x64_size_flags(size), opc, reg, rm, 0);
}

// alu rm, imm32 (sign extended)
TG_INTERNAL void x64_alu_rm_imm(tgAsm *a, x64AluOp op, i32 size, x64Opnd rm, i32 imm) {
	if (size == 1) {
		x64_enc(a, X64_BYTE, 0x80, op, rm, 1);
		tg_b(a, (u8)imm);
	} else if (imm >= -128 && imm <= 127) {
		x64_enc(a, x64_size_flags(size), 0x83, op, rm, 1);
		tg_b(a, (u8)(i8)imm);
	} else if (size == 2) {
		x64_enc(a, x64_size_flags(size), 0x81, op, rm, 2);
		tg_u16(a, (u16)imm);
	} else {
		x64_enc(a, x64_size_flags(size), 0x81, op, rm, 4);
		tg_u32(a, (u32)imm);
	}
}

TG_INTERNAL void x64_test_rm_r(tgAsm *a, i32 size, x64Opnd rm, u8 reg) {
	x64_enc(a, x64_size_flags(size), size == 1 ? 0x84 : 0x85, reg, rm, 0);
}

TG_INTERNAL void x64_imul_r_rm(tgAsm *a, i32 size, u8 reg, x64Opnd rm) {
	TG_ASSERT(size >= 2);
	x64_enc(a, x64_size_flags(size)|X64_0F, 0xAF, reg, rm, 0);
}

// group 3: F7 /n -- 2 not, 3 neg, 4 mul, 5 imul, 6 div, 7 idiv
TG_INTERNAL void x64_grp3(tgAsm *a, u8 n, i32 size, x64Opnd rm) {
	x64_enc(a, x64_size_flags(size), size == 1 ? 0xF6 : 0xF7, n, rm, 0);
}

// shifts by cl: D3 /n -- 4 shl, 5 shr, 7 sar, 0 rol, 1 ror
TG_INTERNAL void x64_shift_cl(tgAsm *a, u8 n, i32 size, x64Opnd rm) {
	x64_enc(a, x64_size_flags(size), size == 1 ? 0xD2 : 0xD3, n, rm, 0);
}

TG_INTERNAL void x64_shift_imm(tgAsm *a, u8 n, i32 size, x64Opnd rm, u8 imm) {
	x64_enc(a, x64_size_flags(size), size == 1 ? 0xC0 : 0xC1, n, rm, 1);
	tg_b(a, imm);
}

TG_INTERNAL void x64_setcc(tgAsm *a, x64CC cc, u8 reg) {
	x64_enc(a, X64_BYTE|X64_0F, (u8)(0x90 + cc), 0, x64_r(reg), 0);
}

TG_INTERNAL void x64_cmov(tgAsm *a, x64CC cc, i32 size, u8 reg, x64Opnd rm) {
	if (size < 4) size = 4;
	x64_enc(a, x64_size_flags(size)|X64_0F, (u8)(0x40 + cc), reg, rm, 0);
}

// sign-extends rax into rdx for division
TG_INTERNAL void x64_sign_extend_rdx(tgAsm *a, i32 size) {
	switch (size) {
	case 2: tg_b(a, 0x66); tg_b(a, 0x99); break;
	case 4: tg_b(a, 0x99); break;
	case 8: tg_b(a, 0x48); tg_b(a, 0x99); break;
	default: TG_PANIC("bad size");
	}
}

////////////////////////////////////////////////////////////////
// Control flow and system
////////////////////////////////////////////////////////////////

TG_INTERNAL i64 x64_jmp32(tgAsm *a) {
	tg_b(a, 0xE9);
	i64 at = tg_pos(a);
	tg_u32(a, 0);
	return at;
}

TG_INTERNAL i64 x64_jcc32(tgAsm *a, x64CC cc) {
	tg_b(a, 0x0F);
	tg_b(a, (u8)(0x80 + cc));
	i64 at = tg_pos(a);
	tg_u32(a, 0);
	return at;
}

TG_INTERNAL void x64_patch_rel32(tgAsm *a, i64 at, i64 target) {
	i64 rel = target - (at + 4);
	tg_patch_u32(a, at, (u32)(i32)rel);
}

TG_INTERNAL void x64_call_sym(tgAsm *a, i32 sym) {
	tg_b(a, 0xE8);
	i64 at = tg_pos(a);
	tg_u32(a, 0);
	tg_asm_reloc(a, tgReloc_PLT32, at, sym, -4);
}

TG_INTERNAL void x64_call_rm(tgAsm *a, x64Opnd rm) {
	x64_enc(a, 0, 0xFF, 2, rm, 0);
}

TG_INTERNAL void x64_push(tgAsm *a, u8 reg) {
	if (reg & 8) tg_b(a, 0x41);
	tg_b(a, (u8)(0x50 + (reg & 7)));
}

TG_INTERNAL void x64_pop(tgAsm *a, u8 reg) {
	if (reg & 8) tg_b(a, 0x41);
	tg_b(a, (u8)(0x58 + (reg & 7)));
}

TG_INTERNAL void x64_ret(tgAsm *a)  { tg_b(a, 0xC3); }
TG_INTERNAL void x64_leave(tgAsm *a) { tg_b(a, 0xC9); }
TG_INTERNAL void x64_ud2(tgAsm *a)  { tg_b(a, 0x0F); tg_b(a, 0x0B); }
TG_INTERNAL void x64_int3(tgAsm *a) { tg_b(a, 0xCC); }
TG_INTERNAL void x64_rep_movsb(tgAsm *a) { tg_b(a, 0xF3); tg_b(a, 0xA4); }
TG_INTERNAL void x64_rep_stosb(tgAsm *a) { tg_b(a, 0xF3); tg_b(a, 0xAA); }
TG_INTERNAL void x64_mfence(tgAsm *a) { tg_b(a, 0x0F); tg_b(a, 0xAE); tg_b(a, 0xF0); }
TG_INTERNAL void x64_pause(tgAsm *a) { tg_b(a, 0xF3); tg_b(a, 0x90); }
TG_INTERNAL void x64_rdtsc(tgAsm *a) { tg_b(a, 0x0F); tg_b(a, 0x31); }
TG_INTERNAL void x64_rdtscp(tgAsm *a) { tg_b(a, 0x0F); tg_b(a, 0x01); tg_b(a, 0xF9); }
TG_INTERNAL void x64_syscall(tgAsm *a) { tg_b(a, 0x0F); tg_b(a, 0x05); }
TG_INTERNAL void x64_std(tgAsm *a) { tg_b(a, 0xFD); }
TG_INTERNAL void x64_cld(tgAsm *a) { tg_b(a, 0xFC); }

////////////////////////////////////////////////////////////////
// SSE
////////////////////////////////////////////////////////////////

// movss/movsd xmm, m  (or xmm, xmm)
TG_INTERNAL void x64_movs_x_rm(tgAsm *a, i32 size, u8 xmm, x64Opnd rm) {
	x64_enc(a, (size == 4 ? X64_PF3 : X64_PF2)|X64_0F, 0x10, xmm, rm, 0);
}
// movss/movsd m, xmm
TG_INTERNAL void x64_movs_rm_x(tgAsm *a, i32 size, x64Opnd rm, u8 xmm) {
	x64_enc(a, (size == 4 ? X64_PF3 : X64_PF2)|X64_0F, 0x11, xmm, rm, 0);
}
TG_INTERNAL void x64_movups_x_m(tgAsm *a, u8 xmm, x64Opnd m) {
	x64_enc(a, X64_0F, 0x10, xmm, m, 0);
}
TG_INTERNAL void x64_movups_m_x(tgAsm *a, x64Opnd m, u8 xmm) {
	x64_enc(a, X64_0F, 0x11, xmm, m, 0);
}
// vfmadd213ss/sd xmm, xmm_v, xmm/m: xmm = xmm_v*xmm + rm
TG_INTERNAL void x64_vfmadd213_s(tgAsm *a, i32 size, u8 xmm, u8 xmm_v, x64Opnd rm) {
	u8 not_r = (xmm & 8) ? 0 : 0x80;
	u8 not_b = (rm.reg != X64_RIP && (rm.reg & 8)) ? 0 : 0x20;
	tg_reserve_instr(a);
	tg_b_raw(a, 0xC4);
	tg_b_raw(a, (u8)(not_r | 0x40 | not_b | 0x02));                       // ~R ~X ~B, map 0F38
	tg_b_raw(a, (u8)((size == 8 ? 0x80 : 0) | ((~xmm_v & 15) << 3) | 0x01)); // W, ~vvvv, LIG, 66
	tg_b_raw(a, 0xA9);
	x64_enc_modrm(a, xmm, rm, 0, 1);
}
// movd/movq xmm, r/m32/64
TG_INTERNAL void x64_movd_x_rm(tgAsm *a, i32 size, u8 xmm, x64Opnd rm) {
	x64_enc(a, X64_P66|X64_0F|(size == 8 ? X64_W : 0), 0x6E, xmm, rm, 0);
}
// movd/movq r/m32/64, xmm
TG_INTERNAL void x64_movd_rm_x(tgAsm *a, i32 size, x64Opnd rm, u8 xmm) {
	x64_enc(a, X64_P66|X64_0F|(size == 8 ? X64_W : 0), 0x7E, xmm, rm, 0);
}

typedef u8 x64SseOp;
enum {
	SSE_SQRT = 0x51,
	SSE_AND  = 0x54,
	SSE_XOR  = 0x57,
	SSE_ADD  = 0x58,
	SSE_MUL  = 0x59,
	SSE_CVT  = 0x5A, // ss<->sd
	SSE_SUB  = 0x5C,
	SSE_MIN  = 0x5D,
	SSE_DIV  = 0x5E,
	SSE_MAX  = 0x5F,
};

// scalar op: addss/addsd xmm, xmm/m
TG_INTERNAL void x64_sse_scalar(tgAsm *a, x64SseOp op, i32 size, u8 xmm, x64Opnd rm) {
	x64_enc(a, (size == 4 ? X64_PF3 : X64_PF2)|X64_0F, op, xmm, rm, 0);
}

TG_INTERNAL void x64_xorps(tgAsm *a, u8 x, u8 y) {
	x64_enc(a, X64_0F, 0x57, x, x64_r(y), 0);
}

TG_INTERNAL void x64_ucomis(tgAsm *a, i32 size, u8 xmm, x64Opnd rm) {
	x64_enc(a, (size == 8 ? X64_P66 : 0)|X64_0F, 0x2E, xmm, rm, 0);
}

// cvtsi2ss/sd xmm, r/m32/64
TG_INTERNAL void x64_cvtsi2f(tgAsm *a, i32 fsize, i32 isz, u8 xmm, x64Opnd rm) {
	x64_enc(a, (fsize == 4 ? X64_PF3 : X64_PF2)|X64_0F|(isz == 8 ? X64_W : 0), 0x2A, xmm, rm, 0);
}

// cvttss/sd2si r32/64, xmm/m
TG_INTERNAL void x64_cvttf2si(tgAsm *a, i32 fsize, i32 isz, u8 reg, x64Opnd rm) {
	x64_enc(a, (fsize == 4 ? X64_PF3 : X64_PF2)|X64_0F|(isz == 8 ? X64_W : 0), 0x2C, reg, rm, 0);
}

TG_INTERNAL void x64_bswap(tgAsm *a, i32 size, u8 reg) {
	u8 rex = 0x40;
	if (size == 8) rex |= 0x08;
	if (reg & 8)   rex |= 0x01;
	if (rex != 0x40) tg_b(a, rex);
	tg_b(a, 0x0F);
	tg_b(a, (u8)(0xC8 + (reg & 7)));
}

////////////////////////////////////////////////////////////////
// Vector intrinsics
////////////////////////////////////////////////////////////////

// How an x86 vector intrinsic maps onto its 128-bit SSE instruction
typedef u8 x64VecForm;
enum {
	x64VecForm_Binary,   // op xmm1(a), xmm2(b)
	x64VecForm_Unary,    // op xmm1(a), xmm2(a): the scalar forms keep the upper lanes of a
	x64VecForm_Xmm0,     // op xmm1(a), xmm2(b), with c implicitly in xmm0
	x64VecForm_ShiftImm, // op /ext xmm1(a), imm8
	x64VecForm_ToGpr,    // op eax, xmm1(a): the result is a scalar
	x64VecForm_Flags,    // op xmm1(a), xmm2(b): the result is the condition in ext
	x64VecForm_Rdtscp,   // rdtscp: the result is the (u64, u32) tuple of the counter and IA32_TSC_AUX
};

// ext of x64VecForm_Flags: a x64CC, possibly combined with a tgVecCond_ flag (declared with the x64CC values)

typedef struct x64VecIntrinsic {
	char const *name;
	u32 flags;
	u8  opcode;
	x64VecForm form;
	u8  ext;  // the modrm reg field of x64VecForm_ShiftImm, the condition of x64VecForm_Flags
	bool imm; // the last argument is a constant imm8
} x64VecIntrinsic;

static x64VecIntrinsic const x64_vec_intrinsics[] = {
	{"llvm.x86.ssse3.pshuf.b.128",   X64_P66|X64_0F38, 0x00, x64VecForm_Binary, 0, false},
	{"llvm.x86.sha1msg1",            X64_0F38,         0xC9, x64VecForm_Binary, 0, false},
	{"llvm.x86.sha1msg2",            X64_0F38,         0xCA, x64VecForm_Binary, 0, false},
	{"llvm.x86.sha1nexte",           X64_0F38,         0xC8, x64VecForm_Binary, 0, false},
	{"llvm.x86.sha1rnds4",           X64_0F3A,         0xCC, x64VecForm_Binary, 0, true},
	{"llvm.x86.sha256msg1",          X64_0F38,         0xCC, x64VecForm_Binary, 0, false},
	{"llvm.x86.sha256msg2",          X64_0F38,         0xCD, x64VecForm_Binary, 0, false},
	{"llvm.x86.sha256rnds2",         X64_0F38,         0xCB, x64VecForm_Xmm0, 0, false},

	{"llvm.x86.aesni.aesenc",          X64_P66|X64_0F38, 0xDC, x64VecForm_Binary, 0, false},
	{"llvm.x86.aesni.aesenclast",      X64_P66|X64_0F38, 0xDD, x64VecForm_Binary, 0, false},
	{"llvm.x86.aesni.aesdec",          X64_P66|X64_0F38, 0xDE, x64VecForm_Binary, 0, false},
	{"llvm.x86.aesni.aesdeclast",      X64_P66|X64_0F38, 0xDF, x64VecForm_Binary, 0, false},
	{"llvm.x86.aesni.aesimc",          X64_P66|X64_0F38, 0xDB, x64VecForm_Unary, 0, false},
	{"llvm.x86.aesni.aeskeygenassist", X64_P66|X64_0F3A, 0xDF, x64VecForm_Unary, 0, true},
	{"llvm.x86.pclmulqdq",             X64_P66|X64_0F3A, 0x44, x64VecForm_Binary, 0, true},

	{"llvm.x86.sse.max.ss",   X64_PF3|X64_0F, 0x5F, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse.max.ps",   X64_0F,         0x5F, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse.min.ss",   X64_PF3|X64_0F, 0x5D, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse.min.ps",   X64_0F,         0x5D, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse.rcp.ss",   X64_PF3|X64_0F, 0x53, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse.rcp.ps",   X64_0F,         0x53, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse.rsqrt.ss", X64_PF3|X64_0F, 0x52, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse.rsqrt.ps", X64_0F,         0x52, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse.cmp.ss",   X64_PF3|X64_0F, 0xC2, x64VecForm_Binary, 0, true},
	{"llvm.x86.sse.cmp.ps",   X64_0F,         0xC2, x64VecForm_Binary, 0, true},

	{"llvm.x86.sse2.pavg.b",        X64_P66|X64_0F, 0xE0, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.pavg.w",        X64_P66|X64_0F, 0xE3, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.pmadd.wd",      X64_P66|X64_0F, 0xF5, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.pmulh.w",       X64_P66|X64_0F, 0xE5, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.pmulhu.w",      X64_P66|X64_0F, 0xE4, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psad.bw",       X64_P66|X64_0F, 0xF6, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psll.w",        X64_P66|X64_0F, 0xF1, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psll.d",        X64_P66|X64_0F, 0xF2, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psll.q",        X64_P66|X64_0F, 0xF3, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psrl.w",        X64_P66|X64_0F, 0xD1, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psrl.d",        X64_P66|X64_0F, 0xD2, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psrl.q",        X64_P66|X64_0F, 0xD3, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psra.w",        X64_P66|X64_0F, 0xE1, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.psra.d",        X64_P66|X64_0F, 0xE2, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.pslli.w",       X64_P66|X64_0F, 0x71, x64VecForm_ShiftImm, 6, true},
	{"llvm.x86.sse2.pslli.d",       X64_P66|X64_0F, 0x72, x64VecForm_ShiftImm, 6, true},
	{"llvm.x86.sse2.pslli.q",       X64_P66|X64_0F, 0x73, x64VecForm_ShiftImm, 6, true},
	{"llvm.x86.sse2.psrli.w",       X64_P66|X64_0F, 0x71, x64VecForm_ShiftImm, 2, true},
	{"llvm.x86.sse2.psrli.d",       X64_P66|X64_0F, 0x72, x64VecForm_ShiftImm, 2, true},
	{"llvm.x86.sse2.psrli.q",       X64_P66|X64_0F, 0x73, x64VecForm_ShiftImm, 2, true},
	{"llvm.x86.sse2.psrai.w",       X64_P66|X64_0F, 0x71, x64VecForm_ShiftImm, 4, true},
	{"llvm.x86.sse2.psrai.d",       X64_P66|X64_0F, 0x72, x64VecForm_ShiftImm, 4, true},
	{"llvm.x86.sse2.cvtps2dq",      X64_P66|X64_0F, 0x5B, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse2.cvttps2dq",     X64_PF3|X64_0F, 0x5B, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse2.cvtpd2ps",      X64_P66|X64_0F, 0x5A, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse2.cvtsd2ss",      X64_PF2|X64_0F, 0x5A, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.cvtpd2dq",      X64_PF2|X64_0F, 0xE6, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse2.cvttpd2dq",     X64_P66|X64_0F, 0xE6, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse2.packsswb.128",  X64_P66|X64_0F, 0x63, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.packssdw.128",  X64_P66|X64_0F, 0x6B, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.packuswb.128",  X64_P66|X64_0F, 0x67, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.max.sd",        X64_PF2|X64_0F, 0x5F, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.max.pd",        X64_P66|X64_0F, 0x5F, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.min.sd",        X64_PF2|X64_0F, 0x5D, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.min.pd",        X64_P66|X64_0F, 0x5D, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse2.cmp.sd",        X64_PF2|X64_0F, 0xC2, x64VecForm_Binary, 0, true},
	{"llvm.x86.sse2.cmp.pd",        X64_P66|X64_0F, 0xC2, x64VecForm_Binary, 0, true},

	{"llvm.x86.sse3.addsub.ps", X64_PF2|X64_0F, 0xD0, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse3.addsub.pd", X64_P66|X64_0F, 0xD0, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse3.hadd.ps",   X64_PF2|X64_0F, 0x7C, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse3.hadd.pd",   X64_P66|X64_0F, 0x7C, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse3.hsub.ps",   X64_PF2|X64_0F, 0x7D, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse3.hsub.pd",   X64_P66|X64_0F, 0x7D, x64VecForm_Binary, 0, false},

	{"llvm.x86.ssse3.phadd.w.128",     X64_P66|X64_0F38, 0x01, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.phadd.d.128",     X64_P66|X64_0F38, 0x02, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.phadd.sw.128",    X64_P66|X64_0F38, 0x03, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.pmadd.ub.sw.128", X64_P66|X64_0F38, 0x04, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.phsub.w.128",     X64_P66|X64_0F38, 0x05, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.phsub.d.128",     X64_P66|X64_0F38, 0x06, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.phsub.sw.128",    X64_P66|X64_0F38, 0x07, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.psign.b.128",     X64_P66|X64_0F38, 0x08, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.psign.w.128",     X64_P66|X64_0F38, 0x09, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.psign.d.128",     X64_P66|X64_0F38, 0x0A, x64VecForm_Binary, 0, false},
	{"llvm.x86.ssse3.pmul.hr.sw.128",  X64_P66|X64_0F38, 0x0B, x64VecForm_Binary, 0, false},

	{"llvm.x86.sse41.pblendvb",   X64_P66|X64_0F38, 0x10, x64VecForm_Xmm0, 0, false},
	{"llvm.x86.sse41.blendvps",   X64_P66|X64_0F38, 0x14, x64VecForm_Xmm0, 0, false},
	{"llvm.x86.sse41.blendvpd",   X64_P66|X64_0F38, 0x15, x64VecForm_Xmm0, 0, false},
	{"llvm.x86.sse41.packusdw",   X64_P66|X64_0F38, 0x2B, x64VecForm_Binary, 0, false},
	{"llvm.x86.sse41.phminposuw", X64_P66|X64_0F38, 0x41, x64VecForm_Unary, 0, false},
	{"llvm.x86.sse41.round.ps",   X64_P66|X64_0F3A, 0x08, x64VecForm_Unary,  0, true},
	{"llvm.x86.sse41.round.pd",   X64_P66|X64_0F3A, 0x09, x64VecForm_Unary,  0, true},
	{"llvm.x86.sse41.round.ss",   X64_P66|X64_0F3A, 0x0A, x64VecForm_Binary, 0, true},
	{"llvm.x86.sse41.round.sd",   X64_P66|X64_0F3A, 0x0B, x64VecForm_Binary, 0, true},
	{"llvm.x86.sse41.insertps",   X64_P66|X64_0F3A, 0x21, x64VecForm_Binary, 0, true},
	{"llvm.x86.sse41.dpps",       X64_P66|X64_0F3A, 0x40, x64VecForm_Binary, 0, true},
	{"llvm.x86.sse41.dppd",       X64_P66|X64_0F3A, 0x41, x64VecForm_Binary, 0, true},
	{"llvm.x86.sse41.mpsadbw",    X64_P66|X64_0F3A, 0x42, x64VecForm_Binary, 0, true},

	{"llvm.x86.sse.movmsk.ps",       X64_0F,               0x50, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse2.movmsk.pd",      X64_P66|X64_0F,       0x50, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse2.pmovmskb.128",   X64_P66|X64_0F,       0xD7, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse.cvtss2si",        X64_PF3|X64_0F,       0x2D, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse.cvttss2si",       X64_PF3|X64_0F,       0x2C, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse.cvtss2si64",      X64_PF3|X64_0F|X64_W, 0x2D, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse.cvttss2si64",     X64_PF3|X64_0F|X64_W, 0x2C, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse2.cvtsd2si",       X64_PF2|X64_0F,       0x2D, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse2.cvttsd2si",      X64_PF2|X64_0F,       0x2C, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse2.cvtsd2si64",     X64_PF2|X64_0F|X64_W, 0x2D, x64VecForm_ToGpr, 0, false},
	{"llvm.x86.sse2.cvttsd2si64",    X64_PF2|X64_0F|X64_W, 0x2C, x64VecForm_ToGpr, 0, false},

	// the conditions LLVM's X86 lowering picks for each predicate
	{"llvm.x86.sse.comieq.ss",    X64_0F,           0x2F, x64VecForm_Flags, CC_E|x64VecCond_AndNP, false},
	{"llvm.x86.sse.comineq.ss",   X64_0F,           0x2F, x64VecForm_Flags, CC_NE|x64VecCond_OrP, false},
	{"llvm.x86.sse.comigt.ss",    X64_0F,           0x2F, x64VecForm_Flags, CC_A, false},
	{"llvm.x86.sse.comige.ss",    X64_0F,           0x2F, x64VecForm_Flags, CC_AE, false},
	{"llvm.x86.sse.comilt.ss",    X64_0F,           0x2F, x64VecForm_Flags, CC_A|x64VecCond_Swap, false},
	{"llvm.x86.sse.comile.ss",    X64_0F,           0x2F, x64VecForm_Flags, CC_AE|x64VecCond_Swap, false},
	{"llvm.x86.sse.ucomieq.ss",   X64_0F,           0x2E, x64VecForm_Flags, CC_E|x64VecCond_AndNP, false},
	{"llvm.x86.sse.ucomineq.ss",  X64_0F,           0x2E, x64VecForm_Flags, CC_NE|x64VecCond_OrP, false},
	{"llvm.x86.sse.ucomigt.ss",   X64_0F,           0x2E, x64VecForm_Flags, CC_A, false},
	{"llvm.x86.sse.ucomige.ss",   X64_0F,           0x2E, x64VecForm_Flags, CC_AE, false},
	{"llvm.x86.sse.ucomilt.ss",   X64_0F,           0x2E, x64VecForm_Flags, CC_A|x64VecCond_Swap, false},
	{"llvm.x86.sse.ucomile.ss",   X64_0F,           0x2E, x64VecForm_Flags, CC_AE|x64VecCond_Swap, false},
	{"llvm.x86.sse2.comieq.sd",   X64_P66|X64_0F,   0x2F, x64VecForm_Flags, CC_E|x64VecCond_AndNP, false},
	{"llvm.x86.sse2.comineq.sd",  X64_P66|X64_0F,   0x2F, x64VecForm_Flags, CC_NE|x64VecCond_OrP, false},
	{"llvm.x86.sse2.comigt.sd",   X64_P66|X64_0F,   0x2F, x64VecForm_Flags, CC_A, false},
	{"llvm.x86.sse2.comige.sd",   X64_P66|X64_0F,   0x2F, x64VecForm_Flags, CC_AE, false},
	{"llvm.x86.sse2.comilt.sd",   X64_P66|X64_0F,   0x2F, x64VecForm_Flags, CC_A|x64VecCond_Swap, false},
	{"llvm.x86.sse2.comile.sd",   X64_P66|X64_0F,   0x2F, x64VecForm_Flags, CC_AE|x64VecCond_Swap, false},
	{"llvm.x86.sse2.ucomieq.sd",  X64_P66|X64_0F,   0x2E, x64VecForm_Flags, CC_E|x64VecCond_AndNP, false},
	{"llvm.x86.sse2.ucomineq.sd", X64_P66|X64_0F,   0x2E, x64VecForm_Flags, CC_NE|x64VecCond_OrP, false},
	{"llvm.x86.sse2.ucomigt.sd",  X64_P66|X64_0F,   0x2E, x64VecForm_Flags, CC_A, false},
	{"llvm.x86.sse2.ucomige.sd",  X64_P66|X64_0F,   0x2E, x64VecForm_Flags, CC_AE, false},
	{"llvm.x86.sse2.ucomilt.sd",  X64_P66|X64_0F,   0x2E, x64VecForm_Flags, CC_A|x64VecCond_Swap, false},
	{"llvm.x86.sse2.ucomile.sd",  X64_P66|X64_0F,   0x2E, x64VecForm_Flags, CC_AE|x64VecCond_Swap, false},
	{"llvm.x86.sse41.ptestz",     X64_P66|X64_0F38, 0x17, x64VecForm_Flags, CC_E, false},
	{"llvm.x86.sse41.ptestc",     X64_P66|X64_0F38, 0x17, x64VecForm_Flags, CC_B, false},
	{"llvm.x86.sse41.ptestnzc",   X64_P66|X64_0F38, 0x17, x64VecForm_Flags, CC_A, false},

	{"llvm.x86.rdtscp", 0, 0, x64VecForm_Rdtscp, 0, false},
};

// tgOp_Vec128 keeps the index in its u8 aux
typedef char tg_vec_intrinsics_fit_in_u8[tg_count_of(x64_vec_intrinsics) <= 256 ? 1 : -1];

TG_INTERNAL i32 x64_vec_intrinsic_index(tgString name) {
	for (isize i = 0; i < tg_count_of(x64_vec_intrinsics); i++) {
		if (tg_str_eq(name, tg_str(x64_vec_intrinsics[i].name))) {
			return (i32)i;
		}
	}
	return -1;
}
