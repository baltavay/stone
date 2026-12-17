// The passes tyg_proc_end runs over a procedure's IR before lowering, and the walks over the
// IR that the passes, the register allocator (regalloc.c) and both lowerings share.
// tyg_proc_end (build.c) runs the passes in order and says what each is for.

////////////////////////////////////////////////////////////////
// IR walks
////////////////////////////////////////////////////////////////

// f(ctx, vreg, is_def) and slot-based walker f(ctx, &vreg, is_def) shared by analysis and renaming.
// Both are inlined into their callers so each pass inlines its callback directly.
typedef void (*tgVregProc)(void *ctx, u32 v, bool is_def);
typedef void (*tgVregSlotProc)(void *ctx, u32 *v, bool is_def);

TG_FORCEINLINE void tg__use_mem_slot(tgMem *m, tgVregSlotProc f, void *ctx) {
	if (m->kind == tgMem_Reg) f(ctx, &m->base, false);
}

TG_FORCEINLINE void tg_for_each_vreg_slot(tgProc *p, tgInstr *in, tgVregSlotProc f, void *ctx) {
	switch (in->op) {
	case tgOp_Nop:
	case tgOp_Loc:
	case tgOp_Scope:
	case tgOp_Jump:
	case tgOp_Unreachable:
	case tgOp_Trap:
	case tgOp_DebugTrap:
	case tgOp_AtomicFence:
	case tgOp_CpuRelax:
		break;
	case tgOp_IConst:
	case tgOp_FConst:
	case tgOp_ReadCycleCounter:
	case tgOp_StackPointer:
	case tgOp_FrameAddress:
	case tgOp_ReturnAddress:
	case tgOp_Param:
		f(ctx, &in->dst, true);
		break;
	case tgOp_Lea:
	case tgOp_Load:
	case tgOp_AtomicLoad:
		tg__use_mem_slot(&in->mem, f, ctx);
		f(ctx, &in->dst, true);
		break;
	case tgOp_Store:
	case tgOp_AtomicStore:
		f(ctx, &in->a, false);
		tg__use_mem_slot(&in->mem, f, ctx);
		break;
	case tgOp_MemZero:
	case tgOp_Prefetch:
		tg__use_mem_slot(&in->mem, f, ctx);
		break;
	case tgOp_MemCopy:
	case tgOp_MemMove:
	case tgOp_VaCopy:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		break;
	case tgOp_MemCopyDyn:
	case tgOp_MemMoveDyn:
	case tgOp_MemSetDyn:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		f(ctx, &in->c, false);
		break;
	case tgOp_Select:
	case tgOp_Fma:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		f(ctx, &in->c, false);
		f(ctx, &in->dst, true);
		break;
	case tgOp_Branch:
	case tgOp_VaStart:
		f(ctx, &in->a, false);
		break;
	case tgOp_AtomicRmw:
		f(ctx, &in->a, false);
		tg__use_mem_slot(&in->mem, f, ctx);
		f(ctx, &in->dst, true);
		break;
	case tgOp_AtomicCas:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		tg__use_mem_slot(&in->mem, f, ctx);
		f(ctx, &in->dst, true);
		f(ctx, &in->c, true);
		break;
	case tgOp_Cpuid:
	case tgOp_Xgetbv:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		tg__use_mem_slot(&in->mem, f, ctx);
		break;
	case tgOp_Vec128:
		if (in->a) f(ctx, &in->a, false);
		if (in->b) f(ctx, &in->b, false);
		if (in->c) f(ctx, &in->c, false);
		tg__use_mem_slot(&in->mem, f, ctx);
		break;
	case tgOp_Valgrind:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		f(ctx, &in->dst, true);
		break;
	case tgOp_X87:
		if (in->a) f(ctx, &in->a, false);
		if (in->b) f(ctx, &in->b, false);
		if (in->c) f(ctx, &in->c, false);
		if (in->dst) f(ctx, &in->dst, true);
		break;
	case tgOp_TlsAddr:
		f(ctx, &in->dst, true);
		break;
	case tgOp_Alloca:
		f(ctx, &in->a, false);
		f(ctx, &in->dst, true);
		break;
	case tgOp_StackRestore:
		f(ctx, &in->a, false);
		break;
	case tgOp_AddOvf:
	case tgOp_SubOvf:
	case tgOp_MulOvf:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		f(ctx, &in->dst, true);
		f(ctx, &in->c, true);
		break;
	case tgOp_Call:
	case tgOp_Ret:
	case tgOp_Syscall: {
		tgCall *c = &p->calls.data[(isize)in->imm];
		if (c->target_vreg) f(ctx, &c->target_vreg, false);
		for (isize i = 0; i < c->args.count; i++) {
			tgCallArg *arg = &c->args.data[i];
			switch (arg->kind) {
			case tgCallArg_Gpr:
			case tgCallArg_Xmm:
			case tgCallArg_Stack:
				f(ctx, &arg->vreg, false);
				break;
			default:
				tg__use_mem_slot(&arg->mem, f, ctx);
				break;
			}
		}
		for (isize i = 0; i < c->rets.count; i++) {
			tg__use_mem_slot(&c->rets.data[i].dst, f, ctx);
		}
		if (in->op == tgOp_Syscall || c->result_vreg != 0) f(ctx, &c->result_vreg, true);
		break;
	}
	case tgOp_Copy:
	case tgOp_Neg:
	case tgOp_Not:
	case tgOp_FNeg:
	case tgOp_Zext:
	case tgOp_Sext:
	case tgOp_Trunc:
	case tgOp_SIToF:
	case tgOp_UIToF:
	case tgOp_FToSI:
	case tgOp_FToUI:
	case tgOp_FExt:
	case tgOp_FTrunc:
	case tgOp_Bitcast:
	case tgOp_Sqrt:
	case tgOp_Bswap:
	case tgOp_Popcount:
	case tgOp_Ctz:
	case tgOp_Clz:
	case tgOp_FToHalf:
	case tgOp_HalfToF:
	case tgOp_VaArg:
		f(ctx, &in->a, false);
		f(ctx, &in->dst, true);
		break;
	case tgOp_Add:
	case tgOp_Sub:
	case tgOp_Mul:
	case tgOp_SDiv:
	case tgOp_UDiv:
	case tgOp_SRem:
	case tgOp_URem:
	case tgOp_And:
	case tgOp_Or:
	case tgOp_Xor:
	case tgOp_Shl:
	case tgOp_LShr:
	case tgOp_AShr:
	case tgOp_FAdd:
	case tgOp_FSub:
	case tgOp_FMul:
	case tgOp_FDiv:
	case tgOp_ICmp:
	case tgOp_FCmp:
	case tgOp_MulHiU:
		f(ctx, &in->a, false);
		f(ctx, &in->b, false);
		f(ctx, &in->dst, true);
		break;
	default:
		// every op is listed above, so an op added to the enum without an operand rule stops here, not in a pass
		TG_PANIC("tg_for_each_vreg_slot: op has no operand rule");
	}
}

typedef struct tgVregValCtx { tgVregProc f; void *ctx; } tgVregValCtx;

TG_FORCEINLINE void tg__vreg_slot_to_val(void *vctx, u32 *slot, bool is_def) {
	tgVregValCtx *c = (tgVregValCtx *)vctx;
	c->f(c->ctx, *slot, is_def);
}

TG_FORCEINLINE void tg_for_each_vreg(tgProc *p, tgInstr const *in, tgVregProc f, void *ctx) {
	tgVregValCtx vc;
	vc.f = f;
	vc.ctx = ctx;
	tg_for_each_vreg_slot(p, (tgInstr *)in, tg__vreg_slot_to_val, &vc);
}

// Whether the op only computes its result, so it can be skipped when nothing reads it.
// Loads and divisions stay, they can fault.
TG_INTERNAL bool tg_op_is_pure(tgOp op) {
	switch (op) {
	case tgOp_IConst:
	case tgOp_FConst:
	case tgOp_Lea:
	case tgOp_Copy:
	case tgOp_Add:
	case tgOp_Sub:
	case tgOp_Mul:
	case tgOp_And:
	case tgOp_Or:
	case tgOp_Xor:
	case tgOp_Shl:
	case tgOp_LShr:
	case tgOp_AShr:
	case tgOp_FAdd:
	case tgOp_FSub:
	case tgOp_FMul:
	case tgOp_FDiv:
	case tgOp_Neg:
	case tgOp_Not:
	case tgOp_FNeg:
	case tgOp_ICmp:
	case tgOp_FCmp:
	case tgOp_Zext:
	case tgOp_Sext:
	case tgOp_Trunc:
	case tgOp_SIToF:
	case tgOp_UIToF:
	case tgOp_FToSI:
	case tgOp_FToUI:
	case tgOp_FExt:
	case tgOp_FTrunc:
	case tgOp_Bitcast:
	case tgOp_Select:
	case tgOp_Fma:
	case tgOp_Param:
		return true;
	}
	return false;
}

////////////////////////////////////////////////////////////////
// Definition and use counts
////////////////////////////////////////////////////////////////

// Per vreg, the instructions writing and reading it, and where the last write is: its block's
// place in p->order and its place in the block. The same walk gathers what the passes up to
// tg_cleanup_proc need of the locals. A pass that changes what an instruction reads keeps
// `uses`, `reads` and `mc_reads` up to date. tg_pair_loads moves definitions: the counts end there.
typedef struct tgInstrAt { i32 block; i32 instr; } tgInstrAt;
TG_ARRAY(tgInstrAtArray, tgInstrAt);
// per block in p->order, so that a pass skips the blocks where it has nothing to do
typedef struct tgBlockCounts { i32 loads, cse_ops, copies; } tgBlockCounts;
TG_ARRAY(tgBlockCountsArray, tgBlockCounts);

// Defined with tg_forward_copies.
TG_INTERNAL bool tg__cse_op(tgOp op);

