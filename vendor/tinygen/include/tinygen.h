/*
 * tinygen: a tiny, fast code generator for debug builds.
 * Copyright (c) 2026 BB. zlib license, see LICENSE.
 *
 * A front end builds procedures in a small IR through this API. tinygen lowers
 * them to x86-64 or arm64 machine code and writes an ELF, COFF or Mach-O
 * object with DWARF or CodeView debug info. The object follows the platform's
 * C ABI (System V x86-64, Win64, AAPCS64, Apple arm64), so it links with C compiler
 * objects for those ABIs. With TYG_OUTPUT_C the
 * same IR becomes a C99 source file instead, for a C compiler to optimize.
 *
 * tinygen exists to make debug builds fast. It only optimizes where that is cheap and
 * local: it folds constants, reuses repeated loads, forwards copies and removes dead
 * values.
 *
 * Model
 * -----
 * Scalars (integers, floats, pointers) live in virtual registers, `tyg_val`.
 * Everything else lives in memory and is reached through a `tyg_addr`.
 * Pointers have scalar type TYG_PTR.
 *
 * Module-owned handles live until tyg_module_free: tyg_sym, tyg_type, tyg_sig, tyg_file and
 * the C header text. Procedure-owned handles belong to one procedure: the tyg_proc, its
 * tyg_val, tyg_block and tyg_local, tyg_addr values that name them, and the string from
 * tyg_proc_dump. They expire when the procedure ends, whether tyg_proc_end succeeds or
 * fails, or at tyg_proc_abort. Do not keep one for the next procedure.
 * A module is not thread safe: build it from one thread.
 *
 * Errors
 * ------
 * Check each call's return value for failure. tyg_error(m) returns the latest
 * recorded diagnostic, if any. A later successful call leaves it in place; only
 * tyg_error_clear clears it. Not every failure records one. While a procedure
 * is open, a failing builder records the first failure for tyg_proc_end, which
 * reports it and discards the procedure.
 *
 * tyg_proc_begin reports some errors at once, as NULL: a NULL module, a procedure already
 * open, a bad symbol, a missing or foreign signature, or a TYG_SYM_DECLARED symbol in C
 * output. Other errors wait for tyg_proc_end,
 * for example a symbol that is already defined (a duplicate definition) or a signature the
 * target cannot lower. So a non-NULL tyg_proc is not yet a success: finish it with
 * tyg_proc_end or tyg_proc_abort, and never leave it open. A failed procedure leaves the
 * module usable. An undefined symbol can be defined later. A rejected duplicate leaves
 * the original definition intact.
 *
 * A call given a NULL module does nothing and fails the same way: it returns nonzero, NULL,
 * TYG_NO_SYM or 0 (a file id), and records no error, as there is no module to hold it. Four
 * type constructors still work with a NULL m, as they need no module state: tyg_type_scalar (but
 * not TYG_F80, whose layout depends on the target), tyg_type_int (for an integer scalar),
 * tyg_type_ptr and tyg_type_void. So do tyg_va_list_size, which returns 8 then, and
 * tyg_va_list_align. Every other call that takes a module does nothing and fails.
 * Data and symbol sizes, offsets and alignments are limited to 2^31 - 1 bytes (the 32-bit
 * fields of COFF and Mach-O); a larger one is an ordinary error. Object files cap alignment
 * lower: 8192 bytes on COFF, the most a section header holds, and 32768 bytes for a Mach-O
 * common symbol, whose 4-bit field holds log2 15 at most.
 *
 * Memory
 * ------
 * Running out of memory aborts the process, and so does a size too large to address (an arena
 * allocation of 2^62 bytes or more, an array of more than 2^63 - 1 bytes). tinygen prints
 * "tinygen: file:line: assertion failed" to stderr and calls abort(). An embedder that wants
 * another policy defines TG_ABORT while compiling src/tinygen.c, for example
 * -DTG_ABORT()=my_oom_handler() with my_oom_handler declared before the first use, for example
 * by -include my_oom.h; it must not return.
 *
 * tyg_module_new is the one exception: it returns NULL when it cannot allocate the module.
 */
#ifndef TINYGEN_H
#define TINYGEN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TYG_VERSION_MAJOR 0
#define TYG_VERSION_MINOR 2

/* -------------------------------------------------------------------------
 * Targets and modules
 * ------------------------------------------------------------------------- */

typedef enum tyg_arch { TYG_ARCH_X64, TYG_ARCH_ARM64, TYG_ARCH_ANY } tyg_arch;
typedef enum tyg_os   { TYG_OS_LINUX, TYG_OS_DARWIN, TYG_OS_WINDOWS, TYG_OS_ANY } tyg_os;

/* What tyg_module_write writes: an object file, or with TYG_OUTPUT_C a C99 source file for
 * the target's arch and os (or portable C when arch/os is TYG_*_ANY). */
typedef enum tyg_output { TYG_OUTPUT_OBJECT = 0, TYG_OUTPUT_C } tyg_output;

/* The debug info format. DEFAULT is the platform's: DWARF, CodeView on Windows for the
 * Microsoft debuggers. DWARF writes DWARF on Windows too, in the COFF object, for gdb,
 * lldb and the MinGW toolchain. README.md lists what each debugger shows of each format. */
typedef enum tyg_debug_format {
	TYG_DEBUG_NONE    = 0,
	TYG_DEBUG_DEFAULT = 1,
	TYG_DEBUG_DWARF   = 2,
} tyg_debug_format;

/* How hard tyg_proc_end works on the code. FAST compiles quicker into larger, slower code: it
 * skips IR passes and keeps only the values that live in one block in registers. The C output
 * ignores it. */
