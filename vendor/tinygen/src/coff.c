// COFF (x86-64) relocatable object writer for Windows, with .pdata/.xdata unwind info and
// CodeView debug info (codeview.c).
//
// The object goes into a byte buffer, which api.c writes to the file.
//
// A named section (tyg_data_named, tyg_proc_section) keeps its name as it is, so the
// linker's $ grouping applies: ".CRT$XCU" holds constructors, sorted after ".CRT$XCA".

// one of the fixed sections below, or tgCoff_COUNT + the index of a named section. After the
// named sections come the .pdata of each of them (see tg_coff_pdata_of).
typedef u16 tgCoffSec;
enum {
	tgCoff_Text,
	tgCoff_Rdata,
	tgCoff_Data,
	tgCoff_Bss,
	tgCoff_Tls,
	tgCoff_Pdata,
	tgCoff_Xdata,
	tgCoff_Drectve,
	tgCoff_DebugS,
	tgCoff_DebugT,
	tgCoff_DebugAbbrev, // DWARF instead of CodeView, for gdb
	tgCoff_DebugInfo,
	tgCoff_DebugLine,
	tgCoff_DebugRanges,
	tgCoff_COUNT,
};

enum {
	TG_IMAGE_REL_AMD64_ADDR64   = 0x1,
	TG_IMAGE_REL_AMD64_ADDR32   = 0x2,
	TG_IMAGE_REL_AMD64_ADDR32NB = 0x3,
	TG_IMAGE_REL_AMD64_REL32    = 0x4,
	TG_IMAGE_REL_AMD64_SECTION  = 0xA,
	TG_IMAGE_REL_AMD64_SECREL   = 0xB,
};

// a relocation in one of the sections this file builds, against a section's start
typedef struct tgCoffReloc {
	u32       offset;
	i32       sym;         // module symbol, or -1 for the start of `sym_section`
	tgCoffSec sym_section;
	u16       type;
} tgCoffReloc;

TG_ARRAY(tgCoffRelocArray, tgCoffReloc);

typedef struct tgCoffWriter {
	tgModule *         m;
	isize              nsec;        // tgCoff_COUNT, the named sections and their .pdata
	tgBytes *          sec;         // nsec of each
	tgCoffRelocArray * relocs;
	i64 *              align;
	i64                bss_size;
	i64                tbss_base;   // .tbss follows .tdata in .tls$
} tgCoffWriter;

TG_INTERNAL tgCoffSec tg_coff_section_of(tgSection s) {
	if (s >= tgSection_COUNT) return (tgCoffSec)(tgCoff_COUNT + (s - tgSection_COUNT));
	switch (s) {
	case tgSection_Text:   return tgCoff_Text;
	case tgSection_Rodata: return tgCoff_Rdata;
	case tgSection_Data:   return tgCoff_Data;
	case tgSection_Bss:    return tgCoff_Bss;
	case tgSection_TData:  return tgCoff_Tls;
	case tgSection_TBss:   return tgCoff_Tls;
	}
	TG_PANIC("bad section");
	return tgCoff_Text;
}

// The offset of a symbol in its COFF section.
TG_INTERNAL i64 tg_coff_symbol_offset(tgCoffWriter *w, tgSymbol const *s) {
	if (s->section == tgSection_TBss) return w->tbss_base + s->offset;
	return s->offset;
}

TG_INTERNAL void tg_coff_add_reloc(tgCoffWriter *w, tgCoffSec in, u32 offset, tgCoffSec target, u16 type) {
	tgCoffReloc r;
	r.offset = offset;
	r.sym = -1;
	r.sym_section = target;
	r.type = type;
	tg_array_add(&w->relocs[in], r);
}

// Defined by codeview.c, later in the unity build.
TG_INTERNAL void tg_codeview_emit(tgCoffWriter *w);

// The addend of a relocation, which COFF keeps in the bytes it patches.
TG_INTERNAL void tg_coff_write_addend(tgCoffWriter *w, tgCoffSec in, u32 offset, u16 type, i64 value) {
	u8 *p = w->sec[in].data + offset;
	if (type == TG_IMAGE_REL_AMD64_ADDR64) {
		tg_put_u64(p, (u64)value);
	} else if (type == TG_IMAGE_REL_AMD64_SECTION) {
		tg_put_u16(p, (u16)value);
	} else {
		tg_put_u32(p, (u32)(i32)value);
	}
}

