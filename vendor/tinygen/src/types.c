// The public types for the ABI (tyg_type), signatures (tyg_sig) and debug types
// (tyg_dtype). They live in the module's arena, as long as the module.

#include <ctype.h>
#include <stdarg.h>

////////////////////////////////////////////////////////////////
// Errors
////////////////////////////////////////////////////////////////

// Records why a public call failed, for tyg_error.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
TG_INTERNAL void tg_set_error(tgModule *m, char const *fmt, ...) {
	va_list va;
	if (m == NULL) return;
	va_start(va, fmt);
	vsnprintf(m->error, sizeof(m->error), fmt, va);
	va_end(va);
	m->has_error = true;
}

// A zero terminated copy of a name in the module's arena. NULL is the empty name.
TG_INTERNAL tgString tg_module_str(tgModule *m, char const *s) {
	isize len;
	char *p;
	if (s == NULL || s[0] == 0) return tg_str_make("", 0);
	len = (isize)strlen(s);
	p = (char *)tg_arena_alloc(&m->arena, len + 1, 1);
	memcpy(p, s, (usize)len);
	return tg_str_make(p, len);
}

////////////////////////////////////////////////////////////////
// Types for the ABI
////////////////////////////////////////////////////////////////

// Scalars do not depend on the module, so they are shared.
static tyg_type const tg_t_void = {tgT_Void, false, 0, 0, 1, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}};
static tyg_type const tg_t_f32  = {tgT_F32,  false, 0, 4, 4, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}};
static tyg_type const tg_t_f64  = {tgT_F64,  false, 0, 8, 8, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}};
static tyg_type const tg_t_ptr  = {tgT_Ptr,  false, 0, 8, 8, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}};
static tyg_type const tg_t_ints[2][4] = {
	{
		{tgT_Int, false,  8, 1, 1, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
		{tgT_Int, false, 16, 2, 2, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
		{tgT_Int, false, 32, 4, 4, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
		{tgT_Int, false, 64, 8, 8, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
	},
	{
		{tgT_Int, true,  8, 1, 1, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
		{tgT_Int, true, 16, 2, 2, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
		{tgT_Int, true, 32, 4, 4, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
		{tgT_Int, true, 64, 8, 8, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}},
	},
};

// long double. On x86-64 SysV it is the x87 extended type in 16 bytes. On arm64 macOS it
// is a double, which as a record of one double passes like one everywhere. On Windows x64
// it is MSVC's double; a record of one double would pass in an integer register there, so
// it keeps its own kind, which the Win64 ABI passes like a double. arm64 Linux has IEEE
// binary128, which the ABI code cannot express yet: its type is laid out right and fails
// where it is used, see tg_ld_supported.
static tyg_type const tg_t_f80     = {tgT_F80, false, 0, 16, 16, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}};
static tyg_type const tg_t_f80_win = {tgT_F80, false, 0, 8, 8, NULL, 0, NULL, 0, NULL, NULL, NULL, {NULL, 0, 0, NULL}};
static const tyg_field tg_t_f80_apple_fields[1] = {{&tg_t_f64, 0}};
static tyg_type const tg_t_f80_apple = {tgT_Record, false, 0, 8, 8, NULL, 0, tg_t_f80_apple_fields, 1, NULL, NULL, NULL, {NULL, 0, 0, NULL}};

// Whether long double works on the current target.
TG_INTERNAL bool tg_ld_supported(tgModule const *m) {
	if (tg_is_arm64(m)) return tg_is_darwin(m);
	return true;
}

// Whether t is or holds a long double the current target does not support.
TG_INTERNAL bool tg_t_unsupported_ld(tgModule const *m, tyg_type const *t) {
	i32 i;
	if (t == NULL || tg_ld_supported(m)) return false;
	switch (t->kind) {
	case tgT_F80:    return true;
	case tgT_Array:  return tg_t_unsupported_ld(m, t->elem);
	case tgT_Record:
		for (i = 0; i < t->field_count; i++) {
			if (tg_t_unsupported_ld(m, t->fields[i].type)) return true;
		}
		return false;
	}
	return false;
}

TG_INTERNAL bool tg_t_is_void(tyg_type const *t) { return t->kind == tgT_Void; }

const tyg_type *tyg_type_int(tyg_module *m, tyg_scalar s, int is_signed) {
	int sign = is_signed ? 1 : 0;
	switch (s) {
	case TYG_I8:  return &tg_t_ints[sign][0];
	case TYG_I16: return &tg_t_ints[sign][1];
	case TYG_I32: return &tg_t_ints[sign][2];
	case TYG_I64: return &tg_t_ints[sign][3];
	default: break;
	}
	tg_set_error(m, "tyg_type_int: %d is not an integer type", (int)s);
	return NULL;
}

// An integer from tyg_type_scalar is signed, like C's char, short, int and long on x86-64.
const tyg_type *tyg_type_scalar(tyg_module *m, tyg_scalar s) {
	switch (s) {
	case TYG_VOID: return &tg_t_void;
	case TYG_I8:
	case TYG_I16:
	case TYG_I32:
	case TYG_I64:  return tyg_type_int(m, s, 1);
	case TYG_F32:  return &tg_t_f32;
	case TYG_F64:  return &tg_t_f64;
	case TYG_PTR:  return &tg_t_ptr;
	case TYG_F80:
		if (m == NULL) return NULL;
		if (m->target.arch == TYG_ARCH_ARM64 && m->target.os == TYG_OS_DARWIN) return &tg_t_f80_apple;
		if (m->target.os == TYG_OS_WINDOWS) return &tg_t_f80_win;
		return &tg_t_f80;
	}
	tg_set_error(m, "tyg_type_scalar: unknown scalar %d", (int)s);
	return NULL;
}

const tyg_type *tyg_type_ptr(tyg_module *m) {
	(void)m;
	return &tg_t_ptr;
}

TG_INTERNAL const tyg_dtype *tg_dt_array(tyg_module *m, const tyg_dtype *elem, int64_t count);
TG_INTERNAL const tyg_dtype *tg_type_to_dtype(tgModule *m, const tyg_type *t);

const tyg_type *tyg_type_array(tyg_module *m, const tyg_type *elem, int64_t count) {
	tyg_type *t;
	if (m == NULL) return NULL;
	if (elem == NULL || tg_t_is_void(elem)) {
		tg_set_error(m, "tyg_type_array: the element type is missing or void");
		return NULL;
	}
	if (count > 0 && elem->size > 0 && count > INT64_MAX / elem->size) {
		tg_set_error(m, "tyg_type_array: bad count %lld", (long long)count);
		return NULL;
	}
	t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	t->kind  = tgT_Array;
	t->elem  = elem;
	t->count = count < 0 ? -1 : count;
	t->size  = count < 0 ? 0 : elem->size * count;
	t->align = elem->align;
	if (elem->dt != NULL || count < 0) {
		t->dt = tg_dt_array(m, tg_type_to_dtype(m, elem), count);
	}
	return t;
}

// Whether s is a C keyword or reserved prefix that cannot be a struct tag or member name.
TG_INTERNAL bool tg_is_c_keyword(char const *s) {
	static char const *const kw[] = {
		"auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else",
		"enum", "extern", "float", "for", "goto", "if", "inline", "int", "long", "register",
		"restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch", "typedef",
		"union", "unsigned", "void", "volatile", "while", "asm", "typeof", "alignas", "alignof",
		"bool", "true", "false", "nullptr", "static_assert", "thread_local", "constexpr",
	};
	if (strncmp(s, "tyg_", 4) == 0 || strncmp(s, "TYG_", 4) == 0) return true;
	for (isize i = 0; i < tg_count_of(kw); i++) {
		if (strcmp(s, kw[i]) == 0) return true;
	}
	return false;
}

// Whether s is a C identifier usable as a struct tag or member name.
TG_INTERNAL bool tg_is_ident(char const *s) {
	if (s == NULL || !(isalpha((unsigned char)s[0]) || s[0] == '_')) return false;
	for (char const *q = s; *q; q++) if (!(isalnum((unsigned char)*q) || *q == '_')) return false;
	return !tg_is_c_keyword(s);
}

TG_INTERNAL char *tg_arena_strdup(tgArena *a, char const *s) {
	usize n = strlen(s) + 1;
	char *d = (char *)tg_arena_alloc(a, (isize)n, 1);
	memcpy(d, s, n);
	return d;
}

int tyg_type_name(tyg_module *m, const tyg_type *record, const char *name, const char *const *field_names) {
	if (m == NULL) return 1;
	if (record == NULL || record == &tg_t_f80_apple || record->kind != tgT_Record || !tg_is_ident(name) || record->c_name != NULL) {
		tg_set_error(m, "tyg_type_name: a record not named yet, and an identifier");
		return 1;
	}
	if (tg_map_get(&m->c_type_ids, (u64)(uintptr_t)record) != NULL) {
		tg_set_error(m, "tyg_type_name: the record is already in the C output");
		return 1;
	}
	// a name another record has: name_2, name_3, ...
	// the C's struct tags, which the debug types' names share (c_dtags): taken, a suffix
	usize nlen = strlen(name);
	usize bcap = nlen + 32;
	char *buf = (char *)malloc(bcap);
	TG_ASSERT(buf != NULL);
	memcpy(buf, name, nlen + 1);
	for (int k = 2; tg_strmap_get(&m->c_dtags, tg_str(buf)) != NULL; k++) {
		snprintf(buf, bcap, "%s_%d", name, k);
	}
	tyg_type *t = (tyg_type *)record;
	t->c_name = tg_arena_strdup(&m->arena, buf);
	free(buf);
	tg_strmap_set(&m->c_dtags, tg_str(t->c_name), 1);
	if (field_names != NULL && record->field_count > 0) {
		char const **fs = (char const **)tg_arena_alloc(&m->arena, (isize)sizeof(char *) * record->field_count, 8);
		for (i32 i = 0; i < record->field_count; i++) {
			char const *f = field_names[i];
			bool ok = tg_is_ident(f);
			// avoid colliding with another field's auto-generated f<k> name
			if (ok && f[0] == 'f' && isdigit((unsigned char)f[1])) {
				char *end = NULL;
				long long idx = strtoll(f + 1, &end, 10);
				if (end != f + 1 && *end == 0 && idx >= 0 && idx < record->field_count && idx != i) ok = false;
			}
			for (i32 j = 0; ok && j < i; j++) ok = fs[j] == NULL || strcmp(fs[j], f) != 0;
			fs[i] = ok ? tg_arena_strdup(&m->arena, f) : NULL;
		}
		t->c_fields = fs;
	}
	tg_array_add(&m->c_named, record);
	return 0;
}

const tyg_type *tyg_type_record(tyg_module *m, int64_t size, int64_t align,
                                const tyg_field *fields, int count) {
	tyg_type *t;
	int i;
	if (m == NULL) return NULL;
	if (size < 0 || !tg_is_pow2(align) || size % align != 0) {
		tg_set_error(m, "tyg_type_record: bad size %lld or alignment %lld", (long long)size, (long long)align);
		return NULL;
	}
	if (count < 0 || (count > 0 && fields == NULL)) {
		tg_set_error(m, "tyg_type_record: bad field count %d", count);
		return NULL;
	}
	for (i = 0; i < count; i++) {
		tyg_type const *ft = fields[i].type;
		if (ft == NULL || tg_t_is_void(ft)) {
			tg_set_error(m, "tyg_type_record: field %d has no type or is void", i);
			return NULL;
		}
		if (fields[i].offset < 0 || fields[i].offset > size - ft->size) {
			tg_set_error(m, "tyg_type_record: field %d at offset %lld does not fit in %lld bytes",
			             i, (long long)fields[i].offset, (long long)size);
			return NULL;
		}
	}
	t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	t->kind  = tgT_Record;
	t->size  = size;
	t->align = align;
	t->field_count = count;
	if (count > 0) {
		tyg_field *copy = (tyg_field *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_field) * count, 16);
		memcpy(copy, fields, sizeof(tyg_field) * (usize)count);
		t->fields = copy;
	}
	return t;
}

int64_t tyg_type_size(const tyg_type *t)  { return t ? t->size : 0; }
int64_t tyg_type_align(const tyg_type *t) { return t ? t->align : 1; }

// SysV x86-64: {gp_offset, fp_offset, overflow_arg_area, reg_save_area}.
// AAPCS64 on Linux: {__stack, __gr_top, __vr_top, __gr_offs, __vr_offs}.
// Apple arm64 and Win64: a plain pointer.
int64_t tyg_va_list_size(tyg_module *m) {
	if (m == NULL) return 8;
	// Portable C needs room for the largest supported va_list (Linux arm64).
	if (tg_is_c_output(m) && (m->target.arch == TYG_ARCH_ANY || m->target.os == TYG_OS_ANY)) return 32;
	if (m->target.os == TYG_OS_WINDOWS) return 8;
	if (m->target.arch == TYG_ARCH_ARM64) return m->target.os == TYG_OS_DARWIN ? 8 : 32;
	return 24;
}

int64_t tyg_va_list_align(tyg_module *m) {
	(void)m;
	return 8;
}

tyg_sig *tyg_sig_new(tyg_module *m, const tyg_type *ret,
                     const tyg_type *const *params, int count, unsigned flags) {
	tyg_sig *s;
	int i;
	if (m == NULL) return NULL;
	if (count < 0 || (count > 0 && params == NULL)) {
		tg_set_error(m, "tyg_sig_new: bad parameter count %d", count);
		return NULL;
	}
	if (flags & ~(unsigned)(TYG_SIG_VARIADIC | TYG_SIG_RETURNS_TWICE | TYG_SIG_NORETURN | TYG_SIG_CONST)) {
		tg_set_error(m, "tyg_sig_new: unknown flags 0x%x", flags);
		return NULL;
	}
	if ((flags & TYG_SIG_RETURNS_NORMALLY) && (flags & (TYG_SIG_NORETURN | TYG_SIG_RETURNS_TWICE))) {
		tg_set_error(m, "tyg_sig_new: contradictory return guarantees");
		return NULL;
	}
	for (i = 0; i < count; i++) {
		if (params[i] == NULL || tg_t_is_void(params[i])) {
			tg_set_error(m, "tyg_sig_new: parameter %d has no type or is void", i);
			return NULL;
		}
	}
	s = (tyg_sig *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_sig), 16);
	s->m     = m;
	s->ret   = ret ? ret : &tg_t_void; // NULL is void
	s->count = count;
	s->flags = flags;
	if (count > 0) {
		s->params = (tyg_type const **)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type const *) * count, 16);
		memcpy((void *)s->params, params, sizeof(tyg_type const *) * (usize)count);
	}
	return s;
}

int tyg_sig_read_only(tyg_sig *sig, int index, int valid_storage) {
	if (sig == NULL) return 1;
	if (index < 0 || index >= sig->count || sig->params[index]->kind != tgT_Ptr) {
		tg_set_error(sig->m, "tyg_sig_read_only: parameter %d is not a pointer", index);
		return 1;
	}
	if (!sig->read_only) sig->read_only = tg_alloc_items(&sig->m->arena, u8, sig->count);
	sig->read_only[index] = valid_storage ? 2 : 1;
	return 0;
}

int tyg_sig_noalias(tyg_sig *sig, int index) {
	if (sig == NULL) return 1;
	if (index < 0 || index >= sig->count || sig->params[index]->kind != tgT_Ptr) {
		tg_set_error(sig->m, "tyg_sig_noalias: parameter %d is not a pointer", index);
		return 1;
	}
	if (!sig->noalias) sig->noalias = tg_alloc_items(&sig->m->arena, u8, sig->count);
	sig->noalias[index] = 1;
	return 0;
}

////////////////////////////////////////////////////////////////
// Debug types
////////////////////////////////////////////////////////////////

TG_INTERNAL tyg_dtype *tg_dt_new(tgModule *m, tgDtKind kind) {
	tyg_dtype *d = (tyg_dtype *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_dtype), 16);
	d->kind  = kind;
	d->align = 1;
	d->members.arena     = &m->arena;
	d->enumerators.arena = &m->arena;
	d->index = (i32)m->dtypes.count;
	tg_array_add(&m->dtypes, d);
	return d;
}