typedef enum tyg_opt { TYG_OPT_DEFAULT = 0, TYG_OPT_FAST } tyg_opt;

typedef struct tyg_target {
	tyg_arch         arch;
	tyg_os           os;
	int              pic;       /* position independent code: data of foreign symbols through the GOT */
	tyg_debug_format debug_info;
	tyg_output       output;
	int              verify_ir; /* run IR verification after each pass in tyg_proc_end */
	tyg_opt          opt;
} tyg_target;

/* The target this library was compiled for. */
tyg_target tyg_host_target(void);
/* A portable C99 output target (TYG_ARCH_ANY, TYG_OS_ANY, TYG_OUTPUT_C). */
tyg_target tyg_c_target(void);

typedef struct tyg_module tyg_module;

/* Returns NULL for unsupported or invalid targets or if the initial module allocation
 * fails. Later allocation failures may abort. Native output supports x86-64 and arm64 on
 * Linux (ELF) and macOS (Mach-O), and x86-64 on Windows (COFF). */
tyg_module *tyg_module_new(tyg_target target, const char *source_name);
void        tyg_module_free(tyg_module *m);

/* The source language for the debug info: any DWARF DW_LANG_* code. The default
 * is TYG_LANG_C99. */
typedef enum tyg_language {
	TYG_LANG_C89         = 0x01,
	TYG_LANG_C           = 0x02,
	TYG_LANG_C_PLUS_PLUS = 0x04,
	TYG_LANG_C99         = 0x0c,
	TYG_LANG_D           = 0x13,
	TYG_LANG_GO          = 0x16,
	TYG_LANG_RUST        = 0x1c,
	TYG_LANG_C11         = 0x1d,
	TYG_LANG_SWIFT       = 0x1e,
	TYG_LANG_ZIG         = 0x27,
	TYG_LANG_C17         = 0x2c,
	TYG_LANG_C23         = 0x3e,
} tyg_language;
int tyg_module_language(tyg_module *m, uint16_t language);

/* Writes the object file, or the C source with TYG_OUTPUT_C. Returns 0 on success.
 * It emits before opening the file. A failed emit or open leaves the existing file intact.
 * Once the file opens, a write or close failure can leave it truncated. To keep an existing
 * artifact, write to a temporary file in the same directory and use your platform's
 * replacement operation after tyg_module_write succeeds. Check the replacement separately.
 * tyg_module_emit writes nothing. Both fail while a procedure is open.
 * In the C output, TYG_STACK_POINTER and TYG_STACK_RESTORE are not supported: the
 * procedure fails. Named sections, aliases, common, weak and the
 * visibilities become attributes of the C compiler, which decides whether the
 * platform has them. The C output is ABI sensitive: it leaves the layout of calls,
 * structs and va_list to the C compiler that builds it, so a front end that needs exact
 * sizes or offsets must use a concrete target (not TYG_ARCH_ANY or TYG_OS_ANY) and build
 * the C with that target's compiler. */
int tyg_module_write(tyg_module *m, const char *path);
/* The object file (or C source) in memory. Every tyg_module_emit and tyg_module_write
 * rewrites this buffer, so the bytes are valid until the next of those calls or
 * tyg_module_free. */
int tyg_module_emit(tyg_module *m, const uint8_t **bytes, size_t *size);

/* Per-module timing hooks, for a host that measures where the time goes. tinygen calls `begin`
 * with a stage's name (a string literal) when the stage starts and `end` when it stops; stages
 * nest. NULL, NULL (the default) turns them off. */
void tyg_module_trace(tyg_module *m, void (*begin)(void *ctx, const char *name),
                      void (*end)(void *ctx), void *ctx);

/* The latest diagnostic, or NULL. A failing call usually records one, and a successful call
 * does not clear it, so check return values first. tyg_error_clear resets it. */
const char *tyg_error(tyg_module *m);
void        tyg_error_clear(tyg_module *m);

/* C output: appends `text` to the C that is printed verbatim after tinygen's prelude and
 * before everything the module declares (types, symbols, data, procedures), for example
 * `#include "runtime.h"`. Calls append in order, each followed by a newline. Pair it with
 * TYG_SYM_DECLARED for the symbols the text declares. Object output ignores it. */
void tyg_c_header(tyg_module *m, const char *text);

/* -------------------------------------------------------------------------
 * Symbols and data
 * ------------------------------------------------------------------------- */

typedef int32_t tyg_sym;
#define TYG_NO_SYM (-1)

enum {
	TYG_SYM_FUNC    = 1 << 0,
	TYG_SYM_GLOBAL  = 1 << 1, /* visible to other objects */
	TYG_SYM_WEAK    = 1 << 2,
	TYG_SYM_HIDDEN  = 1 << 3, /* global within the linked image only */
	TYG_SYM_FOREIGN = 1 << 4, /* may be defined in a shared library: data through the GOT; on
	                           * Windows no effect, see TYG_SYM_DLLIMPORT */
	TYG_SYM_TLS     = 1 << 5,
	TYG_SYM_EXPORT  = 1 << 6, /* exported from a shared library or DLL */
	/* ELF: visible to other objects, but references from within the linked image bind to
	 * this definition. Mach-O has no such visibility and treats it as default, like
	 * clang; COFF ignores it. TYG_SYM_HIDDEN wins over it. */
	TYG_SYM_PROTECTED = 1 << 7,
	/* C output: the text given to tyg_c_header declares this symbol. The C then has no
	 * prototype, extern declaration or asm label for it, and uses the name as it is, so
	 * the name must be a C identifier that tinygen does not reserve (keywords, libc and
	 * math names, tyg_*, TYG_*, names ending in _t, v1, l1, B1, p1, all-uppercase names):
	 * otherwise tyg_symbol fails. Defining the symbol in this module is an error. Calls
	 * convert the arguments to the parameter types of the tyg_sig and C converts them to
	 * the header's parameter types, so `void *` fits any pointer parameter; that the
	 * header's declaration and the tyg_sig agree is up to the host. Object output ignores
	 * the flag. */
	TYG_SYM_DECLARED = 1 << 8,
	/* Windows: __declspec(dllimport), data that a DLL defines. It is read through the import
	 * table (__imp_<name>), which only a DLL's data needs: a symbol of the executable itself,
	 * from another object, is reached directly, and the linker warns (LNK4217) when such a
	 * symbol is imported. The other platforms ignore it. */
	TYG_SYM_DLLIMPORT = 1 << 9,
};

