// The public procedure builder: tyg_proc_begin ... tyg_proc_end and the calls that build a
// procedure's IR in between, up to calls. ir.c makes the instructions, args.c places the
// arguments, and call.c holds the public calls and C varargs.

////////////////////////////////////////////////////////////////
// Conversions between the public API and the IR
////////////////////////////////////////////////////////////////

TG_INTERNAL tgType tg_scalar_of(tyg_scalar s) {
	switch (s) {
	case TYG_I8:  return tgType_I8;
	case TYG_I16: return tgType_I16;
	case TYG_I32: return tgType_I32;
	case TYG_I64: return tgType_I64;
	case TYG_F32: return tgType_F32;
	case TYG_F64: return tgType_F64;
	case TYG_PTR: return tgType_I64;
	case TYG_VOID:
	case TYG_F80: break;
	}
	return tgType_None;
}

TG_INTERNAL void tg_mark_ptr(tgProc *p, u32 v) {
	if (p != NULL && v != 0 && (isize)v < p->vinfo.count) p->vinfo.data[v].is_ptr = true;
}

TG_INTERNAL bool tg_is_ptr_vreg(tgProc *p, u32 v) {
	return p != NULL && v != 0 && (isize)v < p->vinfo.count && p->vinfo.data[v].is_ptr;
}

TG_INTERNAL tyg_scalar tg_public_scalar(tgType t) {
	switch (t) {
	case tgType_I8:  return TYG_I8;
	case tgType_I16: return TYG_I16;
	case tgType_I32: return TYG_I32;
	case tgType_I64: return TYG_I64;
	case tgType_F32: return TYG_F32;
	case tgType_F64: return TYG_F64;
	}
	return TYG_VOID;
}

// Whether the builder may go on: the procedure exists and has not failed. Every public
// builder call starts here, which also makes the procedure's arena and target current.
TG_INTERNAL bool tg_b_ok(tgProc *p) {
	if (p == NULL) return false;
	return p->fail_reason == NULL;
}

// A fresh value for a call made after a failure, so the caller can go on.
TG_INTERNAL u32 tg_dummy(tgProc *p, tgType t) {
	if (p == NULL) return 0;
	return tg_new_vreg(p, t != tgType_None ? t : tgType_I64);
}

// The type of a value the caller passed, or None after recording the failure.
TG_INTERNAL tgType tg_val_check(tgProc *p, tyg_val v) {
	if (v == 0 || (isize)v >= p->vregs.count) {
		tg_fail(p, "invalid value");
		return tgType_None;
	}
	return p->vregs.data[v];
}

TG_INTERNAL bool tg_ptr_check(tgProc *p, tyg_val v) {
	tgType t = tg_val_check(p, v);
	if (t == tgType_None) return false;
	if (t != tgType_I64 || !tg_is_ptr_vreg(p, v)) {
		tg_fail(p, "a pointer value is not TYG_PTR");
		return false;
	}
	return true;
}

// An address x + c, or x + (y + c), goes into the access as [x + c] or [(x + y) + c]: the
// offset costs nothing there, and the neighbors of an element (a[i - 1], a[i + 1]) share
// one x + y, which tg_cse_proc makes once per block.
TG_INTERNAL void tg_fold_address(tgProc *p, u32 *base, i64 *off) {
	tgVregInfo const *vi = &p->vinfo.data[*base];
	if (vi->kbase != 0) {
		i64 o = (i64)((u64)*off + (u64)vi->kadd);
		if (vi->kadd >= -(1ll << 31) && vi->kadd <= (1ll << 31) &&
		    *off >= -(1ll << 31) && *off <= (1ll << 31) &&
		    o >= -(1ll << 30) && o < (1ll << 30) && p->vregs.data[vi->kbase] == tgType_I64) {
			*base = vi->kbase;
			*off = o;
		}
		return;
	}
	if (vi->suma == 0) return;
	u32 x = vi->suma, y = vi->sumb;
	if (p->vinfo.data[y].kbase == 0) {
		u32 t = x;
		x = y;
		y = t;
	}
	tgVregInfo const *yi = &p->vinfo.data[y];
	if (yi->kbase == 0 || p->vregs.data[yi->kbase] != tgType_I64) return;
	if (yi->kadd < -(1ll << 31) || yi->kadd > (1ll << 31) || *off < -(1ll << 31) || *off > (1ll << 31)) return;
	i64 o = (i64)((u64)*off + (u64)yi->kadd);
	if (o < -(1ll << 30) || o >= (1ll << 30)) return;
	*base = tg_binop(p, tgOp_Add, tgType_I64, x, yi->kbase);
	*off = o;
}

// Typed memory, see tinygen.h. A type found through the current one extends the path,
// anything else starts a new one, whose outer type is the type itself.
static void tg_addr_type(tyg_addr *a, tyg_type const *through, tyg_type const *t, i64 off) {
	if (a->type != NULL && a->type == through) {
		a->path_offset += off;
	} else {
		a->outer = through;
		a->path_offset = off;
	}
	a->type = t;
}

tyg_addr tyg_at_type(tyg_addr a, const tyg_type *t) {
	if (t == NULL) {
		a.type = a.outer = NULL;
		return a;
	}
	if (a.type == t) return a;
	// the type at the start of the current one keeps the path: a record's first field, an
	// array's first element, else the type stands alone
	if (a.type != NULL && a.type->kind == tgT_Array && a.type->elem == t) tg_addr_type(&a, a.type, t, 0);
	else if (a.type != NULL && a.type->kind == tgT_Record) {
		i32 k = 0;
		while (k < a.type->field_count && !(a.type->fields[k].offset == 0 && a.type->fields[k].type == t)) k++;
		if (k < a.type->field_count) tg_addr_type(&a, a.type, t, 0);
		else tg_addr_type(&a, t, t, 0);
	} else tg_addr_type(&a, t, t, 0);
	return a;
}

tyg_addr tyg_at_field(tyg_addr a, const tyg_type *record, int field) {
	if (record == NULL || record->kind != tgT_Record || field < 0 || field >= record->field_count) {
		a.type = a.outer = NULL; // not a field: the access stays untyped
		return a;
	}
	a.offset += record->fields[field].offset;
	tg_addr_type(&a, record, record->fields[field].type, record->fields[field].offset);
	return a;
}

tyg_addr tyg_at_elem(tyg_addr a, const tyg_type *array, int64_t index) {
	if (array == NULL || array->kind != tgT_Array || index < 0 || index >= array->count) {
		a.type = a.outer = NULL;
		return a;
	}
	a.offset += index * array->elem->size;
	tg_addr_type(&a, array, array->elem, index * array->elem->size);
	return a;
}

tyg_addr tyg_at_index(tyg_proc *p, tyg_addr a, const tyg_type *array, tyg_val index) {
	if (!tg_b_ok(p)) return tyg_at_val(tg_dummy(p, tgType_I64), 0);
	if (array == NULL || array->kind != tgT_Array) {
		tg_fail(p, "tyg_at_index: not an array type");
		return tyg_at_val(tg_dummy(p, tgType_I64), 0);
	}
	tgType it = tg_val_check(p, index);
	if (it == tgType_None || !tg_type_is_int(it)) {
		if (it != tgType_None) tg_fail(p, "tyg_at_index: index is not an integer");
		return tyg_at_val(tg_dummy(p, tgType_I64), 0);
	}
	if (it != tgType_I64) index = tg_convop(p, tgOp_Sext, tgType_I64, it, index);
	u32 base = tyg_addr_of(p, a);
	i64 esz = array->elem->size;
	u32 ptr = base;
	if (esz != 0) {
		u32 off = esz == 1 ? index : tg_binop(p, tgOp_Mul, tgType_I64, index, tg_iconst(p, tgType_I64, esz));
		ptr = tg_binop(p, tgOp_Add, tgType_I64, base, off);
		tg_mark_ptr(p, ptr);
	}
	return tyg_at_type(tyg_at_val(ptr, 0), array->elem);
}

TG_INTERNAL bool tg_addr_to_mem(tgProc *p, tyg_addr a, tgMem *out) {
	tgMem m;
	if (a.offset < INT32_MIN || a.offset > INT32_MAX) {
		tg_fail(p, "address offset out of range");
		return false;
	}
	switch (a.kind) {
	case TYG_ADDR_VAL: {
		if (!tg_ptr_check(p, (tyg_val)a.base)) return false;
		u32 base = (u32)a.base;
		i64 off = a.offset;
		tg_fold_address(p, &base, &off);
		m = tg_mem(tgMem_Reg, base, (i32)off);
		break;
	}
	case TYG_ADDR_LOCAL:
		if (a.base < 0 || a.base >= p->locals.count) {
			tg_fail(p, "invalid local");
			return false;
		}
		m = tg_mem(tgMem_Local, (u32)a.base, (i32)a.offset);
		break;
	case TYG_ADDR_SYM:
		if (a.base < 0 || a.base >= p->m->symbols.count) {
			tg_fail(p, "invalid symbol");
			return false;
		}
		tg_alias_take_tls(p->m, (i32)a.base);
		// the C names a thread local like any variable
		if ((p->m->symbols.data[a.base].flags & tgSymbolFlag_TLS) && !tg_is_c_output(p->m)) {
			m = tg_tls_mem(p, a.base);
			m = tg_mem_offset(m, a.offset);
		} else {
			m = tg_mem(tgMem_Sym, (u32)a.base, (i32)a.offset);
		}
		break;
	default:
		tg_fail(p, "invalid address kind");
		return false;
	}
	if (a.align > 0) {
		if (!tg_is_pow2(a.align)) {
			tg_fail(p, "address alignment is not a power of two");
			return false;
		}
		// below 256 bytes the known alignment fits, above it any type is aligned
		if (a.align < 256) m.align = (u8)a.align;
	}
	if (a.type != NULL && tg_is_c_output(p->m)) m.tag = tg_c_tag(p->m, a.outer, a.type, a.path_offset);
	*out = m;
	return true;
}

TG_INTERNAL bool tg_block_check(tgProc *p, tyg_block b) {
	if (b < 0 || b >= p->blocks.count) {
		tg_fail(p, "invalid block");
		return false;
	}
	return true;
}

// A condition as the IR's branches and selects take it: a byte that is 0 or not.
TG_INTERNAL u32 tg_cond_bool(tgProc *p, u32 cond) {
	tgType t = p->vregs.data[cond];
	if (t == tgType_I8) return cond;
	if (tg_type_is_float(t)) return tg_cmp(p, tgCond_FNE, t, cond, tg_fconst(p, t, 0.0));
	return tg_cmp(p, tgCond_NE, t, cond, tg_iconst(p, t, 0));
}