typedef struct tgVregCounts {
	tgI32Array defs, uses;
	tgI32Array def_block, def_at;
	i32        bi, ii; // the instruction being counted
	tgBlockCountsArray blocks;
	// tg_cleanup_proc: per local, a debug variable's, and the instructions that may read it; the
	// stores to the other locals, and per block their count
	tgBoolArray     dbg;
	tgI32Array      reads;
	tgInstrAtArray  stores;
	tgI32Array      block_stores;
	// tg_fold_const_locals, per local: not a plain int local, its plain stores, the last value stored
	tgBoolArray     k_bad;
	tgI32Array      k_stores;
	tgU32Array      k_value;
	bool            k_any;
	// tg_reuse_loads: a local whose address is taken, a pointer or a call may write it
	tgBoolArray     taken;
	// tg_forward_mem_copies, per local: its address escapes some way but a memcopy, the loads
	// and call arguments that read it, and the writes besides the prologue's
	tgBoolArray     mc_escaped;
	tgI32Array      mc_reads, mc_writes;
	// per vreg that a lea of a local makes: 1 + the local, and the offset
	tgI32Array      lea_local, lea_off;
	tgInstrAtArray  copies; // the memcopies, in order
} tgVregCounts;

TG_FORCEINLINE void tg__count_vreg(void *ctx, u32 v, bool is_def) {
	tgVregCounts *c = (tgVregCounts *)ctx;
	if (v == 0) return;
	if (is_def) {
		c->defs.data[v]++;
		c->def_block.data[v] = c->bi;
		c->def_at.data[v] = c->ii;
	} else {
		c->uses.data[v]++;
	}
}

TG_FORCEINLINE void tg__count_unuse(void *ctx, u32 v, bool is_def) {
	tgVregCounts *c = (tgVregCounts *)ctx;
	if (v != 0 && !is_def) c->uses.data[v]--;
}

// Counts a read moved to `m`.
TG_INTERNAL void tg__count_moved_read(tgVregCounts *c, tgMem m) {
	if (m.kind == tgMem_Reg) c->uses.data[m.base]++;
	if (m.kind == tgMem_Local) c->reads.data[m.base]++;
}

// Removes `in` and its reads from the counts.
TG_INTERNAL void tg__count_remove(tgProc *p, tgVregCounts *c, tgInstr *in) {
	tg_for_each_vreg(p, in, tg__count_unuse, c);
	*in = tg_instr(tgOp_Nop);
}

// When the IR is checked: the counts the passes keep up to date against a count from scratch: the
// reads, and where each definition is.
typedef struct tgCountCheck { tgVregCounts const *c; tgI32Array uses; i32 bi, ii; } tgCountCheck;

TG_INTERNAL void tg__count_check_vreg(void *ctx, u32 v, bool is_def) {
	tgCountCheck *k = (tgCountCheck *)ctx;
	if (v == 0) return;
	if (is_def) {
		TG_ASSERT_MSG(k->c->def_block.data[v] == k->bi && k->c->def_at.data[v] == k->ii, "a definition moved under the vreg counts");
	} else {
		k->uses.data[v]++;
	}
}

TG_INTERNAL void tg__check_counts(tgProc *p, tgVregCounts const *c) {
	tgCountCheck k;
	k.c = c;
	tg_array_make(tg_proc_arena(p), &k.uses, p->vregs.count);
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock *b = p->order.data[bi];
		k.bi = (i32)bi;
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			k.ii = (i32)ii;
			tg_for_each_vreg(p, &b->instrs.data[ii], tg__count_check_vreg, &k);
		}
	}
	for (isize v = 1; v < p->vregs.count; v++) TG_ASSERT_MSG(k.uses.data[v] == c->uses.data[v], "the vreg counts lost a read");
	tg_array_free(&k.uses);
}

// Whether tyg_proc_end checks the IR after each pass, see tg_check_ir.
#ifdef TG_CHECK_IR
#define TG_CHECKING_IR(p) true
#else
#define TG_CHECKING_IR(p) ((p)->m->target.verify_ir)
#endif

// What the passes learn from an instruction's local, when it names one.
TG_FORCEINLINE void tg__count_local(tgProc *p, tgVregCounts *c, tgInstr const *in) {
	u32 l = in->mem.base;
	bool plain = (in->op == tgOp_Load || in->op == tgOp_Store) && in->mem.offset == 0 && tg_type_is_int(in->type) &&
	             tg_type_size(in->type) == p->locals.data[l].size && !(in->flags & tgInstrFlag_Volatile);
	if (!plain) {
		c->k_bad.data[l] = true;
	} else if (in->op == tgOp_Store) {
		c->k_stores.data[l]++;
		c->k_value.data[l] = in->a;
		c->k_any = true;
	}
	switch (in->op) {
	case tgOp_Load:
		if (in->flags & tgInstrFlag_Volatile) c->mc_escaped.data[l] = true;
		c->mc_reads.data[l]++;
		c->reads.data[l]++;
		break;
	case tgOp_Store:
	case tgOp_MemZero:
		if (in->op == tgOp_MemZero) c->taken.data[l] = true;
		if (in->flags & tgInstrFlag_Volatile) c->mc_escaped.data[l] = true;
		c->mc_writes.data[l]++;
		if (!c->dbg.data[l] && !(in->flags & tgInstrFlag_Volatile)) {
			tgInstrAt at;
			at.block = c->bi;
			at.instr = c->ii;
			tg_array_add(&c->stores, at);
			c->block_stores.data[c->bi]++;
		}
		break;
	case tgOp_MemCopy:
	case tgOp_MemMove:
	case tgOp_Lea:
		c->taken.data[l] = true;
		c->reads.data[l]++;
		break;
	default:
		c->taken.data[l] = true;
		c->mc_escaped.data[l] = true;
		c->reads.data[l]++;
		break;
	}
}

TG_INTERNAL void tg_count_vregs(tgProc *p, tgVregCounts *counts) {
	isize vn = p->vregs.count;
	isize ln = p->locals.count;
	tgArena *a = tg_proc_arena(p);
	tg_array_make(a, &counts->defs, vn);
	tg_array_make(a, &counts->uses, vn);
	tg_array_make(a, &counts->def_block, vn);
	tg_array_make(a, &counts->def_at, vn);
	tg_array_make(a, &counts->dbg, ln);
	tg_array_make(a, &counts->reads, ln);
	tg_array_make_cap(a, &counts->stores, 0, 64);
	tg_array_make(a, &counts->block_stores, p->order.count);
	tg_array_make(a, &counts->k_bad, ln);
	tg_array_make(a, &counts->k_stores, ln);
	tg_array_make(a, &counts->k_value, ln);
	counts->k_any = false;
	tg_array_make(a, &counts->taken, ln);
	tg_array_make(a, &counts->mc_escaped, ln);
	tg_array_make(a, &counts->mc_reads, ln);
	tg_array_make(a, &counts->mc_writes, ln);
	tg_array_make(a, &counts->lea_local, ln ? vn : 0);
	tg_array_make(a, &counts->lea_off, ln ? vn : 0);
	tg_array_make_cap(a, &counts->copies, 0, 16);
	tg_array_make(a, &counts->blocks, p->order.count);
	for (isize i = 0; i < p->params_in.count; i++) {
		tgParamIn const *in = &p->params_in.data[i];
		if (in->dst.kind == tgMem_Local) counts->k_bad.data[in->dst.base] = true;
	}
	for (isize i = 0; i < p->debug_vars.count; i++) {
		if (p->debug_vars.data[i].local < 0) continue;
		counts->k_bad.data[p->debug_vars.data[i].local] = true;
		counts->dbg.data[p->debug_vars.data[i].local] = true;
	}
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock *b = p->order.data[bi];
		counts->bi = (i32)bi;
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr *in = &b->instrs.data[ii];
			counts->ii = (i32)ii;
			tg_for_each_vreg(p, in, tg__count_vreg, counts);
			switch (in->op) {
			case tgOp_Call:
			case tgOp_Ret:
			case tgOp_Syscall: {
				if (in->mem.kind == tgMem_Local) counts->taken.data[in->mem.base] = true;
				tgCall const *c = &p->calls.data[(isize)in->imm];
				for (isize ai = 0; ai < c->args.count; ai++) {
					tgCallArg const *arg = &c->args.data[ai];
					if (arg->kind == tgCallArg_Gpr || arg->kind == tgCallArg_Xmm || arg->kind == tgCallArg_Stack) continue;
					if (arg->mem.kind != tgMem_Local) continue;
					counts->k_bad.data[arg->mem.base] = true;
					counts->reads.data[arg->mem.base]++;
					if (arg->kind == tgCallArg_GprMem || arg->kind == tgCallArg_XmmMem || arg->kind == tgCallArg_StackMem) {
						counts->mc_reads.data[arg->mem.base]++;
					} else {
						counts->mc_escaped.data[arg->mem.base] = true;
					}
				}
				for (isize ri = 0; ri < c->rets.count; ri++) {
					if (c->rets.data[ri].dst.kind != tgMem_Local) continue;
					counts->k_bad.data[c->rets.data[ri].dst.base] = true;
					counts->mc_writes.data[c->rets.data[ri].dst.base]++;
				}
				continue;
			}
			case tgOp_MemCopy:
			case tgOp_MemMove: {
				tgInstrAt at;
				at.block = (i32)bi;
				at.instr = (i32)ii;
				tg_array_add(&counts->copies, at);
				break;
			}
			case tgOp_Lea:
				if (in->mem.kind == tgMem_Local) {
					counts->lea_local.data[in->dst] = (i32)in->mem.base + 1;
					counts->lea_off.data[in->dst] = in->mem.offset;
				}
				break;
			case tgOp_Load:
				counts->blocks.data[bi].loads++;
				break;
			case tgOp_Copy:
				counts->blocks.data[bi].copies++;
				break;
			default:
				if (tg__cse_op(in->op)) counts->blocks.data[bi].cse_ops++;
				break;
			}
			if (in->mem.kind == tgMem_Local) tg__count_local(p, counts, in);
		}
	}
}

