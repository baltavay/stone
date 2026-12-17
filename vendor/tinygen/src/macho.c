// Mach-O relocatable object writer for macOS, arm64 and x86-64.
//
// The object goes into a byte buffer, which api.c writes to the file.
//
// All sections live in one unnamed segment, as in the objects clang writes. A section's
// file offset mirrors its address, so `offset - fileoff == addr`.
//
// The module's symbol names are C names: the writer adds the leading underscore of Mach-O
// C symbols to every one of them, defined, undefined or local.
//
// Thread locals follow the TLV scheme: the symbol names a descriptor in __thread_vars,
// which points at `__tlv_bootstrap` and at the initial value, the `$tlv$init` symbol.
//
// A named section (tyg_data_named, tyg_proc_section) is "segment,section", as in clang's
// section attribute. A name without a comma is the section's name, in __TEXT for code and
// for read-only data without relocations, else in __DATA.

////////////////////////////////////////////////////////////////
// The file format
////////////////////////////////////////////////////////////////

enum {
	MACHO_CPU_TYPE_ARM64    = 0x0100000c,
	MACHO_CPU_TYPE_X86_64   = 0x01000007,
	MACHO_CPU_SUBTYPE_X86_64_ALL = 3,
	MACHO_MH_OBJECT         = 1,
	MACHO_MH_SUBSECTIONS_VIA_SYMBOLS = 0x2000,

	MACHO_LC_SYMTAB         = 0x2,
	MACHO_LC_DYSYMTAB       = 0xb,
	MACHO_LC_SEGMENT_64     = 0x19,
	MACHO_LC_BUILD_VERSION  = 0x32,
	MACHO_PLATFORM_MACOS    = 1,

	MACHO_S_REGULAR                    = 0x0,
	MACHO_S_ZEROFILL                   = 0x1,
	MACHO_S_MOD_INIT_FUNC_POINTERS     = 0x9,
	MACHO_S_MOD_TERM_FUNC_POINTERS     = 0xa,
	MACHO_S_THREAD_LOCAL_REGULAR       = 0x11,
	MACHO_S_THREAD_LOCAL_ZEROFILL      = 0x12,
	MACHO_S_THREAD_LOCAL_VARIABLES     = 0x13,
	MACHO_S_ATTR_SOME_INSTRUCTIONS     = 0x00000400,
	MACHO_S_ATTR_DEBUG                 = 0x02000000,

	MACHO_RELOC_UNSIGNED                  = 0, // the same number on both
	MACHO_ARM64_RELOC_BRANCH26            = 2,
	MACHO_ARM64_RELOC_PAGE21              = 3,
	MACHO_ARM64_RELOC_PAGEOFF12           = 4,
	MACHO_ARM64_RELOC_GOT_LOAD_PAGE21     = 5,
	MACHO_ARM64_RELOC_GOT_LOAD_PAGEOFF12  = 6,
	MACHO_ARM64_RELOC_TLVP_LOAD_PAGE21    = 8,
	MACHO_ARM64_RELOC_TLVP_LOAD_PAGEOFF12 = 9,

	MACHO_X86_64_RELOC_SIGNED   = 1,
	MACHO_X86_64_RELOC_BRANCH   = 2,
	MACHO_X86_64_RELOC_GOT_LOAD = 3,
	MACHO_X86_64_RELOC_SIGNED_1 = 6, // SIGNED_n: n immediate bytes follow the field
	MACHO_X86_64_RELOC_SIGNED_2 = 7,
	MACHO_X86_64_RELOC_SIGNED_4 = 8,
	MACHO_X86_64_RELOC_TLV      = 9,

	MACHO_UNWIND_ARM64_MODE_FRAME  = 0x04000000,
	MACHO_UNWIND_X86_64_MODE_RBP_FRAME = 0x01000000,
	MACHO_UNWIND_X86_64_MODE_STACK_IMMD = 0x02000000,
};

// these do not fit a C enum
#define MACHO_MH_MAGIC_64 0xfeedfacfu
#define MACHO_S_ATTR_PURE_INSTRUCTIONS 0x80000000u

enum {
	MACHO_N_UNDF = 0x0,
	MACHO_N_EXT  = 0x01,
	MACHO_N_SECT = 0x0e,
	MACHO_N_PEXT = 0x10,
};

enum {
	MACHO_N_WEAK_REF = 0x40,
	MACHO_N_WEAK_DEF = 0x80,
};

// The minimum macOS versions the objects ask for: 11.0 is the first macOS on arm64; 10.13 is the oldest x86-64 macOS current toolchains target.
// clang itself writes the host's version.
enum {
	MACHO_MIN_MACOS_ARM64  = (11 << 16),
	MACHO_MIN_MACOS_X86_64 = (10 << 16) | (13 << 8),
};

typedef struct tgMachoHeader {
	u32 magic;
	u32 cputype;
	u32 cpusubtype;
	u32 filetype;
	u32 ncmds;
	u32 sizeofcmds;
	u32 flags;
	u32 reserved;
} tgMachoHeader;

typedef struct tgMachoSegmentCommand {
	u32  cmd;
	u32  cmdsize;
	char segname[16];
	u64  vmaddr;
	u64  vmsize;
	u64  fileoff;
	u64  filesize;
	u32  maxprot;
	u32  initprot;
	u32  nsects;
	u32  flags;
} tgMachoSegmentCommand;

typedef struct tgMachoSection {
	char sectname[16];
	char segname[16];
	u64  addr;
	u64  size;
	u32  offset;
	u32  align;
	u32  reloff;
	u32  nreloc;
	u32  flags;
	u32  reserved1;
	u32  reserved2;
	u32  reserved3;
} tgMachoSection;

typedef struct tgMachoBuildVersion {
	u32 cmd;
	u32 cmdsize;
	u32 platform;
	u32 minos;
	u32 sdk;
	u32 ntools;
} tgMachoBuildVersion;

typedef struct tgMachoSymtabCommand {
	u32 cmd;
	u32 cmdsize;
	u32 symoff;
	u32 nsyms;
	u32 stroff;
	u32 strsize;
} tgMachoSymtabCommand;