// The frame or symbol memory that the pointer v is the address of, when v comes from a
// Lea in the current or the entry block, like the parameters' addresses.
TG_INTERNAL bool tg_val_addr_mem(tgProc *p, u32 v, tgMem *out) {
	tgBlock *look[2];
	i32 k;
	look[0] = p->curr;
	look[1] = p->blocks.count > 0 ? p->blocks.data[0] : NULL;
	for (k = 0; k < 2; k++) {
		tgBlock *b = look[k];
		isize i;
		if (b == NULL || (k == 1 && b == look[0])) continue;
		for (i = b->instrs.count-1; i >= 0; i--) {
			tgInstr const *in = &b->instrs.data[i];
			if (in->dst == v && in->op == tgOp_Lea && (in->mem.kind == tgMem_Local || in->mem.kind == tgMem_Sym)) {
				*out = in->mem;
				return true;
			}
		}
	}
	return false;
}

// The local an incoming parameter's pointer is stored in, when v is that pointer loaded in the
// entry block, like the address of an aggregate the caller passes by pointer to a copy.
TG_INTERNAL bool tg_val_param_ptr_local(tgProc *p, u32 v, i32 *out) {
	tgBlock *b = p->blocks.count > 0 ? p->blocks.data[0] : NULL;
	if (b == NULL) return false;
	for (isize i = 0; i < b->instrs.count; i++) {
		tgInstr const *in = &b->instrs.data[i];
		if (in->dst != v || in->op != tgOp_Load || in->mem.kind != tgMem_Local || in->mem.offset != 0) continue;
		for (isize k = 0; k < p->params_in.count; k++) {
			tgMem const *d = &p->params_in.data[k].dst;
			if (d->kind == tgMem_Local && d->base == in->mem.base && d->offset == 0 && p->params_in.data[k].size == 8) {
				*out = (i32)in->mem.base;
				return true;
			}
		}
		return false;
	}
	return false;
}

////////////////////////////////////////////////////////////////
// Procedures
////////////////////////////////////////////////////////////////

// Starts building a procedure.
tyg_proc *tyg_proc_begin(tyg_module *m, tyg_sym sym, const tyg_sig *sig) {
	tgProc *p;
	char const *reason = NULL;
	tgBlock *entry;
	i32 i;
	if (m == NULL) return NULL;
	if (m->proc != NULL) {
		tg_set_error(m, "tyg_proc_begin: a procedure is already being built");
		return NULL;
	}
	if (sig == NULL || sig->m != m || sym < 0 || sym >= m->symbols.count) {
		tg_set_error(m, "tyg_proc_begin: invalid symbol or signature");
		return NULL;
	}
	if (!tg_c_check_not_declared(m, sym, "tyg_proc_begin")) return NULL;
	tg_arena_reset(&m->proc_arena);

	p = tg_alloc_item(&m->proc_arena, tgProc);
	p->m = m;
	p->sig = sig;
	p->sym = sym;
	p->name = m->symbols.data[sym].name;
	p->vregs.arena = tg_proc_arena(p);
	p->vinfo.arena = tg_proc_arena(p);
	p->blocks.arena = tg_proc_arena(p);
	p->order.arena = tg_proc_arena(p);
	p->switches.arena = tg_proc_arena(p);
	p->structs.arena = tg_proc_arena(p);
	p->s_open.arena = tg_proc_arena(p);
	p->sw_values.arena = tg_proc_arena(p);
	p->sw_targets.arena = tg_proc_arena(p);
	p->sw_bodies.arena = tg_proc_arena(p);
	p->locals.arena = tg_proc_arena(p);
	p->calls.arena = tg_proc_arena(p);
	p->params_in.arena = tg_proc_arena(p);
	p->param_vals.arena = tg_proc_arena(p);
	p->debug_vars.arena = tg_proc_arena(p);
	p->debug_scope_parent.arena = tg_proc_arena(p);
	p->inline_sites.arena = tg_proc_arena(p);
	p->c_va_types.arena = tg_proc_arena(p);
	tg_array_reserve(&p->vregs, 256);
	tg_array_add(&p->vregs, tgType_None); // vreg 0 is invalid
	{
		tgVregInfo none = {0, ~0ull, false, false, 0, 0, 0, 0};
		tg_array_add(&p->vinfo, none);
	}
	tg_array_add(&p->debug_scope_parent, -1);
	p->file_id = -1;
	p->sret_local = -1;
	p->va_save_local = -1;
	m->proc = p;

	entry = tg_new_block(p);
	tg_start_block(p, entry, true);

	if (m->symbols.data[sym].section != tgSection_Undef || m->symbols.data[sym].alias_of != 0 || m->symbols.data[sym].common_align != 0) {
		tg_fail(p, "the symbol is already defined");
	}
	if (m->target.output == TYG_OUTPUT_C) {
		// the C compiler receives the parameters: p->abi stays NULL, and each parameter is
		// a tgOp_Param, its value or for an aggregate or a long double a pointer to it
		if ((sig->flags & TYG_SIG_VARIADIC) && sig->count == 0) tg_fail(p, "C output: a variadic signature needs a named parameter");
		for (i = 0; i < sig->count; i++) {
			tgType st = tg_t_scalar(sig->params[i]);
			tgInstr in = tg_instr_t(tgOp_Param, st != tgType_None ? st : tgType_I64);
			in.dst = tg_new_vreg(p, in.type);
			in.imm = i;
			tg_emit(p, in);
			if (st == tgType_None || sig->params[i]->kind == tgT_Ptr) tg_mark_ptr(p, in.dst);
			tg_array_add(&p->param_vals, in.dst);
		}
		return p;
	}
	p->abi = tg_sig_abi((tyg_sig *)sig, &reason);
	if (p->abi == NULL) {
		tg_fail(p, reason ? reason : "abi");
	}
	if (p->fail_reason == NULL) {
		tg_begin_params(p);
		for (i = 0; i < sig->count && i < p->param_vals.count; i++) {
			if (tg_t_scalar(sig->params[i]) == tgType_None || sig->params[i]->kind == tgT_Ptr) {
				tg_mark_ptr(p, p->param_vals.data[i]);
			}
		}
	} else {
		for (i = 0; i < sig->count; i++) {
			tgType st = tg_t_scalar(sig->params[i]);
			u32 dv = tg_dummy(p, st);
			if (st == tgType_None || sig->params[i]->kind == tgT_Ptr) tg_mark_ptr(p, dv);
			tg_array_add(&p->param_vals, dv);
		}
	}
	return p;
}

// Discards the procedure being built.
TG_INTERNAL void tg_proc_discard(tgModule *m) {
	tg_arena_reset(&m->proc_arena);
	m->proc = NULL;
}

void tyg_proc_abort(tyg_proc *p) {
	if (p == NULL) return;
	tg_proc_discard(p->m);
}

int tyg_proc_end(tyg_proc *p) {
	tgModule *m;
	tgLowerOut out;
	if (p == NULL) return 1;
	m = p->m;
	if (tg_b_ok(p)) {
		tg_end_proc(p);
	}
	if (p->fail_reason != NULL) {
		tg_set_error(m, "%.*s: %s", (int)p->name.len, p->name.text, p->fail_reason);
		tg_proc_discard(m);
		return 1;
	}
	if (m->target.output == TYG_OUTPUT_C) {
		// the builder's IR as a C function, without the passes; on failure the symbol stays
		// undefined and m->c_procs unchanged
		tgSymbol *s = &m->symbols.data[p->sym];
		u16 flags = s->flags;
		TG_CHECK_IR_AFTER(p, "the builder");
		s->section = p->code_section != 0 ? p->code_section : tgSection_Text;
		s->flags |= tgSymbolFlag_Func;
		TG_STAGE(p->m, "tinygen: C procedure");
		bool written = tg_c_proc(p);
		TG_STAGE_END(p->m);
		if (!written) {
			s->section = tgSection_Undef;
			s->flags = flags;
			tg_set_error(m, "%.*s: %s", (int)p->name.len, p->name.text, p->fail_reason);
			tg_proc_discard(m);
			return 1;
		}
		// Only accepted bodies contribute prototypes, in the order the calls were built.
		tg_c_sym_sig_set(m, p->sym, p->sig, true);
		for (isize i = 0; i < p->calls.count; i++) {
			tgCall const *call = &p->calls.data[i];
			if (call->target_sym >= 0) tg_c_sym_sig_set(m, call->target_sym, call->c->sig, false);
		}
		tg_proc_discard(m);
		return 0;
	}

	// the procedure counts as defined from here on, and calls to itself see that
	tgSymbol *sym = &m->symbols.data[p->sym];
	tgSection was_section = sym->section;
	u16 was_flags = sym->flags;
	sym->section = tgSection_Text;
	sym->flags |= tgSymbolFlag_Func;

	// the procedure's arena holds the code and its records until they are appended
	memset(&out, 0, sizeof(out));
	out.text.arena = tg_proc_arena(p);
	out.relocs.arena = tg_proc_arena(p);
	out.lines.arena = tg_proc_arena(p);
	out.pending.arena = tg_proc_arena(p);

	// The passes over the IR, in order. Each walks p->order and acts only on vregs with one
	// definition. None adds a block or a local, and none gives a vreg a second definition, so
	// each pass may rely on the builder's single definitions. Each turns what it removes into a
	// Nop, which keeps positions stable. TYG_OPT_FAST skips those that only make the code a little
	// better, which the lowerings handle.
	TG_CHECK_IR_AFTER(p, "the builder");
	bool fast = tg_opt_fast(m);
	// The definitions and uses of each vreg, and what the passes first learn of the locals.
	// Each pass keeps the counts up to date, up to tg_pair_loads, which moves definitions.
	tgVregCounts counts;
	TG_STAGE(p->m, "tinygen: count_vregs");
	tg_count_vregs(p, &counts);
	TG_STAGE_END(p->m);
	bool counted = true;
	// A load of a local that one store sets to a constant becomes that constant. The store
	// stays for tg_cleanup_proc.
	if (!fast) {
		TG_STAGE(p->m, "tinygen: fold_const_locals");
		tg_fold_const_locals(p, &counts);
		TG_STAGE_END(p->m);
		TG_CHECK_IR_AFTER(p, "tg_fold_const_locals");
	}
	// A read of a memcopy's destination reads its source, and a memcopy nothing reads goes.
	// It also rewrites p->params_in and the memory operands of call arguments. Fast mode runs
	// it too, for the struct copies it removes.
	TG_STAGE(p->m, "tinygen: forward_mem_copies");
	tg_forward_mem_copies(p, &counts);
	TG_STAGE_END(p->m);
	TG_CHECK_IR_AFTER(p, "tg_forward_mem_copies");
	if (!fast) {
		// A load that repeats one in its block becomes a Copy of the earlier value, defined in
		// the same block, so that the next pass can drop it.
		TG_STAGE(p->m, "tinygen: reuse_loads");
		tg_reuse_loads(p, &counts);
		TG_STAGE_END(p->m);
		TG_CHECK_IR_AFTER(p, "tg_reuse_loads");
		// Those copies and repeated pure operations go, and their readers read the value itself.
		// Without this pass the copies stay, which the lowerings handle.
		TG_STAGE(p->m, "tinygen: forward_copies");
		tg_forward_copies(p, &counts);
		TG_STAGE_END(p->m);
		TG_CHECK_IR_AFTER(p, "tg_forward_copies");
		// arm64: two narrow loads next to each other become one wide load. The only pass that
		// adds vregs, three per pair, each with one definition, and it moves instructions.
		TG_STAGE(p->m, "tinygen: pair_loads");
		if (tg_pair_loads(p)) {
			tg_vreg_counts_free(&counts);
			counted = false;
		}
		TG_STAGE_END(p->m);
		TG_CHECK_IR_AFTER(p, "tg_pair_loads");
	}
	// Last, since it removes what the passes before leave dead: unused values and loads, and
	// stores to locals that nothing reads or that a later store overwrites.
	TG_STAGE(p->m, "tinygen: cleanup_proc");
	tg_cleanup_proc(p, counted ? &counts : NULL);
	TG_STAGE_END(p->m);
	if (counted) tg_vreg_counts_free(&counts);
	TG_CHECK_IR_AFTER(p, "tg_cleanup_proc");
	// tg_alloc_regs sizes its facts from the final p->vregs.count
	TG_STAGE(p->m, "tinygen: lower");
	if (tg_is_arm64(p->m)) {
		a64_lower_proc(p, &out);
	} else {
		x64_lower_proc(p, &out);
	}
	TG_STAGE_END(p->m);
	if (p->fail_reason != NULL) {
		// the lowering refused the procedure and emitted nothing
		sym->section = was_section;
		sym->flags = was_flags;
		tg_set_error(m, "%.*s: %s", (int)p->name.len, p->name.text, p->fail_reason);
		tg_proc_discard(m);
		return 1;
	}
	out.section = p->code_section != 0 ? p->code_section : tgSection_Text;
	TG_STAGE(p->m, "tinygen: append");
	tg_append_lowered(m, &out);
	TG_STAGE_END(p->m);
	tg_proc_discard(m);
	return 0;
}