TG_INTERNAL void tg_vreg_counts_free(tgVregCounts *counts) {
	tg_array_free(&counts->defs);
	tg_array_free(&counts->uses);
	tg_array_free(&counts->def_block);
	tg_array_free(&counts->def_at);
	tg_array_free(&counts->dbg);
	tg_array_free(&counts->reads);
	tg_array_free(&counts->stores);
	tg_array_free(&counts->block_stores);
	tg_array_free(&counts->k_bad);
	tg_array_free(&counts->k_stores);
	tg_array_free(&counts->k_value);
	tg_array_free(&counts->taken);
	tg_array_free(&counts->mc_escaped);
	tg_array_free(&counts->mc_reads);
	tg_array_free(&counts->mc_writes);
	tg_array_free(&counts->lea_local);
	tg_array_free(&counts->lea_off);
	tg_array_free(&counts->copies);
	tg_array_free(&counts->blocks);
}

////////////////////////////////////////////////////////////////
// Promotable locals, for the register allocator
////////////////////////////////////////////////////////////////

// The scalar locals that can live in a register, heaviest first. A local qualifies when
// every access is a plain whole-value load or store, all int or all float, so nothing can see
// its memory. `is_float` tells which locals hold a float.
typedef struct tgRankedLocal { i32 weight; i32 index; } tgRankedLocal;
TG_ARRAY(tgRankedLocalArray, tgRankedLocal);

// heavier first, then in order
TG_INTERNAL int tg_ranked_local_cmp(void const *a, void const *b) {
	tgRankedLocal const *x = (tgRankedLocal const *)a;
	tgRankedLocal const *y = (tgRankedLocal const *)b;
	if (x->weight != y->weight) return x->weight > y->weight ? -1 : 1;
	return x->index < y->index ? -1 : x->index > y->index;
}

// A call may read a whole local as a register argument or write its single result to one.
TG_INTERNAL bool tg_call_mem_is_local(tgProc *p, tgMem const *m, i32 size) {
	return m->kind == tgMem_Local && m->offset == 0 && p->locals.data[m->base].size == size;
}

// Per block in p->order, the loops around it: a loop is a jump back to or before its block.
TG_INTERNAL void tg_block_loop_depths(tgProc *p, tgI32Array *depth) {
	isize bc = p->order.count;
	tgIsizeArray pos;
	tg_array_make(tg_proc_arena(p), &pos, p->blocks.count);
	// the loops starting at each block minus those ending before it, summed up below
	tg_array_make(tg_proc_arena(p), depth, bc + 1);
	for (isize i = 0; i < bc; i++) pos.data[p->order.data[i]->index] = i;
	for (isize i = 0; i < bc; i++) {
		tgBlock *b = p->order.data[i];
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr const *in = &b->instrs.data[ii];
			i32 targets[2] = {-1, -1};
			if (in->op == tgOp_Jump) targets[0] = (i32)in->imm;
			if (in->op == tgOp_Branch) { targets[0] = (i32)in->imm; targets[1] = (i32)in->c; }
			for (i32 ti = 0; ti < 2; ti++) {
				i32 t = targets[ti];
				if (t < 0 || !p->blocks.data[t]->placed || pos.data[t] > i) continue;
				depth->data[pos.data[t]] += 1;
				depth->data[i+1] -= 1;
			}
		}
	}
	for (isize i = 1; i < bc; i++) depth->data[i] += depth->data[i-1];
	tg_array_free(&pos);
}

typedef struct tgLocalRank {
	i32  weight;
	u8   kind; // 1: int, 2: float
	bool ok;
} tgLocalRank;
TG_ARRAY(tgLocalRankArray, tgLocalRank);

TG_INTERNAL void tg__rank_bad(tgLocalRank *rank, tgMem const *m) {
	if (m->kind == tgMem_Local) rank[m->base].ok = false;
}

TG_INTERNAL void tg__rank_access(tgLocalRank *r, bool fp) {
	u8 k = fp ? 2 : 1;
	if (r->kind != 0 && r->kind != k) r->ok = false;
	r->kind = k;
}

TG_INTERNAL bool tg__rank_begin(tgProc *p, tgLocalRankArray *locals, tgI32Array *ranked, tgBoolArray *is_float) {
	tg_array_make_cap(tg_proc_arena(p), ranked, 0, 8);
	isize n = p->locals.count;
	tg_array_make(tg_proc_arena(p), is_float, n);
	if (n == 0) return false;
	// after a second return from setjmp the locals must have the values they had at the
	// longjmp, as they do in memory; a callee saved register would be rolled back
	for (isize i = 0; i < p->calls.count; i++) {
		if (p->calls.data[i].returns_twice) return false;
	}

	tg_array_make(tg_proc_arena(p), locals, n);
	for (isize i = 0; i < n; i++) {
		tgLocal const *l = &p->locals.data[i];
		locals->data[i].ok = l->over_align <= 16 && (l->size == 1 || l->size == 2 || l->size == 4 || l->size == 8);
	}
	return true;
}

// Collected alongside the vreg facts on the final IR.
TG_INTERNAL void tg__rank_instr(tgProc *p, tgLocalRank *rank, tgInstr const *in, i32 access_weight) {
	switch (in->op) {
	case tgOp_Load:
	case tgOp_Store: {
		if (in->mem.kind != tgMem_Local) break;
		tgLocal const *l = &p->locals.data[in->mem.base];
		bool fp = tg_type_is_float(in->type);
		bool plain = in->mem.offset == 0 && (tg_type_is_int(in->type) || (fp && l->size >= 4)) && tg_type_size(in->type) == l->size &&
		             !(in->flags & tgInstrFlag_Volatile);
		if (!plain) rank[in->mem.base].ok = false;
		tg__rank_access(&rank[in->mem.base], fp);
		rank[in->mem.base].weight += access_weight;
		break;
	}
	case tgOp_Lea:
	case tgOp_AtomicLoad:
	case tgOp_AtomicStore:
	case tgOp_MemZero:
	case tgOp_Prefetch:
	case tgOp_AtomicRmw:
	case tgOp_AtomicCas:
	case tgOp_Cpuid:
	case tgOp_Xgetbv:
	case tgOp_Vec128:
		tg__rank_bad(rank, &in->mem);
		break;
	case tgOp_Call:
	case tgOp_Ret:
	case tgOp_Syscall: {
		tgCall const *c = &p->calls.data[(isize)in->imm];
		for (isize ai = 0; ai < c->args.count; ai++) {
			tgCallArg const *arg = &c->args.data[ai];
			if (arg->kind == tgCallArg_Gpr || arg->kind == tgCallArg_Xmm || arg->kind == tgCallArg_Stack) continue;
			if (arg->kind == tgCallArg_GprMem && tg_call_mem_is_local(p, &arg->mem, arg->size)) {
				tg__rank_access(&rank[arg->mem.base], false);
				rank[arg->mem.base].weight += access_weight;
				continue;
			}
			tg__rank_bad(rank, &arg->mem);
		}
		for (isize ri = 0; ri < c->rets.count; ri++) {
			tgCallRet const *r = &c->rets.data[ri];
			if (in->op == tgOp_Call && c->rets.count == 1 && r->loc == tgLoc_Gpr && tg_call_mem_is_local(p, &r->dst, r->size)) {
				tg__rank_access(&rank[r->dst.base], false);
				rank[r->dst.base].weight += access_weight;
				continue;
			}
			tg__rank_bad(rank, &r->dst);
		}
		break;
	}
	}
}

TG_INTERNAL void tg_rank_promotable_locals(tgProc *p, tgLocalRank *rank, tgI32Array *ranked, tgBoolArray *is_float) {
	isize n = p->locals.count;
	for (isize i = 0; i < p->params_in.count; i++) {
		tgParamIn const *in = &p->params_in.data[i];
		if (in->dst.kind != tgMem_Local) continue;
		bool fp = in->loc == tgLoc_Xmm || (in->loc == tgLoc_Stack && tg_type_is_float(in->type));
		bool plain = (in->loc == tgLoc_Gpr || in->loc == tgLoc_Xmm || (in->loc == tgLoc_Stack && in->type != tgType_V128)) &&
		             in->dst.offset == 0 && in->size == p->locals.data[in->dst.base].size && (!fp || in->size >= 4);
		if (!plain) rank[in->dst.base].ok = false;
		tg__rank_access(&rank[in->dst.base], fp);
	}
	for (isize i = 0; i < p->debug_vars.count; i++) {
		tgDebugVar const *v = &p->debug_vars.data[i];
		if (v->local >= 0 && v->by_ref && v->frame_offset_fixup != 0) rank[v->local].ok = false;
	}

	tgRankedLocalArray order;
	tg_array_make_cap(tg_proc_arena(p), &order, 0, n);
	for (isize i = 0; i < n; i++) {
		is_float->data[i] = rank[i].kind == 2;
		if (!rank[i].ok || rank[i].weight <= 0) continue;
		tgRankedLocal r;
		r.weight = rank[i].weight;
		r.index = (i32)i;
		tg_array_add(&order, r);
	}
	if (order.count <= 16) {
		// procedures have few promotable locals, too few for qsort's calls to pay off
		for (isize i = 1; i < order.count; i++) {
			tgRankedLocal r = order.data[i];
			isize j = i;
			for (; j > 0 && tg_ranked_local_cmp(&r, &order.data[j-1]) < 0; j--) order.data[j] = order.data[j-1];
			order.data[j] = r;
		}
	} else {
		tg_sort(order.data, order.count, tg_ranked_local_cmp);
	}
	for (isize i = 0; i < order.count; i++) tg_array_add(ranked, order.data[i].index);
	tg_array_free(&order);
}

////////////////////////////////////////////////////////////////
// The cleanup pass
////////////////////////////////////////////////////////////////

// Removes what the builder leaves unused: pure values and frame loads that nothing reads,
// stores to frame locals that nothing reads, and stores that a later store in the same block
// overwrites before anything can read them. A debugger may look at a debug variable's local at
// any time, so its stores stay.
typedef struct tgCleanupCover { isize epoch; u64 bytes; } tgCleanupCover;
TG_ARRAY(tgCleanupCoverArray, tgCleanupCover);