TG_INTERNAL const tyg_dtype *tg_dt_void(tyg_module *m) {
	if (m == NULL) return NULL;
	return tg_dt_new(m, tgDt_Void);
}

TG_INTERNAL const tyg_dtype *tg_dt_base(tyg_module *m, const char *name, int64_t size, tyg_dt_encoding enc) {
	tyg_dtype *d;
	if (m == NULL) return NULL;
	if (size <= 0 || (u32)enc > (u32)TYG_DT_BOOL) {
		tg_set_error(m, "tyg_dt_base: bad size %lld or encoding %d", (long long)size, (int)enc);
		return NULL;
	}
	d = tg_dt_new(m, tgDt_Base);
	d->name     = tg_module_str(m, name);
	d->encoding = (u8)enc;
	d->size     = size;
	d->align    = tg_is_pow2(size) ? tg_min(size, 16) : 1;
	return d;
}

TG_INTERNAL const tyg_dtype *tg_dt_pointer(tyg_module *m, const tyg_dtype *to) {
	tyg_dtype *d;
	if (m == NULL) return NULL;
	if (to == NULL) {
		tg_set_error(m, "tyg_dt_pointer: no target type");
		return NULL;
	}
	d = tg_dt_new(m, tgDt_Pointer);
	d->target = to;
	d->size   = 8;
	d->align  = 8;
	return d;
}