// The DWARF sections, as MinGW's gcc writes them: offsets into the other debug sections are
// SECREL, addresses ADDR64, with the addend in the bytes.
TG_INTERNAL void tg_coff_dwarf(tgCoffWriter *w) {
	tgModule *m = w->m;
	tgDwarf d;
	TG_STAGE(m, "tinygen: dwarf");
	tg_dwarf_build(m, &d);
	TG_STAGE_END(m);
	tg_dwarf_take_sections(&d, &w->sec[tgCoff_DebugAbbrev], &w->sec[tgCoff_DebugInfo], &w->sec[tgCoff_DebugLine], &w->sec[tgCoff_DebugRanges]);
	tg_coff_add_reloc(w, tgCoff_DebugInfo, (u32)d.abbrev_offset_at, tgCoff_DebugAbbrev, TG_IMAGE_REL_AMD64_SECREL);
	tg_coff_add_reloc(w, tgCoff_DebugInfo, (u32)d.stmt_list_at, tgCoff_DebugLine, TG_IMAGE_REL_AMD64_SECREL);
	for (isize i = 0; i < d.ranges_refs.count; i++) {
		tg_coff_add_reloc(w, tgCoff_DebugInfo, (u32)d.ranges_refs.data[i], tgCoff_DebugRanges, TG_IMAGE_REL_AMD64_SECREL);
	}
	// .debug_ranges needs none: its entries count from the compile unit's low_pc
	for (isize k = 0; k < 2; k++) {
		tgDwarfAddrArray const *addrs = k == 0 ? &d.info_addrs : &d.line_addrs;
		tgCoffSec in = k == 0 ? tgCoff_DebugInfo : tgCoff_DebugLine;
		for (isize i = 0; i < addrs->count; i++) {
			tgDwarfAddr const *a = &addrs->data[i];
			tgCoffReloc r;
			r.offset = (u32)a->offset;
			r.sym = -1;
			r.sym_section = a->sym < 0 ? tg_coff_section_of(a->section) : tgCoff_Text;
			r.type = TG_IMAGE_REL_AMD64_ADDR64;
			i64 addend = a->addend;
			if (a->sym >= 0) {
				// a global or undefined symbol by name, a local through its section
				tgSymbol const *s = &m->symbols.data[a->sym];
				if ((s->flags & tgSymbolFlag_Global) || s->section == tgSection_Undef) {
					r.sym = a->sym;
					addend = 0;
				} else {
					r.sym_section = tg_coff_section_of(s->section);
					addend = tg_coff_symbol_offset(w, s);
				}
			}
			tg_coff_write_addend(w, in, r.offset, r.type, addend);
			tg_array_add(&w->relocs[in], r);
		}
	}
	// the base addresses of the range lists of code in named sections
	for (isize i = 0; i < d.ranges_addrs.count; i++) {
		tgDwarfAddr const *a = &d.ranges_addrs.data[i];
		tg_coff_write_addend(w, tgCoff_DebugRanges, (u32)a->offset, TG_IMAGE_REL_AMD64_ADDR64, a->addend);
		tg_coff_add_reloc(w, tgCoff_DebugRanges, (u32)a->offset, tg_coff_section_of(a->section), TG_IMAGE_REL_AMD64_ADDR64);
	}
	tg_dwarf_free(&d);
}

////////////////////////////////////////////////////////////////
// Unwind info
////////////////////////////////////////////////////////////////

enum {
	TG_UWOP_PUSH_NONVOL = 0,
	TG_UWOP_ALLOC_LARGE = 1,
	TG_UWOP_ALLOC_SMALL = 2,
	TG_UWOP_SET_FPREG   = 3,
	TG_UWOP_SAVE_XMM128 = 8,
};

typedef struct tgUnwindCodes {
	u16 codes[48];
	i32 n;
} tgUnwindCodes;

TG_INTERNAL void tg_uw_code(tgUnwindCodes *u, u8 at, u8 op, u8 info) {
	u->codes[u->n++] = (u16)(at | (op << 8) | (info << 12));
}

TG_INTERNAL void tg_uw_alloc(tgUnwindCodes *u, u8 at, u32 size) {
	if (size <= 128) {
		tg_uw_code(u, at, TG_UWOP_ALLOC_SMALL, (u8)(size/8 - 1));
	} else if (size <= 512*1024 - 8) {
		tg_uw_code(u, at, TG_UWOP_ALLOC_LARGE, 0);
		u->codes[u->n++] = (u16)(size/8);
	} else {
		tg_uw_code(u, at, TG_UWOP_ALLOC_LARGE, 1);
		u->codes[u->n++] = (u16)(size & 0xffff);
		u->codes[u->n++] = (u16)(size >> 16);
	}
}