// The state the helpers of tg_cleanup_proc share.
typedef struct tgCleanup {
	tgProc *         p;
	tgI32Array       uses;
	tgI32Array       def_block, def_at;
	tgI32Array       reads;  // the instructions that may read the local
	tgU32Array       work;
	i32              bi, ii; // the instruction being counted
} tgCleanup;

TG_INTERNAL i32 tg__cleanup_local_of(tgMem const *m) {
	return m->kind == tgMem_Local ? (i32)m->base : -1;
}

TG_INTERNAL void tg__cleanup_count(void *ctx, u32 v, bool is_def) {
	tgCleanup *C = (tgCleanup *)ctx;
	if (v == 0) return;
	if (is_def) {
		C->def_block.data[v] = C->bi;
		C->def_at.data[v] = C->ii;
	} else {
		C->uses.data[v]++;
	}
}

TG_INTERNAL void tg__cleanup_unuse(void *ctx, u32 v, bool is_def) {
	tgCleanup *C = (tgCleanup *)ctx;
	if (v != 0 && !is_def && --C->uses.data[v] == 0) tg_array_add(&C->work, v);
}

TG_INTERNAL void tg__cleanup_kill(tgCleanup *C, tgInstr *in) {
	tg_for_each_vreg(C->p, in, tg__cleanup_unuse, C);
	if (in->op == tgOp_Load || in->op == tgOp_Lea) {
		i32 l = tg__cleanup_local_of(&in->mem);
		if (l >= 0) C->reads.data[l]--;
	}
	*in = tg_instr(tgOp_Nop);
}

TG_INTERNAL bool tg__cleanup_dead_value(tgCleanup *C, tgInstr const *in) {
	if (in->dst == 0 || C->uses.data[in->dst] != 0) return false;
	if (tg_op_is_pure(in->op)) return true;
	if (in->op != tgOp_Load || (in->flags & tgInstrFlag_Volatile)) return false;
	if (in->mem.kind == tgMem_Local || in->mem.kind == tgMem_Incoming) return true;
	// a symbol that resolves is readable: a front end's entry block loads global addresses that
	// some paths never use (an undefined weak symbol may resolve to 0, so its load stays)
	return in->mem.kind == tgMem_Sym && !(C->p->m->symbols.data[in->mem.base].flags & (tgSymbolFlag_Weak | tgSymbolFlag_TLS));
}

TG_INTERNAL void tg__cleanup_drain(tgCleanup *C) {
	while (C->work.count > 0) {
		u32 v = tg_array_pop(&C->work);
		tgInstr *in = &C->p->order.data[C->def_block.data[v]]->instrs.data[C->def_at.data[v]];
		if (in->dst == v && tg__cleanup_dead_value(C, in)) tg__cleanup_kill(C, in);
	}
}

// Per local, the instructions that may read it, and the stores to locals that are no debug
// variable's, in order, with their count per block. With `vregs`, the uses and definitions too.
TG_INTERNAL void tg__cleanup_scan(tgCleanup *C, tgBoolArray const *keep, tgI32Array *reads, tgInstrAtArray *stores, tgI32Array *block_stores, bool vregs) {
	tgProc *p = C->p;
	isize bc = p->order.count;
	tg_array_make(tg_proc_arena(p), reads, p->locals.count);
	tg_array_make_cap(tg_proc_arena(p), stores, 0, 64);
	tg_array_make(tg_proc_arena(p), block_stores, bc);
	for (isize bi = 0; bi < bc; bi++) {
		tgBlock *b = p->order.data[bi];
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr const *in = &b->instrs.data[ii];
			if (vregs) {
				C->bi = (i32)bi;
				C->ii = (i32)ii;
				tg_for_each_vreg(p, in, tg__cleanup_count, C);
			}
			switch (in->op) {
			case tgOp_Store:
			case tgOp_MemZero: {
				i32 l = tg__cleanup_local_of(&in->mem);
				if (l >= 0 && !keep->data[l] && !(in->flags & tgInstrFlag_Volatile)) {
					tgInstrAt at;
					at.block = (i32)bi;
					at.instr = (i32)ii;
					tg_array_add(stores, at);
					block_stores->data[bi]++;
				}
				break;
			}
			case tgOp_Call:
			case tgOp_Ret:
			case tgOp_Syscall: {
				tgCall const *c = &p->calls.data[(isize)in->imm];
				for (isize ai = 0; ai < c->args.count; ai++) {
					tgCallArg const *arg = &c->args.data[ai];
					if (arg->kind != tgCallArg_Gpr && arg->kind != tgCallArg_Xmm && arg->kind != tgCallArg_Stack) {
						i32 l = tg__cleanup_local_of(&arg->mem);
						if (l >= 0) reads->data[l]++;
					}
				}
				break;
			}
			default: {
				i32 l = tg__cleanup_local_of(&in->mem);
				if (l >= 0) reads->data[l]++;
				break;
			}
			}
		}
	}
}

// When the IR is checked: what the vreg counts hand to tg_cleanup_proc against a scan from scratch.
TG_INTERNAL void tg__cleanup_check(tgCleanup *C, tgBoolArray const *keep, tgInstrAtArray const *stores, tgI32Array const *block_stores) {
	tgI32Array reads, bs;
	tgInstrAtArray st;
	tg__cleanup_scan(C, keep, &reads, &st, &bs, false);
	for (isize l = 0; l < reads.count; l++) TG_ASSERT_MSG(reads.data[l] == C->reads.data[l], "the vreg counts lost a read of a local");
	for (isize bi = 0; bi < bs.count; bi++) TG_ASSERT_MSG(bs.data[bi] == block_stores->data[bi], "the vreg counts lost a store");
	TG_ASSERT_MSG(st.count == stores->count, "the vreg counts lost a store");
	for (isize i = 0; i < st.count; i++) {
		TG_ASSERT_MSG(st.data[i].block == stores->data[i].block && st.data[i].instr == stores->data[i].instr, "the vreg counts lost a store");
	}
}

// `counts`, or NULL to count from scratch.
TG_INTERNAL void tg_cleanup_proc(tgProc *p, tgVregCounts *counts) {
	isize vn = p->vregs.count;
	isize ln = p->locals.count;
	isize bc = p->order.count;
	tgCleanup C;
	memset(&C, 0, sizeof(C));
	C.p = p;
	if (counts != NULL) {
		if (TG_CHECKING_IR(p)) tg__check_counts(p, counts);
		C.uses = counts->uses;
		C.def_block = counts->def_block;
		C.def_at = counts->def_at;
	} else {
		tg_array_make(tg_proc_arena(p), &C.uses, vn);
		tg_array_make(tg_proc_arena(p), &C.def_block, vn);
		tg_array_make(tg_proc_arena(p), &C.def_at, vn);
	}
	tgBoolArray keep;  // a debug variable's local
	tgInstrAtArray stores; // stores to locals that may be dead
	tgI32Array block_stores; // per block, those of the stores
	if (counts != NULL) {
		keep = counts->dbg;
		C.reads = counts->reads;
		stores = counts->stores;
		block_stores = counts->block_stores;
	} else {
		tg_array_make(tg_proc_arena(p), &keep, ln);
		for (isize i = 0; i < p->debug_vars.count; i++) {
			tgDebugVar const *v = &p->debug_vars.data[i];
			if (v->local >= 0) keep.data[v->local] = true;
		}
		tg__cleanup_scan(&C, &keep, &C.reads, &stores, &block_stores, true);
	}
	if (counts != NULL && TG_CHECKING_IR(p)) tg__cleanup_check(&C, &keep, &stores, &block_stores);
	tg_array_make_cap(tg_proc_arena(p), &C.work, 0, 64);

	for (u32 v = 1; v < vn; v++) {
		if (C.uses.data[v] == 0) tg_array_add(&C.work, v);
	}
	tg__cleanup_drain(&C);

	// the locals that nothing reads any more
	for (isize si = 0; si < stores.count; si++) {
		tgInstrAt at = stores.data[si];
		tgInstr *in = &p->order.data[at.block]->instrs.data[at.instr];
		if (in->op != tgOp_Store && in->op != tgOp_MemZero) continue;
		if (C.reads.data[tg__cleanup_local_of(&in->mem)] == 0) tg__cleanup_kill(&C, in);
	}
	tg__cleanup_drain(&C);

	// Stores that a later one in the block overwrites first. Going back, `covered` holds the
	// bytes the stores after this point write, below offset 64, of the locals nothing read since.
	// A new block or a possible alias invalidates every mask without clearing the array.
	tgCleanupCoverArray covered = {0};
	isize epoch = 0;
	for (isize bi = 0; bi < bc; bi++) {
		if (block_stores.data[bi] < 2) continue; // only a later store may overwrite one
		tgBlock *b = p->order.data[bi];
		if (!covered.data) tg_array_make(tg_proc_arena(p), &covered, ln);
		epoch++;
		for (isize ii = b->instrs.count-1; ii >= 0; ii--) {
			tgInstr *in = &b->instrs.data[ii];
			switch (in->op) {
			case tgOp_Nop:
			case tgOp_Loc:
			case tgOp_Scope:
			case tgOp_Jump:
			case tgOp_Branch:
			case tgOp_Lea:
				continue;
			case tgOp_Store:
			case tgOp_MemZero: {
				i32 l = tg__cleanup_local_of(&in->mem);
				i64 size = in->op == tgOp_Store ? tg_type_size(in->type) : in->imm;
				if (l < 0 || keep.data[l] || (in->flags & tgInstrFlag_Volatile) || in->mem.offset < 0 || in->mem.offset + size > 64) continue;
				u64 bytes = (size >= 64 ? ~0ull : ((1ull << size) - 1)) << in->mem.offset;
				tgCleanupCover *c = &covered.data[l];
				if (c->epoch != epoch) {
					c->epoch = epoch;
					c->bytes = 0;
				}
				if ((c->bytes & bytes) == bytes) {
					tg__cleanup_kill(&C, in);
				} else {
					c->bytes |= bytes;
				}
				continue;
			}
			case tgOp_Load: {
				i32 l = tg__cleanup_local_of(&in->mem);
				if (l >= 0) {
					covered.data[l].bytes = 0;
					continue;
				}
				epoch++; // through a pointer, it may read any local whose address is known
				continue;
			}
			}
			if (tg_op_is_pure(in->op)) continue;
			epoch++;
		}
	}
	tg__cleanup_drain(&C);
	tg_array_free(&covered);
	tg_array_free(&C.uses);
	tg_array_free(&C.def_block);
	tg_array_free(&C.def_at);
	tg_array_free(&keep);
	tg_array_free(&C.reads);
	tg_array_free(&stores);
	tg_array_free(&block_stores);
	tg_array_free(&C.work);
}