typedef enum tyg_section {
	TYG_SECTION_RODATA,
	TYG_SECTION_DATA,
	TYG_SECTION_BSS,
	TYG_SECTION_TDATA,
	TYG_SECTION_TBSS,
} tyg_section;

/* Declares a symbol, or returns the existing one with the same name. Names are the C
 * names: on macOS the Mach-O writer adds the leading underscore, so "printf" refers to
 * the symbol `_printf`. */
tyg_sym tyg_symbol(tyg_module *m, const char *name, unsigned flags);
/* Creates a fresh, unique module-private symbol (never merges with an existing symbol).
 * `hint` may be NULL. Strips TYG_SYM_GLOBAL. */
tyg_sym tyg_symbol_local(tyg_module *m, const char *hint, unsigned flags);
int     tyg_symbol_add_flags(tyg_module *m, tyg_sym sym, unsigned flags);

/* Defines a data symbol. `bytes` is NULL for the zero-filled sections. */
int tyg_data(tyg_module *m, tyg_sym sym, tyg_section section,
             const void *bytes, int64_t size, int64_t align);
/* Stores the address of `target` + addend at `offset` in the data of `sym`. `size` is 8,
 * or 4 except on macOS. */
int tyg_data_reloc(tyg_module *m, tyg_sym sym, int64_t offset, int size,
                   tyg_sym target, int64_t addend);

/* Structured data builder: appends bytes, zero padding, and pointer relocations into a
 * data symbol without manual offset tracking or pre-allocated zero buffers. */
int  tyg_data_begin(tyg_module *m, tyg_sym sym, tyg_section section, int64_t align);
void tyg_data_bytes(tyg_module *m, const void *bytes, int64_t size);
void tyg_data_zero(tyg_module *m, int64_t size);
void tyg_data_ptr(tyg_module *m, tyg_sym target, int64_t addend);
int  tyg_data_end(tyg_module *m);

/* Named sections, aliases and common symbols, on every target.
 *
 * A section name is used as it is. On COFF the linker's $ grouping applies: for example
 * ".CRT$XCU" holds constructors. On Mach-O a name is "segment,section" as in clang's
 * section attribute, each part 1 to 16 bytes; a name without a comma is the section, in
 * __TEXT for code and read-only data without relocations, else in __DATA. Mach-O's
 * "__mod_init_func" and "__mod_term_func" get their section types. Thread local named
 * sections (TYG_SECF_TLS) are ELF only: elsewhere the call fails.
 *
 * Flags of a named section. It is always allocated (loaded). */
enum {
	TYG_SECF_WRITE = 1 << 0, /* writable */
	TYG_SECF_TLS   = 1 << 1, /* thread local */
	TYG_SECF_ZERO  = 1 << 2, /* zero filled, takes no room in the object */
	TYG_SECF_EXEC  = 1 << 3, /* executable: code, see tyg_proc_section; not with TLS or ZERO */
};

/* Defines a data symbol in the section called `section` (for example
 * ".init_array" or a name from the source), made on first use with `flags`
 * (TYG_SECF_*). Every definition in one section gives the same flags. On ELF,
 * the .init_array, .fini_array and .preinit_array names, and their ".N"
 * priority forms, get those section types. */
int tyg_data_named(tyg_module *m, tyg_sym sym, const char *section, unsigned flags,
                   const void *bytes, int64_t size, int64_t align);

/* Makes `alias` another name for `target`, which must be defined in this
 * module by the time the object is written. */
int tyg_alias(tyg_module *m, tyg_sym alias, tyg_sym target);

/* Makes `sym`, a global data symbol, a common symbol: zero filled data the
 * linker merges with the other objects' common symbols and definitions. On COFF
 * the linker aligns a common symbol by its size, up to 32 bytes, so tinygen
 * writes the size raised to the alignment, up to 32. An alignment over 32 relies
 * on a -aligncomm directive: lld-link and GNU ld honour it, and MSVC link.exe
 * does not, capping common alignment at 32 bytes. */
int tyg_common(tyg_module *m, tyg_sym sym, int64_t size, int64_t align);

/* -------------------------------------------------------------------------
 * Types for the ABI
 *
 * Calls need the C type of each parameter, because the ABI classifies
 * aggregates by their fields. A record lists its fields at their offsets;
 * fields may overlap, which describes a union. A bitfield is described by
 * its storage unit.
 * ------------------------------------------------------------------------- */

typedef struct tyg_type tyg_type;

typedef enum tyg_scalar {
	TYG_VOID,
	TYG_I8,
	TYG_I16,
	TYG_I32,
	TYG_I64,
	TYG_F32,
	TYG_F64,
	TYG_F80, /* C's long double: only for tyg_type_scalar, see "long double" below */
	TYG_PTR, /* pointer value (64-bit on x86-64/arm64, typed char* in C output) */
} tyg_scalar;