// link.exe wants the .pdata of a code section to cover just that section, so every executable
// section has its own, with .text using the fixed one.
TG_INTERNAL tgCoffSec tg_coff_pdata_of(tgCoffWriter *w, tgCoffSec code) {
	if (code < tgCoff_COUNT) return tgCoff_Pdata;
	return (tgCoffSec)(code + w->m->named_sections.count);
}

TG_INTERNAL void tg_coff_unwind(tgCoffWriter *w) {
	tgModule *m = w->m;
	tgBytes *xdata = &w->sec[tgCoff_Xdata];
	for (isize k = 0; k < m->proc_debug.count; k++) {
		tgProcDebug const *pd = &m->proc_debug.data[k];
		// a procedure without a frame is a leaf, which needs no unwind info
		if (pd->naked || pd->win_push_count == 0) continue;
		tgb_align(xdata, 4, 0);
		u32 info_at = (u32)xdata->count;

		// the codes undo the prologue, so they are listed last operation first
		tgUnwindCodes u;
		memset(&u, 0, sizeof(u));
		if (pd->win_alloc_at != 0) {
			tg_uw_alloc(&u, pd->win_alloc_at, (u32)pd->win_alloc_size);
		}
		tg_uw_code(&u, pd->win_setfp_at, TG_UWOP_SET_FPREG, 0);
		// after UWOP_SET_FPREG restores rsp = rbp, the saved XMMs are at [rsp + 16*i]
		for (i32 i = pd->win_xmm_count-1; i >= 0; i--) {
			tg_uw_code(&u, pd->win_xmm_at[i], TG_UWOP_SAVE_XMM128, pd->win_xmm_reg[i]);
			u.codes[u.n++] = (u16)i;
		}
		if (pd->win_pad_at != 0) {
			tg_uw_alloc(&u, pd->win_pad_at, (u32)pd->win_pad_size);
		}
		for (i32 i = pd->win_push_count-1; i >= 0; i--) {
			tg_uw_code(&u, pd->win_push_at[i], TG_UWOP_PUSH_NONVOL, pd->win_push_reg[i]);
		}
		u8 prolog_size = pd->win_alloc_at != 0 ? pd->win_alloc_at : pd->win_setfp_at;

		tgb_u8(xdata, 1); // version 1, no flags
		tgb_u8(xdata, prolog_size);
		tgb_u8(xdata, (u8)u.n);
		tgb_u8(xdata, (u8)(RBP | (0 << 4))); // frame register rbp, offset 0
		for (i32 i = 0; i < u.n; i++) tgb_u16(xdata, u.codes[i]);
		if (u.n % 2) tgb_u16(xdata, 0);

		tgCoffSec code = tg_coff_section_of((tgSection)pd->section);
		tgCoffSec pd_sec = tg_coff_pdata_of(w, code);
		tgBytes *pdata = &w->sec[pd_sec];
		u32 at = (u32)pdata->count;
		tgb_u32(pdata, (u32)pd->start);
		tgb_u32(pdata, (u32)pd->end);
		tgb_u32(pdata, info_at);
		tg_coff_add_reloc(w, pd_sec, at + 0, code, TG_IMAGE_REL_AMD64_ADDR32NB);
		tg_coff_add_reloc(w, pd_sec, at + 4, code, TG_IMAGE_REL_AMD64_ADDR32NB);
		tg_coff_add_reloc(w, pd_sec, at + 8, tgCoff_Xdata, TG_IMAGE_REL_AMD64_ADDR32NB);
	}
}

////////////////////////////////////////////////////////////////
// The object file
////////////////////////////////////////////////////////////////

typedef struct tgCoffSym {
	tgString name;
	u32      value;
	i16      section; // 1-based, 0 undefined
	u16      type;
	u8       storage_class;
	u8       aux_count;
	u8       aux[18];
} tgCoffSym;

TG_ARRAY(tgCoffSymArray, tgCoffSym);

typedef struct tgCoffOutReloc { u32 offset; u32 sym; u16 type; } tgCoffOutReloc;
TG_ARRAY(tgCoffOutRelocArray, tgCoffOutReloc);

TG_INTERNAL u32 tg_coff_align_flag(i64 align) {
	TG_ASSERT(align <= 8192); // the API rejects more: the field holds up to IMAGE_SCN_ALIGN_8192BYTES
	u32 log = 0;
	while (((i64)1 << log) < align) log++;
	return (log + 1) << 20;
}

TG_INTERNAL bool tg_coff_needs_quotes(tgString name) {
	for (isize i = 0; i < name.len; i++) {
		u8 c = (u8)name.text[i];
		bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		             c == '_' || c == '$' || c == '@' || c == '?' || c == '.';
		if (!plain) return true;
	}
	return false;
}