// Whether the object format can hold a section of this name and flags (TYG_SECF_*): a
// Mach-O name is "segment,section" or a section name, each part 1 to 16 bytes; thread
// local named sections are ELF only.
TG_INTERNAL bool tg_check_section_name(tgModule *m, const char *section, unsigned flags, char const *what) {
	if (section == NULL || section[0] == 0) {
		tg_set_error(m, "%s: no section name", what);
		return false;
	}
	if (m->target.output == TYG_OUTPUT_C || m->target.os == TYG_OS_LINUX) return true;
	if (flags & TYG_SECF_TLS) {
		tg_set_error(m, "%s: thread local named sections are supported on Linux (ELF) only", what);
		return false;
	}
	if (m->target.os == TYG_OS_DARWIN) {
		char const *comma = strchr(section, ',');
		usize seg = comma ? (usize)(comma - section) : 0;
		usize sect = comma ? strlen(comma + 1) : strlen(section);
		if ((comma && (seg == 0 || seg > 16 || strchr(comma + 1, ',') != NULL)) || sect == 0 || sect > 16) {
			tg_set_error(m, "%s: the Mach-O section name %s is not \"segment,section\" or \"section\" with parts of 1 to 16 bytes", what, section);
			return false;
		}
		// dyld reads these as arrays in the file, so they cannot be zero fill: offset 0 would overlap the headers
		char const *name = comma ? comma + 1 : section;
		if ((flags & TYG_SECF_ZERO) && (strcmp(name, "__mod_init_func") == 0 || strcmp(name, "__mod_term_func") == 0)) {
			tg_set_error(m, "%s: the Mach-O section %s holds pointers to read, so it cannot be zero fill (TYG_SECF_ZERO)", what, section);
			return false;
		}
	}
	return true;
}

int tyg_proc_section(tyg_proc *p, const char *section) {
	if (p == NULL) return 1;
	tgModule *m = p->m;
	if (!tg_check_section_name(m, section, TYG_SECF_EXEC, "tyg_proc_section")) return 1;
	isize i = tg_named_section_get(m, section, TYG_SECF_EXEC, "tyg_proc_section");
	if (i < 0) return 1;
	p->code_section = (u8)(tgSection_COUNT + i);
	return 0;
}

tyg_local tyg_local_new(tyg_proc *p, int64_t size, int64_t align) {
	if (!tg_b_ok(p)) return p ? (tyg_local)tg_add_local_raw(p, 1, 1) : 0;
	if (size < 0 || (align != 0 && !tg_is_pow2(align))) {
		tg_fail(p, "tyg_local_new: bad size or alignment");
		return (tyg_local)tg_add_local_raw(p, 1, 1);
	}
	return (tyg_local)tg_add_local_raw(p, size, align);
}

tyg_local tyg_local_typed(tyg_proc *p, const tyg_type *t, int64_t align) {
	i32 l;
	if (!tg_b_ok(p)) return p ? (tyg_local)tg_add_local_raw(p, 1, 1) : 0;
	if (t == NULL || t->kind == tgT_Void || t->size < 0 || align < 0 || (align != 0 && !tg_is_pow2(align))) {
		tg_fail(p, "tyg_local_typed: a non-void type, and an alignment of 0 or a power of two");
		return (tyg_local)tg_add_local_raw(p, 1, 1);
	}
	l = tg_add_local_raw(p, t->size, tg_max(t->align, align));
	p->locals.data[l].type = t;
	return (tyg_local)l;
}

void tyg_local_set_aliasing(tyg_proc *p, tyg_local l, unsigned guarantee) {
	if (!tg_b_ok(p)) return;
	if (l < 0 || l >= p->locals.count || (guarantee != TYG_LOCAL_IMMUTABLE && guarantee != TYG_LOCAL_CALL_BORROWED)) {
		tg_fail(p, "tyg_local_set_aliasing: invalid local or guarantee");
		return;
	}
	p->locals.data[l].aliasing = (u8)guarantee;
	p->has_local_aliasing = true;
}

tyg_val tyg_param(tyg_proc *p, int index) {
	if (p == NULL) return 0;
	tg_b_ok(p);
	if (index < 0 || index >= p->param_vals.count) {
		tg_fail(p, "tyg_param: no such parameter");
		return tg_dummy(p, tgType_I64);
	}
	return p->param_vals.data[index];
}

tyg_block tyg_block_new(tyg_proc *p) {
	if (p == NULL) return 0;
	tg_b_ok(p);
	return tg_new_block(p)->index;
}

void tyg_block_set(tyg_proc *p, tyg_block b) {
	tgBlock *blk;
	if (!tg_b_ok(p)) return;
	if (!tg_block_check(p, b)) return;
	blk = p->blocks.data[b];
	if (blk == p->curr) return;
	if (blk->placed) {
		// back to a block started before: it goes on where it stopped
		if (tg_block_terminated(blk)) {
			tg_fail(p, "tyg_block_set: the block is already terminated");
			return;
		}
		p->curr = blk;
		return;
	}
	tg_start_block(p, blk, true);
}

tyg_block tyg_block_current(tyg_proc *p) {
	if (p == NULL || p->curr == NULL) return 0;
	return p->curr->index;
}

int tyg_block_terminated(tyg_proc *p) {
	if (p == NULL) return 1;
	return tg_curr_terminated(p) ? 1 : 0;
}

////////////////////////////////////////////////////////////////
// Values
////////////////////////////////////////////////////////////////

tyg_val tyg_iconst(tyg_proc *p, tyg_scalar type, int64_t value) {
	tgType t = tg_scalar_of(type);
	if (!tg_b_ok(p)) return tg_dummy(p, t);
	if (!tg_type_is_int(t)) {
		tg_fail(p, "tyg_iconst: not an integer type");
		return tg_dummy(p, t);
	}
	return tg_iconst(p, t, tg_fold_norm(t, value));
}

tyg_val tyg_fconst(tyg_proc *p, tyg_scalar type, double value) {
	tgType t = tg_scalar_of(type);
	if (!tg_b_ok(p)) return tg_dummy(p, t);
	if (!tg_type_is_float(t)) {
		tg_fail(p, "tyg_fconst: not a float type");
		return tg_dummy(p, t);
	}
	return tg_fconst(p, t, value);
}

tyg_val tyg_addr_of(tyg_proc *p, tyg_addr a) {
	tgMem m;
	u32 v;
	if (!tg_b_ok(p)) { v = tg_dummy(p, tgType_I64); tg_mark_ptr(p, v); return v; }
	if (!tg_addr_to_mem(p, a, &m)) { v = tg_dummy(p, tgType_I64); tg_mark_ptr(p, v); return v; }
	v = tg_lea_mem(p, m);
	tg_mark_ptr(p, v);
	return v;
}

tyg_scalar tyg_val_type(tyg_proc *p, tyg_val v) {
	if (p == NULL || v == 0 || (isize)v >= p->vregs.count) return TYG_VOID;
	if (p->vregs.data[v] == tgType_I64 && tg_is_ptr_vreg(p, v)) return TYG_PTR;
	return tg_public_scalar(p->vregs.data[v]);
}

tyg_val tyg_null(tyg_proc *p) {
	u32 v;
	if (!tg_b_ok(p)) { v = tg_dummy(p, tgType_I64); tg_mark_ptr(p, v); return v; }
	v = tg_iconst(p, tgType_I64, 0);
	tg_mark_ptr(p, v);
	return v;
}

tyg_val tyg_ptr_add(tyg_proc *p, tyg_val ptr, tyg_val offset) {
	u32 v;
	tgType ot;
	if (!tg_b_ok(p)) { v = tg_dummy(p, tgType_I64); tg_mark_ptr(p, v); return v; }
	if (!tg_ptr_check(p, ptr)) { v = tg_dummy(p, tgType_I64); tg_mark_ptr(p, v); return v; }
	ot = tg_val_check(p, offset);
	if (ot == tgType_None || !tg_type_is_int(ot) || tg_is_ptr_vreg(p, offset)) {
		if (ot != tgType_None) tg_fail(p, "tyg_ptr_add: offset must be an integer");
		v = tg_dummy(p, tgType_I64); tg_mark_ptr(p, v); return v;
	}
	if (ot != tgType_I64) offset = tg_convop(p, tgOp_Sext, tgType_I64, ot, offset);
	v = tg_binop(p, tgOp_Add, tgType_I64, ptr, offset);
	tg_mark_ptr(p, v);
	return v;
}

tyg_val tyg_ptr_diff(tyg_proc *p, tyg_val a, tyg_val b) {
	if (!tg_b_ok(p)) return tg_dummy(p, tgType_I64);
	if (!tg_ptr_check(p, a) || !tg_ptr_check(p, b)) return tg_dummy(p, tgType_I64);
	return tg_binop(p, tgOp_Sub, tgType_I64, a, b);
}

////////////////////////////////////////////////////////////////
// Memory
////////////////////////////////////////////////////////////////

