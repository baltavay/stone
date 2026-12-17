// A text dump of a procedure's IR, for debugging: tyg_proc_dump(p) or tg_dump_proc(p, stderr).
#include <stdarg.h>

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
TG_INTERNAL void tg_dump_printf(tgBytes *b, char const *fmt, ...) {
	char small[256];
	va_list va;
	va_start(va, fmt);
	int n = vsnprintf(small, sizeof(small), fmt, va);
	va_end(va);
	if (n <= 0) return;
	if (n < (int)sizeof(small)) {
		tg_array_add_elems(b, (u8 const *)small, n);
		return;
	}
	tg_array_reserve(b, b->count + n + 1);
	va_start(va, fmt);
	vsnprintf((char *)b->data + b->count, (usize)n + 1, fmt, va);
	va_end(va);
	b->count += n;
}

static char const *const tg_op_names[] = {
	"nop", "loc", "scope",
	"iconst", "fconst", "lea", "load", "store", "copy",
	"add", "sub", "mul", "sdiv", "udiv", "srem", "urem", "and", "or", "xor", "shl", "lshr", "ashr",
	"fadd", "fsub", "fmul", "fdiv",
	"neg", "not", "fneg",
	"icmp", "fcmp",
	"zext", "sext", "trunc", "sitof", "uitof", "ftosi", "ftoui", "fext", "ftrunc", "bitcast",
	"select",
	"memcopy", "memmove", "memzero", "memcopy.dyn", "memmove.dyn", "memset.dyn",
	"call",
	"jump", "branch", "ret", "unreachable", "trap", "debugtrap",
	"fence", "atomic.load", "atomic.store", "atomic.rmw", "atomic.cas",
	"rdcycle", "cpurelax", "prefetch", "stackptr", "frameaddr", "retaddr", "sqrt", "fma",
	"bswap", "popcount", "ctz", "clz", "syscall", "addovf", "subovf", "mulovf", "mulhiu", "cpuid", "xgetbv",
	"vec128", "valgrind", "alloca", "tlsaddr", "ftohalf", "halftof",
	"stackrestore", "x87", "param", "vastart", "vaarg", "vacopy",
};
// one name per op, in enum order: a missing or extra name breaks the build, not the dump
typedef char tg_op_names_match_ops[tg_count_of(tg_op_names) == tgOp_COUNT ? 1 : -1];

static char const *const tg_type_names[tgType_COUNT] = {"none", "i8", "i16", "i32", "i64", "f32", "f64", "v128"};

static char const *const tg_cond_names[] = {
	"eq", "ne", "slt", "sle", "sgt", "sge", "ult", "ule", "ugt", "uge",
	"feq", "fne", "flt", "fle", "fgt", "fge",
};

static char const *const tg_rmw_names[] = {"xchg", "add", "sub", "and", "or", "xor", "nand"};

TG_INTERNAL char const *tg_dump_type_name(tgType t) {
	return t < tgType_COUNT ? tg_type_names[t] : "?";
}

TG_INTERNAL void tg_dump_mem(tgProc *p, tgMem m, tgBytes *out) {
	switch (m.kind) {
	case tgMem_None:     tg_dump_printf(out, "[none]"); return;
	case tgMem_Reg:      tg_dump_printf(out, "[v%u", m.base); break;
	case tgMem_Local:    tg_dump_printf(out, "[local%u", m.base); break;
	case tgMem_Incoming: tg_dump_printf(out, "[incoming"); break;
	case tgMem_Sym:
		if ((isize)m.base < p->m->symbols.count) {
			tgString name = p->m->symbols.data[m.base].name;
			tg_dump_printf(out, "[%.*s", (int)name.len, name.text);
		} else {
			tg_dump_printf(out, "[sym%u", m.base);
		}
		break;
	default: tg_dump_printf(out, "[?%d", m.kind); break;
	}
	if (m.offset != 0) tg_dump_printf(out, "%+d", m.offset);
	tg_dump_printf(out, "]");
	if (m.align != 0) tg_dump_printf(out, " align %d", m.align);
}