// A qualifier or typedef takes the size of its type when it is made, so one of a
// record that is completed later has size 0. Debug info does not need it.
TG_INTERNAL tyg_dtype *tg_dt_wrap(tgModule *m, tgDtKind kind, tyg_dtype const *t, char const *what) {
	tyg_dtype *d;
	if (t == NULL) {
		tg_set_error(m, "%s: no type", what);
		return NULL;
	}
	d = tg_dt_new(m, kind);
	d->target = t;
	d->size   = t->size;
	d->align  = t->align;
	return d;
}

TG_INTERNAL const tyg_dtype *tg_dt_const(tyg_module *m, const tyg_dtype *t) {
	if (m == NULL) return NULL;
	return tg_dt_wrap(m, tgDt_Const, t, "tyg_dt_const");
}

TG_INTERNAL const tyg_dtype *tg_dt_volatile(tyg_module *m, const tyg_dtype *t) {
	if (m == NULL) return NULL;
	return tg_dt_wrap(m, tgDt_Volatile, t, "tyg_dt_volatile");
}

TG_INTERNAL const tyg_dtype *tg_dt_typedef(tyg_module *m, const char *name, const tyg_dtype *t, tyg_file file, int line) {
	tyg_dtype *d;
	if (m == NULL) return NULL;
	if (name == NULL || name[0] == 0) {
		tg_set_error(m, "tyg_dt_typedef: no name");
		return NULL;
	}
	d = tg_dt_wrap(m, tgDt_Typedef, t, "tyg_dt_typedef");
	if (d == NULL) return NULL;
	d->name    = tg_module_str(m, name);
	d->file_id = file;
	d->line    = line;
	return d;
}