TG_INTERNAL tyg_val tg_load_public(tyg_proc *p, tyg_scalar type, tyg_addr a, bool is_volatile) {
	tgType t = tg_scalar_of(type);
	tgMem m;
	u32 v;
	if (!tg_b_ok(p)) { v = tg_dummy(p, t); if (type == TYG_PTR) tg_mark_ptr(p, v); return v; }
	if (t == tgType_None) {
		tg_fail(p, "tyg_load: void type");
		return tg_dummy(p, t);
	}
	if (!tg_addr_to_mem(p, a, &m)) { v = tg_dummy(p, t); if (type == TYG_PTR) tg_mark_ptr(p, v); return v; }
	if (is_volatile) {
		tgInstr i = tg_instr_t(tgOp_Load, t);
		i.dst = tg_new_vreg(p, t);
		i.mem = m;
		i.flags = tgInstrFlag_Volatile;
		tg_emit(p, i);
		v = i.dst;
	} else {
		v = tg_load(p, t, m);
	}
	if (type == TYG_PTR) tg_mark_ptr(p, v);
	return v;
}

tyg_val tyg_load(tyg_proc *p, tyg_scalar type, tyg_addr a) {
	return tg_load_public(p, type, a, false);
}

tyg_val tyg_load_volatile(tyg_proc *p, tyg_scalar type, tyg_addr a) {
	return tg_load_public(p, type, a, true);
}

TG_INTERNAL void tg_store_public(tyg_proc *p, tyg_addr a, tyg_val v, bool is_volatile) {
	tgType t;
	tgMem m;
	tgInstr i;
	if (!tg_b_ok(p)) return;
	t = tg_val_check(p, v);
	if (t == tgType_None) return;
	if (!tg_addr_to_mem(p, a, &m)) return;
	i = tg_instr_t(tgOp_Store, t);
	i.a = v;
	i.mem = m;
	if (is_volatile) i.flags = tgInstrFlag_Volatile;
	tg_emit(p, i);
}

void tyg_store(tyg_proc *p, tyg_addr a, tyg_val v) {
	tg_store_public(p, a, v, false);
}

void tyg_store_volatile(tyg_proc *p, tyg_addr a, tyg_val v) {
	tg_store_public(p, a, v, true);
}

void tyg_copy(tyg_proc *p, tyg_addr dst, tyg_addr src, int64_t size) {
	tgMem d, s;
	if (!tg_b_ok(p)) return;
	if (size < 0) { tg_fail(p, "tyg_copy: negative size"); return; }
	if (!tg_addr_to_mem(p, dst, &d) || !tg_addr_to_mem(p, src, &s)) return;
	tg_memcopy(p, d, s, size);
}

void tyg_move(tyg_proc *p, tyg_addr dst, tyg_addr src, int64_t size) {
	tgMem d, s;
	if (!tg_b_ok(p)) return;
	if (size < 0) { tg_fail(p, "tyg_move: negative size"); return; }
	if (!tg_addr_to_mem(p, dst, &d) || !tg_addr_to_mem(p, src, &s)) return;
	tg_memmove(p, d, s, size);
}

void tyg_zero(tyg_proc *p, tyg_addr dst, int64_t size) {
	tgMem d;
	if (!tg_b_ok(p)) return;
	if (size < 0) { tg_fail(p, "tyg_zero: negative size"); return; }
	if (!tg_addr_to_mem(p, dst, &d)) return;
	tg_memzero(p, d, size);
}

// A size for the dynamic memory operations: a 64-bit integer.
TG_INTERNAL u32 tg_size_i64(tgProc *p, u32 v) {
	tgType t = tg_val_check(p, v);
	if (t == tgType_I64 || t == tgType_None) return v;
	if (!tg_type_is_int(t)) {
		tg_fail(p, "a size is not an integer");
		return v;
	}
	return tg_convop(p, tgOp_Zext, tgType_I64, t, v);
}

TG_INTERNAL void tg_mem_dyn(tgProc *p, tgOp op, u32 dst, u32 src, u32 size) {
	tgInstr i;
	if (!tg_ptr_check(p, dst) || !tg_ptr_check(p, src)) return;
	size = tg_size_i64(p, size);
	if (p->fail_reason) return;
	i = tg_instr(op);
	i.a = dst;
	i.b = src;
	i.c = size;
	tg_emit(p, i);
}

void tyg_copy_dyn(tyg_proc *p, tyg_val dst, tyg_val src, tyg_val size) {
	if (!tg_b_ok(p)) return;
	tg_mem_dyn(p, tgOp_MemCopyDyn, dst, src, size);
}

void tyg_move_dyn(tyg_proc *p, tyg_val dst, tyg_val src, tyg_val size) {
	if (!tg_b_ok(p)) return;
	tg_mem_dyn(p, tgOp_MemMoveDyn, dst, src, size);
}

void tyg_set_dyn(tyg_proc *p, tyg_val dst, tyg_val byte, tyg_val size) {
	tgType bt;
	tgInstr i;
	if (!tg_b_ok(p)) return;
	if (!tg_ptr_check(p, dst)) return;
	bt = tg_val_check(p, byte);
	if (bt == tgType_None) return;
	if (!tg_type_is_int(bt)) {
		tg_fail(p, "tyg_set_dyn: the byte is not an integer");
		return;
	}
	if (bt != tgType_I8) byte = tg_convop(p, tgOp_Trunc, tgType_I8, bt, byte);
	size = tg_size_i64(p, size);
	if (p->fail_reason) return;
	i = tg_instr(tgOp_MemSetDyn);
	i.a = dst;
	i.b = byte;
	i.c = size;
	tg_emit(p, i);
}

tyg_val tyg_alloca(tyg_proc *p, tyg_val size, int64_t align) {
	tgInstr i;
	if (!tg_b_ok(p)) return tg_dummy(p, tgType_I64);
	if (align < 0 || (align != 0 && !tg_is_pow2(align)) || align > 4096) {
		tg_fail(p, "tyg_alloca: bad alignment");
		return tg_dummy(p, tgType_I64);
	}
	size = tg_size_i64(p, size);
	if (p->fail_reason) return tg_dummy(p, tgType_I64);
	i = tg_instr_t(tgOp_Alloca, tgType_I64);
	i.a = size;
	i.imm = tg_max(align, (i64)16);
	i.dst = tg_new_vreg(p, tgType_I64);
	tg_emit(p, i);
	tg_mark_ptr(p, i.dst);
	return i.dst;
}

////////////////////////////////////////////////////////////////
// Arithmetic
////////////////////////////////////////////////////////////////

tyg_val tyg_bin(tyg_proc *p, tyg_binop op, tyg_val a, tyg_val b) {
	tgType ta, tb;
	tgOp iop = tgOp_Nop;
	bool is_float = false;
	if (!tg_b_ok(p)) return tg_dummy(p, p && a && (isize)a < p->vregs.count ? p->vregs.data[a] : tgType_I64);
	ta = tg_val_check(p, a);
	tb = tg_val_check(p, b);
	if (ta == tgType_None || tb == tgType_None) return tg_dummy(p, ta);
	switch (op) {
	case TYG_ADD:  iop = tgOp_Add;  break;
	case TYG_SUB:  iop = tgOp_Sub;  break;
	case TYG_MUL:  iop = tgOp_Mul;  break;
	case TYG_SDIV: iop = tgOp_SDiv; break;
	case TYG_UDIV: iop = tgOp_UDiv; break;
	case TYG_SREM: iop = tgOp_SRem; break;
	case TYG_UREM: iop = tgOp_URem; break;
	case TYG_AND:  iop = tgOp_And;  break;
	case TYG_OR:   iop = tgOp_Or;   break;
	case TYG_XOR:  iop = tgOp_Xor;  break;
	case TYG_SHL:  iop = tgOp_Shl;  break;
	case TYG_LSHR: iop = tgOp_LShr; break;
	case TYG_ASHR: iop = tgOp_AShr; break;
	case TYG_FADD: iop = tgOp_FAdd; is_float = true; break;
	case TYG_FSUB: iop = tgOp_FSub; is_float = true; break;
	case TYG_FMUL: iop = tgOp_FMul; is_float = true; break;
	case TYG_FDIV: iop = tgOp_FDiv; is_float = true; break;
	default:
		tg_fail(p, "tyg_bin: invalid operation");
		return tg_dummy(p, ta);
	}
	if (ta != tb || (is_float ? !tg_type_is_float(ta) : !tg_type_is_int(ta))) {
		tg_fail(p, "tyg_bin: operand types");
		return tg_dummy(p, ta);
	}
	if ((iop == tgOp_Shl || iop == tgOp_LShr || iop == tgOp_AShr) && tg_type_size(ta) < 4) {
		// the count is taken modulo the bit width; x86 masks it to 5 bits for narrow values
		b = tg_binop(p, tgOp_And, ta, b, tg_iconst(p, ta, 8*tg_type_size(ta) - 1));
	}
	return tg_binop(p, iop, ta, a, b);
}

tyg_val tyg_bin_ovf(tyg_proc *p, tyg_ovfop op, tyg_val a, tyg_val b, tyg_val *overflow) {
	tgType ta, tb;
	u32 ovf = 0, r;
	if (!tg_b_ok(p) || overflow == NULL) {
		tgType t = p && a && (isize)a < p->vregs.count ? p->vregs.data[a] : tgType_I64;
		if (p && overflow == NULL) tg_fail(p, "tyg_bin_ovf: no overflow result");
		if (overflow) *overflow = tg_dummy(p, tgType_I8);
		return tg_dummy(p, t);
	}
	ta = tg_val_check(p, a);
	tb = tg_val_check(p, b);
	if (ta == tgType_None || tb == tgType_None) {
		*overflow = tg_dummy(p, tgType_I8);
		return tg_dummy(p, ta);
	}
	if ((int)op < (int)TYG_SADD_OVF || (int)op > (int)TYG_UMUL_OVF) {
		tg_fail(p, "tyg_bin_ovf: invalid operation");
		*overflow = tg_dummy(p, tgType_I8);
		return tg_dummy(p, ta);
	}
	if (ta != tb || !tg_type_is_int(ta)) {
		tg_fail(p, "tyg_bin_ovf: operand types");
		*overflow = tg_dummy(p, tgType_I8);
		return tg_dummy(p, ta);
	}
	// tyg_ovfop pairs a signed and an unsigned op for add, sub and mul
	r = tg_ovfop(p, op <= TYG_UADD_OVF ? tgOp_Add : op <= TYG_USUB_OVF ? tgOp_Sub : tgOp_Mul,
	             (op - TYG_SADD_OVF) % 2 == 0, ta, a, b, &ovf);
	*overflow = ovf;
	return r;
}

tyg_val tyg_un(tyg_proc *p, tyg_unop op, tyg_val a) {
	tgType t;
	if (!tg_b_ok(p)) return tg_dummy(p, tgType_I64);
	t = tg_val_check(p, a);
	if (t == tgType_None) return tg_dummy(p, t);
	switch (op) {
	case TYG_NEG:
	case TYG_NOT:
		if (!tg_type_is_int(t)) break;
		return tg_unop(p, op == TYG_NEG ? tgOp_Neg : tgOp_Not, t, a);
	case TYG_FNEG:
		if (!tg_type_is_float(t)) break;
		return tg_unop(p, tgOp_FNeg, t, a);
	}
	tg_fail(p, "tyg_un: operand type");
	return tg_dummy(p, t);
}