typedef struct tyg_field {
	const tyg_type *type;
	int64_t         offset;
} tyg_field;

const tyg_type *tyg_type_scalar(tyg_module *m, tyg_scalar s);
/* A signed or unsigned integer; matters for extension of small ints in calls. */
const tyg_type *tyg_type_int(tyg_module *m, tyg_scalar s, int is_signed);
const tyg_type *tyg_type_ptr(tyg_module *m);
const tyg_type *tyg_type_array(tyg_module *m, const tyg_type *elem, int64_t count);
const tyg_type *tyg_type_record(tyg_module *m, int64_t size, int64_t align,
                                const tyg_field *fields, int count);
/* Names a record for the C output, before anything is printed with it: `struct name`, its fields
 * field_names[i] (NULL, or a NULL entry: f<i>). A name another record has gets a suffix; a field
 * name that is not an identifier or repeats one stays f<i>. Returns 0 on success. */
int tyg_type_name(tyg_module *m, const tyg_type *record, const char *name, const char *const *field_names);

int64_t tyg_type_size(const tyg_type *t);
int64_t tyg_type_align(const tyg_type *t);

/* The size and alignment of the target's va_list, for the front end's layout. For a
 * concrete native target they are exact: 24 on System V x86-64, 32 on AAPCS64 Linux, 8
 * on Win64 and Apple arm64, aligned to 8.
 * For C output with TYG_ARCH_ANY or TYG_OS_ANY, tinygen does not know the C compiler's
 * va_list: the answer is a conservative 32 bytes aligned to 8, which holds a va_list on
 * every supported ABI but is not its exact sizeof. When the C has va operations
 * (tyg_va_start, tyg_va_arg, tyg_va_copy), it checks that the compiler's va_list fits that
 * size and alignment, and the C compiler rejects the file if it does not. A front end
 * that needs the exact layout names a concrete target. */
int64_t tyg_va_list_size(tyg_module *m);
int64_t tyg_va_list_align(tyg_module *m);

typedef struct tyg_sig tyg_sig;

enum {
	TYG_SIG_VARIADIC      = 1 << 0,
	TYG_SIG_RETURNS_TWICE = 1 << 1, /* setjmp and friends */
	TYG_SIG_NORETURN      = 1 << 2,
	/* Independent guarantees. Local scratch memory does not count. A read-only
	 * function may still trap or diverge. NO_WRITES also rules out I/O. */
	TYG_SIG_NO_WRITES     = 1 << 3,
	TYG_SIG_VALUE_ONLY    = 1 << 4, /* result depends only on argument values */
	TYG_SIG_RETURNS_NORMALLY = 1 << 5, /* terminates without an observable trap */
	TYG_SIG_PURE          = TYG_SIG_NO_WRITES | TYG_SIG_RETURNS_NORMALLY,
	TYG_SIG_CONST         = TYG_SIG_PURE | TYG_SIG_VALUE_ONLY,
};

tyg_sig *tyg_sig_new(tyg_module *m, const tyg_type *ret,
                     const tyg_type *const *params, int count, unsigned flags);
/* No writes through pointer parameter index (zero-based). When valid_storage is
 * also guaranteed, C output can use GCC's stronger access(read_only) contract. */
int tyg_sig_read_only(tyg_sig *sig, int index, int valid_storage);
/* Pointer parameter index (zero-based) does not alias any conflicting access during the call. */
int tyg_sig_noalias(tyg_sig *sig, int index);
/* Supply a function symbol's C prototype before taking its address in this module. The
 * signature must come from this module. In C output, a definition accepted by tyg_proc_end
 * supersedes an earlier prototype. Direct calls can publish a callee's signature when
 * their body ends successfully. An explicit prototype registered while a body is open
 * wins over pending calls if the callee has no published signature yet. Once published,
 * a signature stays in place until an accepted definition replaces it. A discarded
 * body publishes no signatures for itself or its direct callees. */
int tyg_symbol_prototype(tyg_module *m, tyg_sym sym, const tyg_sig *sig);

/* -------------------------------------------------------------------------
 * Procedures
 * ------------------------------------------------------------------------- */

typedef struct tyg_proc tyg_proc;
typedef uint32_t tyg_val;   /* 0 is no value */
typedef int32_t  tyg_block;
typedef int32_t  tyg_local;

typedef enum tyg_addr_kind {
	TYG_ADDR_VAL,   /* [val + offset], val holds a pointer */
	TYG_ADDR_LOCAL, /* [local + offset] */
	TYG_ADDR_SYM,   /* [symbol + offset] */
} tyg_addr_kind;

typedef struct tyg_addr {
	tyg_addr_kind kind;
	int32_t       base;   /* a tyg_val, tyg_local or tyg_sym */
	int64_t       offset;
	int32_t       align;  /* the known alignment when it is below the type's, else 0 */
	/* Typed memory, see below: the type accessed, the outermost record it was reached
	 * through (the type itself when none) and the offset of the access in it. */
	const tyg_type *type;
	const tyg_type *outer;
	int64_t         path_offset;
} tyg_addr;

static inline tyg_addr tyg_at_val(tyg_val v, int64_t off)     { tyg_addr a = {TYG_ADDR_VAL,   (int32_t)v, off, 0, NULL, NULL, 0}; return a; }
static inline tyg_addr tyg_at_local(tyg_local l, int64_t off) { tyg_addr a = {TYG_ADDR_LOCAL, l, off, 0, NULL, NULL, 0}; return a; }
static inline tyg_addr tyg_at_sym(tyg_sym s, int64_t off)     { tyg_addr a = {TYG_ADDR_SYM,   s, off, 0, NULL, NULL, 0}; return a; }