TG_INTERNAL const tyg_dtype *tg_dt_array(tyg_module *m, const tyg_dtype *elem, int64_t count) {
	tyg_dtype *d;
	if (m == NULL) return NULL;
	if (elem == NULL) {
		tg_set_error(m, "tyg_dt_array: no element type");
		return NULL;
	}
	if (count > 0 && elem->size > 0 && count > INT64_MAX / elem->size) {
		tg_set_error(m, "tyg_dt_array: bad count %lld", (long long)count);
		return NULL;
	}
	d = tg_dt_new(m, tgDt_Array);
	d->target = elem;
	d->count  = count < 0 ? -1 : count;
	d->size   = count < 0 ? 0 : elem->size * count;
	d->align  = elem->align;
	return d;
}

TG_INTERNAL const tyg_dtype *tg_dt_func(tyg_module *m, const tyg_dtype *ret, const tyg_dtype *const *params, int count, int variadic) {
	tyg_dtype *d;
	int i;
	if (m == NULL) return NULL;
	if (count < 0 || (count > 0 && params == NULL)) {
		tg_set_error(m, "tyg_dt_func: bad parameter count %d", count);
		return NULL;
	}
	for (i = 0; i < count; i++) {
		if (params[i] == NULL) {
			tg_set_error(m, "tyg_dt_func: parameter %d has no type", i);
			return NULL;
		}
	}
	d = tg_dt_new(m, tgDt_Func);
	d->target      = ret; // NULL is void
	d->variadic    = variadic != 0;
	d->param_count = count;
	if (count > 0) {
		d->params = (tyg_dtype const **)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_dtype const *) * count, 16);
		memcpy((void *)d->params, params, sizeof(tyg_dtype const *) * (usize)count);
	}
	return d;
}