tyg_val tyg_cmp(tyg_proc *p, tyg_cond c, tyg_val a, tyg_val b) {
	tgType ta, tb;
	bool fc;
	if (!tg_b_ok(p)) return tg_dummy(p, tgType_I8);
	ta = tg_val_check(p, a);
	tb = tg_val_check(p, b);
	if (ta == tgType_None || tb == tgType_None) return tg_dummy(p, tgType_I8);
	if ((int)c < (int)TYG_EQ || (int)c > (int)TYG_FGE) {
		tg_fail(p, "tyg_cmp: invalid condition");
		return tg_dummy(p, tgType_I8);
	}
	fc = c >= TYG_FEQ;
	if (ta != tb || (fc ? !tg_type_is_float(ta) : !tg_type_is_int(ta))) {
		tg_fail(p, "tyg_cmp: operand types");
		return tg_dummy(p, tgType_I8);
	}
	// tyg_cond and tgCond list the conditions in the same order
	return tg_cmp(p, (tgCond)(tgCond_EQ + (c - TYG_EQ)), ta, a, b);
}

tyg_val tyg_convert(tyg_proc *p, tyg_conv op, tyg_scalar to, tyg_val a) {
	tgType dst = tg_scalar_of(to);
	tgType src;
	tgOp iop = tgOp_Nop;
	bool ok = false;
	if (!tg_b_ok(p)) return tg_dummy(p, dst);
	src = tg_val_check(p, a);
	if (src == tgType_None || dst == tgType_None) {
		tg_fail(p, "tyg_convert: void type");
		return tg_dummy(p, dst);
	}
	switch (op) {
	case TYG_ZEXT:
	case TYG_SEXT:
		ok = tg_type_is_int(src) && tg_type_is_int(dst) && tg_type_size(dst) >= tg_type_size(src);
		iop = op == TYG_ZEXT ? tgOp_Zext : tgOp_Sext;
		break;
	case TYG_TRUNC:
		ok = tg_type_is_int(src) && tg_type_is_int(dst) && tg_type_size(dst) <= tg_type_size(src);
		iop = tgOp_Trunc;
		break;
	case TYG_SITOF:
	case TYG_UITOF:
		ok = tg_type_is_int(src) && tg_type_is_float(dst);
		iop = op == TYG_SITOF ? tgOp_SIToF : tgOp_UIToF;
		break;
	case TYG_FTOSI:
	case TYG_FTOUI:
		ok = tg_type_is_float(src) && tg_type_is_int(dst);
		iop = op == TYG_FTOSI ? tgOp_FToSI : tgOp_FToUI;
		break;
	case TYG_FEXT:
		ok = src == tgType_F32 && dst == tgType_F64;
		iop = tgOp_FExt;
		break;
	case TYG_FTRUNC:
		ok = src == tgType_F64 && dst == tgType_F32;
		iop = tgOp_FTrunc;
		break;
	case TYG_BITCAST:
		ok = tg_type_size(src) == tg_type_size(dst) && !tg_is_ptr_vreg(p, a) && to != TYG_PTR;
		iop = tgOp_Bitcast;
		break;
	case TYG_PTRTOINT:
		if (!tg_is_ptr_vreg(p, a) || to == TYG_PTR || !tg_type_is_int(dst)) {
			tg_fail(p, "tyg_convert: TYG_PTRTOINT requires a TYG_PTR operand and integer result");
			return tg_dummy(p, dst);
		}
		if (dst == tgType_I64) {
			tgInstr cp = tg_instr_t(tgOp_Copy, tgType_I64);
			cp.dst = tg_new_vreg(p, tgType_I64);
			cp.a = a;
			tg_emit(p, cp);
			return cp.dst;
		}
		return tg_convop(p, tgOp_Trunc, dst, tgType_I64, a);
	case TYG_INTTOPTR:
		if (tg_is_ptr_vreg(p, a) || !tg_type_is_int(src) || to != TYG_PTR) {
			tg_fail(p, "tyg_convert: TYG_INTTOPTR requires an integer operand and TYG_PTR result");
			u32 dv = tg_dummy(p, tgType_I64); tg_mark_ptr(p, dv); return dv;
		}
		{
			u32 r;
			if (src == tgType_I64) {
				tgInstr cp = tg_instr_t(tgOp_Copy, tgType_I64);
				cp.dst = tg_new_vreg(p, tgType_I64);
				cp.a = a;
				tg_emit(p, cp);
				r = cp.dst;
			} else {
				r = tg_convop(p, tgOp_Zext, tgType_I64, src, a);
			}
			tg_mark_ptr(p, r);
			return r;
		}
	}
	if (!ok) {
		tg_fail(p, "tyg_convert: operand types");
		return tg_dummy(p, dst);
	}
	if (src == dst && (iop == tgOp_Zext || iop == tgOp_Sext || iop == tgOp_Trunc || iop == tgOp_Bitcast)) {
		return a;
	}
	return tg_convop(p, iop, dst, src, a);
}

tyg_val tyg_select(tyg_proc *p, tyg_val cond, tyg_val a, tyg_val b) {
	tgType tc, ta, tb;
	if (!tg_b_ok(p)) return tg_dummy(p, tgType_I64);
	tc = tg_val_check(p, cond);
	ta = tg_val_check(p, a);
	tb = tg_val_check(p, b);
	if (tc == tgType_None || ta == tgType_None || tb == tgType_None) return tg_dummy(p, ta);
	if (ta != tb || tg_is_ptr_vreg(p, a) != tg_is_ptr_vreg(p, b)) {
		tg_fail(p, "tyg_select: operand types");
		return tg_dummy(p, ta);
	}
	{
		u32 r = tg_select(p, ta, tg_cond_bool(p, cond), a, b);
		if (tg_is_ptr_vreg(p, a)) tg_mark_ptr(p, r);
		return r;
	}
}

////////////////////////////////////////////////////////////////
// long double
//
// x86-64 SysV computes on the x87 unit with tgOp_X87, whose operands are pointers to the
// values in memory. On arm64 macOS and Windows x64 long double is a double: the calls load,
// compute and store doubles. The C output takes the tgOp_X87 form on every target, which it
// prints as the C compiler's long double; on arm64 Linux that is binary128, whose 16 bytes
// aligned to 16 tyg_type_scalar already gives.
////////////////////////////////////////////////////////////////

// Whether the builder may go on with a long double operation.
TG_INTERNAL bool tg_ld_ok(tgProc *p) {
	if (!tg_b_ok(p)) return false;
	if (!tg_is_c_output(p->m) && !tg_ld_supported(p->m)) {
		tg_fail(p, TG_LD_UNSUPPORTED);
		return false;
	}
	return true;
}

// Whether long double is a double the operations load and store as such.
TG_INTERNAL bool tg_ld_is_f64(tgModule const *m) {
	return !tg_is_c_output(m) && (tg_is_arm64(m) || tg_is_win64(m));
}

TG_INTERNAL u32 tg_x87(tgProc *p, tgX87Op op, tgType type, tgType dst_type, u32 a, u32 b, u32 c, i64 imm) {
	tgInstr i = tg_instr_t(tgOp_X87, type);
	i.aux = op;
	i.a = a;
	i.b = b;
	i.c = c;
	i.imm = imm;
	if (dst_type != tgType_None) i.dst = tg_new_vreg(p, dst_type);
	tg_emit(p, i);
	if (op == tgX87_Cmp) tg_note_umax(p, i.dst, 1);
	return i.dst;
}

void tyg_ld_bin(tyg_proc *p, tyg_binop op, tyg_addr dst, tyg_addr a, tyg_addr b) {
	tgMem md, ma, mb;
	tgX87Op xop;
	tgOp fop;
	if (!tg_ld_ok(p)) return;
	if (!tg_addr_to_mem(p, dst, &md) || !tg_addr_to_mem(p, a, &ma) || !tg_addr_to_mem(p, b, &mb)) return;
	switch (op) {
	case TYG_FADD: xop = tgX87_Add; fop = tgOp_FAdd; break;
	case TYG_FSUB: xop = tgX87_Sub; fop = tgOp_FSub; break;
	case TYG_FMUL: xop = tgX87_Mul; fop = tgOp_FMul; break;
	case TYG_FDIV: xop = tgX87_Div; fop = tgOp_FDiv; break;
	default:
		tg_fail(p, "tyg_ld_bin: invalid operation");
		return;
	}
	if (tg_ld_is_f64(p->m)) {
		u32 x = tg_load(p, tgType_F64, ma);
		u32 y = tg_load(p, tgType_F64, mb);
		tg_store(p, tgType_F64, md, tg_binop(p, fop, tgType_F64, x, y));
		return;
	}
	tg_x87(p, xop, tgType_None, tgType_None, tg_lea_mem(p, md), tg_lea_mem(p, ma), tg_lea_mem(p, mb), 0);
}

void tyg_ld_neg(tyg_proc *p, tyg_addr dst, tyg_addr a) {
	tgMem md, ma;
	if (!tg_ld_ok(p)) return;
	if (!tg_addr_to_mem(p, dst, &md) || !tg_addr_to_mem(p, a, &ma)) return;
	if (tg_ld_is_f64(p->m)) {
		tg_store(p, tgType_F64, md, tg_unop(p, tgOp_FNeg, tgType_F64, tg_load(p, tgType_F64, ma)));
		return;
	}
	tg_x87(p, tgX87_Neg, tgType_None, tgType_None, tg_lea_mem(p, md), tg_lea_mem(p, ma), 0, 0);
}

tyg_val tyg_ld_cmp(tyg_proc *p, tyg_cond c, tyg_addr a, tyg_addr b) {
	tgMem ma, mb;
	tgCond cond;
	if (!tg_ld_ok(p)) return tg_dummy(p, tgType_I8);
	if (!tg_addr_to_mem(p, a, &ma) || !tg_addr_to_mem(p, b, &mb)) return tg_dummy(p, tgType_I8);
	if ((int)c < (int)TYG_FEQ || (int)c > (int)TYG_FGE) {
		tg_fail(p, "tyg_ld_cmp: invalid condition");
		return tg_dummy(p, tgType_I8);
	}
	// tyg_cond and tgCond list the conditions in the same order
	cond = (tgCond)(tgCond_EQ + (c - TYG_EQ));
	if (tg_ld_is_f64(p->m)) {
		u32 x = tg_load(p, tgType_F64, ma);
		u32 y = tg_load(p, tgType_F64, mb);
		return tg_cmp(p, cond, tgType_F64, x, y);
	}
	return tg_x87(p, tgX87_Cmp, tgType_None, tgType_I8, 0, tg_lea_mem(p, ma), tg_lea_mem(p, mb), cond);
}