////////////////////////////////////////////////////////////////
// The constant locals pass
////////////////////////////////////////////////////////////////

// A local that is no debug variable, whose address nothing takes, and that one store sets to a
// constant, holds that constant wherever it is read: its loads become the constant, which the
// lowerings put in an instruction's immediate or make at its use. A counted loop's bound
// (`for i in 3`) then takes no register. Read before the store, it held nothing defined anyway.
TG_INTERNAL void tg_fold_const_locals(tgProc *p, tgVregCounts *counts) {
	isize n = p->locals.count;
	if (n == 0 || !counts->k_any) return;
	// a local whose value holds wherever it is read: its stored value then, else 0
	tgU32Array value = counts->k_value;
	bool any = false;
	for (isize l = 0; l < n; l++) {
		u32 v = value.data[l];
		if (counts->k_bad.data[l] || counts->k_stores.data[l] != 1 || v == 0 || (isize)v >= p->vinfo.count || !p->vinfo.data[v].is_k) {
			value.data[l] = 0;
		} else {
			any = true;
		}
	}
	if (!any) return;
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock *b = p->order.data[bi];
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr *in = &b->instrs.data[ii];
			if (in->op != tgOp_Load || in->mem.kind != tgMem_Local) continue;
			u32 l = in->mem.base;
			u32 v = value.data[l];
			if (v == 0 || p->vregs.data[v] != in->type || p->vregs.data[in->dst] != in->type) continue;
			u32 dst = in->dst;
			tgType t = in->type;
			*in = tg_instr(tgOp_IConst);
			in->type = t;
			in->dst = dst;
			in->imm = p->vinfo.data[v].k;
			counts->mc_reads.data[l]--;
			counts->reads.data[l]--;
		}
	}
}

////////////////////////////////////////////////////////////////
// The repeated loads pass
////////////////////////////////////////////////////////////////

// A load that repeats an earlier one in its block, from the same address with nothing between
// that may write memory, becomes a copy of the earlier one's value: a loop body that reads a slice
// header before each element read loads it once. An address is the same when its base vreg is a
// copy made here of the earlier base. A whole local whose address nothing takes is only written by
// stores that name it, so a store to it forgets only what was read from it, and a later load of
// the whole local becomes a copy of the stored value. Only vregs defined once take part, so no
// value changes under the table; the earlier load already ran, so the copy cannot hide a fault.
// tg_forward_copies then lets the copies' readers read the values themselves.
typedef struct tgSeenLoad { tgMem mem; tgType type; u32 dst; } tgSeenLoad;
TG_ARRAY(tgSeenLoadArray, tgSeenLoad);

TG_INTERNAL bool tg_call_preserves_local(tgProc *p, tgVregCounts *counts, tgCall const *c, u32 l) {
	if (c->returns_twice || c->sret_local < 0 || c->sret_local == (i32)l + 1) return false;
	for (isize i = 0; i < c->rets.count; i++) {
		tgMem dst = c->rets.data[i].dst;
		if (dst.kind == tgMem_Reg || (dst.kind == tgMem_Local && dst.base == l)) return false;
	}
	if (p->locals.data[l].aliasing == TYG_LOCAL_IMMUTABLE) return true;
	for (isize i = 0; i < c->args.count; i++) {
		tgCallArg const *a = &c->args.data[i];
		if (a->kind != tgCallArg_Gpr && a->kind != tgCallArg_Xmm && a->kind != tgCallArg_Stack) {
			if (!c->c) return false; // a lowered ABI piece may carry a pointer
			continue; // C aggregate argument passed by value
		}
		if ((counts->defs.data[a->vreg] != 1 || counts->lea_local.data[a->vreg] == (i32)l + 1) &&
		    !(c->c && i < c->c->sig->count && c->c->sig->read_only && c->c->sig->read_only[i])) return false;
	}
	return true;
}

TG_INTERNAL void tg_reuse_loads(tgProc *p, tgVregCounts *counts) {
	isize vn = p->vregs.count;
	tgI32Array defs = counts->defs;
	// the passes before change no instruction that takes a local's address
	tgBoolArray escaped = counts->taken;
	bool local_only = p->m->target.output == TYG_OUTPUT_C;
	tgU32Array same; // vreg -> the vreg it copies, from a load made a copy, else itself
	tg_array_make(tg_proc_arena(p), &same, vn);
	for (isize v = 0; v < vn; v++) same.data[v] = (u32)v;
	tgSeenLoadArray seen;
	tg_array_make_cap(tg_proc_arena(p), &seen, 0, 16);
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock *b = p->order.data[bi];
		if (counts->blocks.data[bi].loads == 0) continue;
		seen.count = 0;
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr *in = &b->instrs.data[ii];
			if (in->op == tgOp_Load) {
				tgMem m = in->mem;
				if (local_only && (m.kind != tgMem_Local || !p->locals.data[m.base].aliasing)) continue;
				if (m.kind == tgMem_Reg) m.base = same.data[m.base];
				bool ok = !(in->flags & tgInstrFlag_Volatile) && in->type != tgType_V128 &&
				          defs.data[in->dst] == 1 && (m.kind != tgMem_Reg || defs.data[m.base] <= 1);
				if (!ok) continue;
				isize k = 0;
				while (k < seen.count && !(seen.data[k].mem.kind == m.kind && seen.data[k].mem.base == m.base &&
				                           seen.data[k].mem.offset == m.offset && seen.data[k].type == in->type)) k++;
				if (k < seen.count) {
					u32 dst = in->dst;
					tgType t = in->type;
					if (in->mem.kind == tgMem_Reg) counts->uses.data[in->mem.base]--;
					if (in->mem.kind == tgMem_Local) counts->reads.data[in->mem.base]--;
					counts->uses.data[seen.data[k].dst]++;
					*in = tg_instr(tgOp_Copy);
					in->type = t;
					in->dst = dst;
					in->a = seen.data[k].dst;
					counts->blocks.data[bi].copies++;
					same.data[dst] = seen.data[k].dst;
				} else if (seen.count < 64) {
					tgSeenLoad sl;
					sl.mem = m;
					sl.type = in->type;
					sl.dst = in->dst;
					tg_array_add(&seen, sl);
				}
				continue;
			}
			if (in->op == tgOp_Store && in->mem.kind == tgMem_Local && !(in->flags & tgInstrFlag_Volatile) &&
			    (p->has_local_aliasing || !escaped.data[in->mem.base])) {
				// forget what was read from this local, then remember the value now in it
				isize n = 0;
				for (isize k = 0; k < seen.count; k++) {
					tgSeenLoad const *e = &seen.data[k];
					if (e->mem.kind == tgMem_Local ? e->mem.base != in->mem.base : !escaped.data[in->mem.base])
						seen.data[n++] = *e;
				}
				seen.count = n;
				tgLocal const *l = &p->locals.data[in->mem.base];
				// a value made in this block, so that tg_forward_copies can drop the copy
				if ((l->aliasing || (!local_only && !escaped.data[in->mem.base])) &&
				    in->mem.offset == 0 && tg_type_size(in->type) == l->size && in->type != tgType_V128 && defs.data[in->a] == 1 &&
				    counts->def_block.data[in->a] == (i32)bi &&
				    p->vregs.data[in->a] == in->type && seen.count < 64) {
					tgSeenLoad sl;
					sl.mem = in->mem;
					sl.type = in->type;
					sl.dst = in->a;
					tg_array_add(&seen, sl);
				}
				continue;
			}
			if (in->op == tgOp_Store && in->mem.kind == tgMem_Reg && !(in->flags & tgInstrFlag_Volatile) && in->type != tgType_V128 &&
			    defs.data[same.data[in->mem.base]] <= 1) {
				// A direct address can write its borrowed local, at any offset. For reads
				// through the same pointer, only overlapping bytes need to be forgotten.
				tgMem m = in->mem;
				m.base = same.data[m.base];
				i32 size = tg_type_size(in->type);
				isize n = 0;
				for (isize k = 0; k < seen.count; k++) {
					tgSeenLoad const *e = &seen.data[k];
					bool apart;
					if (e->mem.kind == tgMem_Local) {
						u32 l = e->mem.base;
						u8 aliasing = p->locals.data[l].aliasing;
						apart = !escaped.data[l] || aliasing == TYG_LOCAL_IMMUTABLE ||
						        (aliasing == TYG_LOCAL_CALL_BORROWED && counts->lea_local.data[m.base] != (i32)l + 1);
					} else {
						apart = e->mem.kind == tgMem_Reg && e->mem.base == m.base &&
						        (e->mem.offset + tg_type_size(e->type) <= m.offset || m.offset + size <= e->mem.offset);
					}
					if (apart) seen.data[n++] = *e;
				}
				seen.count = n;
				if (!local_only && defs.data[in->a] == 1 && p->vregs.data[in->a] == in->type && seen.count < 64) {
					tgSeenLoad sl;
					sl.mem = m;
					sl.type = in->type;
					sl.dst = in->a;
					tg_array_add(&seen, sl);
				}
				continue;
			}
			switch (in->op) {
			case tgOp_Nop:
			case tgOp_Loc:
			case tgOp_Scope:
			case tgOp_Jump:
			case tgOp_Branch:
			case tgOp_Prefetch:
				continue;
			}
			if (tg_op_is_pure(in->op)) continue;
			if (p->has_local_aliasing && in->op == tgOp_Call) {
				tgCall const *c = &p->calls.data[in->imm];
				isize n = 0;
				for (isize k = 0; k < seen.count; k++) {
					tgMem m = seen.data[k].mem;
					if (m.kind == tgMem_Local && p->locals.data[m.base].aliasing && tg_call_preserves_local(p, counts, c, m.base))
						seen.data[n++] = seen.data[k];
				}
				seen.count = n;
				continue;
			}
			seen.count = 0; // it may write memory
		}
	}
	tg_array_free(&seen);
	tg_array_free(&same);
}