TG_INTERNAL tyg_dtype *tg_dt_record(tyg_module *m, tyg_dt_record_kind kind, const char *name, tyg_file file, int line) {
	tyg_dtype *d;
	if (m == NULL) return NULL;
	if ((u32)kind > (u32)TYG_DT_CLASS) {
		tg_set_error(m, "tyg_dt_record: bad kind %d", (int)kind);
		return NULL;
	}
	d = tg_dt_new(m, tgDt_Record);
	d->record_kind = (u8)kind;
	d->name        = tg_module_str(m, name);
	d->file_id     = file;
	d->line        = line;
	return d;
}

TG_INTERNAL bool tg_dt_check_member(tgModule *m, tyg_dtype *rec, tyg_dtype const *t, char const *what) {
	if (rec == NULL || rec->kind != tgDt_Record) {
		tg_set_error(m, "%s: not a record", what);
		return false;
	}
	if (rec->complete) {
		tg_set_error(m, "%s: the record is already complete", what);
		return false;
	}
	if (t == NULL) {
		tg_set_error(m, "%s: no member type", what);
		return false;
	}
	return true;
}

TG_INTERNAL void tg_dt_member(tyg_module *m, tyg_dtype *rec, const char *name, const tyg_dtype *t, int64_t offset) {
	tgDtMember mem;
	if (m == NULL) return;
	if (!tg_dt_check_member(m, rec, t, "tyg_dt_member")) return;
	if (offset < 0) {
		tg_set_error(m, "tyg_dt_member: bad offset %lld", (long long)offset);
		return;
	}
	memset(&mem, 0, sizeof(mem));
	mem.name       = tg_module_str(m, name);
	mem.type       = t;
	mem.offset     = offset;
	mem.bit_offset = offset * 8;
	tg_array_add(&rec->members, mem);
}