/* Typed memory, for the C output. A load, store or copy through a plain address is a copy
 * of bytes in the C, which the C compiler must assume may alias every other access. An
 * address can instead name the C type it is accessed as: tyg_at_type for a scalar, a
 * pointer, or a whole record or array (a tyg_copy of its size becomes a struct assignment),
 * tyg_at_field for one field of a record and tyg_at_elem for one element of an array,
 * which also add the field's or element's offset. Applied to an address already typed as
 * that record or array they extend the path, so `tyg_at_field(tyg_at_field(a, outer, 1),
 * inner, 0)` is the C's `((struct tyg_r3 *)p)->f1.f0`. The path matters to the C compiler:
 * it may assume, as C's rules say, that accesses of different types do not alias, and two
 * paths alias only where one's outermost type contains the other's; so a global reached
 * through a record of its own is kept apart from the same type inside an array, while a
 * write through a pointer to the inner type still aliases it. A front end tags only memory
 * it always accesses as that type; memory it reinterprets stays untagged, or is tagged
 * through one record whose fields overlap, which the C prints as a union. A tag whose type
 * does not fit the access (its size, or float against integer) is ignored, and the native
 * backends ignore all of them. */
tyg_addr tyg_at_type(tyg_addr a, const tyg_type *t);
tyg_addr tyg_at_field(tyg_addr a, const tyg_type *record, int field);
tyg_addr tyg_at_elem(tyg_addr a, const tyg_type *array, int64_t index);
/* Runtime array element access: computes address of element `index` of `array` and tags it
 * with the element type for C output. */
tyg_addr tyg_at_index(tyg_proc *p, tyg_addr a, const tyg_type *array, tyg_val index);

/* Starts the definition of the function `sym`. One procedure is built at a time. `sig` must
 * come from the same module `m`: its parameter and result types are this module's, and the
 * same sig serves tyg_call in it. Returns NULL at once for the errors listed under "Errors";
 * a duplicate definition and the like show up at tyg_proc_end. The procedure and every
 * handle made through it expire when it ends or aborts. */
tyg_proc *tyg_proc_begin(tyg_module *m, tyg_sym sym, const tyg_sig *sig);
/* Emits the procedure to C or machine code and returns 0 on success. On failure it
 * discards the procedure and tyg_error says why. Either result closes `p` and
 * invalidates its handles. */
int tyg_proc_end(tyg_proc *p);
/* Abandons the procedure being built: its body is discarded and does not reach the object.
 * Symbols, types and signatures made meanwhile stay in the module, so the abort does not
 * roll those back. A front end that finds halfway through that it cannot compile a procedure
 * calls this and then generates the procedure some other way. Only for a procedure that
 * tyg_proc_end has not closed. Any prior definition remains intact. */
void tyg_proc_abort(tyg_proc *p);
/* Returns a human-readable dump of the procedure's current IR, valid until tyg_proc_end/abort. */
const char *tyg_proc_dump(tyg_proc *p);

/* Puts the procedure's code in the section called `section` instead of .text, for
 * example a name from the source. The section is made on first use with
 * TYG_SECF_EXEC, which tyg_data_named must also give for it. The names follow
 * tyg_data_named's rules. Returns 0 on success. On failure it keeps the current section,
 * and tyg_proc_end can still succeed. */
int tyg_proc_section(tyg_proc *p, const char *section);

tyg_local tyg_local_new(tyg_proc *p, int64_t size, int64_t align);
/* A local of type t: tyg_local_new's storage with t's size and alignment, which the C output
 * declares with t's C type; a load or store of the whole local as its scalar prints there as a
 * plain assignment. `align`, a power of two, raises the alignment above t's own, for a type
 * whose alignment is lower than its use needs (a packed record's); 0 keeps t's. */
tyg_local tyg_local_typed(tyg_proc *p, const tyg_type *t, int64_t align);
/* Guarantees about this slot's bytes, not any memory reached through its contents.
 * IMMUTABLE permits explicit initialization (including on each loop iteration),
 * but no writes through aliases. CALL_BORROWED also permits the procedure and its
 * callees to store through a direct tyg_addr_of of the local or a fixed offset into it.
 * No callee may retain a writable alias. Set before proc_end, once all uses are known. */
enum { TYG_LOCAL_IMMUTABLE = 1, TYG_LOCAL_CALL_BORROWED = 2 };
void tyg_local_set_aliasing(tyg_proc *p, tyg_local l, unsigned guarantee);

/* A scalar parameter's value. For an aggregate parameter, the address of the
 * memory that holds it, which the procedure may write. */
tyg_val tyg_param(tyg_proc *p, int index);

/* Blocks. The entry block exists and is current after tyg_proc_begin. */
tyg_block tyg_block_new(tyg_proc *p);
void      tyg_block_set(tyg_proc *p, tyg_block b);
tyg_block tyg_block_current(tyg_proc *p);
/* Whether the current block ends in a jump, branch, return or trap. */
int       tyg_block_terminated(tyg_proc *p);

/* Constants */
tyg_val tyg_iconst(tyg_proc *p, tyg_scalar type, int64_t value);
tyg_val tyg_fconst(tyg_proc *p, tyg_scalar type, double value);
tyg_val tyg_addr_of(tyg_proc *p, tyg_addr a);