void tyg_ld_from(tyg_proc *p, tyg_conv op, tyg_addr dst, tyg_val a) {
	tgMem md;
	tgType src;
	if (!tg_ld_ok(p)) return;
	if (!tg_addr_to_mem(p, dst, &md)) return;
	src = tg_val_check(p, a);
	if (src == tgType_None) return;
	if ((op == TYG_SITOF || op == TYG_UITOF) ? !tg_type_is_int(src) : (op != TYG_FEXT || !tg_type_is_float(src))) {
		tg_fail(p, "tyg_ld_from: operation or operand type");
		return;
	}
	if (tg_ld_is_f64(p->m)) {
		u32 v = a;
		if (op == TYG_SITOF) v = tg_convop(p, tgOp_SIToF, tgType_F64, src, a);
		else if (op == TYG_UITOF) v = tg_convop(p, tgOp_UIToF, tgType_F64, src, a);
		else if (src == tgType_F32) v = tg_convop(p, tgOp_FExt, tgType_F64, src, a);
		tg_store(p, tgType_F64, md, v);
		return;
	}
	{
		u32 d = tg_lea_mem(p, md);
		if (op == TYG_FEXT) {
			tg_x87(p, tgX87_FromF, src, tgType_None, d, 0, a, 0);
		} else if (op == TYG_UITOF && src == tgType_I64) {
			tg_x87(p, tgX87_FromUI, src, tgType_None, d, 0, a, 0);
		} else if (op == TYG_UITOF) {
			// fits a signed 64-bit int
			tg_x87(p, tgX87_FromSI, tgType_I64, tgType_None, d, 0, tg_convop(p, tgOp_Zext, tgType_I64, src, a), 0);
		} else if (tg_type_size(src) < 4) {
			tg_x87(p, tgX87_FromSI, tgType_I32, tgType_None, d, 0, tg_convop(p, tgOp_Sext, tgType_I32, src, a), 0);
		} else {
			tg_x87(p, tgX87_FromSI, src, tgType_None, d, 0, a, 0);
		}
	}
}

tyg_val tyg_ld_to(tyg_proc *p, tyg_conv op, tyg_scalar to, tyg_addr a) {
	tgType dst = tg_scalar_of(to);
	tgMem ma;
	u32 pa;
	if (!tg_ld_ok(p)) return tg_dummy(p, dst);
	if (!tg_addr_to_mem(p, a, &ma)) return tg_dummy(p, dst);
	if (dst == tgType_None || ((op == TYG_FTOSI || op == TYG_FTOUI) ? !tg_type_is_int(dst) : (op != TYG_FTRUNC || !tg_type_is_float(dst)))) {
		tg_fail(p, "tyg_ld_to: operation or result type");
		return tg_dummy(p, dst);
	}
	if (tg_ld_is_f64(p->m)) {
		u32 v = tg_load(p, tgType_F64, ma);
		if (op == TYG_FTOSI) return tg_convop(p, tgOp_FToSI, dst, tgType_F64, v);
		if (op == TYG_FTOUI) return tg_convop(p, tgOp_FToUI, dst, tgType_F64, v);
		if (dst == tgType_F32) return tg_convop(p, tgOp_FTrunc, dst, tgType_F64, v);
		return v;
	}
	pa = tg_lea_mem(p, ma);
	if (op == TYG_FTRUNC) return tg_x87(p, tgX87_ToF, dst, dst, 0, pa, 0, 0);
	if (op == TYG_FTOUI && dst == tgType_I64) return tg_x87(p, tgX87_ToUI, dst, dst, 0, pa, 0, 0);
	if (dst == tgType_I32 || dst == tgType_I64) {
		// an unsigned 32-bit result is the low half of a signed 64-bit one
		tgType via = op == TYG_FTOUI ? tgType_I64 : dst;
		u32 v = tg_x87(p, tgX87_ToSI, via, via, 0, pa, 0, 0);
		return via == dst ? v : tg_convop(p, tgOp_Trunc, dst, via, v);
	}
	return tg_convop(p, tgOp_Trunc, dst, tgType_I32, tg_x87(p, tgX87_ToSI, tgType_I32, tgType_I32, 0, pa, 0, 0));
}

////////////////////////////////////////////////////////////////
// Control flow
////////////////////////////////////////////////////////////////

void tyg_jump(tyg_proc *p, tyg_block target) {
	if (!tg_b_ok(p)) return;
	if (!tg_block_check(p, target)) return;
	tg_jump(p, p->blocks.data[target]);
}

void tyg_branch(tyg_proc *p, tyg_val cond, tyg_block if_true, tyg_block if_false) {
	if (!tg_b_ok(p)) return;
	if (tg_val_check(p, cond) == tgType_None) return;
	if (!tg_block_check(p, if_true) || !tg_block_check(p, if_false)) return;
	if (tg_curr_terminated(p)) return;
	tg_branch(p, tg_cond_bool(p, cond), p->blocks.data[if_true], p->blocks.data[if_false]);
}

// The last instruction of the current block, flagged as construct s's (kind: 0 the if's branch,
// 1 to fall off, 2 a break, 3 a continue), when it is a branch or jump.
TG_INTERNAL void tg_s_flag(tgProc *p, i32 s, u32 kind) {
	tgBlock *b = p->curr;
	if (b == NULL || b->instrs.count == 0) return;
	tgInstr *in = &b->instrs.data[b->instrs.count - 1];
	if (in->op != tgOp_Jump && in->op != tgOp_Branch) return;
	in->flags |= tgInstrFlag_Struct;
	in->b = (u32)s + 1;
	if (in->op == tgOp_Jump) in->c = kind;
}

// The construct open `depth` levels in of the kind wanted (loop), or -1 failing p.
TG_INTERNAL i32 tg_s_find(tgProc *p, bool loop, int depth, char const *who) {
	for (isize i = p->s_open.count - 1; i >= 0; i--) {
		i32 s = p->s_open.data[i];
		if (p->structs.data[s].loop != (u8)(loop ? 1 : 0)) continue;
		if (depth-- == 0) return s;
	}
	tg_fail(p, who);
	return -1;
}

TG_INTERNAL void tg_if(tgProc *p, tyg_val cond, bool neg) {
	tgStruct st;
	if (!tg_b_ok(p) || tg_val_check(p, cond) == tgType_None) return;
	memset(&st, 0, sizeof(st));
	tgBlock *then_ = tg_new_block(p), *end = tg_new_block(p);
	st.at = p->curr->index;
	st.then_ = then_->index;
	st.else_ = -1;
	st.end = end->index;
	i32 s = (i32)p->structs.count;
	st.broken = tg_curr_terminated(p);   // in unreachable code: no branch to print as the if
	if (!st.broken) {
		u32 c = tg_cond_bool(p, cond);
		i64 k = 0;
		if (tg_known(p, c, &k)) st.known = ((k & 0xff) != 0) != neg ? 2 : 1;
		st.cond = c;
		st.neg = neg;
		if (neg) tg_branch(p, c, end, then_);
		else tg_branch(p, c, then_, end);
		tg_s_flag(p, s, 0);
	}
	tg_array_add(&p->structs, st);
	tg_array_add(&p->s_open, s);
	end->s_end = s + 1;
	tyg_block_set(p, then_->index);
}

void tyg_if(tyg_proc *p, tyg_val cond) { tg_if(p, cond, false); }
void tyg_if_not(tyg_proc *p, tyg_val cond) { tg_if(p, cond, true); }

void tyg_else(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	i32 s = p->s_open.count > 0 ? p->s_open.data[p->s_open.count - 1] : -1;
	if (s < 0 || p->structs.data[s].loop || p->structs.data[s].else_ >= 0) {
		tg_fail(p, "tyg_else: no tyg_if open without an else");
		return;
	}
	tgStruct *st = &p->structs.data[s];
	tgBlock *e = tg_new_block(p), *at = p->blocks.data[st->at];
	st = &p->structs.data[s];
	st->else_ = e->index;
	e->s_else = s + 1;
	if (!tg_curr_terminated(p)) {   // a jump it emits, not one that ended the part
		tg_jump(p, p->blocks.data[st->end]);
		tg_s_flag(p, s, 1);
	}
	// the if's branch, or the jump it folded to, goes to the else part instead of the join
	tgInstr *br = at->instrs.count > 0 ? &at->instrs.data[at->instrs.count - 1] : NULL;
	if (br != NULL && (br->flags & tgInstrFlag_Struct) && br->b == (u32)s + 1) {
		if (br->op == tgOp_Branch && st->neg && br->imm == st->end) br->imm = e->index;
		else if (br->op == tgOp_Branch && br->c == (u32)st->end) br->c = (u32)e->index;
		else if (br->op == tgOp_Jump && br->imm == st->end) br->imm = e->index;
	}
	tyg_block_set(p, e->index);
}

void tyg_endif(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	i32 s = p->s_open.count > 0 ? p->s_open.data[p->s_open.count - 1] : -1;
	if (s < 0 || p->structs.data[s].loop) {
		tg_fail(p, "tyg_endif: no tyg_if open");
		return;
	}
	p->s_open.count--;
	if (!tg_curr_terminated(p)) {
		tg_jump(p, p->blocks.data[p->structs.data[s].end]);
		tg_s_flag(p, s, 1);
	}
	tyg_block_set(p, p->structs.data[s].end);
}

void tyg_loop(tyg_proc *p) {
	tgStruct st;
	if (!tg_b_ok(p)) return;
	memset(&st, 0, sizeof(st));
	st.loop = 1;
	tgBlock *head = tg_new_block(p), *end = tg_new_block(p);
	st.at = p->curr->index;
	st.head = head->index;
	st.then_ = head->index;
	st.else_ = -1;
	st.end = end->index;
	st.broken = tg_curr_terminated(p);
	i32 s = (i32)p->structs.count;
	tg_array_add(&p->structs, st);
	tg_array_add(&p->s_open, s);
	head->s_head = s + 1;
	end->s_end = s + 1;
	if (!tg_curr_terminated(p)) {
		tg_jump(p, head);
		tg_s_flag(p, s, 1);
	}
	tyg_block_set(p, head->index);
}

void tyg_break(tyg_proc *p, int depth) {
	if (!tg_b_ok(p)) return;
	i32 s = tg_s_find(p, true, depth, "tyg_break: no loop that deep");
	if (s < 0 || tg_curr_terminated(p)) return;
	tg_jump(p, p->blocks.data[p->structs.data[s].end]);
	// an outer loop's, or one past a switch (whose break C's would leave): a goto
	bool past_switch = false;
	for (isize i = p->s_open.count - 1; i >= 0 && p->s_open.data[i] != s; i--)
		past_switch = past_switch || p->structs.data[p->s_open.data[i]].loop == 2;
	if (depth == 0 && !past_switch) tg_s_flag(p, s, 2);
}

void tyg_continue(tyg_proc *p, int depth) {
	if (!tg_b_ok(p)) return;
	i32 s = tg_s_find(p, true, depth, "tyg_continue: no loop that deep");
	if (s < 0 || tg_curr_terminated(p)) return;
	tg_jump(p, p->blocks.data[p->structs.data[s].head]);
	if (depth == 0) tg_s_flag(p, s, 3);
}

void tyg_endloop(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	i32 s = p->s_open.count > 0 ? p->s_open.data[p->s_open.count - 1] : -1;
	if (s < 0 || p->structs.data[s].loop != 1) {
		tg_fail(p, "tyg_endloop: no tyg_loop open");
		return;
	}
	p->s_open.count--;
	if (!tg_curr_terminated(p)) {
		tg_jump(p, p->blocks.data[p->structs.data[s].head]);
		tg_s_flag(p, s, 1);
	}
	tyg_block_set(p, p->structs.data[s].end);
}