// bit_offset counts from the start of the record. `offset` is the start of the
// storage unit of t's size that holds the field, or its first byte when t has no size.
TG_INTERNAL void tg_dt_bitfield(tyg_module *m, tyg_dtype *rec, const char *name, const tyg_dtype *t, int64_t bit_offset, int bit_size) {
	tgDtMember mem;
	if (m == NULL) return;
	if (!tg_dt_check_member(m, rec, t, "tyg_dt_bitfield")) return;
	if (bit_offset < 0 || bit_size <= 0 || bit_size > 64) {
		tg_set_error(m, "tyg_dt_bitfield: bad bit offset %lld or size %d", (long long)bit_offset, bit_size);
		return;
	}
	memset(&mem, 0, sizeof(mem));
	mem.name       = tg_module_str(m, name);
	mem.type       = t;
	mem.offset     = t->size > 0 ? (bit_offset / (t->size*8)) * t->size : bit_offset / 8;
	mem.bit_offset = bit_offset;
	mem.bit_size   = bit_size;
	tg_array_add(&rec->members, mem);
}

TG_INTERNAL void tg_dt_record_complete(tyg_module *m, tyg_dtype *rec, int64_t size, int64_t align) {
	if (m == NULL) return;
	if (rec == NULL || rec->kind != tgDt_Record) {
		tg_set_error(m, "tyg_dt_record_complete: not a record");
		return;
	}
	if (size < 0 || !tg_is_pow2(align)) {
		tg_set_error(m, "tyg_dt_record_complete: bad size %lld or alignment %lld", (long long)size, (long long)align);
		return;
	}
	rec->size     = size;
	rec->align    = align;
	rec->complete = true;
}

TG_INTERNAL tyg_dtype *tg_dt_enum(tyg_module *m, const char *name, const tyg_dtype *underlying, tyg_file file, int line) {
	tyg_dtype *d;
	if (m == NULL) return NULL;
	if (underlying == NULL) {
		tg_set_error(m, "tyg_dt_enum: no underlying type");
		return NULL;
	}
	d = tg_dt_new(m, tgDt_Enum);
	d->name    = tg_module_str(m, name);
	d->target  = underlying;
	d->size    = underlying->size;
	d->align   = underlying->align;
	d->file_id = file;
	d->line    = line;
	return d;
}

TG_INTERNAL void tg_dt_enumerator(tyg_module *m, tyg_dtype *e, const char *name, int64_t value) {
	tgDtEnumerator en;
	if (m == NULL) return;
	if (e == NULL || e->kind != tgDt_Enum) {
		tg_set_error(m, "tyg_dt_enumerator: not an enum");
		return;
	}
	if (name == NULL || name[0] == 0) {
		tg_set_error(m, "tyg_dt_enumerator: no name");
		return;
	}
	en.name  = tg_module_str(m, name);
	en.value = value;
	tg_array_add(&e->enumerators, en);
}

////////////////////////////////////////////////////////////////
// Unified types (bridging tyg_type <-> internal tyg_dtype)
////////////////////////////////////////////////////////////////