typedef struct tgMachoDysymtabCommand {
	u32 cmd;
	u32 cmdsize;
	u32 ilocalsym;
	u32 nlocalsym;
	u32 iextdefsym;
	u32 nextdefsym;
	u32 iundefsym;
	u32 nundefsym;
	u32 rest[12];
} tgMachoDysymtabCommand;

// packed like the file's nlist_64: 16 bytes, n_value at 8
typedef struct tgMachoNlist {
	u32 n_strx;
	u8  n_type;
	u8  n_sect;
	u16 n_desc;
	u64 n_value;
} tgMachoNlist;

typedef struct tgMachoReloc {
	i32 r_address;
	u32 r_info; // symbolnum:24, pcrel:1, length:2, extern:1, type:4
} tgMachoReloc;

////////////////////////////////////////////////////////////////
// The writer
////////////////////////////////////////////////////////////////

// A relocation before the symbol table is ordered: `sym` indexes the output symbols,
// or the output sections when `by_section`.
typedef struct tgMachoPendingReloc {
	i32  address;
	i32  sym;
	u32  type;
	bool pcrel;
	u32  length; // log2 of the size
	bool by_section;
} tgMachoPendingReloc;

TG_ARRAY(tgMachoPendingRelocArray, tgMachoPendingReloc);

typedef i32 tgMachoOutSection;
enum {
	tgMachoOut_Text,
	tgMachoOut_Const,      // read only data without relocations
	tgMachoOut_DataConst,  // read only data with relocations
	tgMachoOut_Data,
	tgMachoOut_ThreadVars,
	tgMachoOut_ThreadData,
	tgMachoOut_DebugAbbrev,
	tgMachoOut_DebugInfo,
	tgMachoOut_DebugLine,
	tgMachoOut_DebugRanges,
	tgMachoOut_CompactUnwind,
	tgMachoOut_Bss,        // the zerofill sections come last
	tgMachoOut_ThreadBss,
	tgMachoOut_COUNT,
};

// A symbol of the output: one of the module's, or one this writer adds.
typedef struct tgMachoOutSym {
	tgString name;   // with the leading underscore, on the heap
	u8       n_type;
	u16      n_desc;
	i32      out_section; // -1 if undefined
	i64      offset;      // within the output section; the size of a common symbol
	u32      index;       // in the symbol table
} tgMachoOutSym;

TG_ARRAY(tgMachoOutSymArray, tgMachoOutSym);

// An address in the DWARF sections, relocated against its section, or an undefined symbol.
typedef struct tgMachoDwarfAddr { i32 sect; i64 offset; i32 target; i64 target_offset; i32 ext_sym; } tgMachoDwarfAddr;
TG_ARRAY(tgMachoDwarfAddrArray, tgMachoDwarfAddr);

TG_INTERNAL void tg_macho_set_name16(char *dst, char const *src) {
	memset(dst, 0, 16);
	isize n = (isize)strlen(src);
	memmove(dst, src, (usize)tg_min(n, (isize)16));
}

typedef struct tgMachoSortKey {
	tgString name;
	i32      index;
} tgMachoSortKey;

// equal names keep their order
TG_INTERNAL int tg_macho_sort_key_cmp(void const *a, void const *b) {
	tgMachoSortKey const *x = (tgMachoSortKey const *)a;
	tgMachoSortKey const *y = (tgMachoSortKey const *)b;
	isize n = tg_min(x->name.len, y->name.len);
	int c = n > 0 ? memcmp(x->name.text, y->name.text, (usize)n) : 0;
	if (c == 0) c = x->name.len < y->name.len ? -1 : x->name.len > y->name.len ? 1 : 0;
	if (c != 0) return c;
	return x->index < y->index ? -1 : x->index > y->index ? 1 : 0;
}

// The state the helpers of tg_write_macho share.
typedef struct tgMachoWriter {
	tgModule *         m;
	tgMachoOutSection  rodata_out;
	tgMachoOutSymArray out_syms;
} tgMachoWriter;

// The output section of a module section: a named one is tgMachoOut_COUNT + its index.
TG_INTERNAL i32 tg_macho_out_section_of(tgMachoWriter *w, tgSection s) {
	if (s >= tgSection_COUNT) return (i32)(tgMachoOut_COUNT + (s - tgSection_COUNT));
	switch (s) {
	case tgSection_Text:   return tgMachoOut_Text;
	case tgSection_Rodata: return w->rodata_out;
	case tgSection_Data:   return tgMachoOut_Data;
	case tgSection_Bss:    return tgMachoOut_Bss;
	case tgSection_TData:  return tgMachoOut_ThreadData;
	case tgSection_TBss:   return tgMachoOut_ThreadBss;
	}
	return -1;
}

TG_INTERNAL i32 tg_macho_add_sym(tgMachoWriter *w, tgString name, char const *prefix, char const *suffix) {
	tgMachoOutSym os;
	memset(&os, 0, sizeof(os));
	isize pl = (isize)strlen(prefix), sl = (isize)strlen(suffix);
	isize len = pl + name.len + sl;
	char *s = (char *)malloc((usize)len + 1);
	TG_ASSERT(s != NULL);
	memcpy(s, prefix, (usize)pl);
	if (name.len) memcpy(s + pl, name.text, (usize)name.len);
	memcpy(s + pl + name.len, suffix, (usize)sl);
	s[len] = 0;
	os.name = tg_str_make(s, len);
	os.out_section = -1;
	tg_array_add(&w->out_syms, os);
	return (i32)(w->out_syms.count - 1);
}

TG_INTERNAL tgMachoPendingReloc tg_macho_pending_reloc(i32 address, i32 sym, u32 type, bool pcrel, u32 length, bool by_section) {
	tgMachoPendingReloc r;
	r.address = address;
	r.sym = sym;
	r.type = type;
	r.pcrel = pcrel;
	r.length = length;
	r.by_section = by_section;
	return r;
}