////////////////////////////////////////////////////////////////
// The memory copies pass
////////////////////////////////////////////////////////////////

// A memcopy into a frame local T makes T a copy of its source S until either is written. When
// nothing but memcopies takes T's address, T's reads in the rest of the block read S instead: a
// load or a call's argument at T + k reads S + k, and a copy out of the whole of T copies out of
// S. A copy into T that is no debug variable and that nothing reads any more then goes away. A
// struct the front end copies to a temporary before it reads its fields or passes it on moves once
// or not at all.
// S is a local whose address only memcopies take, which only the instructions naming it write, or
// memory through a pointer or a symbol, which any write to memory but one to such a local may
// change. A debugger may write a debug variable, or memory, at a line, so past a line marker only
// copies between two locals that are no debug variables stay.
typedef struct tgCopyFact {
	u32   t;     // the local holding the copy
	i32   toff;  // where in it the copy starts
	i32   n;     // its size
	tgMem src;   // the source, by its own memory operand
	u32   sbase; // the copy's source pointer
	bool  plain; // the source is a local that only instructions naming it write
} tgCopyFact;

// The copy that covers bytes [off, off + size) of local t, or -1.
TG_INTERNAL i32 tg__copy_find(tgCopyFact const *f, i32 nf, u32 t, i64 off, i64 size) {
	for (i32 k = nf - 1; k >= 0; k--) {
		if (f[k].t == t && off >= f[k].toff && off + size <= (i64)f[k].toff + f[k].n) return k;
	}
	return -1;
}

// Drops the copies a write to local l, or with l < 0 to memory past a pointer, may change.
TG_INTERNAL i32 tg__copy_kill(tgCopyFact *f, i32 nf, i64 l) {
	i32 n = 0;
	for (i32 k = 0; k < nf; k++) {
		bool dead = l >= 0 ? (f[k].t == (u32)l || (f[k].src.kind == tgMem_Local && f[k].src.base == (u32)l)) : !f[k].plain;
		if (!dead) f[n++] = f[k];
	}
	return n;
}

// Whether nothing jumps to the entry block, so that it runs once.
TG_INTERNAL bool tg__entry_runs_once(tgProc *p) {
	i32 entry = p->order.data[0]->index;
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock const *b = p->order.data[bi];
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr const *in = &b->instrs.data[ii];
			if ((in->op == tgOp_Jump && in->imm == entry) || (in->op == tgOp_Branch && (in->imm == entry || in->c == (u32)entry))) return false;
		}
	}
	return true;
}

// A parameter whose prologue store lands in a local that only one copy in the entry block reads,
// copying it whole to another local before anything writes that one, lands there right away. A
// front end that stores an aggregate parameter's registers to a slot and copies the slot to the
// parameter's debug variable then stores it once.
TG_INTERNAL void tg__params_in_place(tgProc *p, tgVregCounts *counts, tgI32Array const *lea_local, tgI32Array const *lea_off, tgBoolArray const *escaped,
                                     tgBoolArray const *dbg, tgI32Array *reads, tgI32Array const *writes) {
	if (p->params_in.count == 0 || p->order.count == 0) return;
	tgBlock *b = p->order.data[0];
	bool runs_once = false; // found out at the first copy that may move
	for (isize ii = 0; ii < b->instrs.count; ii++) {
		tgInstr *in = &b->instrs.data[ii];
		if (in->op != tgOp_MemCopy && in->op != tgOp_MemMove) continue;
		i32 t = lea_local->data[in->a], s = lea_local->data[in->b];
		if (t < 0 || s < 0 || s == t || escaped->data[s] || escaped->data[t] || dbg->data[s] || reads->data[s] != 1 || writes->data[s] != 0 ||
		    (in->flags & tgInstrFlag_Volatile)) continue;
		i64 soff = lea_off->data[in->b], toff = lea_off->data[in->a], n = in->imm;
		// every piece of s arrives in the copied bytes, and none of t arrives
		bool ok = true, some = false;
		for (isize i = 0; i < p->params_in.count && ok; i++) {
			tgMem const *d = &p->params_in.data[i].dst;
			if (d->kind != tgMem_Local) continue;
			if (d->base == (u32)t) ok = false;
			if (d->base != (u32)s) continue;
			some = true;
			ok = d->offset >= soff && d->offset + p->params_in.data[i].size <= soff + n;
		}
		if (!ok || !some) continue;
		if (!runs_once && !tg__entry_runs_once(p)) return;
		runs_once = true;
		// nothing before the copy writes t, which would now overwrite the parameter
		for (isize k = 0; k < ii && ok; k++) {
			tgInstr const *e = &b->instrs.data[k];
			switch (e->op) {
			case tgOp_Store:
			case tgOp_MemZero:
				ok = !(e->mem.kind == tgMem_Local && e->mem.base == (u32)t);
				break;
			case tgOp_MemCopy:
			case tgOp_MemMove:
				ok = lea_local->data[e->a] != t;
				break;
			case tgOp_Call:
			case tgOp_Syscall: {
				tgCall const *c = &p->calls.data[(isize)e->imm];
				for (isize ri = 0; ri < c->rets.count; ri++) {
					if (c->rets.data[ri].dst.kind == tgMem_Local && c->rets.data[ri].dst.base == (u32)t) ok = false;
				}
				break;
			}
			}
		}
		if (!ok) continue;
		for (isize i = 0; i < p->params_in.count; i++) {
			tgMem *d = &p->params_in.data[i].dst;
			if (d->kind == tgMem_Local && d->base == (u32)s) *d = tg_mem_offset(tg_mem(tgMem_Local, (u32)t, (i32)toff), d->offset - soff);
		}
		reads->data[s]--;
		tg__count_remove(p, counts, in);
	}
}