TG_INTERNAL const tyg_dtype *tg_type_to_dtype(tgModule *m, const tyg_type *t) {
	if (m == NULL || t == NULL) return NULL;
	if (t->dt != NULL) return t->dt;
	switch (t->kind) {
	case tgT_Void: return tg_dt_void(m);
	case tgT_Int: {
		static char const *const snames[4] = {"int8_t", "int16_t", "int32_t", "int64_t"};
		static char const *const unames[4] = {"uint8_t", "uint16_t", "uint32_t", "uint64_t"};
		int idx = t->bits <= 8 ? 0 : t->bits <= 16 ? 1 : t->bits <= 32 ? 2 : 3;
		return tg_dt_base(m, t->is_signed ? snames[idx] : unames[idx], t->size,
		                  t->is_signed ? TYG_DT_SIGNED : TYG_DT_UNSIGNED);
	}
	case tgT_F32: return tg_dt_base(m, "float", 4, TYG_DT_FLOAT);
	case tgT_F64: return tg_dt_base(m, "double", 8, TYG_DT_FLOAT);
	case tgT_F80: return tg_dt_base(m, "long double", t->size, TYG_DT_FLOAT);
	case tgT_Ptr: return tg_dt_pointer(m, tg_dt_void(m));
	case tgT_Array: return tg_dt_array(m, tg_type_to_dtype(m, t->elem), t->count);
	case tgT_Record: {
		tyg_dtype *rec = tg_dt_record(m, TYG_DT_STRUCT, t->c_name, 0, 0);
		for (i32 i = 0; i < t->field_count; i++) {
			char fbuf[32];
			char const *fn = (t->c_fields && t->c_fields[i]) ? t->c_fields[i] : NULL;
			if (fn == NULL) { snprintf(fbuf, sizeof(fbuf), "f%d", i); fn = fbuf; }
			tg_dt_member(m, rec, fn, tg_type_to_dtype(m, t->fields[i].type), t->fields[i].offset);
		}
		tg_dt_record_complete(m, rec, t->size, t->align);
		return rec;
	}
	}
	return tg_dt_void(m);
}

const tyg_type *tyg_type_void(tyg_module *m) {
	return tyg_type_scalar(m, TYG_VOID);
}

const tyg_type *tyg_type_base(tyg_module *m, const char *name, int64_t size, tyg_dt_encoding enc) {
	const tyg_dtype *d = tg_dt_base(m, name, size, enc);
	if (d == NULL) return NULL;
	tyg_type *t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	t->size = d->size;
	t->align = d->align;
	t->dt = d;
	if (enc == TYG_DT_FLOAT) {
		if (size == 4) t->kind = tgT_F32;
		else if (size == 8) t->kind = tgT_F64;
		else t->kind = tgT_F80;
	} else {
		t->kind = tgT_Int;
		t->bits = (i32)(size * 8);
		t->is_signed = (enc == TYG_DT_SIGNED || enc == TYG_DT_SIGNED_CHAR);
	}
	return t;
}

const tyg_type *tyg_type_ptr_to(tyg_module *m, const tyg_type *to) {
	if (m == NULL) return NULL;
	const tyg_dtype *to_dt = to ? tg_type_to_dtype(m, to) : tg_dt_void(m);
	const tyg_dtype *d = tg_dt_pointer(m, to_dt);
	if (d == NULL) return NULL;
	tyg_type *t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	t->kind = tgT_Ptr;
	t->size = 8;
	t->align = 8;
	t->dt = d;
	return t;
}

TG_INTERNAL const tyg_type *tg_type_wrap(tgModule *m, const tyg_type *inner, const tyg_dtype *d) {
	if (d == NULL) return NULL;
	tyg_type *t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	*t = *inner;
	memset(&t->rec_fields, 0, sizeof(t->rec_fields));
	t->dt = d;
	return t;
}

const tyg_type *tyg_type_const(tyg_module *m, const tyg_type *t) {
	if (m == NULL || t == NULL) { if (m) tg_set_error(m, "tyg_type_const: no type"); return NULL; }
	return tg_type_wrap(m, t, tg_dt_const(m, tg_type_to_dtype(m, t)));
}

const tyg_type *tyg_type_volatile(tyg_module *m, const tyg_type *t) {
	if (m == NULL || t == NULL) { if (m) tg_set_error(m, "tyg_type_volatile: no type"); return NULL; }
	return tg_type_wrap(m, t, tg_dt_volatile(m, tg_type_to_dtype(m, t)));
}

const tyg_type *tyg_type_typedef(tyg_module *m, const char *name, const tyg_type *t, tyg_file file, int line) {
	if (m == NULL || t == NULL) { if (m) tg_set_error(m, "tyg_type_typedef: no type"); return NULL; }
	return tg_type_wrap(m, t, tg_dt_typedef(m, name, tg_type_to_dtype(m, t), file, line));
}