TG_INTERNAL void tg_dump_call(tgProc *p, tgCall const *c, tgBytes *out) {
	static char const *const kinds[] = {"gpr", "xmm", "gpr.mem", "xmm.mem", "stack", "stack.mem", "x87.mem"};
	static char const *const exts[] = {"", " zext", " sext"};
	isize i;
	if (c->target_sym >= 0 && c->target_sym < p->m->symbols.count) {
		tgString name = p->m->symbols.data[c->target_sym].name;
		tg_dump_printf(out, " %.*s", (int)name.len, name.text);
	} else if (c->target_vreg != 0) {
		tg_dump_printf(out, " v%u", c->target_vreg);
	}
	if (c->sse_count >= 0) tg_dump_printf(out, " al=%d", c->sse_count);
	if (c->stack_size != 0) tg_dump_printf(out, " stack=%d", c->stack_size);
	if (c->returns_twice) tg_dump_printf(out, " returns_twice");
	tg_dump_printf(out, " (");
	for (i = 0; i < c->args.count; i++) {
		tgCallArg const *a = &c->args.data[i];
		if (i > 0) tg_dump_printf(out, ", ");
		tg_dump_printf(out, "%s %s/%d", a->kind < 7 ? kinds[a->kind] : "?", tg_dump_type_name(a->type), a->size);
		if (a->kind == tgCallArg_Gpr || a->kind == tgCallArg_Xmm || a->kind == tgCallArg_GprMem || a->kind == tgCallArg_XmmMem) tg_dump_printf(out, " r%d", a->reg);
		if (a->kind == tgCallArg_Stack || a->kind == tgCallArg_StackMem) tg_dump_printf(out, " @%d", a->stack_offset);
		if (a->ext < 3) tg_dump_printf(out, "%s", exts[a->ext]);
		if (a->kind == tgCallArg_Gpr || a->kind == tgCallArg_Xmm || a->kind == tgCallArg_Stack) {
			tg_dump_printf(out, " v%u", a->vreg);
		} else {
			tg_dump_printf(out, " ");
			tg_dump_mem(p, a->mem, out);
		}
	}
	tg_dump_printf(out, ")");
	if (c->rets.count > 0) {
		tg_dump_printf(out, " -> (");
		for (i = 0; i < c->rets.count; i++) {
			tgCallRet const *r = &c->rets.data[i];
			if (i > 0) tg_dump_printf(out, ", ");
			tg_dump_printf(out, "%s r%d %s/%d -> ", r->loc == tgLoc_Gpr ? "gpr" : r->loc == tgLoc_X87 ? "st0" : "xmm", r->reg, tg_dump_type_name(r->type), r->size);
			tg_dump_mem(p, r->dst, out);
		}
		tg_dump_printf(out, ")");
	}
}