// The segment and section of a named section, see the top of the file.
typedef struct tgMachoSectInfo { char sect[17]; char seg[17]; u32 flags; bool zerofill; } tgMachoSectInfo;

TG_INTERNAL tgMachoSectInfo tg_macho_named_info(tgNamedSection const *ns, bool has_relocs) {
	tgMachoSectInfo info;
	memset(&info, 0, sizeof(info));
	isize comma = -1;
	for (isize i = 0; i < ns->name.len && comma < 0; i++) if (ns->name.text[i] == ',') comma = i;
	if (comma >= 0) {
		memmove(info.seg, ns->name.text, (usize)tg_min(comma, (isize)16));
		memmove(info.sect, ns->name.text + comma + 1, (usize)tg_min(ns->name.len - comma - 1, (isize)16));
	} else {
		bool text = (ns->flags & TYG_SECF_EXEC) || (!(ns->flags & (TYG_SECF_WRITE | TYG_SECF_ZERO)) && !has_relocs);
		memmove(info.seg, text ? "__TEXT" : "__DATA", 6);
		memmove(info.sect, ns->name.text, (usize)tg_min(ns->name.len, (isize)16));
	}
	info.flags = MACHO_S_REGULAR;
	// ld64 expects pure_instructions on any section whose functions carry compact unwind info
	if (ns->flags & TYG_SECF_EXEC) info.flags |= MACHO_S_ATTR_PURE_INSTRUCTIONS | MACHO_S_ATTR_SOME_INSTRUCTIONS;
	if (ns->flags & TYG_SECF_ZERO) {
		info.flags = MACHO_S_ZEROFILL;
		info.zerofill = true;
	}
	if (strcmp(info.sect, "__mod_init_func") == 0) info.flags = MACHO_S_MOD_INIT_FUNC_POINTERS;
	if (strcmp(info.sect, "__mod_term_func") == 0) info.flags = MACHO_S_MOD_TERM_FUNC_POINTERS;
	return info;
}