/* Memory */
tyg_val tyg_load(tyg_proc *p, tyg_scalar type, tyg_addr a);
tyg_val tyg_load_volatile(tyg_proc *p, tyg_scalar type, tyg_addr a);
void    tyg_store(tyg_proc *p, tyg_addr a, tyg_val v);
void    tyg_store_volatile(tyg_proc *p, tyg_addr a, tyg_val v);
void    tyg_copy(tyg_proc *p, tyg_addr dst, tyg_addr src, int64_t size);
void    tyg_move(tyg_proc *p, tyg_addr dst, tyg_addr src, int64_t size);  /* may overlap */
void    tyg_zero(tyg_proc *p, tyg_addr dst, int64_t size);
void    tyg_copy_dyn(tyg_proc *p, tyg_val dst, tyg_val src, tyg_val size);
void    tyg_move_dyn(tyg_proc *p, tyg_val dst, tyg_val src, tyg_val size);
void    tyg_set_dyn(tyg_proc *p, tyg_val dst, tyg_val byte, tyg_val size);
tyg_val tyg_alloca(tyg_proc *p, tyg_val size, int64_t align);

/* Arithmetic. Both operands have the same type, which is the result's. */
typedef enum tyg_binop {
	TYG_ADD, TYG_SUB, TYG_MUL,
	TYG_SDIV, TYG_UDIV, TYG_SREM, TYG_UREM,
	TYG_AND, TYG_OR, TYG_XOR,
	TYG_SHL, TYG_LSHR, TYG_ASHR, /* the count is taken modulo the bit width */
	TYG_FADD, TYG_FSUB, TYG_FMUL, TYG_FDIV,
} tyg_binop;

typedef enum tyg_unop { TYG_NEG, TYG_NOT, TYG_FNEG } tyg_unop;

typedef enum tyg_cond {
	TYG_EQ, TYG_NE,
	TYG_SLT, TYG_SLE, TYG_SGT, TYG_SGE,
	TYG_ULT, TYG_ULE, TYG_UGT, TYG_UGE,
	TYG_FEQ, TYG_FNE, /* FNE is true for unordered operands */
	TYG_FLT, TYG_FLE, TYG_FGT, TYG_FGE,
} tyg_cond;

typedef enum tyg_conv {
	TYG_ZEXT, TYG_SEXT, TYG_TRUNC,
	TYG_SITOF, TYG_UITOF, TYG_FTOSI, TYG_FTOUI,
	TYG_FEXT, TYG_FTRUNC,
	TYG_BITCAST,  /* between an int and a float of the same size */
	TYG_PTRTOINT, /* TYG_PTR to an integer type */
	TYG_INTTOPTR, /* an integer type to TYG_PTR */
} tyg_conv;

tyg_scalar tyg_val_type(tyg_proc *p, tyg_val v);

tyg_val tyg_null(tyg_proc *p); /* null pointer constant (TYG_PTR) */
tyg_val tyg_ptr_add(tyg_proc *p, tyg_val ptr, tyg_val offset); /* ptr + byte offset -> TYG_PTR */
tyg_val tyg_ptr_diff(tyg_proc *p, tyg_val a, tyg_val b);       /* a - b -> TYG_I64 */

tyg_val tyg_bin(tyg_proc *p, tyg_binop op, tyg_val a, tyg_val b);
tyg_val tyg_un(tyg_proc *p, tyg_unop op, tyg_val a);
tyg_val tyg_cmp(tyg_proc *p, tyg_cond c, tyg_val a, tyg_val b);           /* TYG_I8: 0 or 1 */
tyg_val tyg_convert(tyg_proc *p, tyg_conv op, tyg_scalar to, tyg_val a);
tyg_val tyg_select(tyg_proc *p, tyg_val cond, tyg_val a, tyg_val b);

/* Arithmetic that tells whether it overflowed: the result is a op b at the operands' integer type,
 * wrapped like tyg_bin's, and *overflow is a TYG_I8 1 where the exact result does not fit the
 * type, read as signed or unsigned by the op. A branch on *overflow right after it is one jump on
 * the flags (x86-64 jo, jb; arm64 b.vs, b.hs, b.lo); the C output calls __builtin_add_overflow and
 * the like. */
typedef enum tyg_ovfop {
	TYG_SADD_OVF, TYG_UADD_OVF,
	TYG_SSUB_OVF, TYG_USUB_OVF,
	TYG_SMUL_OVF, TYG_UMUL_OVF,
} tyg_ovfop;

tyg_val tyg_bin_ovf(tyg_proc *p, tyg_ovfop op, tyg_val a, tyg_val b, tyg_val *overflow);

/* Control flow */
void tyg_jump(tyg_proc *p, tyg_block target);
void tyg_branch(tyg_proc *p, tyg_val cond, tyg_block if_true, tyg_block if_false);
/* To targets[i] where the integer v equals values[i], else to def. Built as a chain of equality
 * tests, which the C output prints as one C switch on v; the values are distinct, n >= 1. */
void tyg_branch_table(tyg_proc *p, tyg_val v, int n, const int64_t *values, const tyg_block *targets,
                      tyg_block def);
/* Structured control flow: the same blocks and branches that tyg_branch and tyg_jump build, which
 * the C output prints as if/else, loops, break and continue instead of labels and gotos. They
 * nest; tyg_block_set and the other jumps may still be used inside them.
 * tyg_if: the then part follows, on cond; tyg_else: the else part follows; tyg_endif: the code
 * after the if. tyg_loop: a loop whose body follows (C: for (;;)); falling off the end of the body
 * at tyg_endloop goes back to its start, and the code after the loop follows. tyg_break and
 * tyg_continue leave or restart the depth-th enclosing loop, 0 the innermost. */