const tyg_type *tyg_type_func(tyg_module *m, const tyg_type *ret, const tyg_type *const *params, int count, int variadic) {
	if (m == NULL) return NULL;
	if (count < 0 || (count > 0 && params == NULL)) {
		tg_set_error(m, "tyg_type_func: bad parameter count %d", count);
		return NULL;
	}
	const tyg_dtype **pdt = NULL;
	if (count > 0) {
		pdt = (const tyg_dtype **)tg_arena_alloc(&m->arena, (isize)sizeof(const tyg_dtype *) * count, 16);
		for (int i = 0; i < count; i++) {
			if (params[i] == NULL) { tg_set_error(m, "tyg_type_func: parameter %d has no type", i); return NULL; }
			pdt[i] = tg_type_to_dtype(m, params[i]);
		}
	}
	const tyg_dtype *d = tg_dt_func(m, ret ? tg_type_to_dtype(m, ret) : NULL, pdt, count, variadic);
	if (d == NULL) return NULL;
	tyg_type *t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	t->kind = tgT_Void;
	t->align = 1;
	t->dt = d;
	return t;
}

tyg_type *tyg_type_record_begin(tyg_module *m, tyg_dt_record_kind kind, const char *name, tyg_file file, int line) {
	tyg_dtype *d = tg_dt_record(m, kind, name, file, line);
	if (d == NULL) return NULL;
	tyg_type *t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	t->kind = tgT_Record;
	t->align = 1;
	t->dt = d;
	t->rec_fields.arena = &m->arena;
	return t;
}

void tyg_type_member(tyg_module *m, tyg_type *rec, const char *name, const tyg_type *t, int64_t offset) {
	if (m == NULL || rec == NULL || rec->kind != tgT_Record || rec->dt == NULL) {
		if (m) tg_set_error(m, "tyg_type_member: not a record");
		return;
	}
	if (t == NULL) { tg_set_error(m, "tyg_type_member: no member type"); return; }
	tg_dt_member(m, (tyg_dtype *)rec->dt, name, tg_type_to_dtype(m, t), offset);
	if (!tg_t_is_void(t) && offset >= 0) {
		tyg_field f = {t, offset};
		tg_array_add(&rec->rec_fields, f);
	}
}

void tyg_type_bitfield(tyg_module *m, tyg_type *rec, const char *name, const tyg_type *t, int64_t bit_offset, int bit_size) {
	if (m == NULL || rec == NULL || rec->kind != tgT_Record || rec->dt == NULL) {
		if (m) tg_set_error(m, "tyg_type_bitfield: not a record");
		return;
	}
	if (t == NULL) { tg_set_error(m, "tyg_type_bitfield: no member type"); return; }
	tg_dt_bitfield(m, (tyg_dtype *)rec->dt, name, tg_type_to_dtype(m, t), bit_offset, bit_size);
}

void tyg_type_record_complete(tyg_module *m, tyg_type *rec, int64_t size, int64_t align) {
	if (m == NULL || rec == NULL || rec->kind != tgT_Record || rec->dt == NULL) {
		if (m) tg_set_error(m, "tyg_type_record_complete: not a record");
		return;
	}
	tg_dt_record_complete(m, (tyg_dtype *)rec->dt, size, align);
	if (size < 0 || !tg_is_pow2(align)) return;
	rec->size = size;
	rec->align = align;
	if (rec->rec_fields.count > 0) {
		rec->field_count = (i32)rec->rec_fields.count;
		rec->fields = rec->rec_fields.data;
	}
}

tyg_type *tyg_type_enum(tyg_module *m, const char *name, const tyg_type *underlying, tyg_file file, int line) {
	if (m == NULL) return NULL;
	if (underlying == NULL) { tg_set_error(m, "tyg_type_enum: no underlying type"); return NULL; }
	tyg_dtype *d = tg_dt_enum(m, name, tg_type_to_dtype(m, underlying), file, line);
	if (d == NULL) return NULL;
	tyg_type *t = (tyg_type *)tg_arena_alloc(&m->arena, (isize)sizeof(tyg_type), 16);
	*t = *underlying;
	memset(&t->rec_fields, 0, sizeof(t->rec_fields));
	t->dt = d;
	return t;
}

void tyg_type_enumerator(tyg_module *m, tyg_type *e, const char *name, int64_t value) {
	if (m == NULL || e == NULL || e->dt == NULL) {
		if (m) tg_set_error(m, "tyg_type_enumerator: not an enum");
		return;
	}
	tg_dt_enumerator(m, (tyg_dtype *)e->dt, name, value);
}