TG_INTERNAL void tg_forward_mem_copies(tgProc *p, tgVregCounts *counts) {
	isize vn = p->vregs.count;
	isize ln = p->locals.count;
	if (ln == 0 || counts->copies.count == 0) return;
	tgInstrAtArray copies = counts->copies;
	tgI32Array copy_uses; // a vreg's reads as a memcopy's pointer
	tg_array_make(tg_proc_arena(p), &copy_uses, vn);
	tgI32Array lea_local = counts->lea_local; // a vreg that one lea makes of a local: the local, else -1
	if (p->has_local_aliasing) { // reuse_loads needs the original addresses of call arguments
		tg_array_make_uninit(tg_proc_arena(p), &lea_local, vn);
		memcpy(lea_local.data, counts->lea_local.data, (usize)vn * sizeof(i32));
	}
	tgI32Array lea_off = counts->lea_off;
	tgBoolArray escaped = counts->mc_escaped;  // a local whose address something but a memcopy takes
	tgBoolArray dbg = counts->dbg;
	tgI32Array reads = counts->mc_reads;
	tgI32Array writes = counts->mc_writes; // besides the prologue's
	tgBoolArray fwd;      // a local some read of which now reads the copy's source
	tg_array_make(tg_proc_arena(p), &fwd, ln);
	for (isize i = 0; i < ln; i++) {
		if (p->locals.data[i].over_align > 16) escaped.data[i] = true;
	}
	for (isize i = 0; i < p->debug_vars.count; i++) {
		tgDebugVar const *v = &p->debug_vars.data[i];
		if (v->local >= 0 && v->by_ref) escaped.data[v->local] = true;
	}
	for (isize i = 0; i < copies.count; i++) {
		tgInstr const *in = &p->order.data[copies.data[i].block]->instrs.data[copies.data[i].instr];
		copy_uses.data[in->a]++;
		copy_uses.data[in->b]++;
	}
	lea_local.data[0] = -1;
	for (isize v = 1; v < vn; v++) {
		i32 l = --lea_local.data[v];
		if (l < 0) continue;
		if (counts->defs.data[v] != 1 || counts->uses.data[v] != copy_uses.data[v]) {
			escaped.data[l] = true;
			lea_local.data[v] = -1;
		}
	}
	// a copy out of a local reads it, a copy into one writes it
	for (isize i = 0; i < copies.count; i++) {
		tgInstr const *in = &p->order.data[copies.data[i].block]->instrs.data[copies.data[i].instr];
		if (lea_local.data[in->b] >= 0) reads.data[lea_local.data[in->b]]++;
		if (lea_local.data[in->a] >= 0) writes.data[lea_local.data[in->a]]++;
	}
	tg__params_in_place(p, counts, &lea_local, &lea_off, &escaped, &dbg, &reads, &writes);

	tgCopyFact facts[16];
	bool forwarded = false;
	// the blocks with a memcopy, from their first: before it nothing is known
	for (isize ci = 0; ci < copies.count; ) {
		isize bi = copies.data[ci].block;
		tgBlock *b = p->order.data[bi];
		i32 nf = 0;
		isize first = copies.data[ci].instr;
		while (ci < copies.count && copies.data[ci].block == bi) ci++;
		for (isize ii = first; ii < b->instrs.count; ii++) {
			tgInstr *in = &b->instrs.data[ii];
			if (nf == 0 && in->op != tgOp_MemCopy && in->op != tgOp_MemMove) continue;
			switch (in->op) {
			case tgOp_Loc: {
				i32 n = 0;
				for (i32 k = 0; k < nf; k++) {
					tgCopyFact const *f = &facts[k];
					if (!dbg.data[f->t] && f->plain && !dbg.data[f->src.base]) facts[n++] = *f;
				}
				nf = n;
				continue;
			}
			case tgOp_Load: {
				if (in->mem.kind != tgMem_Local || (in->flags & tgInstrFlag_Volatile)) continue;
				i32 k = tg__copy_find(facts, nf, in->mem.base, in->mem.offset, tg_type_size(in->type));
				if (k < 0) continue;
				reads.data[in->mem.base]--;
				counts->reads.data[in->mem.base]--;
				fwd.data[in->mem.base] = true;
				in->mem = tg_mem_offset(facts[k].src, in->mem.offset - facts[k].toff);
				tg__count_moved_read(counts, in->mem);
				forwarded = true;
				continue;
			}
			case tgOp_Call:
			case tgOp_Ret:
			case tgOp_Syscall: {
				tgCall *c = &p->calls.data[(isize)in->imm];
				for (isize ai = 0; ai < c->args.count; ai++) {
					tgCallArg *arg = &c->args.data[ai];
					if (arg->kind != tgCallArg_GprMem && arg->kind != tgCallArg_XmmMem && arg->kind != tgCallArg_StackMem) continue;
					if (arg->mem.kind != tgMem_Local) continue;
					i32 k = tg__copy_find(facts, nf, arg->mem.base, arg->mem.offset, arg->size);
					if (k < 0) continue;
					reads.data[arg->mem.base]--;
					counts->reads.data[arg->mem.base]--;
					fwd.data[arg->mem.base] = true;
					arg->mem = tg_mem_offset(facts[k].src, arg->mem.offset - facts[k].toff);
					tg__count_moved_read(counts, arg->mem);
					forwarded = true;
				}
				if (in->op == tgOp_Ret) continue;
				for (isize ri = 0; ri < c->rets.count; ri++) {
					tgMem const *d = &c->rets.data[ri].dst;
					if (d->kind == tgMem_Local) nf = tg__copy_kill(facts, nf, d->base);
				}
				nf = tg__copy_kill(facts, nf, -1);
				continue;
			}
			case tgOp_MemCopy:
			case tgOp_MemMove: {
				i32 sl = lea_local.data[in->b];
				if (sl >= 0) {
					i32 k = tg__copy_find(facts, nf, (u32)sl, lea_off.data[in->b], in->imm);
					if (k >= 0 && lea_off.data[in->b] == facts[k].toff) {
						reads.data[sl]--;
						fwd.data[sl] = true;
						counts->uses.data[in->b]--;
						in->b = facts[k].sbase;
						counts->uses.data[in->b]++;
						in->op = tgOp_MemMove; // dst and forwarded source may overlap
						forwarded = true;
					}
				}
				i32 dl = lea_local.data[in->a];
				if (dl >= 0 && escaped.data[dl]) dl = -1; // a pointer may reach it
				nf = tg__copy_kill(facts, nf, dl);
				if (dl < 0 || in->imm <= 0 || in->imm > 0x7fffffff || counts->defs.data[in->b] != 1 || (in->flags & tgInstrFlag_Volatile)) continue;
				// the source, by its own memory operand when a lea makes it
				tgCopyFact f;
				memset(&f, 0, sizeof(f));
				f.t = (u32)dl;
				f.toff = lea_off.data[in->a];
				f.n = (i32)in->imm;
				f.sbase = in->b;
				f.src = tg_mem(tgMem_Reg, in->b, 0);
				sl = lea_local.data[in->b];
				if (sl >= 0) {
					if (sl == dl) continue;
					f.src = tg_mem(tgMem_Local, (u32)sl, lea_off.data[in->b]);
					f.plain = !escaped.data[sl];
				} else {
					// the symbol, or the pointer and the offset, the lea making the source adds up
					tgInstr const *d = &p->order.data[counts->def_block.data[in->b]]->instrs.data[counts->def_at.data[in->b]];
					tgMem lm = d->mem;
					if (d->op == tgOp_Lea && (lm.kind == tgMem_Sym || (lm.kind == tgMem_Reg && counts->defs.data[lm.base] == 1))) f.src = lm;
				}
				if (nf == 16) {
					memmove(facts, facts + 1, 15 * sizeof(facts[0]));
					nf--;
				}
				facts[nf++] = f;
				continue;
			}
			case tgOp_Store:
			case tgOp_MemZero:
				nf = tg__copy_kill(facts, nf, in->mem.kind == tgMem_Local && !escaped.data[in->mem.base] ? (i64)in->mem.base : -1);
				continue;
			case tgOp_MemCopyDyn:
			case tgOp_MemMoveDyn:
			case tgOp_MemSetDyn:
			case tgOp_AtomicStore:
			case tgOp_AtomicRmw:
			case tgOp_AtomicCas:
			case tgOp_AtomicFence:
			case tgOp_Cpuid:
			case tgOp_Xgetbv:
			case tgOp_Vec128:
			case tgOp_Valgrind:
			case tgOp_X87:
				nf = tg__copy_kill(facts, nf, -1);
				continue;
			}
		}
	}
	if (!forwarded) goto done;
	// the copies into temporaries that nothing reads now
	for (isize i = 0; i < copies.count; i++) {
		tgInstr *in = &p->order.data[copies.data[i].block]->instrs.data[copies.data[i].instr];
		if (in->op != tgOp_MemCopy && in->op != tgOp_MemMove) continue;
		i32 dl = lea_local.data[in->a];
		if (dl < 0 || escaped.data[dl] || dbg.data[dl] || reads.data[dl] != 0) continue;
		// a copy out of memory that nothing read anyway stays, it may fault
		if (!fwd.data[dl] && lea_local.data[in->b] < 0) continue;
		tg__count_remove(p, counts, in);
	}
done:
	if (p->has_local_aliasing) tg_array_free(&lea_local);
	tg_array_free(&copy_uses);
	tg_array_free(&fwd);
}

TG_FORCEINLINE void tg__rename_slot(void *ctx, u32 *slot, bool is_def) {
	if (!is_def) *slot = ((u32 const *)ctx)[*slot];
}

// Replaces each vreg that `in` reads by map[vreg]; the vregs it writes stay.
TG_INTERNAL void tg__rename_uses(tgProc *p, tgInstr *in, u32 const *map) {
	tg_for_each_vreg_slot(p, in, tg__rename_slot, (void *)map);
}

////////////////////////////////////////////////////////////////
// The copies pass
////////////////////////////////////////////////////////////////

// A copy of a vreg defined earlier in the same block goes away: its readers read the source.
// Both must be defined once, and nothing in the block may read the copy before it is made (a
// value from the previous trip around a loop), so the source holds the copy's value wherever the
// copy is read. tg_reuse_loads leaves such copies, one per repeated load.
typedef struct tgForward {
	tgI32Array defs;
	tgI32Array def_block;
	tgI32Array def_at;
	tgBytes    early;    // read in its block before it is defined
	i32        bi, ii;   // the instruction being read
} tgForward;

// The ops a block may compute once for repeats with the same operands: pure, and unable to trap.
TG_INTERNAL bool tg__cse_op(tgOp op) {
	switch (op) {
	case tgOp_Add: case tgOp_Sub: case tgOp_Mul:
	case tgOp_And: case tgOp_Or: case tgOp_Xor:
	case tgOp_Shl: case tgOp_LShr: case tgOp_AShr:
	case tgOp_Neg: case tgOp_Not:
	case tgOp_Zext: case tgOp_Sext: case tgOp_Trunc:
	case tgOp_ICmp:
		return true;
	}
	return false;
}

TG_INTERNAL bool tg__cse_two(tgOp op) {
	return op != tgOp_Neg && op != tgOp_Not && op != tgOp_Zext && op != tgOp_Sext && op != tgOp_Trunc;
}

typedef struct tgCseEntry { tgOp op; tgType type; u32 aux; u32 a, b, dst; i32 ii; } tgCseEntry;

// Whether operand v was redefined inside block bi strictly between earlier instruction `since` and `now`.
TG_INTERNAL bool tg__cse_redefined_between(tgForward const *F, u32 v, i32 bi, i32 since, i32 now) {
	return v != 0 && F->defs.data[v] == 1 && F->def_block.data[v] == bi && F->def_at.data[v] > since && F->def_at.data[v] < now;
}

// A vreg that one instruction defines, or a constant: it holds one value wherever it is read.
TG_INTERNAL bool tg__cse_operand(tgProc *p, tgForward const *F, u32 v) {
	return v != 0 && (F->defs.data[v] == 1 || ((isize)v < p->vinfo.count && p->vinfo.data[v].is_k));
}

// the same vreg, or two of one type holding the same constant
TG_INTERNAL bool tg__same_value(tgProc *p, u32 x, u32 y) {
	if (x == y) return true;
	if (x == 0 || y == 0 || (isize)x >= p->vinfo.count || (isize)y >= p->vinfo.count) return false;
	tgVregInfo const *a = &p->vinfo.data[x], *b = &p->vinfo.data[y];
	return a->is_k && b->is_k && a->k == b->k && p->vregs.data[x] == p->vregs.data[y];
}

TG_INTERNAL void tg__forward_early(void *ctx, u32 v, bool is_def) {
	tgForward *F = (tgForward *)ctx;
	if (v != 0 && !is_def && F->def_block.data[v] == F->bi && F->def_at.data[v] >= F->ii) F->early.data[v] = true;
}