void tyg_switch(tyg_proc *p, tyg_val v, int n, const int64_t *values, const int *cases, int ncases) {
	tgStruct st;
	if (!tg_b_ok(p)) return;
	if (n < 0 || ncases < 1 || (n > 0 && (values == NULL || cases == NULL))) {
		tg_fail(p, "tyg_switch: bad case count or missing tables");
		return;
	}
	for (int i = 0; i < n; i++)
		if (cases[i] < 0 || cases[i] >= ncases) {
			tg_fail(p, "tyg_switch: a value's case out of range");
			return;
		}
	memset(&st, 0, sizeof(st));
	st.loop = 2;
	st.at = p->curr->index;
	st.else_ = -1;
	tyg_block *bodies = tg_alloc_items(tg_proc_arena(p), tyg_block, ncases + 1), *targets = tg_alloc_items(tg_proc_arena(p), tyg_block, n + 1);
	for (int k = 0; k < ncases; k++) bodies[k] = tyg_block_new(p);
	tyg_block def = tyg_block_new(p), end = tyg_block_new(p);
	for (int i = 0; i < n; i++) targets[i] = bodies[cases[i]];
	st.broken = tg_curr_terminated(p);
	st.then_ = bodies[0];
	st.head = def;   // the default's body
	st.end = end;
	i32 s = (i32)p->structs.count;
	if (!st.broken && n == 0) {
		tg_jump(p, p->blocks.data[def]);
		st.broken = true;
	} else if (!st.broken) {
		isize prev_sw = p->switches.count;
		tyg_branch_table(p, v, n, values, targets, def);
		if (p->fail_reason != NULL || p->switches.count <= prev_sw) {
			st.broken = true;
		} else {
			st.sw = (i32)p->switches.count;
			p->switches.data[st.sw - 1].st = s + 1;
		}
	}
	for (int k = 0; k < ncases; k++) p->blocks.data[bodies[k]]->s_case = s + 1;
	p->blocks.data[def]->s_case = s + 1;
	// the cases' bodies, for tyg_case: kept in the procedure's arena with the struct
	tg_array_add(&p->structs, st);
	tg_array_add(&p->s_open, s);
	tg_array_add(&p->sw_bodies, (i32)ncases);
	for (int k = 0; k < ncases; k++) tg_array_add(&p->sw_bodies, (i32)bodies[k]);
	p->structs.data[s].cond = (u32)(p->sw_bodies.count - ncases - 1);   // where they start
	p->blocks.data[end]->s_end = s + 1;
	// the code between tyg_switch and the first tyg_case is unreachable
	tyg_block dead = tyg_block_new(p);
	p->blocks.data[dead]->sw_chain = true;   // not printed, as the chain
	tyg_block_set(p, dead);
}

// The switch open innermost, or -1 failing p.
TG_INTERNAL i32 tg_s_switch(tgProc *p, char const *who) {
	i32 s = p->s_open.count > 0 ? p->s_open.data[p->s_open.count - 1] : -1;
	if (s < 0 || p->structs.data[s].loop != 2) {
		tg_fail(p, who);
		return -1;
	}
	return s;
}

// Ends the body before a case's: falling off it leaves the switch.
TG_INTERNAL void tg_s_case_end(tgProc *p, i32 s) {
	if (!tg_curr_terminated(p)) {
		tg_jump(p, p->blocks.data[p->structs.data[s].end]);
		tg_s_flag(p, s, 1);
	}
}

void tyg_case(tyg_proc *p, int k) {
	if (!tg_b_ok(p)) return;
	i32 s = tg_s_switch(p, "tyg_case: no tyg_switch open");
	if (s < 0) return;
	i32 at = (i32)p->structs.data[s].cond;
	if (k < 0 || k >= p->sw_bodies.data[at]) {
		tg_fail(p, "tyg_case: no such case");
		return;
	}
	tg_s_case_end(p, s);
	tyg_block_set(p, p->sw_bodies.data[at + 1 + k]);
}

void tyg_default(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	i32 s = tg_s_switch(p, "tyg_default: no tyg_switch open");
	if (s < 0) return;
	tg_s_case_end(p, s);
	tyg_block_set(p, p->structs.data[s].head);
}

void tyg_endswitch(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	i32 s = tg_s_switch(p, "tyg_endswitch: no tyg_switch open");
	if (s < 0) return;
	// a default never started: none of the values, which leaves the switch
	tgBlock *def = p->blocks.data[p->structs.data[s].head];
	if (!def->placed) {
		tg_s_case_end(p, s);
		tyg_block_set(p, def->index);
	}
	tg_s_case_end(p, s);
	p->s_open.count--;
	tyg_block_set(p, p->structs.data[s].end);
}

void tyg_branch_table(tyg_proc *p, tyg_val v, int n, const int64_t *values, const tyg_block *targets,
                tyg_block def) {
	tgType t;
	if (!tg_b_ok(p)) return;
	t = tg_val_check(p, v);
	if (t == tgType_None) return;
	if (!tg_type_is_int(t) || n < 1 || values == NULL || targets == NULL) {
		tg_fail(p, "tyg_branch_table: an integer value and at least one case");
		return;
	}
	for (int i = 0; i < n; i++)
		if (!tg_block_check(p, targets[i])) return;
	if (!tg_block_check(p, def) || tg_curr_terminated(p)) return;
	tgSwitch sw;
	memset(&sw, 0, sizeof(sw));
	sw.v = v;
	sw.first = (i32)p->sw_values.count;
	sw.n = n;
	sw.def = def;
	sw.at = p->curr->index;
	sw.chain = (i32)p->blocks.count;   // the blocks the chain creates next
	sw.nchain = n - 1;
	for (int i = 0; i < n; i++) {
		tg_array_add(&p->sw_values, tg_fold_norm(t, values[i]));
		tg_array_add(&p->sw_targets, (i32)targets[i]);
	}
	tg_array_add(&p->switches, sw);
	p->curr->sw = (i32)p->switches.count;
	for (int i = 0; i < n; i++) {
		tyg_val eq = tyg_cmp(p, TYG_EQ, v, tyg_iconst(p, tg_public_scalar(t), values[i]));
		tyg_block next = i + 1 < n ? tyg_block_new(p) : def;
		tyg_branch(p, eq, targets[i], next);
		if (i + 1 < n) {
			p->blocks.data[next]->sw_chain = true;
			tyg_block_set(p, next);
		}
	}
}

void tyg_ret_void(tyg_proc *p) {
	tgMem none;
	if (!tg_b_ok(p)) return;
	memset(&none, 0, sizeof(none));
	if (tg_curr_terminated(p)) return;
	tg_emit_ret(p, false, 0, none);
}

void tyg_ret(tyg_proc *p, tyg_val v) {
	tgMem none;
	tgType rt;
	if (!tg_b_ok(p)) return;
	memset(&none, 0, sizeof(none));
	if (tg_curr_terminated(p)) return;
	if (v == 0) {
		tg_fail(p, "tyg_ret: invalid value (use tyg_ret_void for void procedures)");
		return;
	}
	rt = p->sig->ret != NULL ? tg_t_scalar(p->sig->ret) : tgType_None;
	if (tg_val_check(p, v) == tgType_None) return;
	if (rt == tgType_None || p->vregs.data[v] != rt) {
		tg_fail(p, "tyg_ret: the value's type is not the result's");
		return;
	}
	tg_emit_ret(p, true, v, none);
}

void tyg_ret_mem(tyg_proc *p, tyg_addr a) {
	tgMem m;
	tyg_type const *rt;
	if (!tg_b_ok(p)) return;
	if (!tg_addr_to_mem(p, a, &m)) return;
	if (tg_curr_terminated(p)) return;
	rt = p->sig->ret;
	if (rt == NULL || rt->kind == tgT_Void) {
		tg_fail(p, "tyg_ret_mem: the procedure has no result");
		return;
	}
	if (!tg_is_c_output(p->m) && p->abi->has_sret) {
		tgMem dst = tg_mem(tgMem_Reg, tg_load(p, tgType_I64, tg_mem(tgMem_Local, (u32)p->sret_local, 0)), 0);
		tg_memcopy(p, dst, m, rt->size);
		tg_emit_ret(p, false, 0, m);
		return;
	}
	tg_emit_ret(p, true, 0, m);
}

void tyg_trap(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	if (tg_curr_terminated(p)) return;
	tg_emit(p, tg_instr(tgOp_Trap));
	tg_unreachable(p);
}

void tyg_debug_trap(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	tg_emit(p, tg_instr(tgOp_DebugTrap));
}

void tyg_unreachable(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	tg_unreachable(p);
}

////////////////////////////////////////////////////////////////
// Atomics
////////////////////////////////////////////////////////////////

void tyg_fence(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	tg_emit(p, tg_instr(tgOp_AtomicFence));
}

TG_INTERNAL tgType tg_float_bits_type(tgType t) {
	return t == tgType_F32 ? tgType_I32 : t == tgType_F64 ? tgType_I64 : t;
}

tyg_val tyg_atomic_load(tyg_proc *p, tyg_scalar type, tyg_addr a) {
	tgType t = tg_scalar_of(type);
	tgMem m;
	tgInstr i;
	if (!tg_b_ok(p)) return tg_dummy(p, t);
	if (t == tgType_None) {
		tg_fail(p, "tyg_atomic_load: void type");
		return tg_dummy(p, t);
	}
	if (!tg_addr_to_mem(p, a, &m)) return tg_dummy(p, t);
	i = tg_instr_t(tgOp_AtomicLoad, t);
	i.dst = tg_new_vreg(p, t);
	i.mem = m;
	tg_emit(p, i);
	if (type == TYG_PTR) tg_mark_ptr(p, i.dst);
	return i.dst;
}

void tyg_atomic_store(tyg_proc *p, tyg_addr a, tyg_val v) {
	tgType st;
	tgType it;
	tgMem m;
	tgInstr i;
	u32 r = v;
	if (!tg_b_ok(p)) return;
	st = tg_val_check(p, v);
	if (st == tgType_None) return;
	if (!tg_addr_to_mem(p, a, &m)) return;
	it = tg_float_bits_type(st);
	if (it != st) r = tg_convop(p, tgOp_Bitcast, it, st, r);
	i = tg_instr_t(tgOp_AtomicStore, it);
	i.a = r;
	i.mem = m;
	tg_emit(p, i);
}

tyg_val tyg_atomic_rmw(tyg_proc *p, tyg_rmw op, tyg_addr a, tyg_val v) {
	tgType st;
	tgMem m;
	tgInstr i;
	if (!tg_b_ok(p)) return tg_dummy(p, tgType_I64);
	st = tg_val_check(p, v);
	if (st == tgType_None) return tg_dummy(p, st);
	if (!tg_type_is_int(st)) {
		tg_fail(p, "atomic op type");
		return tg_dummy(p, st);
	}
	if ((int)op < (int)TYG_RMW_XCHG || (int)op > (int)TYG_RMW_NAND) {
		tg_fail(p, "tyg_atomic_rmw: invalid operation");
		return tg_dummy(p, st);
	}
	if (!tg_addr_to_mem(p, a, &m)) return tg_dummy(p, st);
	i = tg_instr_t(tgOp_AtomicRmw, st);
	// tyg_rmw and tgRmwOp list the operations in the same order
	i.aux = (u8)(tgRmw_Xchg + (op - TYG_RMW_XCHG));
	i.a = v;
	i.mem = m;
	i.dst = tg_new_vreg(p, st);
	tg_emit(p, i);
	return i.dst;
}