TG_INTERNAL u32 tg_coff_add_sym(tgCoffSymArray *syms, u32 *sym_count, tgCoffSym const *s) {
	u32 index = *sym_count;
	tg_array_add(syms, *s);
	*sym_count += 1 + s->aux_count;
	return index;
}

// The suffix that makes the names of the defaults of weak definitions unique, like LLVM's:
// the name of the first strong global definition of the module.
TG_INTERNAL tgString tg_coff_weak_suffix(tgModule *m) {
	for (isize i = 0; i < m->symbols.count; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		if ((s->flags & tgSymbolFlag_Global) && !(s->flags & tgSymbolFlag_Weak) && s->section != tgSection_Undef) return s->name;
	}
	return m->source_name.len > 0 ? m->source_name : tg_str_lit("tinygen");
}

typedef struct tgCoffSecHdr {
	u8  name[8];
	u32 virtual_size, virtual_address, size_of_raw_data, pointer_to_raw_data;
	u32 pointer_to_relocations, pointer_to_linenumbers;
	u16 number_of_relocations, number_of_linenumbers;
	u32 characteristics;
} tgCoffSecHdr;

typedef char tg_coff_sechdr_is_40_bytes[sizeof(tgCoffSecHdr) == 40 ? 1 : -1];

// The flags (characteristics) of a section, but for its alignment.
TG_INTERNAL u32 tg_coff_section_flags(tgModule *m, isize i) {
	u32 const CNT_CODE = 0x20, CNT_INIT = 0x40, CNT_UNINIT = 0x80, LNK_INFO = 0x200, LNK_REMOVE = 0x800;
	u32 const DISCARDABLE = 0x02000000, MEM_EXEC = 0x20000000, MEM_READ = 0x40000000, MEM_WRITE = 0x80000000;
	if (i >= tgCoff_COUNT + m->named_sections.count) return CNT_INIT | MEM_READ; // a named section's .pdata
	if (i >= tgCoff_COUNT) {
		u32 f = m->named_sections.data[i - tgCoff_COUNT].flags;
		if (f & TYG_SECF_EXEC) return CNT_CODE | MEM_EXEC | MEM_READ;
		return ((f & TYG_SECF_ZERO) ? CNT_UNINIT : CNT_INIT) | MEM_READ | ((f & TYG_SECF_WRITE) ? MEM_WRITE : 0);
	}
	switch (i) {
	case tgCoff_Text:    return CNT_CODE | MEM_EXEC | MEM_READ;
	case tgCoff_Rdata:   return CNT_INIT | MEM_READ;
	case tgCoff_Data:    return CNT_INIT | MEM_READ | MEM_WRITE;
	case tgCoff_Bss:     return CNT_UNINIT | MEM_READ | MEM_WRITE;
	case tgCoff_Tls:     return CNT_INIT | MEM_READ | MEM_WRITE;
	case tgCoff_Pdata:   return CNT_INIT | MEM_READ;
	case tgCoff_Xdata:   return CNT_INIT | MEM_READ;
	case tgCoff_Drectve: return LNK_INFO | LNK_REMOVE;
	default:             return CNT_INIT | MEM_READ | DISCARDABLE; // CodeView and DWARF
	}
}

// Adds a directive to .drectve, with the name in quotes when it needs them.
TG_INTERNAL void tg_coff_directive(tgBytes *d, char const *option, tgString name) {
	tgb_bytes(d, option, (isize)strlen(option));
	if (tg_coff_needs_quotes(name)) {
		tgb_u8(d, '"'); tgb_bytes(d, name.text, name.len); tgb_u8(d, '"');
	} else {
		tgb_bytes(d, name.text, name.len);
	}
}