TG_INTERNAL void tg_dump_instr(tgProc *p, tgInstr const *in, tgBytes *out) {
	tg_dump_printf(out, "    ");
	if (in->dst != 0) tg_dump_printf(out, "v%u = ", in->dst);
	tg_dump_printf(out, "%s", in->op < tgOp_COUNT ? tg_op_names[in->op] : "?");
	if (in->type != tgType_None) tg_dump_printf(out, ".%s", tg_dump_type_name(in->type));
	if (in->flags & tgInstrFlag_Volatile) tg_dump_printf(out, " volatile");
	switch (in->op) {
	case tgOp_Nop:
		break;
	case tgOp_Loc:
		tg_dump_printf(out, " file %u line %lld col %u", in->a, (long long)in->imm, in->b);
		break;
	case tgOp_Scope:
		tg_dump_printf(out, " %lld", (long long)in->imm);
		break;
	case tgOp_IConst:
		tg_dump_printf(out, " %lld", (long long)in->imm);
		break;
	case tgOp_FConst: {
		f64 d = 0;
		if (in->type == tgType_F32) {
			u32 bits = (u32)in->imm;
			f32 x;
			memcpy(&x, &bits, 4);
			d = x;
		} else {
			memcpy(&d, &in->imm, 8);
		}
		tg_dump_printf(out, " %g", d);
		break;
	}
	case tgOp_Lea:
	case tgOp_Load:
	case tgOp_AtomicLoad:
		tg_dump_printf(out, " ");
		tg_dump_mem(p, in->mem, out);
		break;
	case tgOp_Store:
	case tgOp_AtomicStore:
		tg_dump_printf(out, " ");
		tg_dump_mem(p, in->mem, out);
		tg_dump_printf(out, ", v%u", in->a);
		break;
	case tgOp_ICmp:
	case tgOp_FCmp:
		tg_dump_printf(out, " %s v%u, v%u", in->aux < 16 ? tg_cond_names[in->aux] : "?", in->a, in->b);
		break;
	case tgOp_Zext: case tgOp_Sext: case tgOp_Trunc:
	case tgOp_SIToF: case tgOp_UIToF: case tgOp_FToSI: case tgOp_FToUI:
	case tgOp_FExt: case tgOp_FTrunc: case tgOp_Bitcast:
		tg_dump_printf(out, " v%u.%s", in->a, tg_dump_type_name(in->aux));
		break;
	case tgOp_Select:
		tg_dump_printf(out, " v%u ? v%u : v%u", in->a, in->b, in->c);
		break;
	case tgOp_AddOvf:
	case tgOp_SubOvf:
	case tgOp_MulOvf:
		tg_dump_printf(out, "%s v%u, v%u -> overflow v%u", in->aux ? ".s" : ".u", in->a, in->b, in->c);
		break;
	case tgOp_MemCopy:
	case tgOp_MemMove:
		tg_dump_printf(out, " [v%u] <- [v%u], %lld", in->a, in->b, (long long)in->imm);
		break;
	case tgOp_MemZero:
		tg_dump_printf(out, " ");
		tg_dump_mem(p, in->mem, out);
		tg_dump_printf(out, ", %lld", (long long)in->imm);
		break;
	case tgOp_MemCopyDyn:
	case tgOp_MemMoveDyn:
	case tgOp_MemSetDyn:
		tg_dump_printf(out, " v%u, v%u, v%u", in->a, in->b, in->c);
		break;
	case tgOp_Call:
	case tgOp_Ret:
	case tgOp_Syscall:
		if (in->imm >= 0 && in->imm < p->calls.count) tg_dump_call(p, &p->calls.data[in->imm], out);
		break;
	case tgOp_Jump:
		tg_dump_printf(out, " b%lld", (long long)in->imm);
		break;
	case tgOp_Branch:
		tg_dump_printf(out, " v%u, b%lld, b%u", in->a, (long long)in->imm, in->c);
		break;
	case tgOp_AtomicRmw:
		tg_dump_printf(out, " %s ", in->aux < 7 ? tg_rmw_names[in->aux] : "?");
		tg_dump_mem(p, in->mem, out);
		tg_dump_printf(out, ", v%u", in->a);
		break;
	case tgOp_AtomicCas:
		tg_dump_printf(out, " ");
		tg_dump_mem(p, in->mem, out);
		tg_dump_printf(out, ", v%u, v%u -> ok v%u", in->a, in->b, in->c);
		break;
	case tgOp_Alloca:
		tg_dump_printf(out, " v%u align %lld", in->a, (long long)in->imm);
		break;
	case tgOp_TlsAddr:
		tg_dump_printf(out, " sym %lld", (long long)in->imm);
		break;
	case tgOp_X87: {
		static char const *const x87_names[] = {"add", "sub", "mul", "div", "neg", "cmp", "fromsi", "fromui", "fromf", "tosi", "toui", "tof"};
		tg_dump_printf(out, ".%s", in->aux < 12 ? x87_names[in->aux] : "?");
		if (in->aux == tgX87_Cmp) tg_dump_printf(out, " %s", in->imm >= 0 && in->imm < 16 ? tg_cond_names[in->imm] : "?");
		if (in->a) tg_dump_printf(out, " [v%u]", in->a);
		if (in->b) tg_dump_printf(out, ", [v%u]", in->b);
		if (in->c) tg_dump_printf(out, ", %sv%u%s", in->aux == tgX87_Cmp || in->aux <= tgX87_Div ? "[" : "", in->c, in->aux == tgX87_Cmp || in->aux <= tgX87_Div ? "]" : "");
		break;
	}
	default:
		if (in->a) tg_dump_printf(out, " v%u", in->a);
		if (in->b) tg_dump_printf(out, ", v%u", in->b);
		if (in->c) tg_dump_printf(out, ", v%u", in->c);
		if (in->imm) tg_dump_printf(out, " imm %lld", (long long)in->imm);
		if (in->mem.kind != tgMem_None) {
			tg_dump_printf(out, " ");
			tg_dump_mem(p, in->mem, out);
		}
		break;
	}
	tg_dump_printf(out, "\n");
}