void tyg_if(tyg_proc *p, tyg_val cond);
void tyg_if_not(tyg_proc *p, tyg_val cond);   /* tyg_if whose then part runs where cond is 0 */
void tyg_else(tyg_proc *p);
void tyg_endif(tyg_proc *p);
void tyg_loop(tyg_proc *p);
void tyg_break(tyg_proc *p, int depth);
void tyg_continue(tyg_proc *p, int depth);
void tyg_endloop(tyg_proc *p);
/* A switch whose bodies follow, printed in C as a switch with them inside: on v, each of the n
 * values going to case cases[i] (0 .. ncases - 1; several values may share one). tyg_case(k)
 * starts case k's body, tyg_default the default's (where v is none of the values), tyg_endswitch
 * the code after the switch; falling off a body goes there (C: break). Built as
 * tyg_branch_table's chain; a tyg_break of a loop from inside it is a goto in C. */
void tyg_switch(tyg_proc *p, tyg_val v, int n, const int64_t *values, const int *cases, int ncases);
void tyg_case(tyg_proc *p, int k);
void tyg_default(tyg_proc *p);
void tyg_endswitch(tyg_proc *p);
void tyg_ret_void(tyg_proc *p);               /* void procedure */
void tyg_ret(tyg_proc *p, tyg_val v);         /* scalar result (v != 0) */
void tyg_ret_mem(tyg_proc *p, tyg_addr a);    /* an aggregate result */
void tyg_trap(tyg_proc *p);
void tyg_debug_trap(tyg_proc *p);
void tyg_unreachable(tyg_proc *p);

/* Calls. A scalar argument is a value; an aggregate argument is the address of
 * its memory. Arguments past the signature's parameters are C varargs: their
 * types are given in `vararg_types`. */
typedef struct tyg_arg {
	tyg_val  val;  /* a scalar */
	tyg_addr mem;  /* an aggregate, when val is 0 */
} tyg_arg;

static inline tyg_arg tyg_arg_val(tyg_val v)  { tyg_arg a = {v, {TYG_ADDR_VAL, 0, 0, 0, NULL, NULL, 0}}; return a; }
static inline tyg_arg tyg_arg_mem(tyg_addr m) { tyg_arg a = {0, m}; return a; }

typedef struct tyg_callee {
	tyg_sym sym;   /* a direct call, or TYG_NO_SYM */
	tyg_val val;   /* an indirect call through a pointer */
} tyg_callee;

static inline tyg_callee tyg_direct(tyg_sym s)   { tyg_callee c = {s, 0}; return c; }
static inline tyg_callee tyg_indirect(tyg_val v) { tyg_callee c = {TYG_NO_SYM, v}; return c; }

/* Returns the scalar result, or 0. An aggregate result is stored at `result`. */
tyg_val tyg_call(tyg_proc *p, const tyg_sig *sig, tyg_callee callee,
                 const tyg_arg *args, int count,
                 const tyg_type *const *vararg_types, const tyg_addr *result);

/* C varargs, in a variadic procedure. `ap` points to a va_list. */
void tyg_va_start(tyg_proc *p, tyg_val ap);
/* The address of the next argument of type t, valid until the next va_arg. */
tyg_val tyg_va_arg(tyg_proc *p, tyg_val ap, const tyg_type *t);
void tyg_va_copy(tyg_proc *p, tyg_val dst, tyg_val src);

/* long double
 *
 * A long double value lives in memory, like an aggregate: tyg_type_scalar(m, TYG_F80) is
 * its type for signatures, varargs and records, tyg_type_size and tyg_type_align give its
 * layout, and these calls compute with values in memory. An argument or result of the type
 * is passed like an aggregate (tyg_arg.mem, tyg_call's result, tyg_ret_mem); tyg_param and
 * tyg_va_arg give its address. Copy one with tyg_copy of tyg_type_size bytes.
 *
 * The target decides what it is:
 * - x86-64 Linux and macOS: the x87 80-bit extended type, 16 bytes aligned to 16, its
 *   value in the low 10 bytes. The calls run on the x87 unit with its default control
 *   word (64-bit precision, round to nearest).
 * - arm64 macOS: a double, 8 bytes.
 * - Windows x64: MSVC's double, 8 bytes, passed like a double (MinGW's gcc has the x87
 *   type unless it builds with -mlong-double-64).
 * - arm64 Linux (IEEE binary128): not supported, and not planned. The type exists for
 *   layouts, but a signature, call, va_arg or operation that uses it fails the procedure
 *   (tyg_proc_end returns non-zero, tyg_error says why); the module stays usable. The C
 *   output has it: there long double is the C compiler's on every target, laid out as above.
 *
 * There is no constant call: the front end stores a constant's bytes in the target's
 * format, with tyg_store or as data. `dst` may be the same memory as an operand. */
void    tyg_ld_bin(tyg_proc *p, tyg_binop op, tyg_addr dst, tyg_addr a, tyg_addr b); /* TYG_FADD..TYG_FDIV */
void    tyg_ld_neg(tyg_proc *p, tyg_addr dst, tyg_addr a);
tyg_val tyg_ld_cmp(tyg_proc *p, tyg_cond c, tyg_addr a, tyg_addr b);                 /* TYG_FEQ..TYG_FGE, TYG_I8 */
/* dst = a converted: TYG_SITOF or TYG_UITOF from an integer, TYG_FEXT from TYG_F32 or TYG_F64. */
void    tyg_ld_from(tyg_proc *p, tyg_conv op, tyg_addr dst, tyg_val a);
/* a converted to `to`: TYG_FTOSI or TYG_FTOUI (truncating), TYG_FTRUNC to TYG_F32 or TYG_F64. */
tyg_val tyg_ld_to(tyg_proc *p, tyg_conv op, tyg_scalar to, tyg_addr a);