tyg_val tyg_atomic_cas(tyg_proc *p, tyg_addr a, tyg_val expected, tyg_val desired, tyg_val *ok) {
	tgType st, dt, it;
	tgMem m;
	tgInstr i;
	u32 oldv = expected, newv = desired, loaded;
	if (ok) *ok = 0;
	if (!tg_b_ok(p)) {
		if (ok && p) *ok = tg_dummy(p, tgType_I8);
		return tg_dummy(p, tgType_I64);
	}
	st = tg_val_check(p, expected);
	dt = tg_val_check(p, desired);
	if (st == tgType_None || dt == tgType_None || st != dt) {
		tg_fail(p, "tyg_atomic_cas: operand types");
		if (ok) *ok = tg_dummy(p, tgType_I8);
		return tg_dummy(p, st);
	}
	if (!tg_addr_to_mem(p, a, &m)) {
		if (ok) *ok = tg_dummy(p, tgType_I8);
		return tg_dummy(p, st);
	}
	it = tg_float_bits_type(st);
	if (it != st) {
		oldv = tg_convop(p, tgOp_Bitcast, it, st, oldv);
		newv = tg_convop(p, tgOp_Bitcast, it, st, newv);
	}
	i = tg_instr_t(tgOp_AtomicCas, it);
	i.a = oldv;
	i.b = newv;
	i.mem = m;
	i.dst = tg_new_vreg(p, it);
	i.c = tg_new_vreg(p, tgType_I8);
	tg_emit(p, i);
	tg_note_umax(p, i.c, 1);
	loaded = i.dst;
	if (it != st) loaded = tg_convop(p, tgOp_Bitcast, st, it, loaded);
	if (tg_is_ptr_vreg(p, expected)) tg_mark_ptr(p, loaded);
	if (ok) *ok = i.c;
	return loaded;
}

////////////////////////////////////////////////////////////////
// Intrinsics
////////////////////////////////////////////////////////////////

tyg_val tyg_intrin(tyg_proc *p, tyg_intrinsic op, tyg_val a) {
	tgType t;
	tgInstr i;
	if (!tg_b_ok(p)) return tg_dummy(p, tgType_I64);
	switch (op) {
	case TYG_SQRT:
		t = tg_val_check(p, a);
		if (t == tgType_None) return tg_dummy(p, t);
		if (!tg_type_is_float(t)) break;
		return tg_unop(p, tgOp_Sqrt, t, a);
	case TYG_BSWAP:
	case TYG_POPCOUNT:
	case TYG_CTZ:
	case TYG_CLZ: {
		tgOp iop = op == TYG_BSWAP ? tgOp_Bswap : op == TYG_POPCOUNT ? tgOp_Popcount : op == TYG_CTZ ? tgOp_Ctz : tgOp_Clz;
		t = tg_val_check(p, a);
		if (t == tgType_None) return tg_dummy(p, t);
		if (!tg_type_is_int(t)) break;
		return tg_unop(p, iop, t, a);
	}
	case TYG_FRAME_ADDRESS:
	case TYG_RETURN_ADDRESS:
	case TYG_STACK_POINTER:
		i = tg_instr_t(op == TYG_FRAME_ADDRESS ? tgOp_FrameAddress : op == TYG_RETURN_ADDRESS ? tgOp_ReturnAddress : tgOp_StackPointer, tgType_I64);
		i.dst = tg_new_vreg(p, tgType_I64);
		tg_emit(p, i);
		tg_mark_ptr(p, i.dst);
		return i.dst;
	case TYG_CPU_RELAX:
		tg_emit(p, tg_instr(tgOp_CpuRelax));
		return 0;
	case TYG_STACK_RESTORE:
		if (!tg_ptr_check(p, a)) return 0;
		i = tg_instr(tgOp_StackRestore);
		i.a = a;
		tg_emit(p, i);
		return 0;
	default:
		tg_fail(p, "tyg_intrin: invalid intrinsic");
		return tg_dummy(p, tgType_I64);
	}
	tg_fail(p, "tyg_intrin: operand type");
	return tg_dummy(p, t);
}

////////////////////////////////////////////////////////////////
// Debug info
////////////////////////////////////////////////////////////////

void tyg_loc(tyg_proc *p, tyg_file file, int line, int column) {
	if (!tg_b_ok(p)) return;
	tg_set_debug_loc(p, file, line, column);
}

void tyg_debug_proc(tyg_proc *p, const char *name, const tyg_type *type, tyg_file file, int line) {
	if (!tg_b_ok(p)) return;
	p->debug_name = name != NULL && name[0] != 0 ? tg_str_dup_arena(tg_proc_arena(p), tg_str(name)) : tg_str_make("", 0);
	p->decl_file = file;
	p->decl_line = line;
	p->debug_type = type ? tg_type_to_dtype(p->m, type) : NULL;
	// the entry starts on the declaration's line, before the parameters' code that
	// tyg_proc_begin put there
	if (line > 0 && file > 0 && p->last_line <= 0 && p->blocks.count > 0) {
		tgBlock *entry = p->blocks.data[0];
		tgInstr loc = tg_instr(tgOp_Loc);
		loc.imm = line;
		loc.a = (u32)file;
		loc.b = 0;
		tg_array_add(&entry->instrs, loc);
		memmove(&entry->instrs.data[1], &entry->instrs.data[0], sizeof(tgInstr) * (usize)(entry->instrs.count - 1));
		entry->instrs.data[0] = loc;
		if (p->params_ready > 0) p->params_ready++;
		p->last_line = line;
		p->last_column = 0;
		p->file_id = file;
	}
}

void tyg_scope_begin(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	tg_open_scope(p);
}

void tyg_scope_end(tyg_proc *p) {
	if (!tg_b_ok(p)) return;
	if (p->debug_scope <= 0) {
		tg_fail(p, "tyg_scope_end: no open scope");
		return;
	}
	tg_close_scope(p);
}

// Records a debug variable or parameter of the current scope.
TG_INTERNAL void tg_add_debug_var(tgProc *p, char const *name, tyg_dtype const *t, tyg_addr where, tyg_file file, int line, bool is_param, bool in_prologue) {
	tgDebugVar v;
	tgMem m;
	if (name == NULL || name[0] == 0) return;
	if (where.offset < INT32_MIN || where.offset > INT32_MAX) {
		tg_fail(p, "debug variable offset out of range");
		return;
	}
	memset(&v, 0, sizeof(v));
	v.local = -1;
	v.sym = -1;
	switch (where.kind) {
	case TYG_ADDR_LOCAL:
		if (where.base < 0 || where.base >= p->locals.count) {
			tg_fail(p, "debug variable: invalid local");
			return;
		}
		v.local = where.base;
		v.offset = (i32)where.offset;
		break;
	case TYG_ADDR_SYM:
		if (where.base < 0 || where.base >= p->m->symbols.count) {
			tg_fail(p, "debug variable: invalid symbol");
			return;
		}
		v.sym = where.base;
		v.offset = (i32)where.offset;
		break;
	case TYG_ADDR_VAL:
		// the address of a local or a symbol, like an aggregate parameter's
		if (!tg_ptr_check(p, (tyg_val)where.base)) return;
		if (where.offset == 0 && tg_val_param_ptr_local(p, (u32)where.base, &v.local)) {
			// passed by pointer: the parameter's local holds the variable's address
			v.by_ref = true;
			break;
		}
		if (!tg_val_addr_mem(p, (u32)where.base, &m)) {
			// in C mode an aggregate parameter is the C parameter itself, which its tgOp_Param
			// points at; any other pointer names nothing
			for (isize k = 0; tg_is_c_output(p->m) && where.offset == 0 && k < p->param_vals.count; k++) {
				if (p->param_vals.data[k] == (u32)where.base && tg_t_scalar(p->sig->params[k]) == tgType_None) v.c_param = (i32)k + 1;
			}
			if (v.c_param != 0) break;
			if (tg_is_c_output(p->m)) return;
			tg_fail(p, "debug variable: the address is not a local's or a symbol's");
			return;
		}
		m = tg_mem_offset(m, where.offset);
		if (m.kind == tgMem_Local) v.local = (i32)m.base;
		else v.sym = (i32)m.base;
		v.offset = m.offset;
		break;
	default:
		tg_fail(p, "debug variable: invalid address kind");
		return;
	}
	// a local's offset goes in frame_offset_fixup, which the lowering adds the local's frame
	// offset to
	if (v.local >= 0) v.frame_offset_fixup = v.offset;
	v.name = tg_str_dup_arena(tg_proc_arena(p), tg_str(name));
	v.type = t;
	v.is_param = is_param;
	v.line = line;
	v.file_id = file;
	v.scope = p->debug_scope;
	tg_array_add(&p->debug_vars, v);
	if (in_prologue && p->blocks.count > 0 && p->curr == p->blocks.data[0] && !tg_curr_terminated(p)) {
		// the prologue ends for the debugger once the parameters are where it was told,
		// like LLVM's after their stores: a breakpoint on the procedure stops there
		tgBlock *entry = p->blocks.data[0];
		if (p->params_ready > 0) entry->instrs.data[p->params_ready-1].imm = 0;
		tgInstr mark = tg_instr(tgOp_Nop);
		mark.imm = 2;
		tg_emit(p, mark);
		p->params_ready = entry->instrs.count;
	}
}

void tyg_debug_var(tyg_proc *p, const char *name, const tyg_type *t, tyg_addr where, tyg_file file, int line) {
	if (!tg_b_ok(p)) return;
	tg_add_debug_var(p, name, tg_type_to_dtype(p->m, t), where, file, line, false, false);
}

void tyg_debug_param(tyg_proc *p, const char *name, const tyg_type *t, tyg_addr where, tyg_file file, int line) {
	if (!tg_b_ok(p)) return;
	tg_add_debug_var(p, name, tg_type_to_dtype(p->m, t), where, file, line, true, true);
}

void tyg_debug_var_ref(tyg_proc *p, const char *name, const tyg_type *t, tyg_addr where, tyg_file file, int line) {
	isize n;
	if (!tg_b_ok(p)) return;
	if (where.kind != TYG_ADDR_LOCAL) {
		tg_fail(p, "tyg_debug_var_ref: the pointer must be in a local");
		return;
	}
	n = p->debug_vars.count;
	// in the entry block it is set up like a parameter: the prologue ends after it
	tg_add_debug_var(p, name, tg_type_to_dtype(p->m, t), where, file, line, false, true);
	if (p->debug_vars.count > n) tg_array_last(&p->debug_vars)->by_ref = true;
}