// The placed blocks in order, then the blocks that were never placed (dead code).
TG_INTERNAL void tg_dump_proc_buf(tgProc *p, tgBytes *out) {
	isize i, j;
	tg_dump_printf(out, "proc %.*s", (int)p->name.len, p->name.text);
	if (p->debug_name.len) tg_dump_printf(out, " (%.*s)", (int)p->debug_name.len, p->debug_name.text);
	if (p->fail_reason) tg_dump_printf(out, " FAILED: %s", p->fail_reason);
	tg_dump_printf(out, "\n");
	for (i = 0; i < p->locals.count; i++) {
		tgLocal const *l = &p->locals.data[i];
		tg_dump_printf(out, "  local%d: size %lld align %lld", (int)i, (long long)l->size, (long long)l->align);
		if (l->over_align) tg_dump_printf(out, " over_align %lld", (long long)l->over_align);
		if ((i32)i == p->sret_local) tg_dump_printf(out, " (sret)");
		if ((i32)i == p->va_save_local) tg_dump_printf(out, " (va save area)");
		tg_dump_printf(out, "\n");
	}
	for (i = 0; i < p->params_in.count; i++) {
		tgParamIn const *in = &p->params_in.data[i];
		tg_dump_printf(out, "  param_in %s", in->loc == tgLoc_Gpr ? "gpr" : in->loc == tgLoc_Xmm ? "xmm" : "stack");
		if (in->loc == tgLoc_Stack) tg_dump_printf(out, " @%d", in->stack_offset);
		else tg_dump_printf(out, " r%d", in->reg);
		tg_dump_printf(out, " %s/%d -> ", tg_dump_type_name(in->type), in->size);
		tg_dump_mem(p, in->dst, out);
		tg_dump_printf(out, "\n");
	}
	for (i = 0; i < p->param_vals.count; i++) {
		tg_dump_printf(out, "  param %d = v%u\n", (int)i, p->param_vals.data[i]);
	}
	for (i = 0; i < p->debug_vars.count; i++) {
		tgDebugVar const *v = &p->debug_vars.data[i];
		tg_dump_printf(out, "  %s %.*s scope %d line %d: ", v->is_param ? "param" : "var", (int)v->name.len, v->name.text, v->scope, v->line);
		if (v->local >= 0) tg_dump_printf(out, "local%d%+d\n", v->local, v->offset);
		else tg_dump_printf(out, "sym%d%+d\n", v->sym, v->offset);
	}
	if (p->debug_scope_parent.count > 1) {
		tg_dump_printf(out, "  scope parents:");
		for (i = 0; i < p->debug_scope_parent.count; i++) tg_dump_printf(out, " %d", p->debug_scope_parent.data[i]);
		tg_dump_printf(out, "\n");
	}
	for (i = 0; i < p->order.count; i++) {
		tgBlock *b = p->order.data[i];
		tg_dump_printf(out, "  b%d: (scope %d)\n", b->index, b->debug_scope);
		for (j = 0; j < b->instrs.count; j++) tg_dump_instr(p, &b->instrs.data[j], out);
	}
	for (i = 0; i < p->blocks.count; i++) {
		tgBlock *b = p->blocks.data[i];
		if (b->placed) continue;
		tg_dump_printf(out, "  b%d: (never placed)\n", b->index);
		for (j = 0; j < b->instrs.count; j++) tg_dump_instr(p, &b->instrs.data[j], out);
	}
}

const char *tyg_proc_dump(tyg_proc *p) {
	if (p == NULL) return "";
	tgBytes buf;
	memset(&buf, 0, sizeof(buf));
	buf.arena = tg_proc_arena(p);
	tg_dump_proc_buf(p, &buf);
	tg_array_add(&buf, (u8)0);
	return (const char *)buf.data;
}

TG_INTERNAL void tg_dump_proc(tgProc *p, FILE *f) {
	if (p == NULL || f == NULL) return;
	fputs(tyg_proc_dump(p), f);
}