/* Atomics, sequentially consistent */
typedef enum tyg_rmw { TYG_RMW_XCHG, TYG_RMW_ADD, TYG_RMW_SUB, TYG_RMW_AND, TYG_RMW_OR, TYG_RMW_XOR, TYG_RMW_NAND } tyg_rmw;
void    tyg_fence(tyg_proc *p);
tyg_val tyg_atomic_load(tyg_proc *p, tyg_scalar type, tyg_addr a);
void    tyg_atomic_store(tyg_proc *p, tyg_addr a, tyg_val v);
tyg_val tyg_atomic_rmw(tyg_proc *p, tyg_rmw op, tyg_addr a, tyg_val v);  /* the old value */
/* The old value; *ok is 1 when the exchange happened. */
tyg_val tyg_atomic_cas(tyg_proc *p, tyg_addr a, tyg_val expected, tyg_val desired, tyg_val *ok);

/* Intrinsics */
typedef enum tyg_intrinsic {
	TYG_SQRT,     /* a */
	TYG_BSWAP,    /* a */
	TYG_POPCOUNT, /* a */
	TYG_CTZ,      /* a, defined for 0 */
	TYG_CLZ,      /* a, defined for 0 */
	TYG_FRAME_ADDRESS,
	TYG_RETURN_ADDRESS,
	TYG_STACK_POINTER,
	TYG_CPU_RELAX,
	TYG_STACK_RESTORE, /* a: a value of TYG_STACK_POINTER from earlier in the procedure;
	                      frees the tyg_alloca memory allocated since then */
} tyg_intrinsic;
tyg_val tyg_intrin(tyg_proc *p, tyg_intrinsic op, tyg_val a);

/* -------------------------------------------------------------------------
 * Debug info
 *
 * Rich types (typedefs, enums, bitfields, named structs/unions/classes,
 * cv-qualifiers, function types) are unified with tyg_type: every tyg_type
 * works for both ABI/C codegen and DWARF/CodeView debug info.
 * ------------------------------------------------------------------------- */

typedef int32_t tyg_file;

tyg_file tyg_debug_file(tyg_module *m, const char *path);

/* The source position of the code that follows. */
void tyg_loc(tyg_proc *p, tyg_file file, int line, int column);

typedef enum tyg_dt_encoding {
	TYG_DT_SIGNED, TYG_DT_UNSIGNED, TYG_DT_SIGNED_CHAR, TYG_DT_UNSIGNED_CHAR,
	TYG_DT_FLOAT, TYG_DT_BOOL,
} tyg_dt_encoding;

typedef enum tyg_dt_record_kind { TYG_DT_STRUCT, TYG_DT_UNION, TYG_DT_CLASS } tyg_dt_record_kind;

const tyg_type *tyg_type_void(tyg_module *m);
const tyg_type *tyg_type_base(tyg_module *m, const char *name, int64_t size, tyg_dt_encoding enc);
const tyg_type *tyg_type_ptr_to(tyg_module *m, const tyg_type *to);
const tyg_type *tyg_type_const(tyg_module *m, const tyg_type *t);
const tyg_type *tyg_type_volatile(tyg_module *m, const tyg_type *t);
const tyg_type *tyg_type_typedef(tyg_module *m, const char *name, const tyg_type *t, tyg_file file, int line);
const tyg_type *tyg_type_func(tyg_module *m, const tyg_type *ret, const tyg_type *const *params, int count, int variadic);

/* A record is created first and completed later, so it may refer to itself.
 * One that is never completed is a declaration. name may be NULL.
 * Once completed, it works for ABI calls, typed memory, C output (using its name and
 * member names automatically), and DWARF/CodeView debug info. */
tyg_type *tyg_type_record_begin(tyg_module *m, tyg_dt_record_kind kind, const char *name, tyg_file file, int line);
void tyg_type_member(tyg_module *m, tyg_type *rec, const char *name, const tyg_type *t, int64_t offset);
void tyg_type_bitfield(tyg_module *m, tyg_type *rec, const char *name, const tyg_type *t, int64_t bit_offset, int bit_size);
void tyg_type_record_complete(tyg_module *m, tyg_type *rec, int64_t size, int64_t align);

tyg_type *tyg_type_enum(tyg_module *m, const char *name, const tyg_type *underlying, tyg_file file, int line);
void tyg_type_enumerator(tyg_module *m, tyg_type *e, const char *name, int64_t value);

/* The procedure's own debug entry: its source name, position and type. */
void tyg_debug_proc(tyg_proc *p, const char *name, const tyg_type *type, tyg_file file, int line);
/* Lexical scopes nest; scope 0 is the procedure's. */
void tyg_scope_begin(tyg_proc *p);
void tyg_scope_end(tyg_proc *p);
/* A variable stored at `where` (a local or a symbol) for the rest of its scope. */
void tyg_debug_var(tyg_proc *p, const char *name, const tyg_type *t, tyg_addr where, tyg_file file, int line);
/* A parameter, after its value is stored at `where`. For an aggregate parameter, `where` can
 * also be tyg_at_val(tyg_param(p, i), 0), including one the ABI passes by pointer to a copy.
 * In the entry block, the prologue ends for the debugger after the last of these: a
 * breakpoint on the procedure stops there, with the parameters in place. */
void tyg_debug_param(tyg_proc *p, const char *name, const tyg_type *t, tyg_addr where, tyg_file file, int line);
/* A variable reached through a pointer: `where`, a local, holds the variable's address,
 * for example a closure's captured variable. The debugger shows the variable itself.
 * In the entry block it counts like a parameter: the prologue ends after it. */
void tyg_debug_var_ref(tyg_proc *p, const char *name, const tyg_type *t, tyg_addr where, tyg_file file, int line);

int  tyg_debug_global(tyg_module *m, const char *name, const tyg_type *t, tyg_sym sym, tyg_file file, int line);

#ifdef __cplusplus
}
#endif
#endif