// Writes the module as a Mach-O relocatable object into `out`.
TG_INTERNAL bool tg_write_macho(tgModule *m, tgBytes *out) {
	// the fixed output sections, then the named ones
	isize named_count = m->named_sections.count;
	isize nout = tgMachoOut_COUNT + named_count;
	tgBytes *sec = (tgBytes *)calloc((usize)nout, sizeof(tgBytes));
	i64 *sec_size = (i64 *)calloc((usize)nout, sizeof(i64));
	i64 *sec_align = (i64 *)calloc((usize)nout, sizeof(i64));
	tgMachoPendingRelocArray *sec_relocs = (tgMachoPendingRelocArray *)calloc((usize)nout, sizeof(tgMachoPendingRelocArray));
	tgMachoSectInfo *infos = (tgMachoSectInfo *)calloc((usize)nout, sizeof(tgMachoSectInfo));
	i32 *sect_number = (i32 *)calloc((usize)nout, sizeof(i32)); // 1 based, 0 if not written
	i64 *sect_addr = (i64 *)calloc((usize)nout, sizeof(i64));
	bool *keep = (bool *)calloc((usize)nout, sizeof(bool));
	i64 *reloff = (i64 *)calloc((usize)nout, sizeof(i64));
	i32 *layout = (i32 *)calloc((usize)nout, sizeof(i32)); // the output sections in file order
	TG_ASSERT(sec && sec_size && sec_align && sec_relocs && infos && sect_number && sect_addr && keep && reloff && layout);
	for (isize i = 0; i < nout; i++) sec_align[i] = 1;

	bool ok = true;
	bool arm64 = tg_is_arm64(m);
	tgMachoWriter w;
	memset(&w, 0, sizeof(w));
	w.m = m;

	bool rodata_has_relocs = false;
	bool *named_has_relocs = (bool *)calloc((usize)tg_max(named_count, (isize)1), sizeof(bool));
	TG_ASSERT(named_has_relocs != NULL);
	for (isize i = 0; i < m->relocs.count; i++) {
		tgSection rs = m->relocs.data[i].section;
		if (rs == tgSection_Rodata) rodata_has_relocs = true;
		if (rs >= tgSection_COUNT) named_has_relocs[rs - tgSection_COUNT] = true;
	}
	w.rodata_out = rodata_has_relocs ? tgMachoOut_DataConst : tgMachoOut_Const;
	for (isize k = 0; k < named_count; k++) {
		tgNamedSection const *ns = &m->named_sections.data[k];
		isize i = tgMachoOut_COUNT + k;
		infos[i] = tg_macho_named_info(ns, named_has_relocs[k]);
		sec_align[i] = tg_max(ns->align, (ns->flags & TYG_SECF_EXEC) ? (i64)4 : (i64)1);
		if (ns->flags & TYG_SECF_ZERO) {
			sec_size[i] = ns->nobits_size;
		} else {
			tgb_bytes(&sec[i], ns->bytes.data, ns->bytes.count);
			sec_size[i] = ns->bytes.count;
		}
	}
	free(named_has_relocs);

	{
		tgSection const take[4] = {tgSection_Text, tgSection_Rodata, tgSection_Data, tgSection_TData};
		for (isize k = 0; k < 4; k++) {
			tgSection from = take[k];
			i32 to = tg_macho_out_section_of(&w, from);
			tgb_bytes(&sec[to], m->sections[from].data, m->sections[from].count);
			sec_size[to] = m->sections[from].count;
			sec_align[to] = tg_max(m->section_align[from], (i64)1);
		}
	}
	sec_align[tgMachoOut_Text] = tg_max(sec_align[tgMachoOut_Text], (i64)4);
	sec_size[tgMachoOut_Bss] = m->nobits_size[tgSection_Bss];
	sec_align[tgMachoOut_Bss] = tg_max(m->section_align[tgSection_Bss], (i64)1);
	sec_size[tgMachoOut_ThreadBss] = m->nobits_size[tgSection_TBss];
	sec_align[tgMachoOut_ThreadBss] = tg_max(m->section_align[tgSection_TBss], (i64)1);

	// symbols
	tg_array_reserve(&w.out_syms, m->symbols.count + 16);
	isize nsym = tg_max(m->symbols.count, (isize)1);
	i32 *sym_out = (i32 *)calloc((usize)nsym, sizeof(i32)); // module symbol -> out_syms index

	// only undefined symbols that something refers to, the linker reports every other one
	bool *referenced = (bool *)calloc((usize)nsym, sizeof(bool));
	TG_ASSERT(sym_out != NULL && referenced != NULL);
	for (isize i = 0; i < m->relocs.count; i++) {
		referenced[m->relocs.data[i].sym] = true;
	}

	i32 tlv_bootstrap = -1;
	for (isize i = 0; i < m->symbols.count; i++) sym_out[i] = -1;
	for (isize i = 0; i < m->symbols.count; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		bool global = (s->flags & tgSymbolFlag_Global) != 0;
		if (s->section == tgSection_Undef && s->common_align != 0) {
			// undefined with a size and the log2 of the alignment: common
			i32 o = tg_macho_add_sym(&w, s->name, "_", "");
			u16 log = 0;
			while (((i64)1 << log) < s->common_align) log++;
			if (log > 15) { // SET_COMM_ALIGN has 4 bits; tyg_common rejects more
				tg_set_error(m, "the common symbol %s is aligned past Mach-O's limit of 32768 bytes", s->name.text);
				ok = false;
			}
			w.out_syms.data[o].n_type = MACHO_N_UNDF | MACHO_N_EXT;
			w.out_syms.data[o].n_desc = (u16)(log << 8);
			w.out_syms.data[o].offset = s->size;
			sym_out[i] = o;
			continue;
		}
		if (s->section == tgSection_Undef) {
			if (!referenced[i]) continue;
			i32 o = tg_macho_add_sym(&w, s->name, "_", "");
			w.out_syms.data[o].n_type = MACHO_N_UNDF | MACHO_N_EXT;
			if (s->flags & tgSymbolFlag_Weak) w.out_syms.data[o].n_desc |= MACHO_N_WEAK_REF;
			sym_out[i] = o;
			continue;
		}

		u8 n_type = MACHO_N_SECT;
		u16 n_desc = 0;
		if (global) {
			n_type |= MACHO_N_EXT;
			if ((s->flags & tgSymbolFlag_Hidden) && (s->flags & tgSymbolFlag_Export) == 0) {
				n_type |= MACHO_N_PEXT;
			}
			if (s->flags & tgSymbolFlag_Weak) {
				n_desc |= MACHO_N_WEAK_DEF;
			}
		}

		if ((s->flags & tgSymbolFlag_TLS) && s->alias_of != 0) {
			continue; // names its target's descriptor, below
		}
		if (s->flags & tgSymbolFlag_TLS) {
			// the initial value, then the descriptor that carries the symbol's own name
			i32 init = tg_macho_add_sym(&w, s->name, "_", "$tlv$init");
			w.out_syms.data[init].n_type = MACHO_N_SECT;
			w.out_syms.data[init].out_section = tg_macho_out_section_of(&w, s->section);
			w.out_syms.data[init].offset = s->offset;

			if (tlv_bootstrap < 0) {
				tlv_bootstrap = tg_macho_add_sym(&w, tg_str_lit("_tlv_bootstrap"), "_", "");
				w.out_syms.data[tlv_bootstrap].n_type = MACHO_N_UNDF | MACHO_N_EXT;
			}
			tgBytes *tv = &sec[tgMachoOut_ThreadVars];
			i64 at = tv->count;
			tg_array_resize(tv, at + 24); // zeroed
			sec_size[tgMachoOut_ThreadVars] = tv->count;
			sec_align[tgMachoOut_ThreadVars] = 8;

			i32 o = tg_macho_add_sym(&w, s->name, "_", "");
			w.out_syms.data[o].n_type = n_type;
			w.out_syms.data[o].n_desc = n_desc;
			w.out_syms.data[o].out_section = tgMachoOut_ThreadVars;
			w.out_syms.data[o].offset = at;
			sym_out[i] = o;

			// symbol numbers are patched in once the table is ordered
			tg_array_add(&sec_relocs[tgMachoOut_ThreadVars], tg_macho_pending_reloc((i32)at, tlv_bootstrap, MACHO_RELOC_UNSIGNED, false, 3, false));
			tg_array_add(&sec_relocs[tgMachoOut_ThreadVars], tg_macho_pending_reloc((i32)(at + 16), init, MACHO_RELOC_UNSIGNED, false, 3, false));
			continue;
		}

		i32 o = tg_macho_add_sym(&w, s->name, "_", "");
		w.out_syms.data[o].n_type = n_type;
		w.out_syms.data[o].n_desc = n_desc;
		w.out_syms.data[o].out_section = tg_macho_out_section_of(&w, s->section);
		w.out_syms.data[o].offset = s->offset;
		sym_out[i] = o;
	}
	// an alias of a thread local is another name of the target's descriptor
	for (isize i = 0; i < m->symbols.count; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		if (!(s->flags & tgSymbolFlag_TLS) || s->alias_of == 0 || s->section == tgSection_Undef) continue;
		i32 t = (i32)(tg_alias_target(m, (i32)i) - m->symbols.data);
		TG_ASSERT(sym_out[t] >= 0);
		tgMachoOutSym target = w.out_syms.data[sym_out[t]];
		i32 o = tg_macho_add_sym(&w, s->name, "_", "");
		w.out_syms.data[o].n_type = (s->flags & tgSymbolFlag_Global) ? (u8)(MACHO_N_SECT | MACHO_N_EXT) : (u8)MACHO_N_SECT;
		if ((s->flags & tgSymbolFlag_Global) && (s->flags & tgSymbolFlag_Hidden) && !(s->flags & tgSymbolFlag_Export)) w.out_syms.data[o].n_type |= MACHO_N_PEXT;
		if ((s->flags & tgSymbolFlag_Global) && (s->flags & tgSymbolFlag_Weak)) w.out_syms.data[o].n_desc |= MACHO_N_WEAK_DEF;
		w.out_syms.data[o].out_section = target.out_section;
		w.out_syms.data[o].offset = target.offset;
		sym_out[i] = o;
	}

	for (isize i = 0; i < m->relocs.count; i++) {
		tgReloc const *r = &m->relocs.data[i];
		i32 to = tg_macho_out_section_of(&w, r->section);
		TG_ASSERT(to >= 0);
		TG_ASSERT_MSG(sym_out[r->sym] >= 0, m->symbols.data[r->sym].name.text);
		tgMachoPendingReloc ar = tg_macho_pending_reloc((i32)r->offset, sym_out[r->sym], 0, false, 2, false);
		// x86-64 stores the addend in place, counted from the end of the field like COFF
		i32 rel_addend = (i32)(r->addend + 4);
		switch (r->kind) {
		case tgReloc_Abs64:
			tg_put_u64(sec[to].data + r->offset, (u64)r->addend);
			ar.type = MACHO_RELOC_UNSIGNED;
			ar.length = 3;
			break;
		case tgReloc_PC32:
			tg_put_u32(sec[to].data + r->offset, (u32)rel_addend);
			ar.pcrel = true;
			switch (r->tail) {
			case 0: ar.type = MACHO_X86_64_RELOC_SIGNED;   break;
			case 1: ar.type = MACHO_X86_64_RELOC_SIGNED_1; break;
			case 2: ar.type = MACHO_X86_64_RELOC_SIGNED_2; break;
			case 4: ar.type = MACHO_X86_64_RELOC_SIGNED_4; break;
			default: TG_PANIC("rip relative field followed by an odd number of bytes");
			}
			break;
		case tgReloc_PLT32:
		case tgReloc_REX_GOTPCRELX:
		case tgReloc_TLV:
			// a call, a mov from the GOT, a mov of the descriptor's address: no addend
			TG_ASSERT(rel_addend == 0);
			ar.pcrel = true;
			ar.type = r->kind == tgReloc_PLT32 ? MACHO_X86_64_RELOC_BRANCH :
			          r->kind == tgReloc_TLV   ? MACHO_X86_64_RELOC_TLV : MACHO_X86_64_RELOC_GOT_LOAD;
			break;
		// the code relocations carry no addend, the instruction fields stay zero
		case tgReloc_A64_Branch26:     ar.type = MACHO_ARM64_RELOC_BRANCH26;            ar.pcrel = true; break;
		case tgReloc_A64_Page21:       ar.type = MACHO_ARM64_RELOC_PAGE21;              ar.pcrel = true; break;
		case tgReloc_A64_PageOff12:    ar.type = MACHO_ARM64_RELOC_PAGEOFF12;           break;
		case tgReloc_A64_GotPage21:    ar.type = MACHO_ARM64_RELOC_GOT_LOAD_PAGE21;     ar.pcrel = true; break;
		case tgReloc_A64_GotPageOff12: ar.type = MACHO_ARM64_RELOC_GOT_LOAD_PAGEOFF12;  break;
		case tgReloc_A64_TlvPage21:    ar.type = MACHO_ARM64_RELOC_TLVP_LOAD_PAGE21;    ar.pcrel = true; break;
		case tgReloc_A64_TlvPageOff12: ar.type = MACHO_ARM64_RELOC_TLVP_LOAD_PAGEOFF12; break;
		default:
			TG_PANIC("relocation kind has no Mach-O form");
		}
		TG_ASSERT(r->addend == 0 || r->kind == tgReloc_Abs64 || !arm64);
		tg_array_add(&sec_relocs[to], ar);
	}

	// One compact unwind entry per procedure. Every frame has the standard frame record:
	// on arm64 the callee saved pairs sit right below it, on x86-64 the saved registers
	// take the slots right below rbp.
	for (isize pi = 0; pi < m->proc_debug.count; pi++) {
		tgProcDebug const *pd = &m->proc_debug.data[pi];
		tgBytes *cu = &sec[tgMachoOut_CompactUnwind];
		i64 at = cu->count;
		tg_array_resize(cu, at + 32); // zeroed
		u32 length = (u32)(pd->end - pd->start);
		u32 encoding = 0;
		if (arm64) {
			encoding = MACHO_UNWIND_ARM64_MODE_FRAME;
			for (isize si = 0; si < pd->saved_regs.count; si++) {
				tgSavedReg const *s = &pd->saved_regs.data[si];
				// dwarf x19-x28, then d8-d15 as 72-79
				if (s->dwarf_reg >= 19 && s->dwarf_reg <= 28) encoding |= 1u << ((s->dwarf_reg - 19) / 2);
				if (s->dwarf_reg >= 72 && s->dwarf_reg <= 79) encoding |= 0x100u << ((s->dwarf_reg - 72) / 2);
			}
		} else if (pd->naked) {
			// no frame, the stack holds only the return address
			encoding = MACHO_UNWIND_X86_64_MODE_STACK_IMMD | (1u << 16);
		} else {
			// the slot count below rbp, then a 3 bit register number per slot, the lowest slot first
			i32 slots = 0;
			for (isize si = 0; si < pd->saved_regs.count; si++) slots = tg_max(slots, (i32)(-pd->saved_regs.data[si].frame_offset / 8));
			TG_ASSERT(slots <= 5);
			encoding = MACHO_UNWIND_X86_64_MODE_RBP_FRAME | ((u32)slots << 16);
			for (isize si = 0; si < pd->saved_regs.count; si++) {
				tgSavedReg const *s = &pd->saved_regs.data[si];
				// dwarf rbx 3, r12-r15 12-15; compact unwind rbx 1, r12-r15 2-5
				u32 reg = s->dwarf_reg == 3 ? 1 : (u32)(s->dwarf_reg - 10);
				TG_ASSERT(reg >= 1 && reg <= 5);
				i32 slot = slots - (i32)(-s->frame_offset / 8);
				encoding |= reg << (3*slot);
			}
		}
		tg_put_u32(cu->data + at + 8, length);
		tg_put_u32(cu->data + at + 12, encoding);
		TG_ASSERT(sym_out[pd->sym] >= 0);
		tg_array_add(&sec_relocs[tgMachoOut_CompactUnwind], tg_macho_pending_reloc((i32)at, sym_out[pd->sym], MACHO_RELOC_UNSIGNED, false, 3, false));
	}
	sec_size[tgMachoOut_CompactUnwind] = sec[tgMachoOut_CompactUnwind].count;
	sec_align[tgMachoOut_CompactUnwind] = 8;

	// DWARF stays in the object: dsymutil and lldb read it there through the executable's debug map.
	// Its addresses are object addresses with a relocation against their section, as clang writes them.
	tgMachoDwarfAddrArray dwarf_addrs;
	memset(&dwarf_addrs, 0, sizeof(dwarf_addrs));
	if (tg_debug_info(m)) {
		tgDwarf d;
		TG_STAGE(m, "tinygen: dwarf");
		tg_dwarf_build(m, &d);
		TG_STAGE_END(m);
		tg_dwarf_take_sections(&d, &sec[tgMachoOut_DebugAbbrev], &sec[tgMachoOut_DebugInfo], &sec[tgMachoOut_DebugLine], &sec[tgMachoOut_DebugRanges]);
		for (i32 i = tgMachoOut_DebugAbbrev; i <= tgMachoOut_DebugRanges; i++) {
			sec_size[i] = sec[i].count;
		}
		for (i32 pass = 0; pass < 2; pass++) {
			i32 sect = pass == 0 ? tgMachoOut_DebugInfo : tgMachoOut_DebugLine;
			tgDwarfAddrArray const *addrs = pass == 0 ? &d.info_addrs : &d.line_addrs;
			for (isize i = 0; i < addrs->count; i++) {
				tgDwarfAddr const *a = &addrs->data[i];
				tgMachoDwarfAddr da;
				da.sect = sect;
				da.offset = (i64)a->offset;
				da.target = a->sym < 0 ? tg_macho_out_section_of(&w, a->section) : tgMachoOut_Text;
				da.target_offset = a->addend;
				da.ext_sym = -1;
				if (a->sym >= 0) {
					i32 o = sym_out[a->sym];
					if (o < 0) continue; // an unused undefined symbol, the address stays 0
					da.target = w.out_syms.data[o].out_section;
					da.target_offset = w.out_syms.data[o].offset;
					if (da.target < 0) da.ext_sym = o;
				}
				tg_array_add(&dwarf_addrs, da);
			}
		}
		// the base addresses of the range lists of code in named sections
		for (isize i = 0; i < d.ranges_addrs.count; i++) {
			tgDwarfAddr const *a = &d.ranges_addrs.data[i];
			tgMachoDwarfAddr da;
			da.sect = tgMachoOut_DebugRanges;
			da.offset = (i64)a->offset;
			da.target = tg_macho_out_section_of(&w, a->section);
			da.target_offset = a->addend;
			da.ext_sym = -1;
			tg_array_add(&dwarf_addrs, da);
		}
		tg_dwarf_free(&d);
	}

	// the table is ordered: locals, defined externals, undefined externals
	tgI32Array order;
	memset(&order, 0, sizeof(order));
	tgBytes strtab, cmds;
	memset(&strtab, 0, sizeof(strtab));
	memset(&cmds, 0, sizeof(cmds));
	tg_array_reserve(&order, w.out_syms.count);
	u32 nlocal = 0, nextdef = 0, nundef = 0;
	for (i32 pass = 0; pass < 3; pass++) {
		isize first = order.count;
		for (isize i = 0; i < w.out_syms.count; i++) {
			tgMachoOutSym const *os = &w.out_syms.data[i];
			bool ext = (os->n_type & MACHO_N_EXT) != 0;
			bool undef = os->out_section < 0;
			i32 kind = !ext ? 0 : undef ? 2 : 1;
			if (kind == pass) tg_array_add(&order, (i32)i);
		}
		isize n = order.count - first;
		if (pass > 0 && n > 0) {
			// sorted by name, like the objects of other tools
			tgMachoSortKey *keys = (tgMachoSortKey *)calloc((usize)n, sizeof(tgMachoSortKey));
			TG_ASSERT(keys != NULL);
			for (isize k = 0; k < n; k++) {
				keys[k].name = w.out_syms.data[order.data[first+k]].name;
				keys[k].index = order.data[first+k];
			}
			qsort(keys, (usize)n, sizeof(tgMachoSortKey), tg_macho_sort_key_cmp);
			for (isize k = 0; k < n; k++) {
				order.data[first+k] = keys[k].index;
			}
			free(keys);
		}
		if (pass == 0) nlocal = (u32)n;
		if (pass == 1) nextdef = (u32)n;
		if (pass == 2) nundef = (u32)n;
	}
	for (isize i = 0; i < order.count; i++) {
		w.out_syms.data[order.data[i]].index = (u32)i;
	}

	// sections: the ones with contents, the zerofill ones last
	static struct { char const *sect, *seg; u32 flags; bool zerofill; } const fixed[tgMachoOut_COUNT] = {
		{"__text",        "__TEXT", MACHO_S_REGULAR | MACHO_S_ATTR_PURE_INSTRUCTIONS | MACHO_S_ATTR_SOME_INSTRUCTIONS, false},
		{"__const",       "__TEXT", MACHO_S_REGULAR, false},
		{"__const",       "__DATA", MACHO_S_REGULAR, false},
		{"__data",        "__DATA", MACHO_S_REGULAR, false},
		{"__thread_vars", "__DATA", MACHO_S_THREAD_LOCAL_VARIABLES, false},
		{"__thread_data", "__DATA", MACHO_S_THREAD_LOCAL_REGULAR, false},
		{"__debug_abbrev", "__DWARF", MACHO_S_REGULAR | MACHO_S_ATTR_DEBUG, false},
		{"__debug_info",   "__DWARF", MACHO_S_REGULAR | MACHO_S_ATTR_DEBUG, false},
		{"__debug_line",   "__DWARF", MACHO_S_REGULAR | MACHO_S_ATTR_DEBUG, false},
		{"__debug_ranges", "__DWARF", MACHO_S_REGULAR | MACHO_S_ATTR_DEBUG, false},
		{"__compact_unwind", "__LD", MACHO_S_REGULAR | MACHO_S_ATTR_DEBUG, false},
		{"__bss",         "__DATA", MACHO_S_ZEROFILL, true},
		{"__thread_bss",  "__DATA", MACHO_S_THREAD_LOCAL_ZEROFILL, true},
	};
	for (isize i = 0; i < tgMachoOut_COUNT; i++) {
		memmove(infos[i].sect, fixed[i].sect, strlen(fixed[i].sect));
		memmove(infos[i].seg, fixed[i].seg, strlen(fixed[i].seg));
		infos[i].flags = fixed[i].flags;
		infos[i].zerofill = fixed[i].zerofill;
	}
	// the fixed sections with contents, the named ones, then the zerofill ones of each
	isize nlayout = 0;
	for (i32 zerofill = 0; zerofill < 2; zerofill++) {
		for (isize i = 0; i < nout; i++) if (infos[i].zerofill == (zerofill != 0)) layout[nlayout++] = (i32)i;
	}
	// An empty section stays when a symbol is defined in it. __text always stays, like
	// clang's: the debug info's low_pc refers to it.
	keep[tgMachoOut_Text] = true;
	for (isize i = 0; i < w.out_syms.count; i++) {
		if (w.out_syms.data[i].out_section >= 0) keep[w.out_syms.data[i].out_section] = true;
	}
	i32 nsects = 0;
	i64 addr = 0;
	i64 file_end_addr = 0;
	for (isize li = 0; li < nlayout; li++) {
		i32 i = layout[li];
		if (sec_size[i] == 0 && !keep[i]) continue;
		addr = tg_align_up(addr, sec_align[i]);
		sect_addr[i] = addr;
		sect_number[i] = ++nsects;
		addr += sec_size[i];
		if (!infos[i].zerofill) file_end_addr = addr;
	}
	i64 vmsize = addr;
	if (nsects > 255) { // n_sect is one byte
		tg_set_error(m, "the object has %d sections, over Mach-O's limit of 255", nsects);
		ok = false;
	}
	if (!ok) goto done;

	u32 sizeofcmds = (u32)(sizeof(tgMachoSegmentCommand) + (usize)nsects*sizeof(tgMachoSection) +
	                       sizeof(tgMachoBuildVersion) + sizeof(tgMachoSymtabCommand) + sizeof(tgMachoDysymtabCommand));
	i64 data_start = tg_align_up((i64)(sizeof(tgMachoHeader) + sizeofcmds), 16);
	i64 max_align = 16;
	for (isize i = 0; i < nout; i++) {
		if (sect_number[i]) max_align = tg_max(max_align, sec_align[i]);
	}
	// section addresses only line up with file offsets when the data starts that aligned
	data_start = tg_align_up(data_start, max_align);

	for (isize i = 0; i < dwarf_addrs.count; i++) {
		tgMachoDwarfAddr const *da = &dwarf_addrs.data[i];
		tgMachoPendingReloc r = tg_macho_pending_reloc((i32)da->offset, da->ext_sym, MACHO_RELOC_UNSIGNED, false, 3, false);
		u64 value = 0;
		if (da->ext_sym < 0) {
			TG_ASSERT(sect_number[da->target] != 0);
			value = (u64)(sect_addr[da->target] + da->target_offset);
			r.sym = da->target;
			r.by_section = true;
		}
		tg_put_u64(sec[da->sect].data + da->offset, value);
		tg_array_add(&sec_relocs[da->sect], r);
	}

	// the whole size: section data, relocations, symbols and their names, with alignment
	isize total = data_start + file_end_addr + 8 + (isize)order.count*16 + 8 + 2 + 8;
	for (isize i = 0; i < nout; i++) total += sec_relocs[i].count*8;
	for (isize i = 0; i < order.count; i++) total += w.out_syms.data[order.data[i]].name.len + 1;
	tg_array_clear(out);
	tg_array_reserve(out, total);
	tg_array_resize(out, data_start + file_end_addr); // zeroed
	memset(out->data, 0, (usize)out->count);
	for (isize i = 0; i < nout; i++) {
		if (!sect_number[i] || infos[i].zerofill) continue;
		if (sec[i].count) memmove(out->data + data_start + sect_addr[i], sec[i].data, (usize)sec[i].count);
	}

	// relocations, with the final symbol numbers, in the order of the sections
	tgb_align(out, 8, 0);
	for (isize li = 0; li < nlayout; li++) {
		i32 i = layout[li];
		if (!sect_number[i]) continue;
		reloff[i] = out->count;
		for (isize k = 0; k < sec_relocs[i].count; k++) {
			tgMachoPendingReloc const *pr = &sec_relocs[i].data[k];
			u32 r_info;
			if (pr->by_section) {
				r_info = (u32)sect_number[pr->sym] | ((pr->pcrel ? 1u : 0u) << 24) | (pr->length << 25) | (pr->type << 28);
			} else {
				r_info = w.out_syms.data[pr->sym].index | ((pr->pcrel ? 1u : 0u) << 24) | (pr->length << 25) | (1u << 27) | (pr->type << 28);
			}
			tgb_u32(out, (u32)pr->address);
			tgb_u32(out, r_info);
		}
	}

	// the symbol and string tables
	tg_array_reserve(&strtab, 4096);
	tgb_u8(&strtab, ' ');
	tgb_u8(&strtab, 0);
	tgb_align(out, 8, 0);
	i64 symoff = out->count;
	for (isize i = 0; i < order.count; i++) {
		tgMachoOutSym const *os = &w.out_syms.data[order.data[i]];
		u32 n_strx = (u32)strtab.count;
		tgb_str(&strtab, os->name);
		u8 n_sect = 0;
		u64 n_value = 0;
		if (os->out_section >= 0) {
			TG_ASSERT(sect_number[os->out_section] != 0);
			n_sect = (u8)sect_number[os->out_section];
			n_value = (u64)(sect_addr[os->out_section] + os->offset);
		} else {
			n_value = (u64)os->offset; // a common symbol's size, else 0
		}
		tgb_u32(out, n_strx);
		tgb_u8(out, os->n_type);
		tgb_u8(out, n_sect);
		tgb_u16(out, os->n_desc);
		tgb_u64(out, n_value);
	}
	tgb_align(&strtab, 8, 0);
	i64 stroff = out->count;
	tgb_bytes(out, strtab.data, strtab.count);

	// header and load commands
	tg_array_reserve(&cmds, sizeofcmds);
	{
		char segname[16];
		memset(segname, 0, sizeof(segname));
		tgb_u32(&cmds, MACHO_LC_SEGMENT_64);
		tgb_u32(&cmds, (u32)(sizeof(tgMachoSegmentCommand) + (usize)nsects*sizeof(tgMachoSection)));
		tgb_bytes(&cmds, segname, 16);
		tgb_u64(&cmds, 0); // vmaddr
		tgb_u64(&cmds, (u64)vmsize);
		tgb_u64(&cmds, (u64)data_start);
		tgb_u64(&cmds, (u64)file_end_addr);
		tgb_u32(&cmds, 7); // maxprot
		tgb_u32(&cmds, 7); // initprot
		tgb_u32(&cmds, (u32)nsects);
		tgb_u32(&cmds, 0); // flags
		for (isize li = 0; li < nlayout; li++) {
			i32 i = layout[li];
			if (!sect_number[i]) continue;
			char sname[16], gname[16];
			memset(sname, 0, sizeof(sname));
			memset(gname, 0, sizeof(gname));
			tg_macho_set_name16(sname, infos[i].sect);
			tg_macho_set_name16(gname, infos[i].seg);
			u32 align_log2 = 0;
			while (((i64)1 << align_log2) < sec_align[i]) align_log2 += 1;
			u32 nreloc = (u32)sec_relocs[i].count;
			tgb_bytes(&cmds, sname, 16);
			tgb_bytes(&cmds, gname, 16);
			tgb_u64(&cmds, (u64)sect_addr[i]);
			tgb_u64(&cmds, (u64)sec_size[i]);
			tgb_u32(&cmds, infos[i].zerofill ? 0 : (u32)(data_start + sect_addr[i]));
			tgb_u32(&cmds, align_log2);
			tgb_u32(&cmds, nreloc ? (u32)reloff[i] : 0);
			tgb_u32(&cmds, nreloc);
			tgb_u32(&cmds, infos[i].flags);
			tgb_u32(&cmds, 0);
			tgb_u32(&cmds, 0);
			tgb_u32(&cmds, 0);
		}
	}
	{
		tgb_u32(&cmds, MACHO_LC_BUILD_VERSION);
		tgb_u32(&cmds, (u32)sizeof(tgMachoBuildVersion));
		tgb_u32(&cmds, MACHO_PLATFORM_MACOS);
		tgb_u32(&cmds, arm64 ? MACHO_MIN_MACOS_ARM64 : MACHO_MIN_MACOS_X86_64);
		tgb_u32(&cmds, 0); // sdk
		tgb_u32(&cmds, 0); // ntools
	}
	{
		tgb_u32(&cmds, MACHO_LC_SYMTAB);
		tgb_u32(&cmds, (u32)sizeof(tgMachoSymtabCommand));
		tgb_u32(&cmds, (u32)symoff);
		tgb_u32(&cmds, (u32)order.count);
		tgb_u32(&cmds, (u32)stroff);
		tgb_u32(&cmds, (u32)strtab.count);
	}
	{
		tgb_u32(&cmds, MACHO_LC_DYSYMTAB);
		tgb_u32(&cmds, (u32)sizeof(tgMachoDysymtabCommand));
		tgb_u32(&cmds, 0); // ilocalsym
		tgb_u32(&cmds, nlocal);
		tgb_u32(&cmds, nlocal); // iextdefsym
		tgb_u32(&cmds, nextdef);
		tgb_u32(&cmds, nlocal + nextdef); // iundefsym
		tgb_u32(&cmds, nundef);
		for (int z = 0; z < 12; z++) tgb_u32(&cmds, 0);
	}
	TG_ASSERT(cmds.count == (isize)sizeofcmds);

	tg_put_u32(out->data + 0,  MACHO_MH_MAGIC_64);
	tg_put_u32(out->data + 4,  arm64 ? MACHO_CPU_TYPE_ARM64 : MACHO_CPU_TYPE_X86_64);
	tg_put_u32(out->data + 8,  arm64 ? 0 : MACHO_CPU_SUBTYPE_X86_64_ALL);
	tg_put_u32(out->data + 12, MACHO_MH_OBJECT);
	tg_put_u32(out->data + 16, 4);
	tg_put_u32(out->data + 20, sizeofcmds);
	// the linker splits sections at symbols, so a weak duplicate drops only its own bytes
	tg_put_u32(out->data + 24, MACHO_MH_SUBSECTIONS_VIA_SYMBOLS);
	tg_put_u32(out->data + 28, 0);
	memmove(out->data + sizeof(tgMachoHeader), cmds.data, (usize)cmds.count);

done:
	for (isize i = 0; i < nout; i++) {
		tg_array_free(&sec[i]);
		tg_array_free(&sec_relocs[i]);
	}
	free(sec);
	free(sec_size);
	free(sec_align);
	free(sec_relocs);
	free(infos);
	free(sect_number);
	free(sect_addr);
	free(keep);
	free(reloff);
	free(layout);
	for (isize i = 0; i < w.out_syms.count; i++) free((void *)w.out_syms.data[i].name.text);
	tg_array_free(&w.out_syms);
	tg_array_free(&dwarf_addrs);
	tg_array_free(&order);
	tg_array_free(&strtab);
	tg_array_free(&cmds);
	free(sym_out);
	free(referenced);
	return ok;
}