TG_INTERNAL void tg_forward_copies(tgProc *p, tgVregCounts *counts) {
	isize vn = p->vregs.count;
	tgForward F;
	memset(&F, 0, sizeof(F));
	F.defs = counts->defs;
	F.def_block = counts->def_block;
	F.def_at = counts->def_at;
	tg_array_make(tg_proc_arena(p), &F.early, vn);
	tgU32Array map;
	tg_array_make(tg_proc_arena(p), &map, vn);
	for (isize v = 0; v < vn; v++) map.data[v] = (u32)v;
	bool renamed = false;
	tgCseEntry cse[64];
	i32 ncse = 0;
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock *b = p->order.data[bi];
		ncse = 0;
		// a block with less than two such operations and no copy has nothing to drop
		if (counts->blocks.data[bi].cse_ops < 2 && counts->blocks.data[bi].copies == 0) continue;
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr *in = &b->instrs.data[ii];
			// a definition comes after the reads that make it early, or with them
			F.bi = (i32)bi;
			F.ii = (i32)ii;
			tg_for_each_vreg(p, in, tg__forward_early, &F);
			if (tg__cse_op(in->op)) {
				// an operation repeated with the same operands, after the copies are gone
				u32 v = in->dst;
				if (v == 0 || F.defs.data[v] != 1 || F.early.data[v]) continue;
				u32 a = map.data[in->a], c = tg__cse_two(in->op) ? map.data[in->b] : 0;
				if (!tg__cse_operand(p, &F, a) || (tg__cse_two(in->op) && !tg__cse_operand(p, &F, c))) continue;
				bool commutes = in->op == tgOp_Add || in->op == tgOp_Mul || in->op == tgOp_And || in->op == tgOp_Or || in->op == tgOp_Xor;
				i32 k = 0;
				for (; k < ncse; k++) {
					tgCseEntry const *e = &cse[k];
					if (e->op != in->op || e->type != in->type || e->aux != in->aux || p->vregs.data[e->dst] != p->vregs.data[v]) continue;
					if (tg__cse_redefined_between(&F, a, (i32)bi, e->ii, (i32)ii) ||
					    tg__cse_redefined_between(&F, c, (i32)bi, e->ii, (i32)ii)) continue;
					if ((tg__same_value(p, e->a, a) && tg__same_value(p, e->b, c)) ||
					    (commutes && tg__same_value(p, e->a, c) && tg__same_value(p, e->b, a))) break;
				}
				if (k < ncse) {
					map.data[v] = cse[k].dst;
					tg__count_remove(p, counts, in);
					renamed = true;
				} else {
					tgCseEntry e;
					e.op = in->op;
					e.type = in->type;
					e.aux = in->aux;
					e.a = a;
					e.b = c;
					e.dst = v;
					e.ii = (i32)ii;
					cse[ncse < 64 ? ncse++ : (ii % 64)] = e;
				}
				continue;
			}
			if (in->op != tgOp_Copy) continue;
			u32 v = in->dst, a = in->a;
			if (v == 0 || a == 0 || F.defs.data[v] != 1 || F.defs.data[a] != 1 || F.early.data[v] ||
			    F.def_block.data[a] != bi || F.def_at.data[a] >= ii ||
			    p->vregs.data[v] != p->vregs.data[a] || in->type != p->vregs.data[v]) continue;
			map.data[v] = map.data[a];
			tg__count_remove(p, counts, in);
			renamed = true;
		}
	}
	if (renamed) {
		for (isize bi = 0; bi < p->order.count; bi++) {
			tgBlock *b = p->order.data[bi];
			for (isize ii = 0; ii < b->instrs.count; ii++) tg__rename_uses(p, &b->instrs.data[ii], map.data);
		}
		// no vreg maps to one that maps further
		for (isize v = 1; v < vn; v++) {
			if (map.data[v] == (u32)v) continue;
			counts->uses.data[map.data[v]] += counts->uses.data[v];
			counts->uses.data[v] = 0;
		}
	}
	tg_array_free(&map);
	tg_array_free(&F.early);
}

////////////////////////////////////////////////////////////////
// The load pairs pass
////////////////////////////////////////////////////////////////

// arm64: two loads of adjacent 1, 2 or 4 byte integers in a statement become one load of both,
// split in registers. An image kernel reads three neighbours per row, and loads, not arithmetic,
// limit how fast it runs: three loads and an add take longer than two loads, a shift, a mask and
// an add. The later load joins the earlier one when nothing between them may write memory or
// starts a line, so the debugger sees nothing move. Both bytes of the wider load are read anyway,
// so it touches no memory the two did not. Only memory through a pointer takes part: the frame's
// locals are mostly read soon after their stores, and a load spanning two stores waits for both.

// Defined by ir.c, later in the unity build.
TG_INTERNAL u32 tg_new_vreg(tgProc *p, tgType t);

typedef struct tgPairCount { tgI32Array defs; } tgPairCount;

TG_INTERNAL void tg__pair_count(void *ctx, u32 v, bool is_def) {
	tgPairCount *c = (tgPairCount *)ctx;
	if (v != 0 && is_def) c->defs.data[v]++;
}

TG_INTERNAL tgType tg__wider_int(tgType t) {
	switch (t) {
	case tgType_I8:  return tgType_I16;
	case tgType_I16: return tgType_I32;
	case tgType_I32: return tgType_I64;
	}
	return tgType_None;
}

// Whether it paired any loads.
TG_INTERNAL bool tg_pair_loads(tgProc *p) {
	if (!tg_is_arm64(p->m)) return false;
	tgPairCount pc;
	tg_array_make(tg_proc_arena(p), &pc.defs, p->vregs.count);
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock *b = p->order.data[bi];
		for (isize ii = 0; ii < b->instrs.count; ii++) {
			tgInstr const *in = &b->instrs.data[ii];
			tg_for_each_vreg(p, in, tg__pair_count, &pc);
		}
	}
	isize nv = p->vregs.count; // the vregs the facts know
	tgI32Array seen;           // the loads since the last write or line, that may still pair
	tg_array_make_cap(tg_proc_arena(p), &seen, 0, 16);
	tgI32Array partner;        // per instruction of the block: the later load joining it, or -1
	tg_array_make_cap(tg_proc_arena(p), &partner, 0, 64);
	tgInstrArray out;
	tg_array_make_cap(tg_proc_arena(p), &out, 0, 64);
	bool paired = false;
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock *b = p->order.data[bi];
		isize n = b->instrs.count;
		tg_array_resize(&partner, n);
		for (isize ii = 0; ii < n; ii++) partner.data[ii] = -1;
		seen.count = 0;
		bool any = false;
		for (isize ii = 0; ii < n; ii++) {
			tgInstr const *in = &b->instrs.data[ii];
			if (in->op == tgOp_Load) {
				tgMem m = in->mem;
				tgType wt = tg__wider_int(in->type);
				bool ok = wt != tgType_None && !(in->flags & tgInstrFlag_Volatile) && in->dst != 0 && (isize)in->dst < nv &&
				          pc.defs.data[in->dst] == 1 && p->vregs.data[in->dst] == in->type &&
				          m.kind == tgMem_Reg && (isize)m.base < nv && pc.defs.data[m.base] == 1;
				if (!ok) continue;
				i32 s = tg_type_size(in->type);
				isize k = 0;
				for (; k < seen.count; k++) {
					tgInstr const *e = &b->instrs.data[seen.data[k]];
					if (partner.data[seen.data[k]] < 0 && e->type == in->type && e->mem.kind == m.kind && e->mem.base == m.base &&
					    (e->mem.offset == m.offset - s || e->mem.offset == m.offset + s)) break;
				}
				if (k < seen.count) {
					partner.data[seen.data[k]] = (i32)ii;
					seen.data[k] = seen.data[--seen.count];
					any = true;
				} else if (seen.count < 16) {
					tg_array_add(&seen, (i32)ii);
				}
				continue;
			}
			switch (in->op) {
			case tgOp_Nop:
			case tgOp_Scope:
			case tgOp_Lea:
			case tgOp_Prefetch:
				continue;
			}
			if (tg_op_is_pure(in->op)) continue;
			seen.count = 0; // it may write memory, or it starts a line
		}
		if (!any) continue;
		// the merged load where the earlier one was, the halves after it, the later one gone
		paired = true;
		out.count = 0;
		for (isize ii = 0; ii < n; ii++) {
			tgInstr in = b->instrs.data[ii];
			i32 j = partner.data[ii];
			if (j < 0) {
				tg_array_add(&out, in);
				continue;
			}
			tgInstr later = b->instrs.data[j];
			b->instrs.data[j] = tg_instr(tgOp_Nop);
			bool first_low = in.mem.offset < later.mem.offset;
			u32 lo = first_low ? in.dst : later.dst, hi = first_low ? later.dst : in.dst;
			tgType t = in.type, wt = tg__wider_int(t);
			i32 s = tg_type_size(t);
			u32 w = tg_new_vreg(p, wt);
			u32 c = tg_new_vreg(p, wt);
			u32 sh = tg_new_vreg(p, wt);
			p->vinfo.data[c].is_k = true;
			p->vinfo.data[c].k = 8*s;
			p->vinfo.data[c].umax = (u64)(8*s);
			tgInstr x = tg_instr(tgOp_Load);
			x.type = wt;
			x.dst = w;
			x.mem = first_low ? in.mem : later.mem;
			x.mem.align = 0;
			tg_array_add(&out, x);
			x = tg_instr(tgOp_IConst);
			x.type = wt;
			x.dst = c;
			x.imm = 8*s;
			tg_array_add(&out, x);
			x = tg_instr(tgOp_LShr);
			x.type = wt;
			x.dst = sh;
			x.a = w;
			x.b = c;
			tg_array_add(&out, x);
			x = tg_instr(tgOp_Trunc);
			x.type = t;
			x.aux = wt;
			x.dst = hi;
			x.a = sh;
			tg_array_add(&out, x);
			x = tg_instr(tgOp_Trunc);
			x.type = t;
			x.aux = wt;
			x.dst = lo;
			x.a = w;
			tg_array_add(&out, x);
		}
		tg_array_resize(&b->instrs, out.count);
		memcpy(b->instrs.data, out.data, (size_t)out.count * sizeof(out.data[0]));
	}
	tg_array_free(&out);
	tg_array_free(&partner);
	tg_array_free(&seen);
	tg_array_free(&pc.defs);
	return paired;
}