TG_INTERNAL bool tg_write_coff(tgModule *m, tgBytes *out) {
	tgCoffWriter w;
	memset(&w, 0, sizeof(w));
	w.m = m;
	isize named_count = m->named_sections.count;
	isize nsec = tgCoff_COUNT + 2*named_count;
	w.nsec = nsec;
	w.sec = (tgBytes *)calloc((usize)nsec, sizeof(tgBytes));
	w.relocs = (tgCoffRelocArray *)calloc((usize)nsec, sizeof(tgCoffRelocArray));
	w.align = (i64 *)calloc((usize)nsec, sizeof(i64));
	tgCoffOutRelocArray *out_relocs = (tgCoffOutRelocArray *)calloc((usize)nsec, sizeof(tgCoffOutRelocArray));
	tgString *names = (tgString *)calloc((usize)nsec, sizeof(tgString));
	i16 *number = (i16 *)calloc((usize)nsec, sizeof(i16));
	bool *keep = (bool *)calloc((usize)nsec, sizeof(bool));
	i64 *raw_size = (i64 *)calloc((usize)nsec, sizeof(i64)); // the size of the zero filled ones
	u32 *section_sym = (u32 *)calloc((usize)nsec, sizeof(u32));
	isize *section_sym_pos = (isize *)calloc((usize)nsec, sizeof(isize));
	tgCoffSecHdr *headers = (tgCoffSecHdr *)calloc((usize)nsec, sizeof(tgCoffSecHdr));
	TG_ASSERT(w.sec && w.relocs && w.align && out_relocs && names && number && keep && raw_size && section_sym && section_sym_pos && headers);
	for (isize i = 0; i < nsec; i++) w.align[i] = 1;
	{
		static tgSection const from[4] = {tgSection_Text, tgSection_Rodata, tgSection_Data, tgSection_TData};
		static tgCoffSec const to[4] = {tgCoff_Text, tgCoff_Rdata, tgCoff_Data, tgCoff_Tls};
		for (i32 i = 0; i < 4; i++) {
			tgb_bytes(&w.sec[to[i]], m->sections[from[i]].data, m->sections[from[i]].count);
			w.align[to[i]] = tg_max(w.align[to[i]], tg_max(m->section_align[from[i]], (i64)16));
		}
	}
	w.align[tgCoff_Bss] = tg_max(m->section_align[tgSection_Bss], (i64)16);
	w.bss_size = m->nobits_size[tgSection_Bss];
	{
		// .tbss has no COFF counterpart, its zeros go after .tdata
		i64 a = tg_max(m->section_align[tgSection_TBss], (i64)1);
		w.align[tgCoff_Tls] = tg_max(w.align[tgCoff_Tls], a);
		tgb_align(&w.sec[tgCoff_Tls], (isize)a, 0);
		w.tbss_base = w.sec[tgCoff_Tls].count;
		for (i64 i = 0; i < m->nobits_size[tgSection_TBss]; i++) tgb_u8(&w.sec[tgCoff_Tls], 0);
	}
	w.align[tgCoff_Pdata] = 4;
	w.align[tgCoff_Xdata] = 4;
	w.align[tgCoff_DebugS] = 4;
	w.align[tgCoff_DebugT] = 4;
	raw_size[tgCoff_Bss] = w.bss_size;
	// the named sections; code is aligned like .text
	for (isize k = 0; k < named_count; k++) {
		tgNamedSection const *ns = &m->named_sections.data[k];
		isize i = tgCoff_COUNT + k;
		isize pdata = i + named_count;
		names[i] = ns->name;
		names[pdata] = tg_str(".pdata");
		w.align[pdata] = 4;
		w.align[i] = tg_max(ns->align, (ns->flags & TYG_SECF_EXEC) ? (i64)16 : (i64)1);
		if (ns->flags & TYG_SECF_ZERO) {
			raw_size[i] = ns->nobits_size;
		} else {
			tgb_bytes(&w.sec[i], ns->bytes.data, ns->bytes.count);
		}
	}

	tg_coff_unwind(&w);
	if (tg_debug_codeview(m)) {
		tg_codeview_emit(&w);
	} else if (tg_debug_info(m)) {
		tg_coff_dwarf(&w);
	}

	// exports
	for (isize i = 0; i < m->symbols.count; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		if ((s->flags & tgSymbolFlag_Export) == 0 || s->section == tgSection_Undef) continue;
		tgBytes *d = &w.sec[tgCoff_Drectve];
		tg_coff_directive(d, " -export:", s->name); // the MinGW spelling, which link and lld also take
		if ((s->flags & tgSymbolFlag_Func) == 0) tgb_bytes(d, ",data", 5);
	}
	// link and lld-link align a common symbol like its size, up to 32 bytes, so its size is
	// raised to its alignment (see below), like LLVM's for MSVC. More than 32 needs -aligncomm,
	// which lld-link and GNU ld take and link.exe does not.
	for (isize i = 0; i < m->symbols.count; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		if (s->common_align <= 32) continue;
		tgBytes *d = &w.sec[tgCoff_Drectve];
		tg_coff_directive(d, " -aligncomm:", s->name);
		char buf[8];
		u32 log = 0;
		while (((i64)1 << log) < s->common_align) log++;
		snprintf(buf, sizeof(buf), ",%u", (unsigned)log);
		tgb_bytes(d, buf, (isize)strlen(buf));
	}

	// which sections exist, numbered from 1
	static char const *const fixed_names[tgCoff_COUNT] = {".text", ".rdata", ".data", ".bss", ".tls$", ".pdata", ".xdata", ".drectve", ".debug$S", ".debug$T",
		".debug_abbrev", ".debug_info", ".debug_line", ".debug_ranges"};
	for (isize i = 0; i < tgCoff_COUNT; i++) names[i] = tg_str(fixed_names[i]);
	i16 section_count = 0;
	for (isize i = 0; i < m->symbols.count; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		if (s->section != tgSection_Undef) keep[tg_coff_section_of(s->section)] = true;
	}
	for (isize i = 0; i < nsec; i++) {
		bool present = keep[i] || w.sec[i].count > 0 || raw_size[i] > 0;
		if (i == tgCoff_Text) present = true;
		if (present) number[i] = ++section_count;
	}

	// symbols: section symbols, then the module's
	tgCoffSymArray syms;
	memset(&syms, 0, sizeof(syms));
	tg_array_reserve(&syms, m->symbols.count + nsec + 64);
	u32 sym_count = 0; // with aux records
	for (isize i = 0; i < nsec; i++) section_sym_pos[i] = -1;
	for (isize i = 0; i < nsec; i++) {
		if (number[i] == 0) continue;
		tgCoffSym s;
		memset(&s, 0, sizeof(s));
		s.name = names[i];
		s.section = number[i];
		s.storage_class = 3; // static
		s.aux_count = 1;
		u32 length = (u32)(raw_size[i] > 0 ? raw_size[i] : w.sec[i].count);
		s.aux[0] = (u8)length; s.aux[1] = (u8)(length >> 8); s.aux[2] = (u8)(length >> 16); s.aux[3] = (u8)(length >> 24);
		u16 num = (u16)number[i];
		s.aux[12] = (u8)num; s.aux[13] = (u8)(num >> 8);
		section_sym_pos[i] = syms.count;
		section_sym[i] = tg_coff_add_sym(&syms, &sym_count, &s);
	}

	// lld-link reports every undefined symbol, so only the referenced ones go in
	bool *referenced = (bool *)calloc((usize)tg_max(m->symbols.count, (isize)1), sizeof(bool));
	i64 *sym_index = (i64 *)calloc((usize)tg_max(m->symbols.count, (isize)1), sizeof(i64));
	TG_ASSERT(referenced != NULL && sym_index != NULL);
	for (isize i = 0; i < m->relocs.count; i++) referenced[m->relocs.data[i].sym] = true;
	for (isize i = 0; i < nsec; i++) {
		for (isize k = 0; k < w.relocs[i].count; k++) if (w.relocs[i].data[k].sym >= 0) referenced[w.relocs[i].data[k].sym] = true;
	}

	tgString weak_suffix = tg_coff_weak_suffix(m);
	for (isize i = 0; i < m->symbols.count; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		sym_index[i] = -1;
		bool undef = s->section == tgSection_Undef;
		bool common = undef && s->common_align != 0;
		// a local is referenced through its section symbol; an undefined symbol is external anyway
		if ((s->flags & tgSymbolFlag_Global) == 0 && !undef) continue;
		if (undef && !common && !referenced[i]) continue;
		tgCoffSym cs;
		memset(&cs, 0, sizeof(cs));
		cs.name = s->name;
		cs.type = (s->flags & tgSymbolFlag_Func) ? 0x20 : 0;
		cs.storage_class = 2; // external
		if (common) {
			cs.value = (u32)tg_max(s->size, tg_min(s->common_align, (i64)32)); // undefined with a size: common
		} else if (!undef) {
			cs.section = number[tg_coff_section_of(s->section)];
			cs.value = (u32)tg_coff_symbol_offset(&w, s);
		}
		if (common || !(s->flags & tgSymbolFlag_Weak)) {
			sym_index[i] = tg_coff_add_sym(&syms, &sym_count, &cs);
			continue;
		}
		// A weak symbol is a weak external that falls back to a uniquely named default, like
		// LLVM's: the definition, or for a weak reference the absolute address 0.
		tgCoffSym def = cs;
		isize len = 6 + s->name.len + 9 + weak_suffix.len;
		char *name = (char *)tg_arena_alloc(&m->arena, len + 1, 1);
		snprintf(name, (usize)len + 1, ".weak.%.*s.default.%.*s", (int)s->name.len, s->name.text, (int)weak_suffix.len, weak_suffix.text);
		def.name = tg_str_make(name, len);
		tgCoffSym weak;
		memset(&weak, 0, sizeof(weak));
		weak.name = s->name;
		weak.type = cs.type;
		weak.storage_class = 105; // weak external
		weak.aux_count = 1;
		tg_put_u32(weak.aux + 4, 3); // search_alias
		if (undef) {
			// the weak external, then its default, as clang orders them
			def.section = -1; // IMAGE_SYM_ABSOLUTE
			def.value = 0;
			def.type = 0;
			tg_put_u32(weak.aux + 0, sym_count + 2);
			sym_index[i] = tg_coff_add_sym(&syms, &sym_count, &weak);
			tg_coff_add_sym(&syms, &sym_count, &def);
		} else {
			tg_put_u32(weak.aux + 0, tg_coff_add_sym(&syms, &sym_count, &def));
			sym_index[i] = tg_coff_add_sym(&syms, &sym_count, &weak);
		}
	}

	// relocations, with the addend written into the section's bytes
	tgBytes strtab;
	memset(&strtab, 0, sizeof(strtab));
	bool ok = true;
	for (isize i = 0; i < m->relocs.count; i++) {
		tgReloc const *r = &m->relocs.data[i];
		tgCoffSec in = tg_coff_section_of(r->section);
		tgSymbol const *s = &m->symbols.data[r->sym];
		u32 target = 0;
		i64 base = 0;
		if (sym_index[r->sym] >= 0) {
			target = (u32)sym_index[r->sym];
		} else {
			TG_ASSERT_MSG(s->section != tgSection_Undef, "undefined local symbol");
			target = section_sym[tg_coff_section_of(s->section)];
			base = tg_coff_symbol_offset(&w, s);
		}
		u16 type = 0;
		i64 addend = r->addend + base;
		switch (r->kind) {
		case tgReloc_PC32:
		case tgReloc_PLT32:
			type = TG_IMAGE_REL_AMD64_REL32;
			addend += 4; // COFF counts from the end of the field
			break;
		case tgReloc_Abs64:    type = TG_IMAGE_REL_AMD64_ADDR64; break;
		case tgReloc_Abs32:    type = TG_IMAGE_REL_AMD64_ADDR32; break;
		case tgReloc_SecRel32: type = TG_IMAGE_REL_AMD64_SECREL; break;
		default:
			tg_set_error(m, "relocation kind %d has no COFF form", (int)r->kind);
			ok = false;
			goto done;
		}
		u32 offset = (u32)r->offset;
		if (r->section == tgSection_TBss) offset += (u32)w.tbss_base;
		tg_coff_write_addend(&w, in, offset, type, addend);
		tgCoffOutReloc o;
		o.offset = offset;
		o.sym = target;
		o.type = type;
		tg_array_add(&out_relocs[in], o);
	}
	for (isize i = 0; i < nsec; i++) {
		if (number[i] == 0) continue;
		// the section symbol's aux record carries the count
		u16 nrel = (u16)tg_min(out_relocs[i].count + w.relocs[i].count, (isize)0xffff);
		tgCoffSym *cs = &syms.data[section_sym_pos[i]];
		cs->aux[4] = (u8)nrel;
		cs->aux[5] = (u8)(nrel >> 8);
		for (isize k = 0; k < w.relocs[i].count; k++) {
			tgCoffReloc const *r = &w.relocs[i].data[k];
			u32 target = 0;
			if (r->sym >= 0) {
				TG_ASSERT(sym_index[r->sym] >= 0);
				target = (u32)sym_index[r->sym];
			} else {
				target = section_sym[r->sym_section];
			}
			tgCoffOutReloc o;
			o.offset = r->offset;
			o.sym = target;
			o.type = r->type;
			tg_array_add(&out_relocs[i], o);
		}
	}

	// layout: header, section headers, section data with relocations, symbols, strings
	isize header_size = 20 + 40*section_count;
	{
		// the whole size: sections with their padding and relocations, symbols, strings
		isize total = header_size + 4 + (isize)sym_count*18 + 4;
		for (isize i = 0; i < nsec; i++) {
			if (number[i] != 0) total += w.sec[i].count + 16 + (out_relocs[i].count + 1)*10 + 2 + names[i].len + 1;
		}
		for (isize k = 0; k < syms.count; k++) {
			if (syms.data[k].name.len > 8) total += syms.data[k].name.len + 1;
		}
		tg_array_reserve(out, total);
	}
	tg_array_resize(out, header_size);

	isize sh_at = 20;
	u32 const NRELOC_OVFL = 0x01000000;
	// the string table, of the section and symbol names longer than 8 bytes
	tgb_u32(&strtab, 0);
	for (isize i = 0; i < nsec; i++) {
		if (number[i] == 0) continue;
		tgCoffSecHdr *h = &headers[i];
		tgString n = names[i];
		if (n.len <= 8) {
			memmove(h->name, n.text, (usize)n.len);
		} else {
			// "/" and the offset in decimal, like .debug_info in MinGW's objects
			char buf[16];
			snprintf(buf, sizeof(buf), "/%u", (unsigned)strtab.count);
			memmove(h->name, buf, tg_min((isize)strlen(buf), (isize)8));
			tgb_bytes(&strtab, n.text, n.len);
			tgb_u8(&strtab, 0);
		}
		u32 flags = tg_coff_section_flags(m, i) | tg_coff_align_flag(w.align[i]);
		if (raw_size[i] > 0 || i == tgCoff_Bss) {
			h->size_of_raw_data = (u32)raw_size[i];
		} else {
			tgb_align(out, 16, 0);
			h->pointer_to_raw_data = w.sec[i].count > 0 ? (u32)out->count : 0;
			h->size_of_raw_data = (u32)w.sec[i].count;
			tgb_bytes(out, w.sec[i].data, w.sec[i].count);
		}
		isize nrel = out_relocs[i].count;
		if (nrel > 0) {
			tgb_align(out, 2, 0);
			h->pointer_to_relocations = (u32)out->count;
			if (nrel >= 0xffff) {
				// the real count goes in the first entry
				flags |= NRELOC_OVFL;
				h->number_of_relocations = 0xffff;
				tgb_u32(out, (u32)(nrel + 1));
				tgb_u32(out, 0);
				tgb_u16(out, 0);
			} else {
				h->number_of_relocations = (u16)nrel;
			}
			for (isize k = 0; k < nrel; k++) {
				tgCoffOutReloc const *r = &out_relocs[i].data[k];
				tgb_u32(out, r->offset);
				tgb_u32(out, r->sym);
				tgb_u16(out, r->type);
			}
		}
		h->characteristics = flags;
	}
	for (isize i = 0; i < nsec; i++) {
		if (number[i] == 0) continue;
		u8 *p = out->data + sh_at + 40*(number[i]-1);
		tgCoffSecHdr const *h = &headers[i];
		memcpy(p + 0, h->name, 8);
		tg_put_u32(p + 8,  h->virtual_size);
		tg_put_u32(p + 12, h->virtual_address);
		tg_put_u32(p + 16, h->size_of_raw_data);
		tg_put_u32(p + 20, h->pointer_to_raw_data);
		tg_put_u32(p + 24, h->pointer_to_relocations);
		tg_put_u32(p + 28, h->pointer_to_linenumbers);
		tg_put_u16(p + 32, h->number_of_relocations);
		tg_put_u16(p + 34, h->number_of_linenumbers);
		tg_put_u32(p + 36, h->characteristics);
	}

	// symbols, then the string table
	tgb_align(out, 4, 0);
	u32 symtab_at = (u32)out->count;
	for (isize k = 0; k < syms.count; k++) {
		tgCoffSym const *s = &syms.data[k];
		u8 rec[18];
		memset(rec, 0, sizeof(rec));
		if (s->name.len <= 8) {
			memmove(rec, s->name.text, (usize)s->name.len);
		} else {
			u32 off = (u32)strtab.count;
			tgb_bytes(&strtab, s->name.text, s->name.len);
			tgb_u8(&strtab, 0);
			tg_put_u32(rec + 4, off);
		}
		tg_put_u32(rec + 8, s->value);
		tg_put_u16(rec + 12, (u16)s->section);
		tg_put_u16(rec + 14, s->type);
		rec[16] = s->storage_class;
		rec[17] = s->aux_count;
		tgb_bytes(out, rec, 18);
		if (s->aux_count) tgb_bytes(out, s->aux, 18);
	}
	tg_put_u32(strtab.data, (u32)strtab.count);
	tgb_bytes(out, strtab.data, strtab.count);

	tg_put_u16(out->data + 0, 0x8664);
	tg_put_u16(out->data + 2, (u16)section_count);
	tg_put_u32(out->data + 4, 0); // timestamp
	tg_put_u32(out->data + 8, symtab_at);
	tg_put_u32(out->data + 12, sym_count);

done:
	tg_array_free(&strtab);
	tg_array_free(&syms);
	free(referenced);
	free(sym_index);
	for (isize i = 0; i < nsec; i++) {
		tg_array_free(&w.sec[i]);
		tg_array_free(&w.relocs[i]);
		tg_array_free(&out_relocs[i]);
	}
	free(w.sec);
	free(w.relocs);
	free(w.align);
	free(out_relocs);
	free(names);
	free(number);
	free(keep);
	free(raw_size);
	free(section_sym);
	free(section_sym_pos);
	free(headers);
	return ok;
}
