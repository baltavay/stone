// C output (TYG_OUTPUT_C): the module as one C99 translation unit. tg_write_c prints the
// target, a prelude of macros, the records of the signatures, a declaration of every
// symbol, the data with its relocations as pointers, and the procedures' text.

#include <stdarg.h>

// Appends printf formatted text.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
TG_INTERNAL void tg_c_printf(tgBytes *b, char const *fmt, ...) {
	char small[256];
	va_list va;
	va_start(va, fmt);
	int n = vsnprintf(small, sizeof(small), fmt, va);
	va_end(va);
	TG_ASSERT(n >= 0);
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

TG_INTERNAL void tg_c_puts(tgBytes *b, char const *s) {
	tg_array_add_elems(b, (u8 const *)s, (isize)strlen(s));
}

// The library aborts when memory runs out (see tg_base.h); these do the same for the C emitter's buffers.
TG_INTERNAL void *tg_c_malloc(usize n) {
	void *p = malloc(n ? n : 1);
	if (p == NULL) TG_PANIC("out of memory");
	return p;
}

TG_INTERNAL void *tg_c_calloc(usize n, usize size) {
	void *p = calloc(n ? n : 1, size ? size : 1);
	if (p == NULL) TG_PANIC("out of memory");
	return p;
}

TG_INTERNAL void *tg_c_realloc(void *old, usize n) {
	void *p = realloc(old, n ? n : 1);
	if (p == NULL) TG_PANIC("out of memory");
	return p;
}

static char const tg_c_prelude_1[] =
	"#if defined(TYG_TARGET_X64) && !(defined(__x86_64__) || defined(_M_X64))\n"
	"#error \"this file is for x86-64\"\n"
	"#endif\n"
	"#if defined(TYG_TARGET_ARM64) && !(defined(__aarch64__) || defined(_M_ARM64))\n"
	"#error \"this file is for arm64\"\n"
	"#endif\n"
	"#include <stdint.h>\n"
	"#include <string.h>\n"
	"#include <stddef.h>\n"
	"#include <stdlib.h>\n"
	"#include <math.h>\n"
	"#include <stdarg.h>\n"
	"#if defined(__clang__)\n" // the prototypes of libc functions take void * for const char *
	"#pragma clang diagnostic ignored \"-Wincompatible-library-redeclaration\"\n"
	"#elif defined(__GNUC__)\n"
	"#pragma GCC diagnostic ignored \"-Wbuiltin-declaration-mismatch\"\n"
	"#endif\n"
	"#define TYG_STR2(x) #x\n"
	"#define TYG_STR(x) TYG_STR2(x)\n"
	"#if defined(__GNUC__) || defined(__clang__)\n"
	"#define TYG_PURE __attribute__((__pure__))\n"
	"#define TYG_CONST __attribute__((__const__))\n"
	"#else\n#define TYG_PURE\n#define TYG_CONST\n#endif\n"
	"#if defined(__has_attribute)\n"
	"#if __has_attribute(access)\n"
	"#define TYG_READ_ONLY(i) __attribute__((__access__(__read_only__, i)))\n"
	"#endif\n#endif\n"
	"#ifndef TYG_READ_ONLY\n#define TYG_READ_ONLY(i)\n#endif\n"
	"#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L\n"
	"#define TYG_RESTRICT restrict\n"
	"#elif defined(__GNUC__) || defined(__clang__)\n"
	"#define TYG_RESTRICT __restrict__\n"
	"#elif defined(_MSC_VER)\n"
	"#define TYG_RESTRICT __restrict\n"
	"#else\n#define TYG_RESTRICT\n#endif\n"
	// clang 21 and GCC 15 warn about a char array filled to the last byte by a literal unless it is nonstring;
	// GCC < 15 only accepts nonstring on 1D arrays and warns (-Wattributes) on 2D ones
	"#define TYG_NONSTRING\n"
	"#if defined(__GNUC__) && __GNUC__ >= 15 && !defined(__clang__)\n"
	"#undef TYG_NONSTRING\n#define TYG_NONSTRING __attribute__((nonstring))\n"
	"#elif defined(__clang__) && defined(__has_attribute)\n"
	"#if __has_attribute(nonstring)\n"
	"#undef TYG_NONSTRING\n#define TYG_NONSTRING __attribute__((nonstring))\n"
	"#endif\n#endif\n"
	"#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 4\n"
	"#define TYG_PTR_PAD(k) unsigned char tyg_pad##k[4];\n"
	"#define TYG_PTR_PAD_INIT ,{0}\n"
	"#else\n"
	"#define TYG_PTR_PAD(k)\n"
	"#define TYG_PTR_PAD_INIT\n"
	"#endif\n"
	"#if defined(__GNUC__) || defined(__clang__)\n"
	"#define TYG_ALIGNED(n) __attribute__((aligned(n)))\n"
	"#define TYG_THREAD __thread\n"
	"#define TYG_WEAK __attribute__((weak))\n"
	"#define TYG_WEAK_FUNC __attribute__((weak))\n"
	"#define TYG_NOFOLD(T, x) ((T)(x))\n"
	"#define TYG_SECTION(name) __attribute__((section(name)))\n"
	// Mach-O wants "segment,section"
	"#if defined(__APPLE__)\n"
	"#define TYG_SECTION_SEG(seg, name) __attribute__((section(seg \",\" name)))\n"
	"#else\n"
	"#define TYG_SECTION_SEG(seg, name) __attribute__((section(name)))\n"
	"#endif\n"
	"#define TYG_ASM_NAME(name) __asm__(TYG_STR(__USER_LABEL_PREFIX__) name)\n"
	"#define TYG_ALTERNATE_NAME(c, name)\n"
	"#define TYG_COMMON __attribute__((common))\n"
	"#define TYG_NORETURN __attribute__((noreturn))\n"
	"#define TYG_RETURNS_TWICE __attribute__((returns_twice))\n"
	"#define TYG_UNUSED __attribute__((unused))\n"
	"#define TYG_USED __attribute__((used))\n"
	"#define TYG_UNREACHABLE() __builtin_unreachable()\n"
	"#define TYG_TRAP() __builtin_trap()\n"
	"#if defined(__clang__)\n"
	"#define TYG_DEBUG_TRAP() __builtin_debugtrap()\n"
	"#elif defined(__x86_64__)\n"
	"#define TYG_DEBUG_TRAP() __asm__ volatile(\"int3\")\n"
	"#elif defined(__aarch64__)\n"
	"#define TYG_DEBUG_TRAP() __asm__ volatile(\"brk #0xf000\")\n"
	"#else\n"
	"#define TYG_DEBUG_TRAP() __builtin_trap()\n"
	"#endif\n";

// a second literal: one literal over 4095 characters is not portable C
static char const tg_c_prelude_1b[] =
	"#if defined(_WIN32)\n"
	"#define TYG_HIDDEN\n"
	"#define TYG_PROTECTED\n"
	"#define TYG_EXPORT __declspec(dllexport)\n"
	"#define TYG_DLLIMPORT __declspec(dllimport)\n"
	"#else\n"
	"#define TYG_HIDDEN __attribute__((visibility(\"hidden\")))\n"
	"#define TYG_EXPORT __attribute__((visibility(\"default\")))\n"
	"#define TYG_DLLIMPORT\n"
	"#if defined(__APPLE__)\n"
	"#define TYG_PROTECTED\n"
	"#else\n"
	"#define TYG_PROTECTED __attribute__((visibility(\"protected\")))\n"
	"#endif\n"
	"#endif\n"
	// Mach-O has no alias attribute: file-scope asm defines the alias, so the C only declares it
	"#if defined(__APPLE__)\n"
	"#define TYG_ALIAS(target)\n"
	"#define TYG_ALIAS_STATIC extern\n"
	"#define TYG_ALIAS_USED\n"
	"#define TYG_ALIAS_UNUSED\n"
	"#define TYG_MACHO_DIR(dir, name) __asm__(dir \" \" TYG_STR(__USER_LABEL_PREFIX__) name);\n"
	"#define TYG_MACHO_ALIAS(name, target) __asm__(\".set \" TYG_STR(__USER_LABEL_PREFIX__) name \", \" TYG_STR(__USER_LABEL_PREFIX__) target);\n"
	"#else\n"
	"#define TYG_ALIAS(target) __attribute__((alias(target)))\n"
	"#define TYG_ALIAS_STATIC static\n"
	"#define TYG_ALIAS_USED TYG_USED\n"
	"#define TYG_ALIAS_UNUSED TYG_UNUSED\n"
	"#define TYG_MACHO_DIR(dir, name)\n"
	"#define TYG_MACHO_ALIAS(name, target)\n"
	"#endif\n"
	"#elif defined(_MSC_VER)\n"
	"#define TYG_ALIGNED(n) __declspec(align(n))\n"
	"#define TYG_THREAD __declspec(thread)\n"
	// no weak symbols; a weak function is one the front end keeps out of line, and noinline does that
	"#define TYG_WEAK\n"
	"#define TYG_WEAK_FUNC __declspec(noinline)\n"
	// cl refuses a division whose divisor it has propagated to a constant (C2124): an identity call hides it
	"#define TYG_NOFOLD(T, x) ((T)tyg_nofold((uint64_t)(x)))\n"
	"#define TYG_SECTION(name)\n"
	"#define TYG_SECTION_SEG(seg, name)\n"
	"#define TYG_ASM_NAME(name)\n"
	"#define TYG_ALTERNATE_NAME(c, name) __pragma(comment(linker, \"/alternatename:\" #c \"=\" name))\n"
	"#define TYG_COMMON\n"
	"#define TYG_NORETURN __declspec(noreturn)\n"
	"#define TYG_RETURNS_TWICE\n"
	"#define TYG_UNUSED\n"
	"#define TYG_USED\n"
	"#define TYG_UNREACHABLE() __assume(0)\n"
	"#define TYG_TRAP() abort()\n"
	"#define TYG_DEBUG_TRAP() __debugbreak()\n"
	"#define TYG_HIDDEN\n"
	"#define TYG_PROTECTED\n"
	"#define TYG_EXPORT __declspec(dllexport)\n"
	"#define TYG_DLLIMPORT __declspec(dllimport)\n"
	"#define TYG_ALIAS(target)\n"
	"#define TYG_ALIAS_STATIC static\n"
	"#define TYG_ALIAS_USED TYG_USED\n"
	"#define TYG_ALIAS_UNUSED TYG_UNUSED\n"
	"#define TYG_MACHO_DIR(dir, name)\n"
	"#define TYG_MACHO_ALIAS(name, target)\n"
	"#else\n"
	"#define TYG_ALIGNED(n)\n"
	"#define TYG_THREAD\n"
	"#define TYG_WEAK\n"
	"#define TYG_WEAK_FUNC\n"
	"#define TYG_NOFOLD(T, x) ((T)(x))\n"
	"#define TYG_SECTION(name)\n"
	"#define TYG_SECTION_SEG(seg, name)\n"
	"#define TYG_ASM_NAME(name)\n"
	"#define TYG_ALTERNATE_NAME(c, name)\n"
	"#define TYG_COMMON\n"
	"#define TYG_NORETURN\n"
	"#define TYG_RETURNS_TWICE\n"
	"#define TYG_UNUSED\n"
	"#define TYG_USED\n"
	"#define TYG_UNREACHABLE() abort()\n"
	"#define TYG_TRAP() abort()\n"
	"#define TYG_DEBUG_TRAP() ((void)0)\n"
	"#define TYG_HIDDEN\n"
	"#define TYG_PROTECTED\n"
	"#define TYG_EXPORT\n"
	"#define TYG_DLLIMPORT\n"
	"#define TYG_ALIAS(target)\n"
	"#define TYG_ALIAS_STATIC static\n"
	"#define TYG_ALIAS_USED TYG_USED\n"
	"#define TYG_ALIAS_UNUSED TYG_UNUSED\n"
	"#define TYG_MACHO_DIR(dir, name)\n"
	"#define TYG_MACHO_ALIAS(name, target)\n"
	"#endif\n";

static char const tg_c_prelude_2[] =
	// clang-cl turns an aligned common into a strong .bss definition on MSVC COFF
	"#if defined(__clang__) && defined(_MSC_VER)\n"
	"#define TYG_COMMON_ALIGNED(n)\n"
	"#else\n"
	"#define TYG_COMMON_ALIGNED(n) TYG_ALIGNED(n)\n"
	"#endif\n"
	// the builtin, not the memcpy _FORTIFY_SOURCE makes a __memcpy_chk call, which clang turns
	// into a move only after its loop vectorizer has given up on the loop holding it
	"#if (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)\n"
	"#define TYG_MEMCPY __builtin_memcpy\n"
	"#else\n"
	"#define TYG_MEMCPY memcpy\n"
	"#endif\n"
	// scalar loads (LD), stores (ST) and bitcasts (MV) of 1, 2, 4 and 8 bytes: memcpy, which the
	// compilers turn into plain moves; TinyCC would call it, and has no aliasing rules to break
	"#if defined(__TINYC__)\n"
	"#define TYG_LD_(n, dst, p) (*(uint##n##_t *)(dst) = *(uint##n##_t *)(p))\n"
	"#else\n"
	"#define TYG_LD_(n, dst, p) ((void)TYG_MEMCPY((dst), (p), (n) / 8))\n"
	"#endif\n"
	"#define TYG_LD8(dst, p) TYG_LD_(8, dst, p)\n"
	"#define TYG_LD16(dst, p) TYG_LD_(16, dst, p)\n"
	"#define TYG_LD32(dst, p) TYG_LD_(32, dst, p)\n"
	"#define TYG_LD64(dst, p) TYG_LD_(64, dst, p)\n"
	"#define TYG_ST8(p, src) TYG_LD_(8, p, src)\n"
	"#define TYG_ST16(p, src) TYG_LD_(16, p, src)\n"
	"#define TYG_ST32(p, src) TYG_LD_(32, p, src)\n"
	"#define TYG_ST64(p, src) TYG_LD_(64, p, src)\n"
	"#define TYG_MV8(dst, src) TYG_LD_(8, dst, src)\n"
	"#define TYG_MV16(dst, src) TYG_LD_(16, dst, src)\n"
	"#define TYG_MV32(dst, src) TYG_LD_(32, dst, src)\n"
	"#define TYG_MV64(dst, src) TYG_LD_(64, dst, src)\n"
	// the same as expressions: a load's value, a store of a value, which the C reads as one
	// expression with what computes the address and the value
	"#if defined(__TINYC__)\n"
	"#define TYG_LOAD8(p) (*(uint8_t *)(p))\n"
	"#define TYG_LOAD16(p) (*(uint16_t *)(p))\n"
	"#define TYG_LOAD32(p) (*(uint32_t *)(p))\n"
	"#define TYG_LOAD64(p) (*(uint64_t *)(p))\n"
	"#define TYG_STORE8(p, v) (*(uint8_t *)(p) = (v))\n"
	"#define TYG_STORE16(p, v) (*(uint16_t *)(p) = (v))\n"
	"#define TYG_STORE32(p, v) (*(uint32_t *)(p) = (v))\n"
	"#define TYG_STORE64(p, v) (*(uint64_t *)(p) = (v))\n"
	"#else\n"
	"TYG_UNUSED static __inline uint8_t TYG_LOAD8(const void *p) { uint8_t v; TYG_MEMCPY(&v, p, 1); return v; }\n"
	"TYG_UNUSED static __inline uint16_t TYG_LOAD16(const void *p) { uint16_t v; TYG_MEMCPY(&v, p, 2); return v; }\n"
	"TYG_UNUSED static __inline uint32_t TYG_LOAD32(const void *p) { uint32_t v; TYG_MEMCPY(&v, p, 4); return v; }\n"
	"TYG_UNUSED static __inline uint64_t TYG_LOAD64(const void *p) { uint64_t v; TYG_MEMCPY(&v, p, 8); return v; }\n"
	"TYG_UNUSED static __inline void TYG_STORE8(void *p, uint8_t v) { TYG_MEMCPY(p, &v, 1); }\n"
	"TYG_UNUSED static __inline void TYG_STORE16(void *p, uint16_t v) { TYG_MEMCPY(p, &v, 2); }\n"
	"TYG_UNUSED static __inline void TYG_STORE32(void *p, uint32_t v) { TYG_MEMCPY(p, &v, 4); }\n"
	"TYG_UNUSED static __inline void TYG_STORE64(void *p, uint64_t v) { TYG_MEMCPY(p, &v, 8); }\n"
	"#endif\n"
	"#if defined(__TINYC__)\n" // TinyCC takes the gcc branch, but has no __builtin_trap, no brk and no __USER_LABEL_PREFIX__
	"#undef TYG_TRAP\n"
	"#define TYG_TRAP() abort()\n"
	"#undef TYG_DEBUG_TRAP\n"
	"#define TYG_DEBUG_TRAP() abort()\n"
	"#undef TYG_ASM_NAME\n"
	"#if defined(__leading_underscore)\n"
	"#define TYG_ASM_NAME(name) __asm__(\"_\" name)\n"
	"#else\n"
	"#define TYG_ASM_NAME(name) __asm__(name)\n"
	"#endif\n"
	"#endif\n"
	// a function's address as an integer the compiler does not see through: gcc warns about a
	// call through a cast of the function's own address to another function type
	// gcc's alone: LLVM, which does not warn, inlines it only after it has formed the call graph
	// from what it sees as indirect calls, and at -O3 can then inline recursive procedures into
	// each other for minutes.
	"#if defined(__GNUC__) && !defined(__clang__)\n"
	"static TYG_UNUSED uintptr_t tyg_fn_addr(uintptr_t a) { return a; }\n"
	"#define TYG_FN_ADDR(a) tyg_fn_addr(a)\n"
	"#else\n"
	"#define TYG_FN_ADDR(a) (a)\n"
	"#endif\n"
	// MSVC's TYG_NOFOLD; clang-cl defines _MSC_VER too, and takes the GNU branch
	"#if defined(_MSC_VER) && !defined(__GNUC__) && !defined(__clang__)\n"
	"static __inline uint64_t tyg_nofold(uint64_t x) { return x; }\n"
	"#endif\n"
	"#if defined(TYG_TARGET_WINDOWS)\n"
	"typedef double TYG_F80;\n"
	"#else\n"
	"typedef long double TYG_F80;\n"
	"#endif\n";

// The parts of the prelude a module's procedures may use, see tgProc.c_uses.
enum {
	tgCUse_Atomics = 1, // tg_c_atomics_prelude
	tgCUse_Intrin  = 2, // tg_c_intrin_prelude
	tgCUse_Ld      = 4, // tg_c_ld_prelude
	tgCUse_Ovf     = 8, // tg_c_ovf_prelude
	tgCUse_Va      = 16, // va_list storage checks
};

// TYG_OVF_<op>_<bits>(a, b, &r) for tgOp_AddOvf and the like, op SADD, UADD, SSUB, USUB, SMUL or
// UMUL: r = a op b wrapped, and whether it overflowed. a, b and r are uintN_t. gcc and clang have
// builtins for them; the others get functions.
TG_INTERNAL void tg_c_ovf_prelude(tgBytes *b) {
	static char const *const ops[] = {"ADD", "SUB", "MUL"}, *const builtins[] = {"add", "sub", "mul"};
	tg_c_puts(b, "#if (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)\n");
	for (int w = 0; w < 4; w++) {
		int n = 8 << w;
		for (int op = 0; op < 3; op++) {
			tg_c_printf(b, "#define TYG_OVF_S%s_%d(a, b, r) __builtin_%s_overflow((int%d_t)(a), (int%d_t)(b), (int%d_t *)(r))\n", ops[op], n, builtins[op], n, n, n);
			tg_c_printf(b, "#define TYG_OVF_U%s_%d(a, b, r) __builtin_%s_overflow((uint%d_t)(a), (uint%d_t)(b), (uint%d_t *)(r))\n", ops[op], n, builtins[op], n, n, n);
		}
	}
	tg_c_puts(b, "#else\n");
	for (int w = 0; w < 4; w++) {
		int n = 8 << w;
		// the sign bit of a signed add or sub overflow: the operands' signs agree and the result's differs
		tg_c_printf(b, "static TYG_UNUSED uint8_t TYG_OVF_SADD_%d(uint%d_t a, uint%d_t b, uint%d_t *r) { *r = (uint%d_t)(a + b); return (uint8_t)(((a ^ *r) & (b ^ *r)) >> %d & 1); }\n", n, n, n, n, n, n - 1);
		tg_c_printf(b, "static TYG_UNUSED uint8_t TYG_OVF_UADD_%d(uint%d_t a, uint%d_t b, uint%d_t *r) { *r = (uint%d_t)(a + b); return *r < a; }\n", n, n, n, n, n);
		tg_c_printf(b, "static TYG_UNUSED uint8_t TYG_OVF_SSUB_%d(uint%d_t a, uint%d_t b, uint%d_t *r) { *r = (uint%d_t)(a - b); return (uint8_t)(((a ^ b) & (a ^ *r)) >> %d & 1); }\n", n, n, n, n, n, n - 1);
		tg_c_printf(b, "static TYG_UNUSED uint8_t TYG_OVF_USUB_%d(uint%d_t a, uint%d_t b, uint%d_t *r) { *r = (uint%d_t)(a - b); return a < b; }\n", n, n, n, n, n);
		if (n < 64) {
			// exact in 64 bits
			tg_c_printf(b, "static TYG_UNUSED uint8_t TYG_OVF_SMUL_%d(uint%d_t a, uint%d_t b, uint%d_t *r) { int64_t w = (int64_t)(int%d_t)a * (int%d_t)b; *r = (uint%d_t)w; return w != (int%d_t)w; }\n", n, n, n, n, n, n, n, n);
			tg_c_printf(b, "static TYG_UNUSED uint8_t TYG_OVF_UMUL_%d(uint%d_t a, uint%d_t b, uint%d_t *r) { uint64_t w = (uint64_t)a * b; *r = (uint%d_t)w; return (w >> %d) != 0; }\n", n, n, n, n, n, n);
		} else {
			tg_c_puts(b, "static TYG_UNUSED uint8_t TYG_OVF_SMUL_64(uint64_t a, uint64_t b, uint64_t *r) {\n"
			             "\tint64_t x = (int64_t)a, y = (int64_t)b;\n\t*r = a * b;\n"
			             "\tif (x == 0) return 0;\n\tif (x == -1) return y == INT64_MIN;\n\treturn (int64_t)*r / x != y;\n}\n");
			tg_c_puts(b, "static TYG_UNUSED uint8_t TYG_OVF_UMUL_64(uint64_t a, uint64_t b, uint64_t *r) { *r = a * b; return a != 0 && *r / a != b; }\n");
		}
	}
	tg_c_puts(b, "#endif\n");
}

// The intrinsics and alloca. CTZ and CLZ of zero are the width, like the lowerings'.
static char const tg_c_intrin_prelude[] =
	"#if defined(__GNUC__) || defined(__clang__)\n"
	"#define TYG_BSWAP_16(x) __builtin_bswap16(x)\n"
	"#define TYG_BSWAP_32(x) __builtin_bswap32(x)\n"
	"#define TYG_BSWAP_64(x) __builtin_bswap64(x)\n"
	"#define TYG_POPCOUNT_32(x) __builtin_popcount(x)\n"
	"#define TYG_POPCOUNT_64(x) __builtin_popcountll(x)\n"
	"#define TYG_CTZ_32(x) ((x) ? __builtin_ctz(x) : 32)\n"
	"#define TYG_CTZ_64(x) ((x) ? __builtin_ctzll(x) : 64)\n"
	"#define TYG_CLZ_32(x) ((x) ? __builtin_clz(x) : 32)\n"
	"#define TYG_CLZ_64(x) ((x) ? __builtin_clzll(x) : 64)\n"
	"#define TYG_FRAME_ADDRESS() __builtin_frame_address(0)\n"
	"#define TYG_RETURN_ADDRESS() __builtin_return_address(0)\n"
	"#define TYG_ALLOCA(n) __builtin_alloca(n)\n"
	"#if defined(__x86_64__) || defined(__i386__)\n"
	"#define TYG_CPU_RELAX() __builtin_ia32_pause()\n"
	"#elif defined(__aarch64__) || defined(__arm__)\n"
	"#define TYG_CPU_RELAX() __asm__ __volatile__(\"yield\")\n"
	"#else\n"
	"#define TYG_CPU_RELAX() ((void)0)\n"
	"#endif\n"
	"#elif defined(_MSC_VER)\n"
	"#include <intrin.h>\n"
	"#include <malloc.h>\n"
	"#define TYG_BSWAP_16(x) _byteswap_ushort(x)\n"
	"#define TYG_BSWAP_32(x) _byteswap_ulong(x)\n"
	"#define TYG_BSWAP_64(x) _byteswap_uint64(x)\n"
	"static __inline uint32_t tyg_popcount64(uint64_t x) {\n"
	"\tx = x - ((x >> 1) & 0x5555555555555555ull);\n"
	"\tx = (x & 0x3333333333333333ull) + ((x >> 2) & 0x3333333333333333ull);\n"
	"\treturn (uint32_t)((((x + (x >> 4)) & 0x0f0f0f0f0f0f0f0full) * 0x0101010101010101ull) >> 56);\n"
	"}\n"
	"static __inline uint32_t tyg_ctz64(uint64_t x) { unsigned long i; return _BitScanForward64(&i, x) ? (uint32_t)i : 64; }\n"
	"static __inline uint32_t tyg_clz64(uint64_t x) { unsigned long i; return _BitScanReverse64(&i, x) ? 63 - (uint32_t)i : 64; }\n"
	"#define TYG_POPCOUNT_32(x) tyg_popcount64(x)\n"
	"#define TYG_POPCOUNT_64(x) tyg_popcount64(x)\n"
	"#define TYG_CTZ_32(x) ((x) ? tyg_ctz64(x) : 32)\n"
	"#define TYG_CTZ_64(x) tyg_ctz64(x)\n"
	"#define TYG_CLZ_32(x) (tyg_clz64(x) - 32)\n"
	"#define TYG_CLZ_64(x) tyg_clz64(x)\n"
	"#define TYG_FRAME_ADDRESS() ((void *)((char *)_AddressOfReturnAddress() - sizeof(void *)))\n"
	"#define TYG_RETURN_ADDRESS() _ReturnAddress()\n"
	"#define TYG_ALLOCA(n) _alloca(n)\n"
	"#if defined(_M_ARM64)\n"
	"#define TYG_CPU_RELAX() __yield()\n"
	"#else\n"
	"#define TYG_CPU_RELAX() _mm_pause()\n"
	"#endif\n"
	"#endif\n"
	"#if defined(__TINYC__)\n" // no __builtin_bswap or __builtin_ia32_pause; the rest it has
	"#undef TYG_BSWAP_16\n"
	"#undef TYG_BSWAP_32\n"
	"#undef TYG_BSWAP_64\n"
	"#undef TYG_CPU_RELAX\n"
	"static TYG_UNUSED uint16_t tyg_bswap16(uint16_t x) { return (uint16_t)(x >> 8 | x << 8); }\n"
	"static TYG_UNUSED uint32_t tyg_bswap32(uint32_t x) { return x >> 24 | (x >> 8 & 0xff00u) | (x << 8 & 0xff0000u) | x << 24; }\n"
	"static TYG_UNUSED uint64_t tyg_bswap64(uint64_t x) { return (uint64_t)tyg_bswap32((uint32_t)x) << 32 | tyg_bswap32((uint32_t)(x >> 32)); }\n"
	"#define TYG_BSWAP_16(x) tyg_bswap16(x)\n"
	"#define TYG_BSWAP_32(x) tyg_bswap32(x)\n"
	"#define TYG_BSWAP_64(x) tyg_bswap64(x)\n"
	"#define TYG_CPU_RELAX() ((void)0)\n"
	"#endif\n"
	"#define TYG_BSWAP_8(x) (x)\n"
	"#define TYG_POPCOUNT_8(x) TYG_POPCOUNT_32((uint32_t)(x))\n"
	"#define TYG_POPCOUNT_16(x) TYG_POPCOUNT_32((uint32_t)(x))\n"
	"#define TYG_CTZ_8(x) TYG_CTZ_32((uint32_t)(x) | 0x100u)\n" // a bit above the value: zero counts 8
	"#define TYG_CTZ_16(x) TYG_CTZ_32((uint32_t)(x) | 0x10000u)\n"
	"#define TYG_CLZ_8(x) (TYG_CLZ_32((uint32_t)(x)) - 24)\n"
	"#define TYG_CLZ_16(x) (TYG_CLZ_32((uint32_t)(x)) - 16)\n";

// long double through memcpy: the operands are bytes in locals or anywhere else.
static char const tg_c_ld_prelude[] =
	"#if defined(__TINYC__)\n"
	"static TYG_UNUSED TYG_F80 tyg_ld_get(char const *p) { return *(TYG_F80 const *)p; }\n"
	"static TYG_UNUSED void tyg_ld_set(char *p, TYG_F80 x) { *(TYG_F80 *)p = x; }\n"
	"#else\n"
	"static TYG_UNUSED TYG_F80 tyg_ld_get(char const *p) { TYG_F80 x; TYG_MEMCPY(&x, p, sizeof(x)); return x; }\n"
	"static TYG_UNUSED void tyg_ld_set(char *p, TYG_F80 x) { TYG_MEMCPY(p, &x, sizeof(x)); }\n"
	"#endif\n";

// The names of the tgRmwOp operations in the TYG_ATOMIC_<name>_<bits> macros.
static char const *const tg_c_rmw_names[] = {"XCHG", "FETCH_ADD", "FETCH_SUB", "FETCH_AND", "FETCH_OR", "FETCH_XOR", "FETCH_NAND"};

// Prints the sequentially consistent atomics, for each width N in bits: TYG_ATOMIC_LOAD_N(p),
// TYG_ATOMIC_STORE_N(p, v), TYG_ATOMIC_<rmw>_N(p, v) returning the old value,
// TYG_ATOMIC_CAS_N(p, expected, desired, &ok) returning the old value, and TYG_FENCE().
// p is a uintN_t *. MSVC has a nand, a load and a sub only through other operations.
TG_INTERNAL void tg_c_atomics_prelude(tgBytes *b) {
	static char const *const gnu[] = {"__atomic_exchange_n", "__atomic_fetch_add", "__atomic_fetch_sub", "__atomic_fetch_and", "__atomic_fetch_or", "__atomic_fetch_xor", "__atomic_fetch_nand"};
	static char const *const ms[] = {"_InterlockedExchange", "_InterlockedExchangeAdd", "_InterlockedExchangeAdd", "_InterlockedAnd", "_InterlockedOr", "_InterlockedXor", NULL};
	static char const *const ms_suffix[] = {"8", "16", "", "64"}, *const ms_type[] = {"char", "short", "long", "__int64"};
	// TinyCC has the __atomic_ builtins of <stdatomic.h> and the fetch ones, not __atomic_exchange_n
	tg_c_puts(b, "#if defined(__TINYC__)\n#include <stdatomic.h>\n"
	             "#define __atomic_exchange_n(p, v, o) atomic_exchange_explicit((p), (v), (o))\n#endif\n");
	tg_c_puts(b, "#if defined(__GNUC__) || defined(__clang__)\n#define TYG_FENCE() __atomic_thread_fence(__ATOMIC_SEQ_CST)\n");
	for (int w = 0; w < 4; w++) {
		int n = 8 << w;
		tg_c_printf(b, "#define TYG_ATOMIC_LOAD_%d(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)\n", n);
		tg_c_printf(b, "#define TYG_ATOMIC_STORE_%d(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)\n", n);
		for (int op = 0; op < 7; op++) tg_c_printf(b, "#define TYG_ATOMIC_%s_%d(p, v) %s((p), (v), __ATOMIC_SEQ_CST)\n", tg_c_rmw_names[op], n, gnu[op]);
		tg_c_printf(b, "static TYG_UNUSED uint%d_t tyg_cas%d(uint%d_t *p, uint%d_t e, uint%d_t d, uint8_t *ok) {\n"
		               "\t*ok = (uint8_t)__atomic_compare_exchange_n(p, &e, d, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);\n\treturn e;\n}\n", n, n, n, n, n);
	}
	tg_c_puts(b, "#elif defined(_MSC_VER)\n#include <intrin.h>\n#if defined(_M_ARM64)\n#define TYG_FENCE() __dmb(_ARM64_BARRIER_ISH)\n"
	             "#else\n#define TYG_FENCE() __faststorefence()\n#endif\n");
	for (int w = 0; w < 4; w++) {
		int n = 8 << w;
		char const *sx = ms_suffix[w], *t = ms_type[w];
		tg_c_printf(b, "#define TYG_ATOMIC_LOAD_%d(p) ((uint%d_t)_InterlockedOr%s((%s volatile *)(p), 0))\n", n, n, sx, t);
		tg_c_printf(b, "#define TYG_ATOMIC_STORE_%d(p, v) ((void)_InterlockedExchange%s((%s volatile *)(p), (%s)(v)))\n", n, sx, t, t);
		for (int op = 0; op < 6; op++) {
			char const *neg = op == tgRmw_Sub ? "0u - " : "";
			tg_c_printf(b, "#define TYG_ATOMIC_%s_%d(p, v) ((uint%d_t)%s%s((%s volatile *)(p), (%s)(%s(v))))\n", tg_c_rmw_names[op], n, n, ms[op], sx, t, t, neg);
		}
		tg_c_printf(b, "static __inline uint%d_t tyg_nand%d(uint%d_t *p, uint%d_t v) {\n"
		               "\tuint%d_t o = *(volatile uint%d_t *)p, w;\n"
		               "\twhile ((w = (uint%d_t)_InterlockedCompareExchange%s((%s volatile *)p, (%s)(uint%d_t)~(o & v), (%s)o)) != o) o = w;\n"
		               "\treturn o;\n}\n", n, n, n, n, n, n, n, sx, t, t, n, t);
		tg_c_printf(b, "#define TYG_ATOMIC_FETCH_NAND_%d(p, v) tyg_nand%d((p), (v))\n", n, n);
		tg_c_printf(b, "static __inline uint%d_t tyg_cas%d(uint%d_t *p, uint%d_t e, uint%d_t d, uint8_t *ok) {\n"
		               "\tuint%d_t o = (uint%d_t)_InterlockedCompareExchange%s((%s volatile *)p, (%s)d, (%s)e);\n"
		               "\t*ok = o == e;\n\treturn o;\n}\n", n, n, n, n, n, n, n, sx, t, t, t);
	}
	tg_c_puts(b, "#endif\n");
	for (int w = 0; w < 4; w++) tg_c_printf(b, "#define TYG_ATOMIC_CAS_%d(p, e, d, ok) tyg_cas%d((p), (e), (d), (ok))\n", 8 << w, 8 << w);
}

////////////////////////////////////////////////////////////////
// Names
////////////////////////////////////////////////////////////////

// Names a symbol may not have in the C: keywords, and what the prelude's headers declare,
// with the POSIX names glibc and macOS add to them by default.
static char const *const tg_c_reserved[] = {
	"auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else",
	"enum", "extern", "float", "for", "goto", "if", "inline", "int", "long", "register",
	"restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch", "typedef",
	"union", "unsigned", "void", "volatile", "while", "asm", "typeof", "alignas", "alignof",
	"bool", "true", "false", "nullptr", "static_assert", "thread_local", "constexpr",
	"offsetof", "va_start", "va_arg", "va_end", "va_copy", "va_list", "unix", "linux", // GNU modes predefine the last two
	"memcpy", "memmove", "memset", "memcmp", "memchr", "memccpy", "strcpy", "strncpy", "strcat",
	"strncat", "strcmp", "strncmp", "strcoll", "strxfrm", "strchr", "strrchr", "strspn",
	"strcspn", "strpbrk", "strstr", "strtok", "strtok_r", "strlen", "strnlen", "strerror",
	"strdup", "strndup", "stpcpy", "strcasecmp", "strncasecmp", "index", "rindex", "bzero",
	"bcopy", "bcmp", "ffs",
	"atof", "atoi", "atol", "atoll", "strtod", "strtof", "strtold", "strtol", "strtoll",
	"strtoul", "strtoull", "rand", "srand", "random", "srandom", "calloc", "free", "malloc",
	"realloc", "aligned_alloc", "posix_memalign", "alloca", "abort", "atexit", "exit",
	"quick_exit", "at_quick_exit", "getenv", "setenv", "unsetenv", "putenv", "system",
	"bsearch", "qsort", "abs", "labs", "llabs", "div", "ldiv", "lldiv", "mblen", "mbtowc",
	"wctomb", "mbstowcs", "wcstombs", "mkstemp", "realpath",
	"fpclassify", "isfinite", "isinf", "isnan", "isnormal", "signbit", "isgreater",
	"isgreaterequal", "isless", "islessequal", "islessgreater", "isunordered",
	"j0", "j1", "jn", "y0", "y1", "yn", "gamma", "finite", "drem", "significand",
};

// math.h functions, which also exist with an f and an l suffix.
static char const *const tg_c_reserved_math[] = {
	"acos", "asin", "atan", "atan2", "cos", "sin", "tan", "acosh", "asinh", "atanh", "cosh",
	"sinh", "tanh", "exp", "exp2", "expm1", "frexp", "ilogb", "ldexp", "log", "log10", "log1p",
	"log2", "logb", "modf", "scalbn", "scalbln", "cbrt", "fabs", "hypot", "pow", "sqrt", "erf",
	"erfc", "lgamma", "tgamma", "ceil", "floor", "nearbyint", "rint", "lrint", "llrint",
	"round", "lround", "llround", "trunc", "fmod", "remainder", "remquo", "copysign", "nan",
	"nextafter", "nexttoward", "fdim", "fmax", "fmin", "fma",
};

TG_INTERNAL bool tg_c_in_list(tgString name, char const *const *list, isize count) {
	for (isize i = 0; i < count; i++) {
		if (tg_str_eq(name, tg_str(list[i]))) return true;
	}
	return false;
}

// Whether a symbol keeps its name in the C: a C identifier that no keyword, header or
// prelude macro has, and none of the names later steps give values, blocks and
// parameters (v1, l1, B1, p1).
TG_INTERNAL bool tg_c_name_ok(tgString name) {
	if (name.len == 0 || (name.text[0] >= '0' && name.text[0] <= '9')) return false;
	bool has_lower = false;
	bool digits_after_first = name.len > 1;
	for (isize i = 0; i < name.len; i++) {
		char c = name.text[i];
		bool lower = c >= 'a' && c <= 'z', digit = c >= '0' && c <= '9';
		if (!lower && !digit && !(c >= 'A' && c <= 'Z') && c != '_') return false;
		has_lower |= lower;
		if (i > 0 && !digit) digits_after_first = false;
	}
	if (!has_lower) return false; // the headers' macros, like INT8_MAX
	if (tg_str_has_prefix(name, tg_str_lit("tyg_")) || tg_str_has_prefix(name, tg_str_lit("TYG_"))) return false;
	if (name.len >= 2 && name.text[name.len - 2] == '_' && name.text[name.len - 1] == 't') return false;
	if (digits_after_first && strchr("vlBp", name.text[0]) != NULL) return false;
	if (tg_c_in_list(name, tg_c_reserved, tg_count_of(tg_c_reserved))) return false;
	tgString stem = name;
	if (name.text[name.len - 1] == 'f' || name.text[name.len - 1] == 'l') stem.len--;
	return !tg_c_in_list(name, tg_c_reserved_math, tg_count_of(tg_c_reserved_math)) &&
	       !tg_c_in_list(stem, tg_c_reserved_math, tg_count_of(tg_c_reserved_math));
}

// The symbol's name in the C: its own, or one made from it with the real name as its asm
// label. A debug type's typedef or enumerator took a name only no symbol had then.
// The made name is a function of the real one, not of the symbol's index: MSVC binds it to
// the real name with a linker directive, which reaches every file of the program, so the
// files must agree on it.
TG_INTERNAL tgString tg_c_sym_name(tgModule *m, i32 sym) {
	if (m->c_names.count < m->symbols.count) tg_array_resize(&m->c_names, m->symbols.count);
	tgString *name = &m->c_names.data[sym];
	if (name->len == 0) {
		*name = m->symbols.data[sym].name;
		if (m->symbols.data[sym].flags & tgSymbolFlag_Declared) return *name; // checked by tyg_symbol
		if (!tg_c_name_ok(*name) || tg_strmap_get(&m->c_dnames, *name) != NULL) {
			// tyg_s_ then the name, with _ doubled and any other non-alphanumeric as _XX
			tgBytes b;
			memset(&b, 0, sizeof(b));
			tg_c_puts(&b, "tyg_s_");
			for (isize i = 0; i < name->len; i++) {
				u8 c = (u8)name->text[i];
				if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) tg_array_add(&b, c);
				else if (c == '_') tg_c_puts(&b, "__");
				else tg_c_printf(&b, "_%02x", c);
			}
			*name = tg_module_string(m, tg_str_make((char const *)b.data, b.count));
			tg_array_free(&b);
		}
	}
	return *name;
}

// Whether a symbol may be TYG_SYM_DECLARED: with C output, its name must be one the C keeps.
// Sets the error if not.
TG_INTERNAL bool tg_c_declared_name_ok(tgModule *m, char const *name) {
	if (m->target.output != TYG_OUTPUT_C || tg_c_name_ok(tg_str(name))) return true;
	tg_set_error(m, "TYG_SYM_DECLARED: %s is not a C identifier tinygen keeps (a keyword, a header's name, tyg_*, ...), the header's declaration and the C would disagree", name);
	return false;
}

// Fails when the symbol is declared by the header, and so may not be defined here.
TG_INTERNAL bool tg_c_check_not_declared(tgModule *m, i32 sym, char const *what) {
	if (m->target.output != TYG_OUTPUT_C || sym < 0 || sym >= m->symbols.count || !(m->symbols.data[sym].flags & tgSymbolFlag_Declared)) return true;
	tg_set_error(m, "%s: %s is declared by the header, not defined here", what, m->symbols.data[sym].name.text);
	return false;
}

// A C string literal of s.
TG_INTERNAL void tg_c_string(tgBytes *b, tgString s) {
	tg_array_add(b, (u8)'"');
	for (isize i = 0; i < s.len; i++) {
		u8 c = (u8)s.text[i];
		if (c == '"' || c == '\\') tg_c_printf(b, "\\%c", c);
		else if (c < 0x20 || c >= 0x7f || c == '?') tg_c_printf(b, "\\%03o", c); // '?': no trigraphs
		else tg_array_add(b, c);
	}
	tg_array_add(b, (u8)'"');
}

// Prints the symbol's name, then its asm label when the C name is not its own. A function
// definition takes no label: its prototype has it.
TG_INTERNAL void tg_c_sym_declarator(tgModule *m, tgBytes *b, i32 sym, char const *suffix, bool label) {
	tgString name = tg_c_sym_name(m, sym);
	tg_c_printf(b, "%s%s", name.text, suffix);
	if (label && name.text != m->symbols.data[sym].name.text) {
		tg_c_puts(b, " TYG_ASM_NAME(");
		tg_c_string(b, m->symbols.data[sym].name);
		tg_c_puts(b, ")");
	}
}

// Records sym's signature for its prototype. The first one stays, unless `def`: the
// definition's replaces it, so that the prototype and the definition agree.
TG_INTERNAL void tg_c_sym_sig_set(tgModule *m, i32 sym, tyg_sig const *sig, bool def) {
	if (m->c_sigs.count < m->symbols.count) tg_array_resize(&m->c_sigs, m->symbols.count);
	if (m->c_sigs.data[sym] == NULL || def) m->c_sigs.data[sym] = sig;
}

TG_INTERNAL tyg_sig const *tg_c_sym_sig(tgModule *m, i32 sym) {
	return sym < m->c_sigs.count ? m->c_sigs.data[sym] : NULL;
}

int tyg_symbol_prototype(tyg_module *m, tyg_sym sym, const tyg_sig *sig) {
	if (m == NULL) return 1;
	if (sig == NULL || sig->m != m || sym < 0 || sym >= m->symbols.count ||
	    !(m->symbols.data[sym].flags & tgSymbolFlag_Func)) {
		tg_set_error(m, "tyg_symbol_prototype: invalid function or signature");
		return 1;
	}
	if (m->target.output == TYG_OUTPUT_C) tg_c_sym_sig_set(m, sym, sig, false);
	return 0;
}

////////////////////////////////////////////////////////////////
// Types
////////////////////////////////////////////////////////////////

// Defined below; tg_c_type_decl and it call each other.
TG_INTERNAL i32 tg_c_record(tgModule *m, tyg_type const *t);

// The tgMem tag of an access printed as type t at `offset` in `outer`, interned: the
// tags of one outer type are a list. tg_c_tags(m, tag) gives the tag back.
TG_INTERNAL u32 tg_c_tag(tgModule *m, tyg_type const *outer, tyg_type const *t, i64 offset) {
	i64 *found = tg_map_get(&m->c_tag_ids, (u64)(uintptr_t)outer);
	u32 id = found != NULL ? (u32)*found : 0;
	tgCTag tag;
	for (u32 i = id; i != 0; i = m->c_tags.data[i - 1].next) {
		if (m->c_tags.data[i - 1].type == t && m->c_tags.data[i - 1].offset == offset) return i;
	}
	tag.outer = outer;
	tag.type = t;
	tag.offset = offset;
	tag.next = id;
	tg_array_add(&m->c_tags, tag);
	tg_map_set(&m->c_tag_ids, (u64)(uintptr_t)outer, (i64)m->c_tags.count);
	return (u32)m->c_tags.count;
}

TG_INTERNAL tgCTag tg_c_tags(tgModule *m, u32 tag) {
	TG_ASSERT(tag >= 1 && tag <= m->c_tags.count);
	return m->c_tags.data[tag - 1];
}

// The path from `outer` to the type `t` at `offset` in it, through fields and elements:
// at each step the field index or the element index, written to steps[0..n); 0 steps when
// outer is t. Returns the count, or -1 when no such path exists or it is deeper than max.
TG_INTERNAL int tg_c_path(tyg_type const *outer, i64 offset, tyg_type const *t, i64 *steps, int max) {
	if (outer == t && offset == 0) return 0;
	if (max == 0) return -1;
	if (outer->kind == tgT_Array && outer->elem->size > 0) {
		i64 i = offset / outer->elem->size;
		int n;
		if (i >= outer->count) return -1;
		n = tg_c_path(outer->elem, offset - i * outer->elem->size, t, steps + 1, max - 1);
		if (n < 0) return -1;
		steps[0] = i;
		return n + 1;
	}
	if (outer->kind == tgT_Record) {
		for (i32 k = 0; k < outer->field_count; k++) {
			tyg_field const *f = &outer->fields[k];
			int n;
			if (offset < f->offset || offset >= f->offset + f->type->size) continue;
			n = tg_c_path(f->type, offset - f->offset, t, steps + 1, max - 1);
			if (n < 0) continue; // overlapping fields: another may hold it
			steps[0] = k;
			return n + 1;
		}
	}
	return -1;
}

enum { tgCPathMax = 32 };

// Prints `type name`, or the type alone for an empty name. A record or an array is a
// struct tyg_r<N>, defined in m->c_types.
TG_INTERNAL void tg_c_type_decl(tgModule *m, tgBytes *b, tyg_type const *t, char const *name) {
	char const *space = name[0] ? " " : "";
	if (t == &tg_t_f80_apple) t = &tg_t_f80; // a record of one double: the long double it stands for
	switch (t->kind) {
	case tgT_Void: tg_c_printf(b, "void%s%s", space, name); break;
	case tgT_Int:  tg_c_printf(b, "%sint%d_t%s%s", t->is_signed ? "" : "u", t->bits, space, name); break;
	case tgT_F32:  tg_c_printf(b, "float%s%s", space, name); break;
	case tgT_F64:  tg_c_printf(b, "double%s%s", space, name); break;
	case tgT_Ptr:  tg_c_printf(b, "void *%s", name); break;
	case tgT_F80:  tg_c_printf(b, "TYG_F80%s%s", space, name); break;
	case tgT_Array:
	case tgT_Record: {
		i32 n = tg_c_record(m, t);
		if (t->c_name) tg_c_printf(b, "struct %s%s%s", t->c_name, space, name);
		else tg_c_printf(b, "struct tyg_r%d%s%s", n, space, name);
		break;
	}
	}
}

// A member of a struct, aligned to `align` unless 0. An array member keeps its dimensions, as C
// lays them out.
TG_INTERNAL void tg_c_member(tgModule *m, tgBytes *b, tyg_type const *t, char const *name, i64 align) {
	tyg_type const *elem = t;
	while (elem->kind == tgT_Array) elem = elem->elem;
	tg_c_puts(b, "\t");
	if (align > 0) tg_c_printf(b, "TYG_ALIGNED(%lld) ", (long long)align);
	tg_c_type_decl(m, b, elem, name);
	for (; t->kind == tgT_Array; t = t->elem) tg_c_printf(b, "[%lld]", (long long)t->count);
	tg_c_puts(b, ";\n");
}

// The fields of a laid out record, in offset order.
TG_INTERNAL i32 *tg_c_fields_by_offset(tyg_type const *t) {
	i32 *order = (i32 *)tg_c_malloc(sizeof(i32) * (usize)(t->field_count + 1));
	for (i32 i = 0; i < t->field_count; i++) {
		i32 j = i;
		for (; j > 0 && t->fields[order[j - 1]].offset > t->fields[i].offset; j--) order[j] = order[j - 1];
		order[j] = i;
	}
	return order;
}

// The number N of the struct tyg_r<N> for a record or an array, which defines it in
// m->c_types after the structs of its fields. A record whose fields sit where C puts them
// is a plain struct, so the C compiler classifies it like the ABI code does. Any other
// is packed, with explicit padding and its alignment; overlapping fields go into a union
// of packed structs, one per lane of fields that do not overlap.
TG_INTERNAL i32 tg_c_record(tgModule *m, tyg_type const *t) {
	i64 *found = tg_map_get(&m->c_type_ids, (u64)(uintptr_t)t);
	if (found != NULL) return (i32)*found;
	i32 n = (i32)m->c_type_ids.count;
	tg_map_set(&m->c_type_ids, (u64)(uintptr_t)t, n);
	tgBytes b;
	memset(&b, 0, sizeof(b));
	if (t->kind == tgT_Array) {
		tg_c_printf(&b, "struct tyg_r%d {\n", n);
		tg_c_member(m, &b, t, "a", 0);
		tg_c_puts(&b, "};\n");
	} else {
		i32 *order = tg_c_fields_by_offset(t);
		i32 *lane = (i32 *)tg_c_malloc(sizeof(i32) * (usize)(t->field_count + 1));
		i64 *lane_end = (i64 *)tg_c_malloc(sizeof(i64) * (usize)(t->field_count + 1));
		bool natural = true;
		i64 end = 0, max_align = 1;
		i32 lanes = 0;
		for (i32 k = 0; k < t->field_count; k++) {
			tyg_field const *f = &t->fields[order[k]];
			lane[k] = -1;
			if (f->type->size == 0) continue;
			if (f->offset != tg_align_up(end, f->type->align)) natural = false;
			end = f->offset + f->type->size;
			max_align = tg_max(max_align, f->type->align);
			i32 l = 0;
			while (l < lanes && lane_end[l] > f->offset) l++;
			if (l == lanes) lanes++;
			lane[k] = l;
			lane_end[l] = f->offset + f->type->size;
		}
		natural = natural && t->align >= max_align && t->size == tg_align_up(end, t->align);
		if (!natural) tg_c_puts(&b, "#pragma pack(push, 1)\n");
		tg_c_puts(&b, "struct ");
		if (!natural || t->align > max_align) tg_c_printf(&b, "TYG_ALIGNED(%lld) ", (long long)t->align);
		if (t->c_name) tg_c_printf(&b, "%s {\n", t->c_name);
		else tg_c_printf(&b, "tyg_r%d {\n", n);
		if (lanes > 1) tg_c_puts(&b, "union {\n");
		i32 pads = 0;
		for (i32 l = 0; l < lanes || (l == 0 && !natural); l++) {
			if (lanes > 1) tg_c_puts(&b, "struct {\n");
			i64 at = 0;
			for (i32 k = 0; k < t->field_count; k++) {
				tyg_field const *f = &t->fields[order[k]];
				if (lane[k] != l) continue;
				if (!natural && f->offset > at) tg_c_printf(&b, "\tunsigned char tyg_pad%d[%lld];\n", pads++, (long long)(f->offset - at));
				char name[32];
				snprintf(name, sizeof(name), "f%d", order[k]);
				// a natural record aligned above its fields: its first field too, as arm64 gcc
				// passes a struct by its fields' alignment, not the struct's
				i64 falign = natural && t->align > max_align && f->offset == 0 ? t->align : 0;
				tg_c_member(m, &b, f->type, t->c_fields && t->c_fields[order[k]] ? t->c_fields[order[k]] : name, falign);
				at = f->offset + f->type->size;
			}
			if (!natural && t->size > at) tg_c_printf(&b, "\tunsigned char tyg_pad%d[%lld];\n", pads++, (long long)(t->size - at));
			if (lanes > 1) tg_c_printf(&b, "} l%d;\n", l);
		}
		if (lanes > 1) tg_c_puts(&b, "} u;\n");
		tg_c_puts(&b, "};\n");
		if (!natural) tg_c_puts(&b, "#pragma pack(pop)\n");
		// typed accesses to a field of a union of lanes need its lane, see tg_c_lvalue
		if (lanes > 1) {
			tg_map_set(&m->c_lane_at, (u64)(uintptr_t)t, (i64)m->c_lanes.count + 1);
			for (i32 k = 0; k < t->field_count; k++) tg_array_add(&m->c_lanes, 0);
			for (i32 k = 0; k < t->field_count; k++) m->c_lanes.data[m->c_lanes.count - t->field_count + order[k]] = lane[k];
		}
		free(order);
		free(lane);
		free(lane_end);
	}
	// reading a struct out of a byte local through a cast breaks C's aliasing rules, so
	// values move through memcpy, which the compilers turn into plain moves
	char tag[300];
	if (t->kind == tgT_Record && t->c_name) snprintf(tag, sizeof(tag), "%s", t->c_name);
	else snprintf(tag, sizeof(tag), "tyg_r%d", n);
	tg_c_printf(&b, "#if defined(__TINYC__)\n"
	                "static TYG_UNUSED struct %s tyg_r%d_get(char const *p) { return *(struct %s const *)p; }\n"
	                "static TYG_UNUSED void tyg_r%d_set(char *p, struct %s x) { *(struct %s *)p = x; }\n"
	                "#else\n", tag, n, tag, n, tag, tag);
	tg_c_printf(&b, "static TYG_UNUSED struct %s tyg_r%d_get(char const *p) { struct %s x; TYG_MEMCPY(&x, p, sizeof(x)); return x; }\n", tag, n, tag);
	tg_c_printf(&b, "static TYG_UNUSED void tyg_r%d_set(char *p, struct %s x) { TYG_MEMCPY(p, &x, sizeof(x)); }\n#endif\n", n, tag);
	tg_array_add_elems(&m->c_types, b.data, b.count);
	tg_array_free(&b);
	return n;
}

////////////////////////////////////////////////////////////////
// Debug types
//
// The debug types of the named locals become declarations in m->c_dtypes, so that the C
// compiler's debug info has the source's types. A type has a C form when C lays it out at
// the debug info's size and member offsets; a pointer to one without a form points to an
// incomplete struct, or is a void *. A qualifier is printed under a pointer only: the C
// writes the objects it declares.
////////////////////////////////////////////////////////////////

enum {
	tgCDt_Known    = 1,  // flags Form and Enum, size and align are set
	tgCDt_Form     = 2,  // it has a C form
	tgCDt_Enum     = 4,  // an enum in the C, with its enumerators
	tgCDt_Declared = 8,  // its head and what that names are in m->c_dtypes
	tgCDt_Defined  = 16, // a record: complete in m->c_dtypes
	tgCDt_Busy     = 32, // being laid out or defined
};

// See tg_c_debug_names, which sizes m->c_dts.
TG_INTERNAL tgCDtype *tg_c_dt(tgModule *m, tyg_dtype const *t) {
	return &m->c_dts.data[t->index];
}

// The C type of a base type and its alignment, or NULL.
TG_INTERNAL char const *tg_c_dt_base(tgModule *m, tyg_dtype const *t, i64 *align) {
	static char const *const ints[2][4] = {{"int8_t", "int16_t", "int32_t", "int64_t"}, {"uint8_t", "uint16_t", "uint32_t", "uint64_t"}};
	i64 s = t->size;
	int w = s == 1 ? 0 : s == 2 ? 1 : s == 4 ? 2 : s == 8 ? 3 : -1;
	*align = s;
	switch (t->encoding) {
	case TYG_DT_FLOAT: {
		tyg_type const *f80 = tyg_type_scalar(m, TYG_F80);
		if (s == 4 || s == 8) return s == 4 ? "float" : "double";
		*align = f80->align;
		return s == f80->size && m->target.os != TYG_OS_WINDOWS ? "TYG_F80" : NULL; // see the prelude
	}
	case TYG_DT_SIGNED_CHAR:   if (s == 1) return "signed char"; break;
	case TYG_DT_UNSIGNED_CHAR: if (s == 1) return "unsigned char"; break;
	case TYG_DT_BOOL:          if (s == 1) return "_Bool"; break;
	}
	return w < 0 ? NULL : ints[t->encoding != TYG_DT_SIGNED && t->encoding != TYG_DT_SIGNED_CHAR][w];
}

// Lays t out like C does, as tg_c_record checks a record; returns whether it has a C form.
// A record has one when its members, which are not bitfields, sit where C puts them.
TG_INTERNAL bool tg_c_dt_form(tgModule *m, tyg_dtype const *t) {
	if (t == NULL) return false;
	tgCDtype *c = tg_c_dt(m, t);
	if (c->flags & (tgCDt_Known | tgCDt_Busy)) return (c->flags & tgCDt_Form) != 0; // Busy: a record holding itself
	c->flags |= tgCDt_Busy;
	i64 size = 0, align = 1;
	bool form = false, is_enum = false;
	switch (t->kind) {
	case tgDt_Base: form = tg_c_dt_base(m, t, &align) != NULL; size = t->size; break;
	case tgDt_Pointer: form = true; size = align = 8; break;
	case tgDt_Const:
	case tgDt_Volatile:
	case tgDt_Typedef:
	case tgDt_Enum:
	case tgDt_Array:
		form = tg_c_dt_form(m, t->target) && (t->kind != tgDt_Array || t->count > 0);
		if (!form) break;
		size = tg_c_dt(m, t->target)->size * (t->kind == tgDt_Array ? t->count : 1);
		align = tg_c_dt(m, t->target)->align;
		is_enum = t->kind == tgDt_Enum && size == 4 && t->enumerators.count > 0;
		for (isize i = 0; is_enum && i < t->enumerators.count; i++) is_enum = t->enumerators.data[i].value >= INT32_MIN && t->enumerators.data[i].value <= INT32_MAX;
		break;
	case tgDt_Record: {
		bool is_union = t->record_kind == TYG_DT_UNION;
		form = t->complete && t->members.count > 0;
		for (isize i = 0; form && i < t->members.count; i++) {
			tgDtMember const *f = &t->members.data[i];
			form = f->bit_size == 0 && tg_c_dt_form(m, f->type);
			if (!form) break;
			tgCDtype const *ft = tg_c_dt(m, f->type);
			form = f->offset == (is_union ? 0 : tg_align_up(size, ft->align));
			size = is_union ? tg_max(size, ft->size) : f->offset + ft->size;
			align = tg_max(align, ft->align);
		}
		form = form && t->align == align && t->size == tg_align_up(size, align);
		size = t->size;
		break;
	}
	}
	c->flags = (u8)((c->flags & ~tgCDt_Busy) | tgCDt_Known | (form ? tgCDt_Form : 0) | (is_enum ? tgCDt_Enum : 0));
	c->size = size;
	c->align = align;
	return form;
}

// Whether t can be named in the C, as a pointer's target, a typedef's or a function type's
// part: a type with a C form, void, a record (incomplete without a form) or made of those.
TG_INTERNAL bool tg_c_dt_spellable(tgModule *m, tyg_dtype const *t) {
	if (t == NULL) return true; // a function's void result
	switch (t->kind) {
	case tgDt_Void:
	case tgDt_Record:
	case tgDt_Pointer:
		return true;
	case tgDt_Const:
	case tgDt_Volatile:
	case tgDt_Typedef:
		return tg_c_dt_spellable(m, t->target);
	case tgDt_Array:
		return tg_c_dt_form(m, t->target);
	case tgDt_Func:
		for (i32 i = 0; i < t->param_count; i++) {
			if (t->params[i]->kind == tgDt_Void || !tg_c_dt_spellable(m, t->params[i])) return false;
		}
		return tg_c_dt_spellable(m, t->target);
	}
	return tg_c_dt_form(m, t);
}

// Takes `name` in `names`, m->c_dnames or m->c_dtags, when it is a usable C name that is
// free there; a file scope name must also not be a symbol's.
TG_INTERNAL bool tg_c_dt_take(tgModule *m, tgStrMap *names, tgString name) {
	if (!tg_c_name_ok(name) || tg_strmap_get(names, name) != NULL) return false;
	if (names == &m->c_dnames && tg_strmap_get(&m->symbol_map, name) != NULL) return false;
	tg_strmap_set(names, name, 1);
	return true;
}

// Sets t's head to `kw` and its source name when it can take that, else tyg_t<index>. kw
// is "struct ", "union " or "enum " for a tag, "" for a typedef.
TG_INTERNAL void tg_c_dt_name(tgModule *m, tyg_dtype const *t, char const *kw) {
	tgBytes s;
	memset(&s, 0, sizeof(s));
	if (tg_c_dt_take(m, kw[0] ? &m->c_dtags : &m->c_dnames, t->name)) tg_c_printf(&s, "%s%s", kw, t->name.text);
	else tg_c_printf(&s, "%styg_t%d", kw, t->index);
	tg_c_dt(m, t)->head = tg_module_string(m, tg_str_make((char const *)s.data, s.count));
	tg_array_free(&s);
}

// Prints `inner`, a declarator, declared as t, which tg_c_dt_declare declared. A qualifier
// counts only with `qualify`, under a pointer.
TG_INTERNAL void tg_c_dt_decl(tgModule *m, tgBytes *b, tyg_dtype const *t, char const *inner, bool qualify) {
	char const *sp = inner[0] ? " " : "";
	tyg_dtype const *to;
	tgBytes d;
	memset(&d, 0, sizeof(d));
	if (t == NULL) {
		tg_c_printf(b, "void%s%s", sp, inner);
		return;
	}
	switch (t->kind) {
	case tgDt_Pointer:
		if (!tg_c_dt_spellable(m, t->target)) {
			tg_c_printf(b, "void *%s", inner);
			return;
		}
		for (to = t->target; to->kind == tgDt_Const || to->kind == tgDt_Volatile; to = to->target) {}
		tg_c_printf(&d, to->kind == tgDt_Array || to->kind == tgDt_Func ? "(*%s)" : "*%s", inner);
		qualify = true;
		break;
	case tgDt_Const:
	case tgDt_Volatile:
		if (qualify && t->target->kind != tgDt_Func) tg_c_printf(&d, "%s%s%s", t->kind == tgDt_Const ? "const" : "volatile", sp, inner);
		else tg_c_puts(&d, inner);
		break;
	case tgDt_Array:
		if (t->count >= 0) tg_c_printf(&d, "%s[%lld]", inner, (long long)t->count);
		else tg_c_printf(&d, "%s[]", inner);
		break;
	case tgDt_Func:
		tg_c_printf(&d, "%s(", inner);
		for (i32 i = 0; i < t->param_count; i++) {
			if (i > 0) tg_c_puts(&d, ", ");
			tg_c_dt_decl(m, &d, t->params[i], "", false);
		}
		if (t->param_count == 0 && !t->variadic) tg_c_puts(&d, "void");
		else if (t->variadic && t->param_count > 0) tg_c_puts(&d, ", ...");
		tg_c_puts(&d, ")");
		qualify = false;
		break;
	default:
		if (tg_c_dt(m, t)->head.len > 0) {
			tg_c_printf(b, "%s%s%s", tg_c_dt(m, t)->head.text, sp, inner);
			return;
		}
		tg_c_puts(&d, inner); // an enum without its own name: its underlying type
		break;
	}
	tg_array_add(&d, (u8)0);
	tg_c_dt_decl(m, b, t->target, (char const *)d.data, qualify);
	tg_array_free(&d);
}

// Defined below; tg_c_dt_declare and it call each other.
TG_INTERNAL void tg_c_dt_define(tgModule *m, tyg_dtype const *t);

// Makes t nameable in the C: appends what its spelling names to m->c_dtypes. A record
// that is not complete there yet is declared.
TG_INTERNAL void tg_c_dt_declare(tgModule *m, tyg_dtype const *t) {
	if (t == NULL) return;
	tgCDtype *c = tg_c_dt(m, t);
	tgBytes *out = &m->c_dtypes;
	if (t->kind == tgDt_Record) {
		if (c->head.len == 0) tg_c_dt_name(m, t, t->record_kind == TYG_DT_UNION ? "union " : "struct ");
		if (!(c->flags & (tgCDt_Declared | tgCDt_Defined))) tg_c_printf(out, "%s;\n", c->head.text);
		c->flags |= tgCDt_Declared;
		return;
	}
	if (c->flags & tgCDt_Declared) return;
	c->flags |= tgCDt_Declared;
	tg_c_dt_form(m, t);
	switch (t->kind) {
	case tgDt_Void: c->head = tg_str_lit("void"); break;
	case tgDt_Base: {
		i64 align;
		char const *ct = tg_c_dt_base(m, t, &align);
		if (ct == NULL) break;
		if (tg_c_dt_take(m, &m->c_dnames, t->name)) {
			c->head = t->name;
			tg_c_printf(out, "typedef %s %s;\n", ct, t->name.text);
		} else {
			c->head = tg_str(ct);
		}
		break;
	}
	case tgDt_Pointer:
		if (!tg_c_dt_spellable(m, t->target)) break;
		tg_c_dt_declare(m, t->target); // a record before its first use, which may be in a prototype
		tg_c_dt_define(m, t->target);
		break;
	case tgDt_Const:
	case tgDt_Volatile:
		tg_c_dt_declare(m, t->target);
		break;
	case tgDt_Array:
		tg_c_dt_define(m, t->target);
		break;
	case tgDt_Func:
		tg_c_dt_declare(m, t->target);
		for (i32 i = 0; i < t->param_count; i++) tg_c_dt_declare(m, t->params[i]);
		break;
	case tgDt_Typedef:
		tg_c_dt_declare(m, t->target);
		tg_c_dt_name(m, t, "");
		tg_c_puts(out, "typedef ");
		tg_c_dt_decl(m, out, t->target, c->head.text, false);
		tg_c_puts(out, ";\n");
		break;
	case tgDt_Enum:
		if (!(c->flags & tgCDt_Enum)) {
			// not an int: its underlying type, named when it can be
			tg_c_dt_declare(m, t->target);
			if (!tg_c_dt_form(m, t) || !tg_c_dt_take(m, &m->c_dnames, t->name)) break;
			c->head = t->name;
			tg_c_puts(out, "typedef ");
			tg_c_dt_decl(m, out, t->target, c->head.text, false);
			tg_c_puts(out, ";\n");
			break;
		}
		tg_c_dt_name(m, t, "enum ");
		tg_c_printf(out, "%s {\n", c->head.text);
		for (isize i = 0; i < t->enumerators.count; i++) {
			tgDtEnumerator const *e = &t->enumerators.data[i];
			if (tg_c_dt_take(m, &m->c_dnames, e->name)) tg_c_printf(out, "\t%s", e->name.text);
			else tg_c_printf(out, "\ttyg_t%d_%d", t->index, (int)i);
			tg_c_printf(out, " = %lld,\n", (long long)e->value);
		}
		tg_c_puts(out, "};\n");
		break;
	}
}

// Makes t complete in the C, with every type it holds; a record with a C form is defined
// after the types of its members and their targets.
TG_INTERNAL void tg_c_dt_define(tgModule *m, tyg_dtype const *t) {
	if (t == NULL) return;
	tgCDtype *c = tg_c_dt(m, t);
	if (t->kind != tgDt_Record || !tg_c_dt_form(m, t)) {
		tg_c_dt_declare(m, t);
		if (t->kind == tgDt_Const || t->kind == tgDt_Volatile || t->kind == tgDt_Typedef) tg_c_dt_define(m, t->target);
		return;
	}
	if (c->flags & (tgCDt_Defined | tgCDt_Busy)) return;
	c->flags |= tgCDt_Busy;
	if (c->head.len == 0) tg_c_dt_name(m, t, t->record_kind == TYG_DT_UNION ? "union " : "struct ");
	for (isize i = 0; i < t->members.count; i++) tg_c_dt_define(m, t->members.data[i].type);
	tgBytes b;
	memset(&b, 0, sizeof(b));
	tg_c_printf(&b, "%s {\n", c->head.text);
	for (isize i = 0; i < t->members.count; i++) {
		tgDtMember const *f = &t->members.data[i];
		bool ok = tg_c_name_ok(f->name);
		for (isize j = 0; ok && j < i; j++) ok = !tg_str_eq(f->name, t->members.data[j].name);
		char name[32];
		snprintf(name, sizeof(name), "tyg_m%d", (int)i);
		tg_c_puts(&b, "\t");
		tg_c_dt_decl(m, &b, f->type, ok ? f->name.text : name, false);
		tg_c_puts(&b, ";\n");
	}
	tg_c_puts(&b, "};\n");
	tg_array_add_elems(&m->c_dtypes, b.data, b.count);
	tg_array_free(&b);
	c->flags = (u8)((c->flags & ~tgCDt_Busy) | tgCDt_Defined);
}

////////////////////////////////////////////////////////////////
// Symbols
////////////////////////////////////////////////////////////////

TG_INTERNAL bool tg_c_is_func(tgModule *m, i32 sym) {
	tgSymbol const *s = &m->symbols.data[sym];
	return (s->flags & tgSymbolFlag_Func) || s->section == tgSection_Text || tg_c_sym_sig(m, sym) != NULL;
}

// Whether the symbol's data is const: read-only data.
TG_INTERNAL bool tg_c_is_const(tgModule *m, tgSection sec) {
	if (sec < tgSection_COUNT) return sec == tgSection_Rodata;
	return (tg_named_section(m, sec)->flags & (TYG_SECF_WRITE | TYG_SECF_TLS)) == 0;
}

// The storage class of a symbol's declaration: a symbol defined here is static unless it
// is global.
TG_INTERNAL char const *tg_c_storage(tgSymbol const *s, bool defined) {
	if (defined && !(s->flags & tgSymbolFlag_Global)) return s->alias_of != 0 ? "TYG_ALIAS_STATIC " : "static ";
	return "extern ";
}

// Whether an alias ends at sym. The compiler sees no use of a target the file-scope asm
// of a Mach-O alias names, so a static one needs TYG_USED.
TG_INTERNAL bool tg_c_is_alias_target(tgModule *m, i32 sym) {
	for (isize i = 0; i < m->symbols.count; i++) {
		if (m->symbols.data[i].alias_of != 0 && tg_alias_target(m, (i32)i) == &m->symbols.data[sym]) return true;
	}
	return false;
}

// Prints the attributes of a symbol's declaration and the storage class. Static data is
// kept like in an object, a static function is not warned about.
TG_INTERNAL void tg_c_attrs(tgModule *m, tgBytes *b, i32 sym, char const *storage) {
	tgSymbol const *s = &m->symbols.data[sym];
	if (s->flags & tgSymbolFlag_Weak) tg_c_puts(b, tg_c_is_func(m, sym) ? "TYG_WEAK_FUNC " : "TYG_WEAK ");
	// the visibility the object writers give: on ELF hidden, then protected, win over
	// export; Mach-O exports a hidden symbol; COFF exports definitions only
	bool elf = m->target.os == TYG_OS_LINUX;
	bool exported = (s->flags & tgSymbolFlag_Export) && (m->target.os != TYG_OS_WINDOWS || s->section != tgSection_Undef);
	bool hidden = (s->flags & tgSymbolFlag_Hidden) && (elf || !exported);
	if (hidden) tg_c_puts(b, "TYG_HIDDEN ");
	else if (elf && (s->flags & tgSymbolFlag_Protected)) tg_c_puts(b, "TYG_PROTECTED ");
	else if (exported) tg_c_puts(b, "TYG_EXPORT ");
	// the object writers' rule: only a DLL's undefined data is imported, never a function
	if ((s->flags & tgSymbolFlag_DllImport) && !(s->flags & tgSymbolFlag_Func) && s->section == tgSection_Undef && m->target.os == TYG_OS_WINDOWS) tg_c_puts(b, "TYG_DLLIMPORT ");
	if (s->alias_of == 0 && s->section >= tgSection_COUNT) {
		tgNamedSection const *ns = tg_named_section(m, s->section);
		if (memchr(ns->name.text, ',', (usize)ns->name.len) != NULL) {
			tg_c_puts(b, "TYG_SECTION(");
		} else {
			// as the Mach-O writer picks: __TEXT for code and plain read-only data
			bool relocs = false;
			for (isize i = 0; i < m->relocs.count && !relocs; i++) relocs = m->relocs.data[i].section == s->section;
			bool text = (ns->flags & TYG_SECF_EXEC) || (!(ns->flags & (TYG_SECF_WRITE | TYG_SECF_ZERO | TYG_SECF_TLS)) && !relocs);
			tg_c_puts(b, text ? "TYG_SECTION_SEG(\"__TEXT\", " : "TYG_SECTION_SEG(\"__DATA\", ");
		}
		tg_c_string(b, ns->name);
		tg_c_puts(b, ") ");
	}
	if (strcmp(storage, "static ") == 0) tg_c_puts(b, tg_c_is_func(m, sym) && !tg_c_is_alias_target(m, sym) ? "TYG_UNUSED " : "TYG_USED ");
	else if (strcmp(storage, "TYG_ALIAS_STATIC ") == 0) tg_c_puts(b, tg_c_is_func(m, sym) ? "TYG_ALIAS_UNUSED " : "TYG_ALIAS_USED ");
	tg_c_puts(b, storage);
}

// The C name of the parameter k of the procedure being printed: its source name, or p<k>.
TG_INTERNAL char const *tg_c_param_name(tgProc *p, i32 k, char buf[16]) {
	tgString name = p->c_names[p->locals.count + k];
	if (name.len > 0) return name.text;
	snprintf(buf, 16, "p%d", (int)k);
	return buf;
}

// Prints the parameter list of a signature, with the parameter names of `def`, if given.
TG_INTERNAL void tg_c_params(tgModule *m, tgBytes *b, tyg_sig const *sig, tgProc *def) {
	tg_c_puts(b, "(");
	if (sig == NULL || (sig->count == 0 && !(sig->flags & TYG_SIG_VARIADIC))) tg_c_puts(b, "void");
	for (i32 i = 0; sig != NULL && i < sig->count; i++) {
		char buf[16];
		if (i > 0) tg_c_puts(b, ", ");
		if (sig->params[i]->kind == tgT_Ptr && sig->noalias && sig->noalias[i]) {
			if (def != NULL) tg_c_printf(b, "void *TYG_RESTRICT %s", tg_c_param_name(def, i, buf));
			else tg_c_puts(b, "void *TYG_RESTRICT");
		} else {
			tg_c_type_decl(m, b, sig->params[i], def != NULL ? tg_c_param_name(def, i, buf) : "");
		}
	}
	if (sig != NULL && (sig->flags & TYG_SIG_VARIADIC) && sig->count > 0) tg_c_puts(b, ", ...");
	tg_c_puts(b, ")");
	tg_array_add(b, (u8)0);
	b->count--; // zero terminated, for tg_c_type_decl
}

// Whether two types are one C type: records and arrays are by identity, see tg_c_record.
TG_INTERNAL bool tg_c_type_same(tyg_type const *a, tyg_type const *b) {
	if (a == b) return true;
	if (a == NULL || b == NULL || a->kind != b->kind || a->kind == tgT_Record || a->kind == tgT_Array) return false;
	return a->kind != tgT_Int || (a->bits == b->bits && a->is_signed == b->is_signed);
}

// Whether two signatures declare the same C function type.
TG_INTERNAL bool tg_c_sig_equal(tyg_sig const *a, tyg_sig const *b) {
	if (a == b) return true;
	if (a == NULL || b == NULL || a->count != b->count || ((a->flags ^ b->flags) & TYG_SIG_VARIADIC)) return false;
	if (!tg_c_type_same(a->ret, b->ret)) return false;
	for (i32 i = 0; i < a->count; i++) {
		if (!tg_c_type_same(a->params[i], b->params[i])) return false;
	}
	return true;
}

// The signature sym's prototype has: its own, or for an alias without one its target's.
TG_INTERNAL tyg_sig const *tg_c_proto_sig(tgModule *m, i32 sym) {
	tyg_sig const *sig = tg_c_sym_sig(m, sym);
	if (sig == NULL && m->symbols.data[sym].alias_of != 0) {
		tgSymbol const *target = tg_alias_target(m, sym);
		if (target != NULL) sig = tg_c_sym_sig(m, (i32)(target - m->symbols.data));
	}
	return sig;
}

// Prints the prototype of a function symbol, without the semicolon, or with `def` the
// header of its definition, whose parameters are named.
TG_INTERNAL void tg_c_proto(tgModule *m, tgBytes *b, i32 sym, tgProc *def) {
	tgSymbol const *s = &m->symbols.data[sym];
	tyg_sig const *sig = def != NULL ? def->sig : tg_c_proto_sig(m, sym);
	if (sig != NULL && (sig->flags & TYG_SIG_NORETURN)) tg_c_puts(b, "TYG_NORETURN ");
	if (sig != NULL && (sig->flags & TYG_SIG_RETURNS_TWICE)) tg_c_puts(b, "TYG_RETURNS_TWICE ");
	if (sig != NULL && !tg_t_is_void(sig->ret) && (sig->flags & TYG_SIG_PURE) == TYG_SIG_PURE)
		tg_c_puts(b, sig->flags & TYG_SIG_VALUE_ONLY ? "TYG_CONST " : "TYG_PURE ");
	if (sig != NULL && sig->read_only) {
		for (i32 i = 0; i < sig->count; i++)
			if (sig->read_only[i] == 2) tg_c_printf(b, "TYG_READ_ONLY(%d) ", i + 1);
	}
	char const *storage = tg_c_storage(s, s->section != tgSection_Undef);
	tg_c_attrs(m, b, sym, def && strcmp(storage, "extern ") == 0 ? "" : storage);
	tgBytes params, d;
	memset(&params, 0, sizeof(params));
	memset(&d, 0, sizeof(d));
	tg_c_params(m, &params, sig, def);
	tg_c_sym_declarator(m, &d, sym, (char const *)params.data, def == NULL);
	tg_array_add(&d, (u8)0);
	tg_c_type_decl(m, b, sig ? sig->ret : tyg_type_scalar(m, TYG_VOID), (char const *)d.data);
	tg_array_free(&params);
	tg_array_free(&d);
}

// Prints the declaration of a data symbol, without the semicolon. `data` is the symbol
// whose data it is, the target for an alias.
TG_INTERNAL void tg_c_data_decl(tgModule *m, tgBytes *b, i32 sym, i32 data, bool def) {
	tgSymbol const *s = &m->symbols.data[sym], *d = &m->symbols.data[data];
	bool defined = d->section != tgSection_Undef || d->common_align != 0;
	i64 align = d->common_align ? d->common_align : d->align;
	if (align > 1 && defined && s->alias_of == 0) tg_c_printf(b, d->common_align != 0 ? "TYG_COMMON_ALIGNED(%lld) " : "TYG_ALIGNED(%lld) ", (long long)align);
	char const *storage = tg_c_storage(s, defined);
	if (d->common_align != 0) {
		tg_c_puts(b, "TYG_COMMON ");
		storage = ""; // a common symbol is a tentative definition
	} else if (def && (s->flags & tgSymbolFlag_Global)) {
		storage = "";
	}
	tg_c_attrs(m, b, sym, storage);
	if (s->flags & tgSymbolFlag_TLS) tg_c_puts(b, "TYG_THREAD ");
	if (d->section != tgSection_Undef && tg_c_is_const(m, d->section)) tg_c_puts(b, "const ");
	char suffix[48];
	if (!defined) {
		tg_c_puts(b, "unsigned char ");
		snprintf(suffix, sizeof(suffix), "[]");
	} else if (d->common_align != 0 || tg_section_is_nobits(m, d->section)) {
		tg_c_puts(b, "unsigned char ");
		snprintf(suffix, sizeof(suffix), "[%lld]", (long long)tg_max(d->size, 1));
	} else {
		tg_c_printf(b, "struct tyg_d%d ", data);
		suffix[0] = 0;
	}
	tg_c_sym_declarator(m, b, sym, suffix, true);
}

typedef struct tgCRelocRef {
	tgSection section;
	i64       offset;
	i32       index;
} tgCRelocRef;

TG_INTERNAL int tg_c_reloc_cmp(void const *x, void const *y) {
	tgCRelocRef const *a = (tgCRelocRef const *)x, *b = (tgCRelocRef const *)y;
	if (a->section != b->section) return a->section < b->section ? -1 : 1;
	if (a->offset != b->offset) return a->offset < b->offset ? -1 : 1;
	return a->index < b->index ? -1 : a->index > b->index ? 1 : 0;
}

// Each field or row holds exactly its bytes, with no room for the C literal's terminator.
// Even fully escaped, 4000 bytes stay under MSVC's 16380-character limit.
enum { tgCBytesPerLiteral = 4000 };
TG_INTERNAL void tg_c_byte_literal(tgBytes *init, u8 const *bytes, i32 n) {
	tg_array_reserve(init, init->count + 4 * n + 2);
	u8 *out = init->data + init->count;
	*out++ = '"';
	for (i32 i = 0; i < n; i++) {
		u8 c = bytes[i];
		*out++ = '\\';
		if (c >= 64) *out++ = (u8)('0' + (c >> 6));
		if (c >= 8) *out++ = (u8)('0' + ((c >> 3) & 7));
		*out++ = (u8)('0' + (c & 7));
	}
	*out++ = '"';
	init->count = out - init->data;
}

TG_INTERNAL void tg_c_data_run(tgBytes *types, tgBytes *init, i32 run, u8 const *bytes, i64 size) {
	i64 i = 0;
	while (i < size && bytes[i] == 0) i++;
	if (i == size) {
		tg_c_printf(types, "\tunsigned char b%d[%lld];\n", run, (long long)size);
		tg_c_puts(init, "\n\t{0},");
		return;
	}
	i64 rows = size / tgCBytesPerLiteral;
	if (rows) {
		tg_c_printf(types, "\tunsigned char b%d[%lld][%d] TYG_NONSTRING;\n", run, (long long)rows, tgCBytesPerLiteral);
		tg_c_puts(init, "\n\t{");
		for (i64 row = 0; row < rows; row++) {
			tg_c_puts(init, "\n\t\t");
			tg_c_byte_literal(init, bytes + row * tgCBytesPerLiteral, tgCBytesPerLiteral);
			tg_c_puts(init, ",");
		}
		tg_c_puts(init, "\n\t},");
	}
	i32 tail = (i32)(size % tgCBytesPerLiteral);
	if (tail) {
		tg_c_printf(types, "\tunsigned char b%d_tail[%d] TYG_NONSTRING;\n", run, tail);
		tg_c_puts(init, "\n\t");
		tg_c_byte_literal(init, bytes + size - tail, tail);
		tg_c_puts(init, ",");
	}
}

// Prints the struct tyg_d<sym> of a symbol's initialized data and the data's initializer:
// byte runs, and pointers at the relocations. `sorted` holds all module relocations sorted
// by (section, offset).
TG_INTERNAL bool tg_c_data_struct(tgModule *m, tgBytes *types, tgBytes *init, i32 sym,
                                  tgCRelocRef const *sorted, isize nsorted) {
	tgSymbol const *s = &m->symbols.data[sym];
	// A zero-size symbol still occupies one byte in C.
	u8 const *bytes = s->size ? tg_section_bytes(m, s->section)->data + s->offset : (u8 const *)"";
	isize lo = 0, hi = nsorted;
	while (lo < hi) {
		isize mid = lo + (hi - lo) / 2;
		if (sorted[mid].section < s->section || (sorted[mid].section == s->section && sorted[mid].offset < s->offset)) lo = mid + 1;
		else hi = mid;
	}
	isize first = lo, end = lo;
	while (end < nsorted && sorted[end].section == s->section && sorted[end].offset < s->offset + s->size) end++;
	isize rcount = end - first;
	tg_c_printf(types, "struct tyg_d%d {\n", sym);
	tg_c_puts(init, " = {");
	i64 at = 0;
	i32 runs = 0;
	bool ok = true;
	for (isize k = 0; k <= rcount; k++) {
		tgReloc const *r = k < rcount ? &m->relocs.data[sorted[first + k].index] : NULL;
		i64 next = r != NULL ? r->offset - s->offset : tg_max(s->size, 1);
		if (next < at || (r != NULL && r->kind != tgReloc_Abs64)) {
			tg_set_error(m, "C output: overlapping or 4 byte relocations in %s", s->name.text);
			ok = false;
			break;
		}
		if (next > at) tg_c_data_run(types, init, runs++, bytes + at, next - at);
		if (r == NULL) break;
		bool func = tg_c_is_func(m, r->sym);
		char const *target = tg_c_sym_name(m, r->sym).text;
		if (func && r->addend == 0) {
			tg_c_printf(types, "\tvoid (*p%d)(void);\n", (int)k);
			tg_c_printf(init, "\n\t(void (*)(void))&%s TYG_PTR_PAD_INIT,", target);
		} else {
			tg_c_printf(types, "\tvoid *p%d;\n", (int)k);
			if (r->addend == 0) tg_c_printf(init, "\n\t(void *)&%s TYG_PTR_PAD_INIT,", target);
			else tg_c_printf(init, "\n\t(void *)((char *)&%s + %lld) TYG_PTR_PAD_INIT,", target, (long long)r->addend);
		}
		// a relocation fills 8 bytes; where a C pointer has 4, the rest of them stays zero
		tg_c_printf(types, "\tTYG_PTR_PAD(%d)\n", (int)k);
		at = next + 8;
	}
	init->count--; // the last comma
	tg_c_puts(init, "\n}");
	tg_c_puts(types, "};\n");
	return ok;
}

////////////////////////////////////////////////////////////////
// Procedures
//
// tyg_proc_end prints the builder's IR as one C function: every local is a byte array and
// every vreg a variable, both declared at the top since the blocks are labels that gotos
// reach. A vreg has an unsigned type, so that arithmetic wraps, and a pointer is a char *,
// see tg_c_pointers.
////////////////////////////////////////////////////////////////

static char const *const tg_c_utypes[tgType_COUNT] = {"void", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "float", "double", "void"};
static char const *const tg_c_itypes[tgType_COUNT] = {"void", "int8_t", "int16_t", "int32_t", "int64_t", "float", "double", "void"};

// The C operators of the tgCond conditions, signed or not by the casts around them.
static char const *const tg_c_conds[] = {"==", "!=", "<", "<=", ">", ">=", "<", "<=", ">", ">=", "==", "!=", "<", "<=", ">", ">="};

////////////////////////////////////////////////////////////////
// Pointers
//
// The IR has no pointer type, a pointer is an I64. The C declares the vregs that hold
// pointers as char * all the same, since a pointer keeps the provenance the C compiler's
// alias analysis needs, which a uint64_t cast back to a pointer loses. tg_c_pointers infers
// them per procedure, to a fixpoint. A vreg is a pointer when its definition makes one: a
// Lea, an Alloca, a TlsAddr, a va_arg, a parameter or a call result of a pointer type. A
// vreg used as a pointer, a memory operand's base, a callee, a memcpy operand, is wanted
// as one, and becomes one when its definition can give it: a load of 8 bytes, which keeps
// the provenance of the pointer stored there; a Copy of a pointer; an Add of a pointer and
// an integer, or a Sub of an integer from a pointer; a Select of two pointers. The want
// goes back through those to the operands, and for an Add or a Sub of two vregs that are
// not pointers to the one that is not plainly an integer (see tg_c_intish).
// Where a pointer is used as an integer it is cast, `(uintptr_t)v`, and where an integer
// is used as a pointer `(char *)(uintptr_t)v`, as before.
////////////////////////////////////////////////////////////////

// Whether the instruction's result is plainly an integer, never a pointer: computed only
// from constants and integer operations, or loaded from a local that holds only such.
TG_INTERNAL bool tg_c_intish(tgInstr const *in, u8 const *intish, u8 const *local_int) {
	switch (in->op) {
	case tgOp_IConst:
	case tgOp_Mul:
	case tgOp_UDiv:
	case tgOp_SDiv:
	case tgOp_URem:
	case tgOp_SRem:
	case tgOp_Shl:
	case tgOp_LShr:
	case tgOp_AShr:
	case tgOp_ICmp:
	case tgOp_FCmp:
	case tgOp_Zext:
	case tgOp_Sext:
	case tgOp_Trunc:
	case tgOp_FToSI:
	case tgOp_FToUI:
	case tgOp_Popcount:
	case tgOp_Ctz:
	case tgOp_Clz:
	case tgOp_AddOvf:
	case tgOp_SubOvf:
	case tgOp_MulOvf:
		return true;
	case tgOp_Add:
	case tgOp_Sub:    return intish[in->a] && intish[in->b];
	case tgOp_Copy:   return intish[in->a];
	case tgOp_Select: return intish[in->b] && intish[in->c];
	case tgOp_Load:   return in->mem.kind == tgMem_Local && local_int[in->mem.base];
	}
	return false;
}

// Notes a memory operand: its register base is wanted as a pointer, and a local that is
// accessed other than by an 8-byte integer load or store holds no integer that
// tg_c_intish follows.
TG_INTERNAL void tg_c_mem_use(tgMem const *m, bool int64, u8 *want, u8 *local_int) {
	if (m->kind == tgMem_Reg) want[m->base] = 1;
	else if (m->kind == tgMem_Local && !int64) local_int[m->base] = 0;
}

TG_INTERNAL bool tg_c_mark(u8 *set, u32 v) {
	if (v == 0 || set[v]) return false;
	set[v] = 1;
	return true;
}

// Sets p->c_ptr, see above.
TG_INTERNAL void tg_c_pointers(tgProc *p) {
	isize nv = p->vregs.count + 1, nl = p->locals.count + 1, n = 0;
	u8 *ptr = tg_alloc_items(tg_proc_arena(p), u8, nv), *want = tg_alloc_items(tg_proc_arena(p), u8, nv), *intish = tg_alloc_items(tg_proc_arena(p), u8, nv);
	u8 *local_int = tg_alloc_items(tg_proc_arena(p), u8, nl);
	memset(local_int, 1, (usize)nl);
	p->c_ptr = ptr;
	for (isize v = 1; v < p->vinfo.count; v++) {
		if (p->vinfo.data[v].is_ptr) ptr[v] = 1;
	}
	for (isize bi = 0; bi < p->order.count; bi++) n += p->order.data[bi]->instrs.count;
	tgInstr const **all = tg_alloc_items(tg_proc_arena(p), tgInstr const *, n + 1);
	n = 0;
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock const *blk = p->order.data[bi];
		for (isize ii = 0; ii < blk->instrs.count; ii++) all[n++] = &blk->instrs.data[ii];
	}
	// the uses as pointers, and the locals that hold 8-byte integers alone
	for (isize i = 0; i < n; i++) {
		tgInstr const *in = all[i];
		tgType t = in->dst != 0 ? p->vregs.data[in->dst] : in->type;
		switch (in->op) {
		case tgOp_Load:
		case tgOp_Store:
			tg_c_mem_use(&in->mem, t == tgType_I64, want, local_int);
			break;
		case tgOp_Lea:
		case tgOp_MemZero:
		case tgOp_AtomicLoad:
		case tgOp_AtomicStore:
		case tgOp_AtomicRmw:
		case tgOp_AtomicCas:
			tg_c_mem_use(&in->mem, false, want, local_int);
			break;
		case tgOp_Call:
		case tgOp_Ret: {
			tgCall const *call = &p->calls.data[in->imm];
			for (isize k = 0; k < call->args.count; k++) {
				if (call->args.data[k].kind == tgCallArg_StackMem) tg_c_mem_use(&call->args.data[k].mem, false, want, local_int);
			}
			for (isize k = 0; k < call->rets.count; k++) tg_c_mem_use(&call->rets.data[k].dst, false, want, local_int);
			if (in->op == tgOp_Call) tg_c_mark(want, call->target_vreg);
			break;
		}
		case tgOp_MemCopy:
		case tgOp_MemMove:
		case tgOp_MemCopyDyn:
		case tgOp_MemMoveDyn:
		case tgOp_VaCopy:
			tg_c_mark(want, in->b);
			tg_c_mark(want, in->a);
			break;
		case tgOp_MemSetDyn:
		case tgOp_VaStart:
		case tgOp_VaArg:
			tg_c_mark(want, in->a);
			break;
		case tgOp_X87: // the addresses of the long doubles, see tgX87Op
			if (in->aux != tgX87_Cmp && in->aux < tgX87_ToSI) tg_c_mark(want, in->a);
			if (in->aux <= tgX87_Cmp || in->aux >= tgX87_ToSI) tg_c_mark(want, in->b);
			if (in->aux <= tgX87_Div || in->aux == tgX87_Cmp) tg_c_mark(want, in->c);
			break;
		}
	}
	// the integers: the vregs given the locals, then the locals that keep them, repeated
	for (bool again = true; again;) {
		again = false;
		memset(intish, 0, (usize)nv);
		for (bool grew = true; grew;) {
			grew = false;
			for (isize i = 0; i < n; i++) {
				if (all[i]->dst != 0 && !intish[all[i]->dst] && tg_c_intish(all[i], intish, local_int)) grew = (intish[all[i]->dst] = 1);
			}
		}
		for (isize i = 0; i < n; i++) {
			tgInstr const *in = all[i];
			if (in->op == tgOp_Store && in->mem.kind == tgMem_Local && local_int[in->mem.base] && !intish[in->a]) {
				local_int[in->mem.base] = 0;
				again = true;
			}
		}
	}
	// the pointers
	for (bool grew = true; grew;) {
		grew = false;
		for (isize i = 0; i < n; i++) {
			tgInstr const *in = all[i];
			u32 d = in->dst, a = in->a, b = in->b;
			bool make = false;
			switch (in->op) {
			case tgOp_Lea:
			case tgOp_Alloca:
			case tgOp_TlsAddr:
			case tgOp_VaArg:
				make = true;
				break;
			case tgOp_Param: {
				tyg_type const *pt = p->sig->params[in->imm];
				make = pt->kind == tgT_Ptr || tg_t_scalar(pt) == tgType_None; // an aggregate's is its address
				break;
			}
			case tgOp_Call: {
				tgCall const *call = &p->calls.data[in->imm];
				d = call->result_vreg;
				make = call->c != NULL && d != 0 && call->c->sig->ret->kind == tgT_Ptr;
				break;
			}
			case tgOp_Load:
				make = want[d] || (in->mem.tag != 0 && tg_c_tags(p->m, in->mem.tag).type->kind == tgT_Ptr);
				break;
			case tgOp_Copy:
				if (want[d]) grew |= tg_c_mark(want, a);
				make = want[d] && ptr[a];
				break;
			case tgOp_Add:
			case tgOp_Sub:
				if (!want[d]) break;
				if (ptr[a] ? !ptr[b] : ptr[b] && in->op == tgOp_Add) make = true;
				else if (!ptr[a] && !ptr[b] && intish[b] && !intish[a]) grew |= tg_c_mark(want, a);
				else if (!ptr[a] && !ptr[b] && intish[a] && !intish[b] && in->op == tgOp_Add) grew |= tg_c_mark(want, b);
				break;
			case tgOp_Select:
				if (!want[d]) break;
				grew |= tg_c_mark(want, b);
				grew |= tg_c_mark(want, in->c);
				make = ptr[b] && ptr[in->c];
				break;
			}
			if (make && d != 0 && p->vregs.data[d] == tgType_I64) grew |= tg_c_mark(ptr, d);
		}
	}
}

// Prints a vreg as an integer: a pointer converted.
TG_INTERNAL char const *tg_c_int(tgProc *p, u32 v, char buf[32]) {
	snprintf(buf, 32, p->c_ptr[v] ? "(uintptr_t)v%u" : "v%u", v);
	return buf;
}

// Prints a vreg as a char *: a pointer as it is.
TG_INTERNAL char const *tg_c_charp(tgProc *p, u32 v, char buf[32]) {
	snprintf(buf, 32, p->c_ptr[v] ? "v%u" : "(char *)(uintptr_t)v%u", v);
	return buf;
}

// Prints a vreg as a void * argument: a pointer as it is.
TG_INTERNAL char const *tg_c_voidp(tgProc *p, u32 v, char buf[32]) {
	snprintf(buf, 32, p->c_ptr[v] ? "v%u" : "(void *)(uintptr_t)v%u", v);
	return buf;
}

// The C type a tagged access is printed as, when the tag fits an access of `size` bytes
// and the IR type t (tgType_None for a copy): the tag's type, or its field's. A scalar
// must be the access's kind, integer or float, and a record or an array needs a copy of
// its size.
TG_INTERNAL tyg_type const *tg_c_tag_type(tgModule *m, u32 tag, i64 size, tgType t) {
	tgCTag ct;
	tyg_type const *acc;
	i64 steps[tgCPathMax];
	if (tag == 0) return NULL;
	ct = tg_c_tags(m, tag);
	acc = ct.type;
	if (acc->size != size || acc->kind == tgT_Void || acc->kind == tgT_F80) return NULL;
	if (tg_c_path(ct.outer, ct.offset, ct.type, steps, tgCPathMax) < 0) return NULL;
	// an array reached through a path is a C array member, which cannot be assigned
	if (acc->kind == tgT_Array && ct.outer != acc) return NULL;
	if (tg_t_is_scalar(acc)) {
		if (t == tgType_None) return acc;
		return tg_type_is_float(tg_t_scalar(acc)) == tg_type_is_float(t) ? acc : NULL;
	}
	return t == tgType_None ? acc : NULL;
}

// Prints the lvalue of the tagged access to the bytes at `addr`, a char * expression:
// `(*(T *)(addr))` for a type alone, else `((struct tyg_rN *)(addr - offset))->f1.a[2].f0`
// along the path from the outer type, where the offset is subtracted unless `at_outer`
// says addr is the outer type's already; addr "=lN" names the outer object itself, lN.f1.f0.
// The caller checked the path with tg_c_tag_type.
TG_INTERNAL void tg_c_lvalue(tgProc *p, tgBytes *b, u32 tag, char const *addr, isize addr_len, bool at_outer) {
	tgCTag ct = tg_c_tags(p->m, tag);
	i64 steps[tgCPathMax];
	int n = tg_c_path(ct.outer, ct.offset, ct.type, steps, tgCPathMax);
	tyg_type const *t = ct.outer;
	TG_ASSERT(n >= 0);
	if (n == 0) {
		tg_c_puts(b, "(*(");
		tg_c_type_decl(p->m, b, ct.type, "*");
		tg_c_printf(b, ")(%.*s))", (int)addr_len, addr);
		return;
	}
	i32 rn = tg_c_record(p->m, ct.outer);
	if (addr_len > 0 && addr[0] == '=') {   // "=lN": the typed local of the outer type itself
		tg_c_printf(b, "%.*s.", (int)addr_len - 1, addr + 1);
		goto path;
	}
	if (ct.outer->kind == tgT_Record && ct.outer->c_name) tg_c_printf(b, "((struct %s *)(%.*s", ct.outer->c_name, (int)addr_len, addr);
	else tg_c_printf(b, "((struct tyg_r%d *)(%.*s", rn, (int)addr_len, addr);
	if (ct.offset != 0 && !at_outer) tg_c_printf(b, " - %lld", (long long)ct.offset);
	tg_c_puts(b, "))->");
path:
	for (int i = 0; i < n; i++) {
		if (t->kind == tgT_Array) {
			// an array type alone is struct tyg_rN { T a[n]; }; a member keeps its dimensions
			// behind its name, see tg_c_member: fK[i][j]
			tg_c_printf(b, "%s[%lld]", i == 0 ? "a" : "", (long long)steps[i]);
			t = t->elem;
		} else {
			i64 *lanes;
			tg_c_record(p->m, t); // defines the struct, and with it its lanes
			lanes = tg_map_get(&p->m->c_lane_at, (u64)(uintptr_t)t);
			if (i > 0) tg_c_puts(b, ".");
			if (lanes != NULL) tg_c_printf(b, "u.l%d.", p->m->c_lanes.data[*lanes - 1 + steps[i]]);
			if (t->c_fields && t->c_fields[steps[i]]) tg_c_puts(b, t->c_fields[steps[i]]);
			else tg_c_printf(b, "f%lld", (long long)steps[i]);
			t = t->fields[steps[i]].type;
		}
	}
}

// Prints a memory operand as a char * expression.
TG_INTERNAL void tg_c_mem(tgProc *p, tgBytes *b, tgMem m) {
	char off[32] = "";
	if (m.offset != 0) snprintf(off, sizeof(off), " %c %lld", m.offset < 0 ? '-' : '+', m.offset < 0 ? -(long long)m.offset : (long long)m.offset);
	switch (m.kind) {
	case tgMem_Reg:
		if (!p->c_ptr[m.base]) tg_c_printf(b, "((char *)(uintptr_t)v%u%s)", m.base, off);
		else tg_c_printf(b, m.offset != 0 ? "(v%u%s)" : "v%u%s", m.base, off);
		return;
	case tgMem_Local:
		if (p->c_names[m.base].len > 0) tg_c_printf(b, "((char *)&%s%s)", p->c_names[m.base].text, off);
		else if (p->locals.data[m.base].type != NULL) tg_c_printf(b, "((char *)&l%u%s)", m.base, off);
		else tg_c_printf(b, "((char *)l%u%s)", m.base, off);
		return;
	case tgMem_Sym:
		// ISO C converts a function pointer to an integer, not to a data pointer
		tg_c_printf(b, tg_c_is_func(p->m, (i32)m.base) ? "((char *)(uintptr_t)&%s%s)" : "((char *)&%s%s)", tg_c_sym_name(p->m, (i32)m.base).text, off);
		return;
	}
	tg_fail(p, "C output: incoming stack memory is not supported");
}

// Prints the lvalue of the tagged access to m, see tg_c_lvalue: the outer type's address
// is the memory operand's less the path's offset.
TG_INTERNAL void tg_c_mem_lvalue(tgProc *p, tgBytes *b, tgMem m) {
	tgBytes addr;
	tgCTag ct = tg_c_tags(p->m, m.tag);
	memset(&addr, 0, sizeof(addr));
	m.offset -= (i32)ct.offset;
	if (m.kind == tgMem_Local && m.offset == 0 && p->locals.data[m.base].type == ct.outer &&
	    ct.outer->kind == tgT_Record && ct.outer != ct.type) {
		char nm[80];   // a field of a typed local of the record: lN.f, name.f
		if (p->c_names[m.base].len > 0) snprintf(nm, sizeof(nm), "=%s", p->c_names[m.base].text);
		else snprintf(nm, sizeof(nm), "=l%u", m.base);
		tg_c_lvalue(p, b, m.tag, nm, (isize)strlen(nm), true);
		return;
	}
	tg_c_mem(p, &addr, m);
	tg_c_lvalue(p, b, m.tag, (char const *)addr.data, addr.count, true);
	tg_array_free(&addr);
}

// Whether an access's tag, if any, names a scalar as a whole: the access is the same as an
// untagged one of its size.
TG_INTERNAL bool tg_c_whole_tag(tgModule *m, u32 tag) {
	if (tag == 0) return true;
	tgCTag ct = tg_c_tags(m, tag);
	return ct.offset == 0 && ct.outer == ct.type && tg_t_is_scalar(ct.type);
}

// The scalar type of the typed local a load or store of `size` bytes of vreg type t reads or writes
// whole (tyg_local_typed), or NULL: an integer or pointer for an integer vreg, a float for a float.
TG_INTERNAL tyg_type const *tg_c_whole_local(tgProc *p, tgMem m, i32 size, tgType t) {
	if (m.kind != tgMem_Local || m.offset != 0 || !tg_c_whole_tag(p->m, m.tag) || p->c_names[m.base].len > 0) return NULL;
	tyg_type const *lt = p->locals.data[m.base].type;
	if (lt == NULL || !tg_t_is_scalar(lt) || lt->size != size) return NULL;
	bool fl = t == tgType_F32 || t == tgType_F64, lfl = lt->kind == tgT_F32 || lt->kind == tgT_F64;
	return fl == lfl ? lt : NULL;
}

// The debug variable that names a local alone: not through a pointer, nor with others.
TG_INTERNAL tgDebugVar const *tg_c_local_var(tgProc *p, i32 local) {
	tgDebugVar const *found = NULL;
	for (isize i = 0; i < p->debug_vars.count; i++) {
		tgDebugVar const *v = &p->debug_vars.data[i];
		if (v->local != local) continue;
		if (found != NULL || v->by_ref) return NULL;
		found = v;
	}
	return found;
}

TG_INTERNAL tyg_dtype const *tg_c_local_dtype(tgProc *p, i32 local) {
	return tg_c_local_var(p, local)->type;
}

// The debug type of the named local a load or store of `size` bytes of vreg type t reads or writes
// whole, as its C variable (`v = f`, `f = (T)v`), or NULL; *kind its scalar kind: tgT_Int, tgT_Ptr
// or tgT_F64 (a float of either width). A const one stays an access through its address.
TG_INTERNAL tyg_dtype const *tg_c_whole_named(tgProc *p, tgMem m, i32 size, tgType t, tgTKind *kind) {
	if (m.kind != tgMem_Local || m.offset != 0 || !tg_c_whole_tag(p->m, m.tag) || p->c_names[m.base].len == 0) return NULL;
	tyg_dtype const *dt = tg_c_local_dtype(p, (i32)m.base), *s = dt;
	while (s != NULL && (s->kind == tgDt_Typedef || s->kind == tgDt_Volatile || s->kind == tgDt_Enum)) s = s->target;
	if (s == NULL || tg_c_dt(p->m, dt)->size != size) return NULL;
	for (tyg_dtype const *q = dt; q != NULL && q != s; q = q->target)
		if (q->kind == tgDt_Volatile) return NULL;
	bool fl = t == tgType_F32 || t == tgType_F64;
	if (s->kind == tgDt_Pointer) *kind = tgT_Ptr;
	else if (s->kind == tgDt_Base && s->encoding == TYG_DT_FLOAT) *kind = tgT_F64;
	else if (s->kind == tgDt_Base) *kind = tgT_Int;
	else return NULL;   // const, a record, an array
	return (*kind == tgT_F64) == fl ? dt : NULL;
}

// Fails the procedure on an op the C output does not print yet.
TG_INTERNAL void tg_c_unsupported(tgProc *p, tgOp op) {
	char const *name = op < tgOp_COUNT ? tg_op_names[op] : "?";
	usize n = strlen(name) + 40;
	char *msg = tg_alloc_items(tg_proc_arena(p), char, n); // in the procedure's arena, which lives until the error is set
	snprintf(msg, n, "C output: %s is not supported yet", name);
	tg_fail(p, msg);
}

// Prints the aggregate or long double value of type t at memory m, read with memcpy.
TG_INTERNAL void tg_c_mem_val(tgProc *p, tgBytes *b, tyg_type const *t, tgMem m) {
	if (t->kind == tgT_F80 || t == &tg_t_f80_apple) {
		p->c_uses |= tgCUse_Ld;
		tg_c_puts(b, "tyg_ld_get(");
	} else {
		tg_c_printf(b, "tyg_r%d_get(", tg_c_record(p->m, t));
	}
	tg_c_mem(p, b, m);
	tg_c_puts(b, ")");
}

// Prints the start of a store of such a value to memory m: `tyg_rN_set(m, `; the caller
// prints the value and `)`.
TG_INTERNAL void tg_c_mem_set_begin(tgProc *p, tgBytes *b, tyg_type const *t, tgMem m) {
	if (t->kind == tgT_F80 || t == &tg_t_f80_apple) {
		p->c_uses |= tgCUse_Ld;
		tg_c_puts(b, "tyg_ld_set(");
	} else {
		tg_c_printf(b, "tyg_r%d_set(", tg_c_record(p->m, t));
	}
	tg_c_mem(p, b, m);
	tg_c_puts(b, ", ");
}

// Whether a call to `sym` with signature `sig` can name the function directly in C, that is,
// the call's signature is the one C will declare for it. At emission (caller == NULL)
// aliases are resolved and all prototypes are known.
TG_INTERNAL bool tg_c_call_direct(tgModule *m, i32 sym, tyg_sig const *sig, tgProc const *caller) {
	tgSymbol const *ts = &m->symbols.data[sym];
	if (ts->flags & tgSymbolFlag_Declared) return true;
	if (caller != NULL) {
		if (sym == caller->sym) return tg_c_sig_equal(caller->sig, sig);
		// FOREIGN permits a later definition. An emitted alias can still gain its own prototype.
		if (ts->section == tgSection_Undef || ts->alias_of != 0) return false;
	}
	return tg_c_sig_equal(tg_c_proto_sig(m, sym), sig);
}

// Prints a call's expression: the callee by its name when its prototype has the call's
// signature, else through a pointer to a function of the signature's type. A callee whose
// prototype may still change is decided by tg_write_c, once the prototype is
// known: an indirect call keeps the C compiler from seeing the call graph until it has
// simplified the code, and LLVM at -O3 can take minutes then on recursive procedures
// (test/bench.c's). A symbol's address goes through TYG_FN_ADDR, see the prelude.
TG_INTERNAL void tg_c_call_expr(tgProc *p, tgBytes *b, tgCall const *call) {
	tgModule *m = p->m;
	tyg_sig const *sig = call->c->sig;
	tyg_type const *rt = sig->ret != NULL ? sig->ret : tyg_type_scalar(m, TYG_VOID);
	bool direct = call->target_sym >= 0 && tg_c_call_direct(m, call->target_sym, sig, p);
	if (direct) {
		tg_c_puts(b, tg_c_sym_name(m, call->target_sym).text);
	} else {
		// a marker \1N\2 before the expression: the call is c_fwd_calls[N], see tg_c_write_procs.
		// tg_c_fold moves the expression whole, if at all: it has no vN in it.
		isize fwd = -1;
		if (call->target_sym >= 0) {
			tgCFwdCall f;
			f.sig = sig;
			f.sym = call->target_sym;
			f.len = 0;
			fwd = m->c_fwd_calls.count;
			tg_array_add(&m->c_fwd_calls, f);
			tg_c_printf(b, "\001%lld\002", (long long)fwd);
		}
		isize start = b->count;
		tgBytes d;
		memset(&d, 0, sizeof(d));
		tg_c_puts(&d, "(*)");
		tg_c_params(m, &d, sig, NULL);
		tg_c_puts(b, "((");
		tg_c_type_decl(m, b, rt, (char const *)d.data);
		if (call->target_sym >= 0) tg_c_printf(b, ")TYG_FN_ADDR((uintptr_t)&%s))", tg_c_sym_name(m, call->target_sym).text);
		else tg_c_printf(b, ")(uintptr_t)v%u)", call->target_vreg);   // a call to tg_c_has_call by its cast
		tg_array_free(&d);
		if (fwd >= 0) m->c_fwd_calls.data[fwd].len = (i32)(b->count - start);
	}
	tg_c_puts(b, "(");
	for (isize i = 0; i < call->args.count; i++) {
		tgCallArg const *a = &call->args.data[i];
		tyg_type const *t = call->c->values[i].type;
		char buf[32];
		if (i > 0) tg_c_puts(b, ", ");
		if (a->kind == tgCallArg_StackMem) {
			tg_c_mem_val(p, b, t, a->mem);
		} else if (t->kind == tgT_Ptr) {
			tg_c_puts(b, p->c_ptr[a->vreg] ? "(void *)" : "");
			tg_c_puts(b, tg_c_voidp(p, a->vreg, buf));
		} else {
			tg_c_puts(b, "(");
			tg_c_type_decl(m, b, t, "");
			tg_c_printf(b, ")%s", tg_c_int(p, a->vreg, buf));
		}
	}
	tg_c_puts(b, ")");
}

// Prints a call as a statement, its result stored to its vreg or memory.
TG_INTERNAL void tg_c_call(tgProc *p, tgBytes *b, tgCall const *call) {
	tyg_sig const *sig = call->c->sig;
	if ((sig->flags & TYG_SIG_VARIADIC) && sig->count == 0) {
		tg_fail(p, "C output: a variadic signature needs a named parameter");
		return;
	}
	if (call->result_vreg != 0 && p->c_ptr[call->result_vreg]) {
		tg_c_printf(b, "v%u = (char *)", call->result_vreg);
	} else if (call->result_vreg != 0 && sig->ret->kind == tgT_Ptr) {
		tg_c_printf(b, "v%u = (uint64_t)(uintptr_t)", call->result_vreg);
	} else if (call->result_vreg != 0) {
		tg_c_printf(b, "v%u = (%s)", call->result_vreg, tg_c_utypes[p->vregs.data[call->result_vreg]]);
	} else if (call->rets.count == 1) {
		tg_c_mem_set_begin(p, b, sig->ret, call->rets.data[0].dst);
		tg_c_call_expr(p, b, call);
		tg_c_puts(b, ");");
		return;
	} else if (sig->ret != NULL && sig->ret->kind != tgT_Void) {
		tg_c_puts(b, "(void)");
	}
	tg_c_call_expr(p, b, call);
	tg_c_puts(b, ";");
}

// Prints `return` with the procedure's result: the value of a Ret, or a zero one for a Ret
// without a value in a procedure that has a result, which C does not allow.
TG_INTERNAL void tg_c_ret(tgProc *p, tgBytes *b, tgInstr const *in) {
	tgCall const *call = &p->calls.data[in->imm];
	tyg_type const *rt = p->sig->ret;
	u32 v = call->args.count == 1 ? call->args.data[0].vreg : 0;
	char buf[32];
	if (rt == NULL || rt->kind == tgT_Void) {
		tg_c_puts(b, "return;");
	} else if (call->args.count == 1 && call->args.data[0].kind == tgCallArg_StackMem) {
		tg_c_puts(b, "return ");
		tg_c_mem_val(p, b, rt, call->args.data[0].mem);
		tg_c_puts(b, ";");
	} else if (call->args.count == 1 && rt->kind == tgT_Ptr) {
		tg_c_printf(b, p->c_ptr[v] ? "return (void *)v%u;" : "return (void *)(uintptr_t)v%u;", v);
	} else if (tg_t_is_scalar(rt) || rt->kind == tgT_F80) {
		tg_c_puts(b, "return (");
		tg_c_type_decl(p->m, b, rt, "");
		if (call->args.count == 1) tg_c_printf(b, ")%s;", tg_c_int(p, v, buf));
		else tg_c_puts(b, ")0;");
	} else {
		tg_c_puts(b, "{ ");
		tg_c_type_decl(p->m, b, rt, "tyg_r");
		tg_c_puts(b, "; memset(&tyg_r, 0, sizeof(tyg_r)); return tyg_r; }");
	}
}

// Whether a scalar of `size` bytes has a TYG_LD/ST/MV macro.
TG_INTERNAL bool tg_c_scalar_bits(i32 size) {
	return size == 1 || size == 2 || size == 4 || size == 8;
}

// Prints an atomic access of `bits` to in->mem, see tg_c_atomics_prelude. A float load
// goes through an integer.
TG_INTERNAL void tg_c_atomic(tgProc *p, tgBytes *b, tgInstr const *in, int bits, char const *amp) {
	char ptr[16], va[32], vb[32];
	char const *A = tg_c_int(p, in->a, va), *B = tg_c_int(p, in->b, vb);
	snprintf(ptr, sizeof(ptr), "(uint%d_t *)", bits);
	p->c_uses |= tgCUse_Atomics;
	switch (in->op) {
	case tgOp_AtomicLoad:
		if (tg_type_is_float(p->vregs.data[in->dst])) tg_c_printf(b, "{ uint%d_t tyg_t = ", bits);
		else tg_c_printf(b, "v%u = ", in->dst);
		tg_c_printf(b, "TYG_ATOMIC_LOAD_%d(%s", bits, ptr);
		tg_c_mem(p, b, in->mem);
		if (tg_type_is_float(p->vregs.data[in->dst])) tg_c_printf(b, "); memcpy(%sv%u, &tyg_t, %d); }", amp, in->dst, bits / 8);
		else tg_c_puts(b, ");");
		return;
	case tgOp_AtomicStore:
		tg_c_printf(b, "TYG_ATOMIC_STORE_%d(%s", bits, ptr);
		tg_c_mem(p, b, in->mem);
		tg_c_printf(b, ", %s);", A);
		return;
	case tgOp_AtomicRmw:
		if (in->aux >= tg_count_of(tg_c_rmw_names)) {
			tg_fail(p, "C output: invalid atomic operation");
			return;
		}
		tg_c_printf(b, "v%u = TYG_ATOMIC_%s_%d(%s", in->dst, tg_c_rmw_names[in->aux], bits, ptr);
		tg_c_mem(p, b, in->mem);
		tg_c_printf(b, ", %s);", A);
		return;
	case tgOp_AtomicCas:
		tg_c_printf(b, "{ uint8_t tyg_ok; v%u = TYG_ATOMIC_CAS_%d(%s", in->dst, bits, ptr);
		tg_c_mem(p, b, in->mem);
		tg_c_printf(b, ", %s, %s, &tyg_ok); v%u = tyg_ok; }", A, B, in->c);
		return;
	}
}

// Prints a tgOp_X87 as the C compiler's long double, see tgX87Op. T and S are the unsigned
// and signed C types of the instruction's type.
TG_INTERNAL void tg_c_x87(tgProc *p, tgBytes *b, tgInstr const *in, char const *T, char const *S) {
	static char const ops[] = "+-*/";
	u32 d = in->dst;
	char va[32], vb[32], vc[32], vk[32];
	char const *a = tg_c_charp(p, in->a, va), *pb = tg_c_charp(p, in->b, vb), *c = tg_c_charp(p, in->c, vc);
	char const *k = tg_c_int(p, in->c, vk); // c, the scalar of the From forms
	p->c_uses |= tgCUse_Ld;
	switch (in->aux) {
	case tgX87_Add:
	case tgX87_Sub:
	case tgX87_Mul:
	case tgX87_Div:
		tg_c_printf(b, "tyg_ld_set(%s, tyg_ld_get(%s) %c tyg_ld_get(%s));", a, pb, ops[in->aux - tgX87_Add], c);
		return;
	case tgX87_Neg:    tg_c_printf(b, "tyg_ld_set(%s, -tyg_ld_get(%s));", a, pb); return;
	case tgX87_FromSI: tg_c_printf(b, "tyg_ld_set(%s, (TYG_F80)(%s)%s);", a, S, k); return;
	case tgX87_FromUI:
	case tgX87_FromF:  tg_c_printf(b, "tyg_ld_set(%s, (TYG_F80)%s);", a, k); return;
	case tgX87_ToSI:   tg_c_printf(b, "v%u = (%s)(%s)tyg_ld_get(%s);", d, T, S, pb); return;
	case tgX87_ToUI:
	case tgX87_ToF:    tg_c_printf(b, "v%u = (%s)tyg_ld_get(%s);", d, T, pb); return;
	case tgX87_Cmp:
		if (in->imm >= tgCond_FEQ && in->imm <= tgCond_FGE) {
			tg_c_printf(b, "v%u = (uint8_t)(tyg_ld_get(%s) %s tyg_ld_get(%s));", d, pb, tg_c_conds[in->imm], c);
			return;
		}
		break;
	}
	tg_fail(p, "C output: invalid long double operation");
}

// Prints one instruction as a statement. `line` and `file` are the last #line's.

////////////////////////////////////////////////////////////////
// Structured control flow (tyg_if, tyg_loop)
//
// A construct prints as C's if/else and for (;;) where its blocks were placed as it nests: its
// first block right after the one it starts in, an else part inside it, every construct starting
// inside it ending inside it, and its jumps inside it. One that is not is printed broken, with
// labels and gotos, as are the jumps of a break or continue out of an outer loop.
////////////////////////////////////////////////////////////////

// A front end may fill its entry block last, as it learns what the procedure needs (globals'
// addresses): the entry jumps to a block placed later that only it reaches, which jumps back to the
// block right after the entry. That block prints first, after the entry, so both gotos fall
// through (and go, see tg_c_fold).
TG_INTERNAL void tg_c_entry_first(tgProc *p) {
	if (p->order.count < 3) return;
	tgBlock *entry = p->order.data[0], *next = p->order.data[1];
	tgInstr const *j = entry->instrs.count ? &entry->instrs.data[entry->instrs.count - 1] : NULL;
	if (j == NULL || j->op != tgOp_Jump || (j->flags & tgInstrFlag_Struct)) return;
	isize at = -1;
	for (isize i = 2; i < p->order.count; i++)
		if (p->order.data[i]->index == (i32)j->imm) at = i;
	if (at < 0) return;
	tgBlock *x = p->order.data[at];
	tgInstr const *back = x->instrs.count ? &x->instrs.data[x->instrs.count - 1] : NULL;
	if (back == NULL || back->op != tgOp_Jump || (back->flags & tgInstrFlag_Struct) || back->imm != next->index ||
	    x->s_else || x->s_end || x->s_head || x->sw)
		return;
	// only the entry reaches it
	for (isize i = 0; i < p->order.count; i++) {
		tgBlock const *b = p->order.data[i];
		if (b == entry || b->instrs.count == 0) continue;
		tgInstr const *t = &b->instrs.data[b->instrs.count - 1];
		if ((t->op == tgOp_Jump || t->op == tgOp_Branch) && t->imm == x->index) return;
		if (t->op == tgOp_Branch && t->c == (u32)x->index) return;
		if (b->sw) {
			tgSwitch const *sw = &p->switches.data[b->sw - 1];
			for (i32 k = 0; k < sw->n; k++) if (p->sw_targets.data[sw->first + k] == x->index) return;
			if (sw->def == x->index) return;
		}
	}
	memmove(&p->order.data[2], &p->order.data[1], sizeof(tgBlock *) * (usize)(at - 1));
	p->order.data[1] = x;
}

// Whether the branch or jump is a construct's, printed structured.
TG_INTERNAL bool tg_c_s_live(tgProc *p, tgInstr const *in) {
	return (in->flags & tgInstrFlag_Struct) && in->b > 0 && in->b <= (u32)p->structs.count &&
	       !p->structs.data[in->b - 1].broken;
}

typedef struct tgCSpan { i32 lo, hi, s; } tgCSpan;

TG_INTERNAL int tg_c_span_cmp(void const *x, void const *y) {
	tgCSpan const *a = (tgCSpan const *)x, *b = (tgCSpan const *)y;
	if (a->lo != b->lo) return a->lo < b->lo ? -1 : 1;
	return a->hi > b->hi ? -1 : a->hi < b->hi ? 1 : 0;   // the outer first
}

// Marks the constructs that cannot print structured broken, see above.
TG_INTERNAL void tg_c_structs(tgProc *p) {
	isize nb = p->blocks.count, ns = p->structs.count;
	if (ns == 0) return;
	i32 *pos = tg_alloc_items(tg_proc_arena(p), i32, nb + 1);
	for (isize i = 0; i < nb; i++) pos[i] = -1;
	for (isize i = 0; i < p->order.count; i++) pos[p->order.data[i]->index] = (i32)i;
	tgCSpan *sp = tg_alloc_items(tg_proc_arena(p), tgCSpan, 2 * ns + 1);
	isize n = 0;
	for (isize s = 0; s < ns; s++) {
		tgStruct *st = &p->structs.data[s];
		i32 at = pos[st->at], start = pos[st->loop == 1 ? st->head : st->then_], end = pos[st->end];
		i32 el = st->else_ >= 0 ? pos[st->else_] : -1;
		if (st->loop == 2 && !st->broken && at >= 0 && start > at) {
			// a switch: only its chain between it and its first body, every body inside it
			for (i32 q = at + 1; q < start; q++) if (!p->order.data[q]->sw_chain) st->broken = true;
			tgSwitch const *sw = st->sw ? &p->switches.data[st->sw - 1] : NULL;
			if (sw == NULL) st->broken = true;
			for (i32 k = 0; sw != NULL && k < sw->n; k++) {
				i32 q = pos[p->sw_targets.data[sw->first + k]];
				if (q < start || q >= end) st->broken = true;
			}
			if (pos[st->head] < start || pos[st->head] >= end) st->broken = true;
			start = at + 1;   // its jumps may lie in the chain's unreachable block
		}
		if (at < 0 || start != at + 1 || end < 0 || end <= start || (st->else_ >= 0 && (el <= start || el >= end)))
			st->broken = true;
		if (st->broken) continue;
		sp[n].lo = start; sp[n].hi = end; sp[n].s = (i32)s; n++;
		// the then part nests on its own: nothing crosses its `} else {`
		if (el >= 0) { sp[n].lo = start; sp[n].hi = el; sp[n].s = (i32)s; n++; }
	}
	qsort(sp, (size_t)n, sizeof(tgCSpan), tg_c_span_cmp);
	tgCSpan *stack = tg_alloc_items(tg_proc_arena(p), tgCSpan, n + 1);
	isize top = 0;
	for (isize i = 0; i < n; i++) {
		while (top > 0 && stack[top - 1].hi <= sp[i].lo) top--;
		if (top > 0 && sp[i].hi > stack[top - 1].hi) {   // crosses the one it starts in
			p->structs.data[sp[i].s].broken = true;
			p->structs.data[stack[top - 1].s].broken = true;
		}
		stack[top++] = sp[i];
	}
	// every construct's jumps inside it
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock const *blk = p->order.data[bi];
		if (blk->instrs.count == 0) continue;
		tgInstr const *in = &blk->instrs.data[blk->instrs.count - 1];
		if (!(in->flags & tgInstrFlag_Struct) || in->b == 0 || in->b > (u32)ns) continue;
		tgStruct *st = &p->structs.data[in->b - 1];
		i32 lo = st->loop == 2 ? pos[st->at] : pos[st->loop == 1 ? st->head : st->then_] - 1, hi = pos[st->end];
		if ((i32)bi < lo || (i32)bi >= hi) st->broken = true;
	}
}

// A tyg_branch_table's chain of tests as one switch on its value, which the C names unsigned: each case
// its value's bits in the value's width.
TG_INTERNAL void tg_c_switch(tgProc *p, tgBytes *b, tgSwitch const *sw) {
	char iv[32];
	i32 size = tg_type_size(p->vregs.data[sw->v]);
	u64 mask = size >= 8 ? ~(u64)0 : ((u64)1 << (size * 8)) - 1;
	tg_c_printf(b, "\tswitch (%s) {", tg_c_int(p, sw->v, iv));
	for (i32 k = 0; k < sw->n; k++)
		tg_c_printf(b, " case %lluULL: goto B%d;", (unsigned long long)((u64)p->sw_values.data[sw->first + k] & mask),
		            (int)p->sw_targets.data[sw->first + k]);
	tg_c_printf(b, " default: goto B%d; }\n", (int)sw->def);
}

TG_INTERNAL void tg_c_instr(tgProc *p, tgBytes *b, tgInstr const *in, i32 *line, i32 *file) {
	tgModule *m = p->m;
	tgType t = in->dst != 0 ? p->vregs.data[in->dst] : in->type;
	i32 size = tg_type_size(t);
	char const *T = tg_c_utypes[t], *S = tg_c_itypes[t];
	// what a narrow value computes in, unsigned: uint16_t * uint16_t is an int that overflows
	char const *W = size == 8 ? "uint64_t" : "uint32_t", *SW = size == 8 ? "int64_t" : "int32_t";
	char const *op = NULL;
	tyg_type const *acc; // the C type of a typed load or store, see tg_c_tag_type
	tyg_dtype const *ndt; // a named variable's debug type, see tg_c_whole_named
	tgTKind nk = tgT_Int;
	u32 d = in->dst, a = in->a, c = in->c;
	unsigned shift_mask = size == 8 ? 63 : 31; // the x86 shifts, see tg_fold_shift
	char const *amp = p->c_returns_twice ? "(void *)&" : "&"; // memcpy of a volatile vreg
	// the operands as integers, and as void * arguments
	char ia[32], ib[32], ic[32], pa[32], pb[32];
	char const *A = tg_c_int(p, a, ia), *B = tg_c_int(p, in->b, ib), *C = tg_c_int(p, c, ic);
	switch (in->op) {
	case tgOp_Nop:
	case tgOp_Scope:
		return;
	case tgOp_Loc:
		if (in->imm <= 0 || in->a == 0 || (isize)in->a > m->files.count) return;
		if ((i32)in->imm == *line && (i32)in->a == *file) return;
		*line = (i32)in->imm;
		*file = (i32)in->a;
		tg_c_printf(b, "#line %d ", *line);
		tg_c_string(b, m->files.data[in->a - 1]);
		tg_c_puts(b, "\n");
		return;
	}
	tg_c_puts(b, "\t");
	switch (in->op) {
	case tgOp_Param: {
		tyg_type const *pt = p->sig->params[in->imm];
		char buf[16];
		char const *name = tg_c_param_name(p, (i32)in->imm, buf);
		if (p->c_ptr[d]) tg_c_printf(b, tg_t_scalar(pt) == tgType_None ? "v%u = (char *)&%s;" : "v%u = (char *)%s;", d, name);
		else if (tg_t_scalar(pt) == tgType_None) tg_c_printf(b, "v%u = (uint64_t)(uintptr_t)&%s;", d, name);
		else if (pt->kind == tgT_Ptr) tg_c_printf(b, "v%u = (uint64_t)(uintptr_t)%s;", d, name);
		else tg_c_printf(b, "v%u = (%s)%s;", d, T, name);
		break;
	}
	case tgOp_IConst: {
		unsigned long long k = (u64)in->imm & tg_width_mask(t);
		if (p->c_ptr[d]) tg_c_printf(b, k == 0 ? "v%u = NULL;" : "v%u = (char *)(uintptr_t)UINT64_C(0x%llx);", d, k);
		else tg_c_printf(b, size == 8 ? "v%u = UINT64_C(0x%llx);" : "v%u = 0x%llxu;", d, k);
		break;
	}
	case tgOp_FConst: {
		f64 x = 0;
		if (t == tgType_F32) {
			u32 bits = (u32)in->imm;
			f32 f;
			memcpy(&f, &bits, 4);
			x = f;
		} else {
			memcpy(&x, &in->imm, 8);
		}
		if (x - x == 0) {
			char fbuf[64];
			snprintf(fbuf, sizeof(fbuf), "%a", x);
			for (char *q = fbuf; *q; q++) if (*q == ',') *q = '.'; // locale-independent decimal point
			tg_c_printf(b, "v%u = %s%s;", d, fbuf, t == tgType_F32 ? "f" : "");
		}
		else if (t == tgType_F32) tg_c_printf(b, "{ uint32_t tyg_t = 0x%xu; memcpy(%sv%u, &tyg_t, 4); }", (unsigned)in->imm, amp, d);
		else tg_c_printf(b, "{ uint64_t tyg_t = UINT64_C(0x%llx); memcpy(%sv%u, &tyg_t, 8); }", (unsigned long long)in->imm, amp, d);
		break;
	}
	case tgOp_Lea:
		tg_c_printf(b, p->c_ptr[d] ? "v%u = " : "v%u = (uint64_t)(uintptr_t)", d);
		tg_c_mem(p, b, in->mem);
		tg_c_puts(b, ";");
		break;
	// after a setjmp returns again only volatile accesses see what changed since its first return
	case tgOp_Load:
		if ((in->flags & tgInstrFlag_Volatile) || p->c_returns_twice) {
			if (p->c_ptr[d]) tg_c_printf(b, "v%u = *(char *volatile *)", d);
			else tg_c_printf(b, "v%u = *(volatile %s *)", d, T);
			tg_c_mem(p, b, in->mem);
			tg_c_puts(b, ";");
		} else if (tg_c_whole_named(p, in->mem, size, t, &nk) != NULL) {
			// a named variable read whole
			char const *nm = p->c_names[in->mem.base].text;
			if (p->c_ptr[d]) tg_c_printf(b, nk == tgT_Ptr ? "v%u = (char *)%s;" : "v%u = (char *)(uintptr_t)%s;", d, nm);
			else if (nk == tgT_Ptr) tg_c_printf(b, "v%u = (%s)(uintptr_t)%s;", d, T, nm);
			else tg_c_printf(b, "v%u = (%s)%s;", d, T, nm);
		} else if ((acc = tg_c_whole_local(p, in->mem, size, t)) != NULL) {
			// a typed local read whole
			if (p->c_ptr[d]) tg_c_printf(b, acc->kind == tgT_Ptr ? "v%u = (char *)l%u;" : "v%u = (char *)(uintptr_t)l%u;", d, in->mem.base);
			else if (acc->kind == tgT_Ptr) tg_c_printf(b, "v%u = (%s)(uintptr_t)l%u;", d, T, in->mem.base);
			else tg_c_printf(b, "v%u = (%s)l%u;", d, T, in->mem.base);
		} else if ((acc = tg_c_tag_type(p->m, in->mem.tag, size, t)) != NULL) {
			// a typed access: the vreg's unsigned type from the C type, a pointer as one
			if (p->c_ptr[d]) tg_c_printf(b, acc->kind == tgT_Ptr ? "v%u = (char *)" : "v%u = (char *)(uintptr_t)", d);
			else if (acc->kind == tgT_Ptr) tg_c_printf(b, "v%u = (uint64_t)(uintptr_t)", d);
			else tg_c_printf(b, "v%u = (%s)", d, T);
			tg_c_mem_lvalue(p, b, in->mem);
			tg_c_puts(b, ";");
		} else if (tg_c_scalar_bits(size) && t != tgType_F32 && t != tgType_F64) {
			// an integer or a pointer: TYG_LOADn's value
			if (p->c_ptr[d]) tg_c_printf(b, "v%u = (char *)(uintptr_t)TYG_LOAD%d(", d, size * 8);
			else tg_c_printf(b, "v%u = TYG_LOAD%d(", d, size * 8);
			tg_c_mem(p, b, in->mem);
			tg_c_puts(b, ");");
		} else {
			if (tg_c_scalar_bits(size)) tg_c_printf(b, "TYG_LD%d(&v%u, ", size * 8, d);
			else tg_c_printf(b, "memcpy(&v%u, ", d);
			tg_c_mem(p, b, in->mem);
			if (tg_c_scalar_bits(size)) tg_c_puts(b, ");");
			else tg_c_printf(b, ", %d);", size);
		}
		break;
	case tgOp_Store:
		if ((in->flags & tgInstrFlag_Volatile) || p->c_returns_twice) {
			tg_c_puts(b, p->c_ptr[a] ? "*(char *volatile *)" : "");
			if (!p->c_ptr[a]) tg_c_printf(b, "*(volatile %s *)", T);
			tg_c_mem(p, b, in->mem);
			tg_c_printf(b, " = v%u;", a);
		} else if ((ndt = tg_c_whole_named(p, in->mem, size, t, &nk)) != NULL) {
			// a named variable written whole, converted to its C type
			tgBytes ct;
			memset(&ct, 0, sizeof(ct));
			tg_c_dt_decl(p->m, &ct, ndt, "", false);
			tg_array_add(&ct, (u8)0);
			char const *nm = p->c_names[in->mem.base].text;
			if (nk == tgT_Ptr && !p->c_ptr[a]) tg_c_printf(b, "%s = (%s)(uintptr_t)v%u;", nm, (char const *)ct.data, a);
			else tg_c_printf(b, "%s = (%s)v%u;", nm, (char const *)ct.data, a);
			tg_array_free(&ct);
		} else if ((acc = tg_c_whole_local(p, in->mem, size, t)) != NULL) {
			// a typed local written whole
			if (acc->kind == tgT_Ptr) tg_c_printf(b, p->c_ptr[a] ? "l%u = (void *)v%u;" : "l%u = (void *)(uintptr_t)v%u;", in->mem.base, a);
			else if (acc->kind == tgT_Int) tg_c_printf(b, "l%u = (%s)v%u;", in->mem.base, acc->is_signed ? S : T, a);
			else tg_c_printf(b, "l%u = v%u;", in->mem.base, a);
		} else if ((acc = tg_c_tag_type(p->m, in->mem.tag, size, t)) != NULL) {
			tg_c_mem_lvalue(p, b, in->mem);
			if (acc->kind == tgT_Ptr) tg_c_printf(b, p->c_ptr[a] ? " = (void *)v%u;" : " = (void *)(uintptr_t)v%u;", a);
			else if (acc->kind == tgT_Int) tg_c_printf(b, " = (%s)v%u;", acc->is_signed ? S : T, a);
			else tg_c_printf(b, " = v%u;", a);
		} else if (tg_c_scalar_bits(size) && t != tgType_F32 && t != tgType_F64) {
			tg_c_printf(b, "TYG_STORE%d(", size * 8);
			tg_c_mem(p, b, in->mem);
			tg_c_printf(b, p->c_ptr[a] ? ", (uint64_t)(uintptr_t)v%u);" : ", v%u);", a);
		} else {
			if (tg_c_scalar_bits(size)) tg_c_printf(b, "TYG_ST%d(", size * 8);
			else tg_c_puts(b, "memcpy(");
			tg_c_mem(p, b, in->mem);
			if (tg_c_scalar_bits(size)) tg_c_printf(b, ", &v%u);", a);
			else tg_c_printf(b, ", &v%u, %d);", a, size);
		}
		break;
	case tgOp_Copy:
		if (p->c_ptr[d]) tg_c_printf(b, p->c_ptr[a] ? "v%u = v%u;" : "v%u = (char *)(uintptr_t)v%u;", d, a);
		else tg_c_printf(b, "v%u = %s;", d, A);
		break;
	case tgOp_Add: op = "+"; goto wrap;
	case tgOp_Sub: op = "-"; goto wrap;
	case tgOp_Mul: op = "*"; goto wrap;
	case tgOp_And: op = "&"; goto wrap;
	case tgOp_Or:  op = "|"; goto wrap;
	case tgOp_Xor: op = "^"; goto wrap;
	wrap:
		if (p->c_ptr[d]) {
			// a pointer and an offset, which wraps like the integer does: two's complement
			u32 base = p->c_ptr[a] ? a : in->b;
			tg_c_printf(b, "v%u = v%u %s (int64_t)%s;", d, base, op, base == a ? B : A);
		} else {
			tg_c_printf(b, "v%u = (%s)((%s)%s %s (%s)%s);", d, T, W, A, op, W, B);
		}
		break;
	case tgOp_UDiv: tg_c_printf(b, "v%u = (%s)((%s)%s / TYG_NOFOLD(%s, %s));", d, T, W, A, W, B); break;
	case tgOp_URem: tg_c_printf(b, "v%u = (%s)((%s)%s %% TYG_NOFOLD(%s, %s));", d, T, W, A, W, B); break;
	case tgOp_SDiv: tg_c_printf(b, "v%u = (%s)((%s)%s / TYG_NOFOLD(%s, %s));", d, T, S, A, S, B); break;
	case tgOp_SRem: tg_c_printf(b, "v%u = (%s)((%s)%s %% TYG_NOFOLD(%s, %s));", d, T, S, A, S, B); break;
	case tgOp_Shl:  tg_c_printf(b, "v%u = (%s)((%s)%s << (%s & %u));", d, T, W, A, B, shift_mask); break;
	case tgOp_LShr: tg_c_printf(b, "v%u = (%s)((%s)%s >> (%s & %u));", d, T, W, A, B, shift_mask); break;
	case tgOp_AShr: tg_c_printf(b, "v%u = (%s)((%s)(%s)%s >> (%s & %u));", d, T, SW, S, A, B, shift_mask); break;
	case tgOp_FAdd: tg_c_printf(b, "v%u = v%u + v%u;", d, a, in->b); break;
	case tgOp_FSub: tg_c_printf(b, "v%u = v%u - v%u;", d, a, in->b); break;
	case tgOp_FMul: tg_c_printf(b, "v%u = v%u * v%u;", d, a, in->b); break;
	case tgOp_FDiv: tg_c_printf(b, "v%u = v%u / v%u;", d, a, in->b); break;
	case tgOp_Neg:  tg_c_printf(b, "v%u = (%s)(0u - %s);", d, T, A); break;
	case tgOp_Not:  tg_c_printf(b, "v%u = (%s)~%s;", d, T, A); break;
	case tgOp_FNeg: tg_c_printf(b, "v%u = -v%u;", d, a); break;
	case tgOp_ICmp:
	case tgOp_FCmp: {
		bool is_signed = in->aux >= tgCond_SLT && in->aux <= tgCond_SGE;
		char const *cast = is_signed ? tg_c_itypes[in->type] : "";
		if (in->aux >= tg_count_of(tg_c_conds)) {
			tg_fail(p, "C output: invalid condition");
			break;
		}
		if (p->c_ptr[a] && p->c_ptr[in->b] && in->aux <= tgCond_NE) {
			tg_c_printf(b, "v%u = (uint8_t)(v%u %s v%u);", d, a, tg_c_conds[in->aux], in->b); // pointers compare as they are
			break;
		}
		tg_c_printf(b, is_signed ? "v%u = (uint8_t)((%s)%s %s (%s)%s);" : "v%u = (uint8_t)(%s%s %s %s%s);",
		            d, cast, A, tg_c_conds[in->aux], cast, B);
		break;
	}
	case tgOp_Sext:  tg_c_printf(b, "v%u = (%s)(%s)(%s)%s;", d, T, S, tg_c_itypes[in->aux], A); break;
	case tgOp_SIToF: tg_c_printf(b, "v%u = (%s)(%s)%s;", d, T, tg_c_itypes[in->aux], A); break;
	// through a 32 or 64-bit integer, like the lowerings: out of its range it stays undefined
	case tgOp_FToSI: tg_c_printf(b, "v%u = (%s)(%s)v%u;", d, T, SW, a); break;
	case tgOp_FToUI:
		if (size == 8) tg_c_printf(b, "v%u = (%s)v%u;", d, T, a);
		else tg_c_printf(b, "v%u = (%s)(int64_t)v%u;", d, T, a);
		break;
	case tgOp_Zext:
		if (p->c_ptr[d]) { tg_c_printf(b, "v%u = (char *)(uintptr_t)%s;", d, A); break; }
		/* fall through */
	case tgOp_Trunc:
	case tgOp_UIToF:
	case tgOp_FExt:
	case tgOp_FTrunc:
		tg_c_printf(b, "v%u = (%s)%s;", d, T, A);
		break;
	case tgOp_Bitcast:
		if (tg_c_scalar_bits(size)) tg_c_printf(b, "TYG_MV%d(%sv%u, %sv%u);", size * 8, amp, d, amp, a);
		else tg_c_printf(b, "memcpy(%sv%u, %sv%u, %d);", amp, d, amp, a, size);
		break;
	case tgOp_Select:
		if (p->c_ptr[d]) tg_c_printf(b, "v%u = %s ? v%u : v%u;", d, A, in->b, c);
		else tg_c_printf(b, "v%u = %s ? %s : %s;", d, A, B, C);
		break;
	case tgOp_MemCopy:
	case tgOp_MemMove:
		if (in->op == tgOp_MemCopy && (acc = tg_c_tag_type(p->m, in->mem.tag, in->imm, tgType_None)) != NULL
		    && tg_c_tag_type(p->m, c, in->imm, tgType_None) == acc) {
			// a copy between two places typed alike is an assignment, each side along its own
			// path; the ranges of a copy do not overlap
			char ca[32], cb[32];
			tg_c_charp(p, a, ca);
			tg_c_charp(p, in->b, cb);
			tg_c_lvalue(p, b, in->mem.tag, ca, (isize)strlen(ca), false);
			tg_c_puts(b, " = ");
			tg_c_lvalue(p, b, c, cb, (isize)strlen(cb), false);
			tg_c_puts(b, ";");
			break;
		}
		tg_c_printf(b, "%s(%s, %s, %lld);", in->op == tgOp_MemCopy ? "memcpy" : "memmove", tg_c_voidp(p, a, pa), tg_c_voidp(p, in->b, pb), (long long)in->imm);
		break;
	case tgOp_MemZero:
		tg_c_puts(b, "memset(");
		tg_c_mem(p, b, in->mem);
		tg_c_printf(b, ", 0, %lld);", (long long)in->imm);
		break;
	case tgOp_MemCopyDyn:
	case tgOp_MemMoveDyn:
		tg_c_printf(b, "%s(%s, %s, (size_t)%s);", in->op == tgOp_MemCopyDyn ? "memcpy" : "memmove", tg_c_voidp(p, a, pa), tg_c_voidp(p, in->b, pb), C);
		break;
	case tgOp_MemSetDyn:
		tg_c_printf(b, "memset(%s, (int)%s, (size_t)%s);", tg_c_voidp(p, a, pa), B, C);
		break;
	case tgOp_Jump:
		if (!tg_c_s_live(p, in)) tg_c_printf(b, "goto B%d;", (int)in->imm);
		else if (in->c == 0) tg_c_printf(b, "if (%d) {", p->structs.data[in->b - 1].known == 2);   // an if on a known condition
		else if (in->c == 2 || (in->c == 1 && p->structs.data[in->b - 1].loop == 2)) tg_c_puts(b, "break;");
		else if (in->c == 3) tg_c_puts(b, "continue;");
		else b->count--;   // falls off: no statement (the tab goes)
		break;
	case tgOp_Branch:
		if (tg_c_s_live(p, in)) tg_c_printf(b, p->structs.data[in->b - 1].neg ? "if (!%s) {" : "if (%s) {", A);
		else tg_c_printf(b, "if (%s) goto B%d; else goto B%u;", A, (int)in->imm, c);
		break;
	case tgOp_Ret:         tg_c_ret(p, b, in); break;
	case tgOp_Call:
		if (p->calls.data[in->imm].c == NULL) tg_c_unsupported(p, in->op);
		else tg_c_call(p, b, &p->calls.data[in->imm]);
		break;
	case tgOp_VaStart: {
		char buf[16];
		p->c_uses |= tgCUse_Va;
		tg_c_printf(b, "va_start(*(va_list *)%s, %s);", tg_c_voidp(p, a, pa), tg_c_param_name(p, p->sig->count - 1, buf));
		break;
	}
	case tgOp_VaCopy:
		p->c_uses |= tgCUse_Va;
		tg_c_printf(b, "va_copy(*(va_list *)%s, *(va_list *)%s);", tg_c_voidp(p, a, pa), tg_c_voidp(p, in->b, pb));
		break;
	case tgOp_VaArg: {
		p->c_uses |= tgCUse_Va;
		// fetched as the type the C default argument promotions give it
		tyg_type const *vt = p->c_va_types.data[in->imm];
		char const *promoted = vt->kind == tgT_F32 ? "double" : vt->kind == tgT_Int && vt->bits < 32 ? "int32_t" : NULL;
		tg_c_printf(b, "tyg_va%d = ", (int)in->imm);
		if (promoted != NULL) {
			tg_c_puts(b, "(");
			tg_c_type_decl(m, b, vt, "");
			tg_c_puts(b, ")");
		}
		tg_c_printf(b, "va_arg(*(va_list *)%s, ", tg_c_voidp(p, a, pa));
		if (promoted != NULL) tg_c_puts(b, promoted);
		else tg_c_type_decl(m, b, vt, "");
		tg_c_printf(b, p->c_ptr[d] ? "); v%u = (char *)&tyg_va%d;" : "); v%u = (uint64_t)(uintptr_t)&tyg_va%d;", d, (int)in->imm);
		break;
	}
	case tgOp_Unreachable: tg_c_puts(b, "TYG_UNREACHABLE();"); break;
	case tgOp_Trap:        tg_c_puts(b, "TYG_TRAP();"); break;
	case tgOp_DebugTrap:   tg_c_puts(b, "TYG_DEBUG_TRAP();"); break;
	case tgOp_AtomicFence:
		p->c_uses |= tgCUse_Atomics;
		tg_c_puts(b, "TYG_FENCE();");
		break;
	case tgOp_AtomicLoad:
	case tgOp_AtomicStore:
	case tgOp_AtomicRmw:
	case tgOp_AtomicCas:
		tg_c_atomic(p, b, in, size * 8, amp);
		break;
	case tgOp_Sqrt: tg_c_printf(b, "v%u = %s(v%u);", d, t == tgType_F32 ? "sqrtf" : "sqrt", a); break;
	case tgOp_AddOvf: op = "ADD"; goto ovf;
	case tgOp_SubOvf: op = "SUB"; goto ovf;
	case tgOp_MulOvf: op = "MUL"; goto ovf;
	ovf:
		// the flag is the statement's value, the result is written through &vN; a volatile vN
		// (c_returns_twice) through a plain temporary
		p->c_uses |= tgCUse_Ovf;
		if (p->c_returns_twice) tg_c_printf(b, "{ %s tyg_r; v%u = TYG_OVF_%c%s_%d(%s, %s, &tyg_r); v%u = tyg_r; }", T, c, in->aux ? 'S' : 'U', op, size * 8, A, B, d);
		else tg_c_printf(b, "v%u = TYG_OVF_%c%s_%d(%s, %s, &v%u);", c, in->aux ? 'S' : 'U', op, size * 8, A, B, d);
		break;
	case tgOp_Bswap:    op = "BSWAP"; goto intrin;
	case tgOp_Popcount: op = "POPCOUNT"; goto intrin;
	case tgOp_Ctz:      op = "CTZ"; goto intrin;
	case tgOp_Clz:      op = "CLZ"; goto intrin;
	intrin:
		p->c_uses |= tgCUse_Intrin;
		tg_c_printf(b, "v%u = (%s)TYG_%s_%d(%s);", d, T, op, size * 8, A);
		break;
	case tgOp_FrameAddress:  op = "FRAME_ADDRESS"; goto addr;
	case tgOp_ReturnAddress: op = "RETURN_ADDRESS"; goto addr;
	addr:
		p->c_uses |= tgCUse_Intrin;
		if (p->c_ptr[d]) tg_c_printf(b, "v%u = (char *)TYG_%s();", d, op);
		else tg_c_printf(b, "v%u = (uint64_t)(uintptr_t)TYG_%s();", d, op);
		break;
	case tgOp_CpuRelax:
		p->c_uses |= tgCUse_Intrin;
		tg_c_puts(b, "TYG_CPU_RELAX();");
		break;
	case tgOp_Alloca: {
		// alloca's memory is aligned to 16; more takes room to round the pointer up
		long long over = (long long)in->imm - 1;
		p->c_uses |= tgCUse_Intrin;
		if (p->c_ptr[d] && in->imm <= 16) tg_c_printf(b, "v%u = (char *)TYG_ALLOCA((size_t)%s);", d, A);
		else if (p->c_ptr[d]) tg_c_printf(b, "v%u = (char *)TYG_ALLOCA((size_t)%s + %lld); v%u += (0u - (uintptr_t)v%u) & %lld;", d, A, over, d, d, over);
		else if (in->imm <= 16) tg_c_printf(b, "v%u = (uint64_t)(uintptr_t)TYG_ALLOCA((size_t)%s);", d, A);
		else tg_c_printf(b, "v%u = ((uint64_t)(uintptr_t)TYG_ALLOCA((size_t)%s + %lld) + %lld) & ~(uint64_t)%lld;", d, A, over, over, over);
		break;
	}
	case tgOp_TlsAddr: // not built in C mode, see tg_addr_to_mem
		tg_c_printf(b, p->c_ptr[d] ? "v%u = (char *)&%s;" : "v%u = (uint64_t)(uintptr_t)&%s;", d, tg_c_sym_name(m, (i32)in->imm).text);
		break;
	case tgOp_StackPointer:
	case tgOp_StackRestore:
		tg_fail(p, "C output: stack save and restore are not supported");
		break;
	case tgOp_X87:
		tg_c_x87(p, b, in, T, S);
		break;
	default:
		tg_c_unsupported(p, in->op);
		break;
	}
	tg_c_puts(b, "\n");
}

// A name for a variable of the procedure being printed: `name`, or with `suffix` the first
// of name_1, name_2, ... that is a usable C name, free in the procedure and at file scope.
// Empty when there is none.
TG_INTERNAL tgString tg_c_var_name(tgProc *p, tgString name, bool suffix) {
	tgModule *m = p->m;
	tgString out = {0};
	tgBytes s;
	memset(&s, 0, sizeof(s));
	for (int k = 0; k < (suffix ? 100 : 1) && out.len == 0; k++) {
		tg_array_clear(&s);
		tg_c_printf(&s, k == 0 ? "%.*s" : "%.*s_%d", (int)name.len, name.text, k);
		tgString try_name = tg_str_make((char const *)s.data, s.count);
		bool ok = tg_c_name_ok(try_name) && tg_strmap_get(&m->c_dnames, try_name) == NULL && tg_strmap_get(&m->symbol_map, try_name) == NULL;
		for (isize i = 0; ok && i < p->locals.count + p->sig->count; i++) ok = !tg_str_eq(p->c_names[i], try_name);
		if (ok) out = tg_module_string(m, try_name);
	}
	tg_array_free(&s);
	return out;
}

// The scalar parameter the entry block stores whole to the local, or -1.
TG_INTERNAL i32 tg_c_param_stored(tgProc *p, i32 local) {
	tgBlock const *entry = p->blocks.data[0];
	for (isize i = 0; i < entry->instrs.count; i++) {
		tgInstr const *in = &entry->instrs.data[i];
		if (in->op != tgOp_Store || in->mem.kind != tgMem_Local || in->mem.base != (u32)local || in->mem.offset != 0) continue;
		for (isize k = 0; k < p->param_vals.count; k++) {
			if (p->param_vals.data[k] == in->a && tg_t_scalar(p->sig->params[k]) != tgType_None) return (i32)k;
		}
	}
	return -1;
}

// Sets p->c_names from the debug variables, in their order, and declares the debug types
// of the named locals. A local takes the name of the one variable that covers it, when its
// type has a C form of the local's size and an alignment the local has; an aggregate
// parameter takes its own; a scalar parameter takes the name of the variable whose local
// it is stored to, and that local gets the name with a suffix.
TG_INTERNAL void tg_c_debug_names(tgProc *p) {
	tgModule *m = p->m;
	isize locals = p->locals.count;
	p->c_names = tg_alloc_items(tg_proc_arena(p), tgString, locals + p->sig->count + 1);
	if (p->debug_vars.count == 0) return;
	if (m->c_dts.count < m->dtypes.count) tg_array_resize(&m->c_dts, m->dtypes.count);
	for (isize i = 0; i < p->debug_vars.count; i++) {
		tgDebugVar const *v = &p->debug_vars.data[i];
		if (v->c_param > 0 && p->c_names[locals + v->c_param - 1].len == 0) {
			p->c_names[locals + v->c_param - 1] = tg_c_var_name(p, v->name, true);
			continue;
		}
		if (v->local < 0 || v->by_ref || v->offset != 0 || v->type == NULL) continue;
		// the parameter takes the name first, so a backtrace shows it; its local gets name_1
		i32 k = v->is_param ? tg_c_param_stored(p, v->local) : -1;
		if (k >= 0 && p->c_names[locals + k].len == 0) p->c_names[locals + k] = tg_c_var_name(p, v->name, false);
		tgLocal const *l = &p->locals.data[v->local];
		if (tg_c_local_var(p, v->local) == v && l->type != NULL && l->type->kind == tgT_Record) {
			// a typed record local keeps its type and takes the name: name.field
			p->c_names[v->local] = tg_c_var_name(p, v->name, true);
			continue;
		}
		if (tg_c_local_var(p, v->local) == v && tg_c_dt_form(m, v->type) && tg_c_dt(m, v->type)->size == l->size &&
		    tg_c_dt(m, v->type)->align <= tg_max(l->over_align ? l->over_align : l->align, (i64)1)) {
			tg_c_dt_define(m, v->type); // first: its typedefs take names a variable then avoids
			p->c_names[v->local] = tg_c_var_name(p, v->name, true);
		}
	}
}

////////////////////////////////////////////////////////////////
// Expressions
//
// The printer gives every IR value its own statement, `vN = EXPR;`. A value has one definition,
// so where its single use is in the same block the statement folds into the use as (EXPR), and a
// constant folds into every use: the C reads as expressions. EXPR that reads memory or a variable
// does not move past a line that may write either (a store, a call, an assignment to other than a
// value); a value whose address is taken (&vN) stays a statement.
////////////////////////////////////////////////////////////////

typedef struct tgCLine { char *s; isize n; bool dead; } tgCLine;

TG_INTERNAL bool tg_c_idch(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

// The value a line defines, `\tvN = EXPR;` alone on it, or 0; *expr and *elen its EXPR.
TG_INTERNAL u32 tg_c_def_line(tgCLine const *l, char const **expr, isize *elen) {
	char const *s = l->s;
	if (l->n < 7 || s[0] != '\t' || s[1] != 'v' || s[l->n - 1] != ';') return 0;
	isize i = 2;
	u32 v = 0;
	while (i < l->n && s[i] >= '0' && s[i] <= '9') v = v * 10 + (u32)(s[i++] - '0');
	if (i == 2 || i + 3 > l->n || s[i] != ' ' || s[i + 1] != '=' || s[i + 2] != ' ') return 0;
	*expr = s + i + 3;
	*elen = l->n - (i + 3) - 1;
	for (isize k = 0; k < *elen; k++) if ((*expr)[k] == ';') return 0;   // one statement
	return v;
}

// Calls a token is: an identifier followed by '(' other than these pure macros, or a cast to
// a pointer to a function, `(*)(`, which tg_c_call_expr prints for a call through a pointer.
TG_INTERNAL bool tg_c_has_call(char const *s, isize n) {
	for (isize i = 0; i + 4 <= n; i++) if (!memcmp(s + i, "(*)(", 4)) return true;
	for (isize i = 0; i < n; i++) {
		if (!tg_c_idch(s[i]) || (i > 0 && tg_c_idch(s[i - 1]))) continue;
		isize j = i;
		while (j < n && tg_c_idch(s[j])) j++;
		if (j < n && s[j] == '(' && !(s[i] >= '0' && s[i] <= '9')) {
			isize len = j - i;
			// TYG_LOADn reads memory (tg_c_pure says so), and writes none
			bool load = len >= 9 && len <= 10 && !memcmp(s + i, "TYG_LOAD", 8);
			if (!load && !((len == 8 && !memcmp(s + i, "UINT64_C", 8)) || (len == 7 && !memcmp(s + i, "INT64_C", 7)))) return true;
		}
		i = j;
	}
	return false;
}

// Whether EXPR names nothing but values, constants and C types: it reads no memory or variable.
TG_INTERNAL bool tg_c_pure(char const *s, isize n) {
	static char const *const ok[] = { "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t",
		"int64_t", "uintptr_t", "intptr_t", "char", "double", "float", "UINT64_C", "INT64_C", NULL };
	// A scalar lvalue from tg_c_lvalue, (*(T *)(vN)), can contain only whitelisted names.
	for (isize i = 0; i + 2 < n; i++)
		if (s[i] == '(' && s[i + 1] == '*' && s[i + 2] == '(') return false;
	for (isize i = 0; i < n; i++) {
		if (!tg_c_idch(s[i]) || (i > 0 && tg_c_idch(s[i - 1]))) continue;
		isize j = i;
		while (j < n && tg_c_idch(s[j])) j++;
		bool good = (s[i] >= '0' && s[i] <= '9');
		if (!good && s[i] == 'v' && j - i > 1) {
			good = true;
			for (isize k = i + 1; k < j; k++) good = good && s[k] >= '0' && s[k] <= '9';
		}
		for (int k = 0; !good && ok[k]; k++) good = (isize)strlen(ok[k]) == j - i && !memcmp(s + i, ok[k], (usize)(j - i));
		if (!good) return false;
		i = j;
	}
	return true;
}

// Whether EXPR names a parameter (pN), whose one read keeps it from being unused in C.
TG_INTERNAL bool tg_c_reads_param(char const *s, isize n) {
	for (isize i = 0; i + 1 < n; i++) {
		if (s[i] != 'p' || (i > 0 && tg_c_idch(s[i - 1])) || !(s[i + 1] >= '0' && s[i + 1] <= '9')) continue;
		isize j = i + 1;
		while (j < n && s[j] >= '0' && s[j] <= '9') j++;
		if (j == n || !tg_c_idch(s[j])) return true;
	}
	return false;
}

// A line after which a block's code does not go on: a jump, a return, a switch.
TG_INTERNAL bool tg_c_ends_block(tgCLine const *l) {
	return strchr(l->s, '{') != NULL || strchr(l->s, '}') != NULL || strncmp(l->s, "\tbreak;", 7) == 0 ||
	       strncmp(l->s, "\tcontinue;", 10) == 0 || strstr(l->s, "goto ") != NULL || strncmp(l->s, "\treturn", 7) == 0 || strncmp(l->s, "\tswitch", 7) == 0 ||
	       strstr(l->s, "TYG_UNREACHABLE") != NULL || strstr(l->s, "TYG_TRAP") != NULL;
}

// The token vN's occurrences in s: where each starts, up to max; the count.
TG_INTERNAL isize tg_c_find_v(char const *s, isize n, u32 v, isize *at, isize max) {
	char name[16];
	isize len = snprintf(name, sizeof(name), "v%u", v), c = 0;
	for (isize i = 0; i + len <= n; i++) {
		if (memcmp(s + i, name, (usize)len) || (i > 0 && tg_c_idch(s[i - 1])) || (i + len < n && tg_c_idch(s[i + len]))) continue;
		if (c < max) at[c] = i;
		c++;
	}
	return c;
}

// Replaces every occurrence of the token vN in the line by `by`; where `cast`, by's own type
// as a cast "(T)", stands right before the token, it goes: by has that type already.
TG_INTERNAL void tg_c_subst(tgCLine *l, u32 v, char const *by, isize blen, char const *cast) {
	isize stack_at[64], *at = stack_at;
	isize k = tg_c_find_v(l->s, l->n, v, at, 64);
	if (k == 0) return;
	if (k > 64) {
		at = (isize *)tg_c_malloc((usize)k * sizeof(isize));
		tg_c_find_v(l->s, l->n, v, at, k);
	}
	char name[16];
	isize len = snprintf(name, sizeof(name), "v%u", v);
	isize n = l->n + k * (blen - len);
	char *s = (char *)tg_c_malloc((usize)n + 1), *o = s;
	isize prev = 0, cl = cast ? (isize)strlen(cast) : 0;
	for (isize i = 0; i < k; i++) {
		isize upto = at[i];
		if (cl > 0 && upto - prev >= cl && !memcmp(l->s + upto - cl, cast, (usize)cl)) upto -= cl;
		memcpy(o, l->s + prev, (usize)(upto - prev)); o += upto - prev;
		memcpy(o, by, (usize)blen); o += blen;
		prev = at[i] + len;
	}
	memcpy(o, l->s + prev, (usize)(l->n - prev)); o += l->n - prev;
	*o = 0;
	if (at != stack_at) free(at);
	free(l->s);
	l->s = s;
	l->n = o - s;
}

// An if on a known condition (`if (0) {`, `if (1) {`) gives way to the part that runs; the other
// part goes, unless a goto from outside it names a label in it.
TG_INTERNAL void tg_c_known_ifs(tgCLine *ls, isize first, isize nl) {
	for (isize li = first; li < nl; li++) {
		if (ls[li].dead || (strcmp(ls[li].s, "\tif (0) {") && strcmp(ls[li].s, "\tif (1) {"))) continue;
		isize depth = 1, mid = -1, end = -1;
		for (isize lj = li + 1; lj < nl && end < 0; lj++) {
			if (ls[lj].dead) continue;
			if (ls[lj].n >= 2 && ls[lj].s[0] == '\t' && ls[lj].s[1] == '}' && --depth == 0) {
				if (!strcmp(ls[lj].s, "\t} else {")) mid = lj;
				else end = lj;
			}
			if (ls[lj].n > 0 && ls[lj].s[ls[lj].n - 1] == '{') depth++;
		}
		if (end < 0) continue;
		bool taken = ls[li].s[5] == '1';
		isize d0 = taken ? (mid >= 0 ? mid : end) : li, d1 = taken ? end : (mid >= 0 ? mid : end);   // the part that goes, its bounds
		bool named = false;
		for (isize lj = d0 + 1; lj < d1 && !named; lj++) {
			if (ls[lj].dead || ls[lj].s[0] != 'B' || ls[lj].n < 4 || strcmp(ls[lj].s + ls[lj].n - 2, ":;")) continue;
			char ref[32];
			snprintf(ref, sizeof(ref), "goto %.*s;", (int)(ls[lj].n - 2), ls[lj].s);
			for (isize lk = first; lk < nl && !named; lk++) named = (lk <= d0 || lk >= d1) && !ls[lk].dead && strstr(ls[lk].s, ref) != NULL;
		}
		if (named) continue;
		for (isize lj = d0; lj <= d1; lj++) ls[lj].dead = true;
		ls[li].dead = ls[end].dead = true;
	}
}

// The local that `name` names in the C (lN, or its variable's name), or -1.
TG_INTERNAL i32 tg_c_local_named(tgProc *p, char const *name, isize n) {
	if (n >= 2 && name[0] == 'l') {
		i32 k = 0;
		isize i = 1;
		while (i < n && name[i] >= '0' && name[i] <= '9') k = k * 10 + (name[i++] - '0');
		if (i == n && k < p->locals.count && p->c_names[k].len == 0) return k;
	}
	for (isize k = 0; k < p->locals.count; k++)
		if (p->c_names[k].len == n && !memcmp(p->c_names[k].text, name, (usize)n)) return (i32)k;
	return -1;
}

TG_INTERNAL bool tg_c_local_is_bool(tgProc *p, i32 k) {
	if (p->c_names[k].len == 0) return false;
	tgDebugVar const *v = tg_c_local_var(p, k);
	if (v == NULL) return false;
	tyg_dtype const *s = v->type;
	while (s != NULL && (s->kind == tgDt_Typedef || s->kind == tgDt_Const || s->kind == tgDt_Volatile || s->kind == tgDt_Enum)) s = s->target;
	return s != NULL && s->kind == tgDt_Base && s->encoding == TYG_DT_BOOL;
}

// Marks locals whose address (&name) appears in any live body line.
TG_INTERNAL void tg_c_scan_taken_locals(tgProc *p, tgCLine const *ls, isize first, isize nl, u8 *taken) {
	tgStrMap by_name;
	memset(&by_name, 0, sizeof(by_name));
	for (isize k = 0; k < p->locals.count; k++) {
		if (p->c_names[k].len > 0) tg_strmap_set_owned_hashed(&by_name, p->c_names[k], tg_strmap_hash(p->c_names[k]), k);
	}
	for (isize li = first; li < nl; li++) {
		if (ls[li].dead) continue;
		char const *s = ls[li].s;
		isize n = ls[li].n;
		for (isize i = 0; i + 1 < n; i++) {
			if (s[i] != '&' || !tg_c_idch(s[i + 1])) continue;
			isize j = i + 1;
			while (j < n && tg_c_idch(s[j])) j++;
			isize len = j - (i + 1);
			char const *tok = s + i + 1;
			i32 k = -1;
			if (len >= 2 && tok[0] == 'l' && tok[1] >= '0' && tok[1] <= '9') {
				isize q = 1;
				i32 idx = 0;
				while (q < len && tok[q] >= '0' && tok[q] <= '9') idx = idx * 10 + (tok[q++] - '0');
				if (q == len && idx < p->locals.count && p->c_names[idx].len == 0) k = idx;
			}
			if (k < 0 && by_name.count > 0) {
				i64 *found = tg_strmap_get(&by_name, tg_str_make(tok, len));
				if (found != NULL) k = (i32)*found;
			}
			if (k >= 0) taken[k] = 1;
			i = j - 1;
		}
	}
	tg_strmap_free(&by_name);
}

// After `name = (T)vN;`, a local of the value's size whose address the procedure never takes,
// the lines on to the end of the block read vN as name, up to and with the next assignment to
// it: the C reads the variable as the source does (v = v ^ (v << 13)), not the value it holds.
TG_INTERNAL void tg_c_forward_vars(tgProc *p, tgCLine *ls, isize first, isize nl) {
	u8 *taken = (u8 *)tg_c_calloc((usize)(p->locals.count + 1), 1);
	tg_c_scan_taken_locals(p, ls, first, nl, taken);
	for (isize la = first; la < nl; la++) {
		tgCLine const *a = &ls[la];
		if (a->dead || a->n < 8 || a->s[0] != '\t' || !tg_c_idch(a->s[1])) continue;
		isize i = 1;
		while (i < a->n && tg_c_idch(a->s[i])) i++;
		isize nlen = i - 1;
		char const *name = a->s + 1;
		if (i + 4 > a->n || memcmp(a->s + i, " = (", 4) || (name[0] == 'v' && nlen > 1 && name[1] >= '0' && name[1] <= '9')) continue;
		isize c = i + 4;
		while (c < a->n && a->s[c] != ')') c++;   // the cast's close; a pointer type's has no ')' before
		if (c + 2 >= a->n || a->s[c + 1] != 'v') continue;
		u32 v = 0;
		isize j = c + 2;
		while (j < a->n && a->s[j] >= '0' && a->s[j] <= '9') v = v * 10 + (u32)(a->s[j++] - '0');
		if (j == c + 2 || j + 1 != a->n || a->s[j] != ';' || v == 0 || v >= (u32)p->vregs.count) continue;
		i32 k = tg_c_local_named(p, name, nlen);
		tgType t = p->vregs.data[v];
		if (k < 0 || t == tgType_None || t >= tgType_COUNT || p->locals.data[k].size != (p->c_ptr[v] ? 8 : tg_type_sizes[t])) continue;
		if (taken[k] || nlen > 64 || tg_c_local_is_bool(p, k)) continue;
		char by[96];
		char const *T = p->c_ptr[v] ? "char *" : tg_c_utypes[t];
		if (p->c_ptr[v]) snprintf(by, sizeof(by), "((char *)(uintptr_t)%.*s)", (int)nlen, name);
		else snprintf(by, sizeof(by), "((%s)%.*s)", T, (int)nlen, name);
		char cast[24];
		snprintf(cast, sizeof(cast), "(%s)", T);
		char assign[80];
		isize alen = snprintf(assign, sizeof(assign), "\t%.*s = ", (int)nlen, name);
		for (isize lj = la + 1; lj < nl; lj++) {
			tgCLine *l = &ls[lj];
			if (l->dead || l->n <= 1 || strncmp(l->s, "#line", 5) == 0) continue;   // an empty line: a jump that falls off
			if (l->s[0] == 'B' || !strncmp(l->s, "\tcase ", 6) || !strncmp(l->s, "\tdefault:", 9)) break;
			isize at[64], na = tg_c_find_v(l->s, l->n, v, at, 64);
			bool addr = na > 64;
			for (isize q = 0; q < na && q < 64; q++) addr = addr || (at[q] > 0 && l->s[at[q] - 1] == '&');
			if (addr) break;   // &vN: the value's own storage
			if (na > 0) tg_c_subst(l, v, by, (isize)strlen(by), p->c_ptr[v] ? NULL : cast);
			if (tg_c_ends_block(l) || (l->n > alen && !memcmp(l->s, assign, (usize)alen))) break;
		}
	}
	free(taken);
}

// The token name's occurrences in s; *amp set where one is &name.
TG_INTERNAL isize tg_c_count_tok(char const *s, isize n, char const *name, isize len, bool *amp) {
	isize c = 0;
	for (isize i = 0; i + len <= n; i++) {
		if (memcmp(s + i, name, (usize)len) || (i > 0 && tg_c_idch(s[i - 1])) || (i + len < n && tg_c_idch(s[i + len]))) continue;
		if (i > 0 && s[i - 1] == '&') *amp = true;
		c++;
	}
	return c;
}

// Where each value vN is read: per value, a chain through a pool of (line, next) entries, so
// substituting a value touches only its lines instead of every line of the procedure.
typedef struct tgCOcc { isize line, next; } tgCOcc;
typedef struct tgCOccs { tgCOcc *e; isize n, cap; isize *head; } tgCOccs;
TG_INTERNAL void tg_c_occ_add(tgCOccs *o, u32 v, isize line) {
	if (o->head[v] >= 0 && o->e[o->head[v]].line == line) return;
	if (o->n == o->cap) { o->cap = o->cap ? o->cap * 2 : 256; o->e = (tgCOcc *)tg_c_realloc(o->e, (usize)o->cap * sizeof(tgCOcc)); }
	o->e[o->n].line = line; o->e[o->n].next = o->head[v]; o->head[v] = o->n++;
}
// Records line for every token vN in s.
TG_INTERNAL void tg_c_occ_scan(tgCOccs *o, char const *s, isize n, isize line, isize nv) {
	for (isize i = 0; i < n; i++) {
		if (s[i] != 'v' || (i > 0 && tg_c_idch(s[i - 1]))) continue;
		isize j = i + 1;
		u32 v = 0;
		while (j < n && s[j] >= '0' && s[j] <= '9') v = v * 10 + (u32)(s[j++] - '0');
		if (j == i + 1 || (j < n && tg_c_idch(s[j])) || v >= (u32)nv) continue;
		tg_c_occ_add(o, v, line);
		i = j - 1;
	}
}

// Counts unnamed-local tokens (lN) across live body lines in a single pass.
TG_INTERNAL void tg_c_scan_unnamed_locals(tgProc *p, tgCLine const *ls, isize first, isize nl, isize *uses, u8 *amp) {
	memset(uses, 0, sizeof(isize) * (usize)(p->locals.count + 1));
	if (amp) memset(amp, 0, (usize)(p->locals.count + 1));
	for (isize li = first; li < nl; li++) {
		if (ls[li].dead) continue;
		char const *s = ls[li].s;
		isize n = ls[li].n;
		for (isize i = 0; i < n; i++) {
			if (s[i] != 'l' || (i > 0 && tg_c_idch(s[i - 1]))) continue;
			isize j = i + 1;
			i32 k = 0;
			while (j < n && s[j] >= '0' && s[j] <= '9') k = k * 10 + (s[j++] - '0');
			if (j == i + 1 || (j < n && tg_c_idch(s[j])) || k >= p->locals.count || p->c_names[k].len != 0) continue;
			uses[k]++;
			if (amp && i > 0 && s[i - 1] == '&') amp[k] = 1;
			i = j - 1;
		}
	}
}

// A local with no name (lN) assigned `lN = (EXPR);` and read on one later line of its block,
// and named nowhere else, gives way to EXPR in that read: a value passed through temporaries
// (a call's result, then its destination) reads as one expression. One never read goes.
TG_INTERNAL void tg_c_fold_locals(tgProc *p, tgCLine *ls, isize first, isize nl, bool *changed) {
	isize nloc = p->locals.count;
	if (nloc == 0) return;
	isize *luses = (isize *)tg_c_malloc(sizeof(isize) * (usize)(nloc + 1));
	u8 *lamp = (u8 *)tg_c_malloc((usize)(nloc + 1));
	tg_c_scan_unnamed_locals(p, ls, first, nl, luses, lamp);
	for (isize li = first; li < nl; li++) {
		tgCLine *a = &ls[li];
		if (a->dead || a->n < 7 || a->s[0] != '\t' || a->s[1] != 'l') continue;
		isize i = 2;
		while (i < a->n && a->s[i] >= '0' && a->s[i] <= '9') i++;
		if (i == 2 || i + 4 > a->n || memcmp(a->s + i, " = (", 4) || a->s[a->n - 1] != ';') continue;
		isize nlen = i - 1;
		char name[24];
		if (nlen >= (isize)sizeof(name)) continue;
		memcpy(name, a->s + 1, (usize)nlen);
		name[nlen] = 0;
		i32 lk = tg_c_local_named(p, name, nlen);
		if (lk < 0) continue;
		char const *expr = a->s + i + 3;
		isize elen = a->n - (i + 3) - 1;
		bool one = true;   // a single statement, no assignment in it
		for (isize k = 0; k < elen && one; k++) one = expr[k] != ';' && !(expr[k] == '=' && expr[k + 1] != '=' && (k == 0 || !strchr("=!<>", expr[k - 1])));
		if (!one || tg_c_has_call(expr, elen) || strstr(expr, "volatile") != NULL) continue;
		bool amp = lamp[lk] != 0;
		isize total = luses[lk];
		if (!amp && total == 1 && !tg_c_reads_param(expr, elen)) {   // never read: it goes
			a->dead = true;
			luses[lk] = 0;
			*changed = true;
			continue;
		}
		if (amp || total != 2) continue;
		bool pure = tg_c_pure(expr, elen), found = false;
		isize lj = li + 1;
		for (; lj < nl; lj++) {
			tgCLine const *l = &ls[lj];
			if (l->dead || l->n <= 1 || strncmp(l->s, "#line", 5) == 0) continue;   // an empty line: a jump that falls off
			if (l->s[0] == 'B' || !strncmp(l->s, "\tcase ", 6) || !strncmp(l->s, "\tdefault:", 9)) break;
			bool am = false;
			if (tg_c_count_tok(l->s, l->n, name, nlen, &am) > 0) { found = true; break; }
			if (tg_c_ends_block(l)) break;
			char const *e2;
			isize l2;
			if (!pure && (tg_c_def_line(l, &e2, &l2) == 0 || tg_c_has_call(e2, l2) || strstr(e2, "volatile") != NULL)) break;
		}
		if (!found) continue;
		tgCLine *u = &ls[lj];
		// the read is the token alone, maybe behind a cast: it takes (EXPR)
		isize at = -1;
		for (isize k = 0; k + nlen <= u->n && at < 0; k++)
			if (!memcmp(u->s + k, name, (usize)nlen) && (k == 0 || !tg_c_idch(u->s[k - 1])) && (k + nlen == u->n || !tg_c_idch(u->s[k + nlen]))) at = k;
		if (at < 0 || (at + nlen + 2 < u->n && u->s[at + nlen] == ' ' && u->s[at + nlen + 1] == '=' && u->s[at + nlen + 2] != '=')) continue;   // written there
		isize n = u->n - nlen + elen + 2;
		char *ns = (char *)tg_c_malloc((usize)n + 1);
		memcpy(ns, u->s, (usize)at);
		ns[at] = '(';
		memcpy(ns + at + 1, expr, (usize)elen);
		ns[at + 1 + elen] = ')';
		memcpy(ns + at + 2 + elen, u->s + at + nlen, (usize)(u->n - at - nlen));
		ns[n] = 0;
		free(u->s);
		u->s = ns;
		u->n = n;
		a->dead = true;
		luses[lk] = 0;
		*changed = true;
	}
	free(luses);
	free(lamp);
}

// A cast's width for the C integer types the printer spells, or 0.
TG_INTERNAL int tg_c_int_width(char const *s, isize n) {
	static char const *const ts[] = { "uint8_t", "int8_t", "uint16_t", "int16_t", "uint32_t", "int32_t", "uint64_t", "int64_t" };
	for (int k = 0; k < 8; k++) if ((isize)strlen(ts[k]) == n && !memcmp(s, ts[k], (usize)n)) return 8 << (k / 2);
	return 0;
}

// The end of the atom at s[i]: a parenthesized group or a token; i where there is none.
TG_INTERNAL isize tg_c_atom_end(char const *s, isize n, isize i) {
	if (i < n && s[i] == '(') {
		int d = 0;
		for (isize e = i; e < n; e++) {
			if (s[e] == '(') d++;
			else if (s[e] == ')' && --d == 0) return e + 1;
		}
		return i;
	}
	isize e = i;
	while (e < n && tg_c_idch(s[e])) e++;
	return e;
}

// Whether s[i..e) is an integer for certain: an integer value vN, an integer cast of an atom
// that ends at e, or one of these in parentheses.
TG_INTERNAL bool tg_c_int_expr(tgProc *p, char const *s, isize i, isize e) {
	if (i >= e) return false;
	if (s[i] == 'v') {
		u32 v = 0;
		isize k = i + 1;
		while (k < e && s[k] >= '0' && s[k] <= '9') v = v * 10 + (u32)(s[k++] - '0');
		return k == e && k > i + 1 && v < (u32)p->vregs.count && tg_type_is_int(p->vregs.data[v]) && !p->c_ptr[v];
	}
	if (s[i] != '(') return false;
	isize k = i + 1;
	while (k < e && tg_c_idch(s[k])) k++;
	if (k < e && s[k] == ')' && tg_c_int_width(s + i + 1, k - i - 1) > 0) return tg_c_atom_end(s, e, k + 1) == e && e > k + 1;
	return tg_c_atom_end(s, e, i) == e && tg_c_int_expr(p, s, i + 1, e - 1);
}

// (A)((B)E) with A and B integer types of one width and E an integer is (A)(E): B changes no
// bit; so is (A)((A)E) whatever E is.
TG_INTERNAL void tg_c_casts(tgProc *p, tgCLine *l) {
	// ((X)) is (X), X with no comma of its own
	for (isize i = 0; i + 1 < l->n; i++) {
		if (l->s[i] != '(' || l->s[i + 1] != '(') continue;
		isize m = tg_c_atom_end(l->s, l->n, i + 1);
		if (m == i + 1 || m >= l->n || l->s[m] != ')') continue;
		int d = 0;
		bool comma = false;
		for (isize k = i + 2; k < m - 1 && !comma; k++) {
			if (l->s[k] == '(') d++;
			else if (l->s[k] == ')') d--;
			else if (l->s[k] == ',' && d == 0) comma = true;
		}
		if (comma) continue;
		memmove(l->s + m, l->s + m + 1, (usize)(l->n - m));   // the outer close, then the open
		memmove(l->s + i, l->s + i + 1, (usize)(l->n - 1 - i));
		l->n -= 2;
		i--;
		if (i < -1) i = -1;
	}
	for (isize i = 0; i + 4 < l->n; i++) {
		if (l->s[i] != '(' || (i > 0 && tg_c_idch(l->s[i - 1]))) continue;
		isize j = i + 1;
		while (j < l->n && tg_c_idch(l->s[j])) j++;
		int wa = tg_c_int_width(l->s + i + 1, j - i - 1);
		if (wa == 0 || j + 2 >= l->n || l->s[j] != ')' || l->s[j + 1] != '(' || l->s[j + 2] != '(') continue;
		isize k = j + 3;
		while (k < l->n && tg_c_idch(l->s[k])) k++;
		if (k >= l->n || l->s[k] != ')' || tg_c_int_width(l->s + j + 3, k - j - 3) != wa) continue;
		isize e = tg_c_atom_end(l->s, l->n, k + 1);   // B's operand, the whole of A's
		bool same = k - j - 3 == j - i - 1 && !memcmp(l->s + i + 1, l->s + j + 3, (usize)(j - i - 1));
		if (e == k + 1 || e >= l->n || l->s[e] != ')' || !(same || tg_c_int_expr(p, l->s, k + 1, e))) continue;
		isize cut = k + 1 - (j + 2);   // (A)( (B) E) -> (A)( E)
		memmove(l->s + j + 2, l->s + k + 1, (usize)(l->n - k - 1) + 1);
		l->n -= cut;
		i--;
	}
}

TG_INTERNAL bool tg_c_is_hex(char c) {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Whether s[0..n) is an exact integer constant emitted by tgOp_IConst: UINT64_C(0x...) or 0x...u.
TG_INTERNAL bool tg_c_is_iconst(char const *s, isize n) {
	if (n > 12 && !memcmp(s, "UINT64_C(0x", 11) && s[n - 1] == ')') {
		for (isize i = 11; i < n - 1; i++) if (!tg_c_is_hex(s[i])) return false;
		return true;
	}
	if (n > 3 && s[0] == '0' && s[1] == 'x' && s[n - 1] == 'u') {
		for (isize i = 2; i < n - 1; i++) if (!tg_c_is_hex(s[i])) return false;
		return true;
	}
	return false;
}

// A goto to the label right after it goes, and a label no goto names any more.
TG_INTERNAL void tg_c_labels(tgProc *p, tgCLine *ls, isize first, isize nl) {
	for (isize li = first; li < nl; li++) {
		tgCLine *l = &ls[li];
		if (l->dead || strncmp(l->s, "\tgoto B", 7) != 0) continue;
		isize lj = li + 1;
		while (lj < nl && (ls[lj].dead || ls[lj].n <= 1 || strncmp(ls[lj].s, "#line", 5) == 0)) lj++;
		if (lj < nl && ls[lj].n == l->n - 5 && !memcmp(ls[lj].s, l->s + 6, (usize)(l->n - 7)) &&
		    !strcmp(ls[lj].s + ls[lj].n - 2, ":;"))
			l->dead = true;   // "\tgoto Bn;" before "Bn:;"
	}
	isize nb = p->blocks.count;
	u8 *referenced = (u8 *)tg_c_calloc((usize)(nb + 1), 1);
	for (isize li = first; li < nl; li++) {
		if (ls[li].dead) continue;
		char const *s = ls[li].s;
		for (char const *f = strstr(s, "goto B"); f != NULL; f = strstr(f + 6, "goto B")) {
			char *end = NULL;
			unsigned long id = strtoul(f + 6, &end, 10);
			if (end != f + 6 && *end == ';' && id < (unsigned long)nb) referenced[id] = 1;
		}
	}
	for (isize li = first; li < nl; li++) {
		tgCLine *l = &ls[li];
		if (l->dead || l->s[0] != 'B' || l->n < 4 || strcmp(l->s + l->n - 2, ":;") != 0) continue;
		char *end = NULL;
		unsigned long id = strtoul(l->s + 1, &end, 10);
		if (end != l->s + 1 && strcmp(end, ":;") == 0 && id < (unsigned long)nb && !referenced[id]) l->dead = true;
	}
	free(referenced);
}

// Folds the statements of the body in b from `body` on (and the declarations of what folded
// away, from `decl` to `body`), see above.
TG_INTERNAL void tg_c_fold(tgProc *p, tgBytes *b, isize decl, isize body) {
	isize nl = 0, cap = 256;
	tgCLine *ls = (tgCLine *)tg_c_malloc(sizeof(tgCLine) * (usize)cap);
	for (isize i = decl; i < b->count;) {
		isize j = i;
		while (j < b->count && b->data[j] != '\n') j++;
		if (nl == cap) ls = (tgCLine *)tg_c_realloc(ls, sizeof(tgCLine) * (usize)(cap *= 2));
		ls[nl].n = j - i;
		ls[nl].s = (char *)tg_c_malloc((usize)(j - i) + 1);
		memcpy(ls[nl].s, b->data + i, (usize)(j - i));
		ls[nl].s[j - i] = 0;
		ls[nl].dead = false;
		nl++;
		i = j + 1;
	}
	isize first = 0;   // the first body line
	for (isize i = decl; i < body; i++) if (b->data[i] == '\n') first++;
	tg_c_known_ifs(ls, first, nl);
	tg_c_forward_vars(p, ls, first, nl);
	isize nv = p->vregs.count + 1;
	isize *uses = (isize *)tg_c_calloc((usize)nv, sizeof(isize));
	u8 *amp = (u8 *)tg_c_calloc((usize)nv, 1), *gone = (u8 *)tg_c_calloc((usize)nv, 1);
	tgCOccs occ = {0};
	occ.head = (isize *)tg_c_malloc((usize)nv * sizeof(isize));
	for (isize v = 0; v < nv; v++) occ.head[v] = -1;
	for (isize li = first; li < nl; li++) {
		char const *s = ls[li].s;
		if (ls[li].dead) continue;
		for (isize i = 0; i < ls[li].n; i++) {
			if (s[i] != 'v' || (i > 0 && tg_c_idch(s[i - 1]))) continue;
			isize j = i + 1;
			u32 v = 0;
			while (j < ls[li].n && s[j] >= '0' && s[j] <= '9') v = v * 10 + (u32)(s[j++] - '0');
			if (j == i + 1 || (j < ls[li].n && tg_c_idch(s[j])) || v >= (u32)nv) continue;
			uses[v]++;
			if (i > 0 && s[i - 1] == '&') amp[v] = 1;
			tg_c_occ_add(&occ, v, li);
			i = j - 1;
		}
	}
	tg_c_labels(p, ls, first, nl);
	for (isize li = first; li < nl; li++) {
		char const *expr;
		isize elen;
		u32 v = ls[li].dead ? 0 : tg_c_def_line(&ls[li], &expr, &elen);
		if (v == 0 || v >= (u32)nv || amp[v] || tg_c_has_call(expr, elen)) continue;
		bool is_vol = strstr(expr, "volatile") != NULL;
		if (is_vol) continue;
		tgType t = p->vregs.data[v];
		char const *T = p->c_ptr[v] ? "char *" : tg_c_utypes[t];
		bool konst = tg_c_is_iconst(expr, elen);
		// The expression with the value's C type, parenthesized.
		char *by = (char *)tg_c_malloc((usize)elen + 64);
		isize tl = (isize)strlen(T);
		bool typed = elen > tl + 2 && expr[0] == '(' && !memcmp(expr + 1, T, (usize)tl) && expr[tl + 1] == ')';
		bool wide = t == tgType_I64 || t == tgType_I32;
		if (konst && (wide || !strcmp(T, "char *"))) snprintf(by, (usize)elen + 64, "%.*s", (int)elen, expr);
		else if (typed || (p->c_ptr[v] && expr[0] == '(')) snprintf(by, (usize)elen + 64, "(%.*s)", (int)elen, expr);
		else snprintf(by, (usize)elen + 64, "((%s)(%.*s))", T, (int)elen, expr);
		isize blen = (isize)strlen(by);
		// by's type as a cast, when by has it for certain: a cast to it, or a 64-bit constant
		char cast[24] = "";
		if (typed || (konst && wide && t == tgType_I64 && expr[0] == 'U') || (konst && t == tgType_I32))
			snprintf(cast, sizeof(cast), "(%s)", T);
		if (konst) {
			for (isize e = occ.head[v]; e >= 0; e = occ.e[e].next) {
				isize lj = occ.e[e].line;
				if (lj != li && !ls[lj].dead) tg_c_subst(&ls[lj], v, by, blen, cast[0] ? cast : NULL);
			}
			ls[li].dead = true;
			gone[v] = 1;
			free(by);
			continue;
		}
		if (uses[v] == 1 && !tg_c_reads_param(expr, elen)) {   // never read (a switch's first test, a value of a part that went): it goes
			ls[li].dead = true;
			gone[v] = 1;
			free(by);
			continue;
		}
		if (uses[v] != 2) { free(by); continue; }
		bool pure = tg_c_pure(expr, elen), found = false;
		isize lj = li + 1;
		for (; lj < nl; lj++) {
			if (ls[lj].dead || ls[lj].n <= 1 || strncmp(ls[lj].s, "#line", 5) == 0) continue;
			if (ls[lj].s[0] == 'B' || !strncmp(ls[lj].s, "\tcase ", 6) || !strncmp(ls[lj].s, "\tdefault:", 9))
				break;   // a label: another block
			isize at[1];
			if (tg_c_find_v(ls[lj].s, ls[lj].n, v, at, 1) > 0) { found = true; break; }
			if (tg_c_ends_block(&ls[lj])) break;
			char const *e2;
			isize l2;
			if (!pure && (tg_c_def_line(&ls[lj], &e2, &l2) == 0 || tg_c_has_call(e2, l2) || strstr(e2, "volatile") != NULL)) break;
		}
		if (found) {
			tg_c_subst(&ls[lj], v, by, blen, cast[0] ? cast : NULL);
			tg_c_occ_scan(&occ, by, blen, lj, nv);   // the values in by are read on lj now
			ls[li].dead = true;
			gone[v] = 1;
		}
		free(by);
	}
	free(occ.e); free(occ.head);
	tg_c_labels(p, ls, first, nl);
	for (bool changed = true; changed;) {
		changed = false;
		tg_c_fold_locals(p, ls, first, nl, &changed);
		// a value whose last read went with a folded local: its definition goes too
		memset(uses, 0, sizeof(isize) * (usize)nv);
		for (isize li = first; li < nl; li++) {
			if (ls[li].dead) continue;
			char const *s = ls[li].s;
			for (isize i = 0; i < ls[li].n; i++) {
				if (s[i] != 'v' || (i > 0 && tg_c_idch(s[i - 1]))) continue;
				isize j = i + 1;
				u32 v = 0;
				while (j < ls[li].n && s[j] >= '0' && s[j] <= '9') v = v * 10 + (u32)(s[j++] - '0');
				if (j == i + 1 || (j < ls[li].n && tg_c_idch(s[j])) || v >= (u32)nv) continue;
				uses[v]++;
				i = j - 1;
			}
		}
		for (isize li = first; li < nl; li++) {
			char const *expr;
			isize elen;
			u32 v = ls[li].dead ? 0 : tg_c_def_line(&ls[li], &expr, &elen);
			if (v == 0 || v >= (u32)nv || uses[v] != 1 || amp[v] || tg_c_has_call(expr, elen) || strstr(expr, "volatile") ||
			    tg_c_reads_param(expr, elen))
				continue;
			ls[li].dead = true;
			gone[v] = 1;
			changed = true;
		}
	}
	for (isize li = first; li < nl; li++) if (!ls[li].dead) {
		for (isize n = -1; n != ls[li].n;) {   // each rule makes room for the other
			n = ls[li].n;
			tg_c_casts(p, &ls[li]);
		}
	}
	// the declarations of the values folded away, and of the locals with no name the body names
	// no more
	isize *luses = (isize *)tg_c_malloc(sizeof(isize) * (usize)(p->locals.count + 1));
	tg_c_scan_unnamed_locals(p, ls, first, nl, luses, NULL);
	for (isize li = 0; li < first; li++) {
		char const *s = ls[li].s;
		char const *vp = strrchr(s, ' ');
		if (vp != NULL && vp[1] == 'l' && strncmp(s, "\tTYG_UNUSED ", 12) == 0 && s[ls[li].n - 1] == ';') {
			isize nlen = ls[li].n - (vp + 1 - s) - 1;
			i32 lk = tg_c_local_named(p, vp + 1, nlen);
			if (lk < 0) continue;
			if (luses[lk] == 0) ls[li].dead = true;
			continue;
		}
		if (vp != NULL && vp[1] == '*') vp++;   // char *vN
		if (vp == NULL || strncmp(s, "\tTYG_UNUSED ", 12) != 0 || vp[1] != 'v' || s[ls[li].n - 1] != ';') continue;
		char *end;
		u32 v = (u32)strtoul(vp + 2, &end, 10);
		if (end == vp + 2 || strcmp(end, ";") != 0) continue;   // a named variable such as v2_1
		if (v > 0 && v < (u32)nv && (gone[v] || uses[v] == 0)) ls[li].dead = true;
	}
	free(luses);
	// the body indented by its braces (tyg_if, tyg_loop), labels and #line at the margin; a
	// construct's jump that falls off left an empty line
	b->count = decl;
	isize depth = 0;
	u8 incase[64] = { 0 };   // per depth: past a case label, whose statements go one further in
	for (isize li = 0; li < nl; li++) {
		tgCLine const *l = &ls[li];
		bool keep = !l->dead && (li < first || l->n > 1 || (l->n == 1 && l->s[0] != '\t'));
		if (keep && li >= first && l->n > 0) {
			bool closes = l->n >= 2 && l->s[0] == '\t' && l->s[1] == '}';
			bool label = !strncmp(l->s, "\tcase ", 6) || !strncmp(l->s, "\tdefault:", 9);
			if (closes && depth > 0) {
				if (depth < 64) incase[depth] = 0;
				depth--;
			}
			isize in = depth;   // and one for each case label it is inside, this depth's not for a label
			for (isize d = 0; d <= depth && d < 64; d++) in += (d < depth || !label) ? incase[d] : 0;
			if (l->s[0] == '\t') for (isize d = 0; d < in; d++) tg_array_add(b, (u8)'\t');
			if (label && depth < 64) incase[depth] = 1;
			if (l->s[l->n - 1] == '{') {
				depth++;
				if (depth < 64) incase[depth] = 0;
			}
		}
		if (keep && (li < first || l->n > 0)) {
			tg_array_add_elems(b, (u8 const *)l->s, l->n);
			tg_array_add(b, (u8)'\n');
		}
		free(ls[li].s);
	}
	free(ls); free(uses); free(amp); free(gone);
}

// Marks locals referenced by anything other than a whole-scalar store: a load, its address, a copy.
TG_INTERNAL void tg_c_mark_local_reads(tgProc *p, u8 *read) {
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock const *blk = p->order.data[bi];
		for (isize ii = 0; ii < blk->instrs.count; ii++) {
			tgInstr const *in = &blk->instrs.data[ii];
			if (in->mem.kind != tgMem_Local || in->mem.base >= (u32)p->locals.count) continue;
			if (in->op == tgOp_Store && in->mem.offset == 0 && in->mem.tag == 0) continue;
			if (in->op == tgOp_Nop || in->op == tgOp_Scope || in->op == tgOp_Loc) continue;
			read[in->mem.base] = 1;
		}
	}
}

// Prints the procedure being ended into m->c_procs, or on failure sets p->fail_reason and
// leaves m->c_procs as it was. The symbol counts as defined, for the definition's storage.
TG_INTERNAL bool tg_c_proc(tgProc *p) {
	tgModule *m = p->m;
	// Local declarations precede all executable stores. Forward their known values
	// in the IR so a loop can still initialize the same C object on every iteration.
	if (p->has_local_aliasing) {
		tgVregCounts counts;
		tg_count_vregs(p, &counts);
		tg_reuse_loads(p, &counts);
		tg_vreg_counts_free(&counts);
		TG_CHECK_IR_AFTER(p, "tg_reuse_loads");
	}
	tgBytes b;
	memset(&b, 0, sizeof(b));
	isize fwd_calls = m->c_fwd_calls.count;   // on failure, the calls it marked go with it
	tg_c_debug_names(p);
	tg_c_pointers(p);
	tg_c_puts(&b, " {\n");
	isize decl = b.count;
	// what changes between a setjmp and its longjmp is lost unless volatile
	char const *vol = p->c_returns_twice ? "volatile " : "";
	u8 *local_read = tg_alloc_items(tg_proc_arena(p), u8, p->locals.count + 1);
	tg_c_mark_local_reads(p, local_read);
	for (isize i = 0; i < p->locals.count; i++) {
		tgLocal const *l = &p->locals.data[i];
		i64 align = tg_max(l->over_align ? l->over_align : l->align, (i64)1);
		bool rec = l->type != NULL && l->type->kind == tgT_Record;   // named or not, its own type
		tyg_dtype const *t = p->c_names[i].len > 0 && !rec ? tg_c_local_dtype(p, (i32)i) : NULL;
		if (t == NULL && l->type != NULL) {   // a typed local, its C type
			char name[80];
			if (p->c_names[i].len > 0) snprintf(name, sizeof(name), "%s", p->c_names[i].text);
			else snprintf(name, sizeof(name), "l%d", (int)i);
			// unused where the builder forwarded every value stored to it
			tg_c_printf(&b, "\tTYG_UNUSED TYG_ALIGNED(%lld) %s", (long long)align, vol);
			tg_c_type_decl(m, &b, l->type, name);
			tg_c_puts(&b, ";\n");
			continue;
		}
		if (t == NULL) {
			tg_c_printf(&b, "\tTYG_ALIGNED(%lld) %sunsigned char l%d[%lld];\n", (long long)align, vol, (int)i, (long long)tg_max(l->size, (i64)1));
			continue;
		}
		// a named local: its debug type, at least as aligned as the local
		tgBytes d;
		memset(&d, 0, sizeof(d));
		tg_c_printf(&d, "%s%s", vol, p->c_names[i].text);
		tg_array_add(&d, (u8)0);
		tg_c_puts(&b, "\t");
		// written whole and never read, where the builder forwarded the values stored to it
		if (!local_read[i]) tg_c_puts(&b, "TYG_UNUSED ");
		if (align > tg_c_dt(m, t)->align) tg_c_printf(&b, "TYG_ALIGNED(%lld) ", (long long)align);
		tg_c_dt_decl(m, &b, t, (char const *)d.data, false);
		tg_c_puts(&b, ";\n");
		tg_array_free(&d);
	}
	for (isize v = 1; v < p->vregs.count; v++) {
		tgType t = p->vregs.data[v];
		if (p->c_ptr[v]) tg_c_printf(&b, "\tTYG_UNUSED char *%sv%d;\n", vol, (int)v);
		else if (t != tgType_None) tg_c_printf(&b, "\tTYG_UNUSED %s%s v%d;\n", vol, tg_c_utypes[t], (int)v);
	}
	for (isize i = 0; i < p->c_va_types.count; i++) {
		char name[32];
		snprintf(name, sizeof(name), "tyg_va%d", (int)i);
		tg_c_puts(&b, "\t");
		tg_c_type_decl(m, &b, p->c_va_types.data[i], name);
		tg_c_puts(&b, ";\n");
	}
	tg_c_entry_first(p);
	// a switch whose first test folded to a jump (a known value) is not printed as one: its chain is
	for (isize i = 0; i < p->switches.count; i++) {
		tgSwitch *sw = &p->switches.data[i];
		tgBlock const *at = p->blocks.data[sw->at];
		bool printed = at->instrs.count > 0 && at->instrs.data[at->instrs.count - 1].op == tgOp_Branch;
		if (printed) continue;
		for (i32 k = 0; k < sw->nchain; k++) p->blocks.data[sw->chain + k]->sw_chain = false;
		if (sw->st) p->structs.data[sw->st - 1].broken = true;
	}
	tg_c_structs(p);
	// a label for each block a jump reaches, -Wall warns of the others; tg_end_proc made sure
	// that those are placed. The blocks that are not hold dead code.
	bool *target = tg_alloc_items(tg_proc_arena(p), bool, p->blocks.count + 1);
	memset(target, 0, sizeof(bool) * (usize)(p->blocks.count + 1));
	for (isize bi = 0; bi < p->order.count; bi++) {
		tgBlock const *blk = p->order.data[bi];
		tgInstr const *last = blk->instrs.count > 0 ? &blk->instrs.data[blk->instrs.count - 1] : NULL;
		bool swb = blk->sw != 0 && last != NULL && last->op == tgOp_Branch;   // printed as the switch
		if (last != NULL && tg_c_s_live(p, last)) continue;   // a construct's: no label
		if (blk->sw_chain) continue;   // not printed
		if (swb && p->switches.data[blk->sw - 1].st && !p->structs.data[p->switches.data[blk->sw - 1].st - 1].broken)
			continue;   // a switch with its bodies inside: case labels
		if (!swb && last != NULL && (last->op == tgOp_Jump || last->op == tgOp_Branch)) target[last->imm] = true;
		if (!swb && last != NULL && last->op == tgOp_Branch) target[last->c] = true;
		if (swb) {
			tgSwitch const *sw = &p->switches.data[blk->sw - 1];
			for (i32 k = 0; k < sw->n; k++) target[p->sw_targets.data[sw->first + k]] = true;
			target[sw->def] = true;
		}
	}
	i32 line = 0, file = 0;
	isize body = b.count;
	for (isize bi = 0; bi < p->order.count && p->fail_reason == NULL; bi++) {
		tgBlock *blk = p->order.data[bi];
		if (!tg_block_terminated(blk)) {
			tg_fail(p, "C output: a block does not end in a terminator");
			break;
		}
		if (blk->sw_chain) continue;   // a later test of a switch's chain: the switch has its case
		// a construct's end and else part close what it opened; a loop's body opens
		if (blk->s_end && !p->structs.data[blk->s_end - 1].broken) tg_c_puts(&b, "\t}\n");
		if (blk->s_else && !p->structs.data[blk->s_else - 1].broken) tg_c_puts(&b, "\t} else {\n");
		if (blk->s_case && !p->structs.data[blk->s_case - 1].broken) {
			tgStruct const *st = &p->structs.data[blk->s_case - 1];
			tgSwitch const *sw = &p->switches.data[st->sw - 1];
			i32 size = tg_type_size(p->vregs.data[sw->v]);
			u64 mask = size >= 8 ? ~(u64)0 : ((u64)1 << (size * 8)) - 1;
			for (i32 k = 0; k < sw->n; k++)
				if (p->sw_targets.data[sw->first + k] == blk->index)
					tg_c_printf(&b, "\tcase %lluULL:\n", (unsigned long long)((u64)p->sw_values.data[sw->first + k] & mask));
			if (st->head == blk->index) tg_c_puts(&b, "\tdefault:\n");
		}
		if (target[blk->index]) tg_c_printf(&b, "B%d:;\n", blk->index);
		if (blk->s_head && !p->structs.data[blk->s_head - 1].broken) tg_c_puts(&b, "\tfor (;;) {\n");
		isize ni = blk->instrs.count;
		tgInstr const *last = ni > 0 ? &blk->instrs.data[ni - 1] : NULL;
		// A tyg_branch_table's first test: the whole chain as a switch, the later tests left unreached.
		bool sw = blk->sw != 0 && last != NULL && last->op == tgOp_Branch;
		for (isize ii = 0; ii < ni - (sw ? 1 : 0); ii++) tg_c_instr(p, &b, &blk->instrs.data[ii], &line, &file);
		if (sw) {
			tgSwitch const *swi = &p->switches.data[blk->sw - 1];
			if (swi->st && !p->structs.data[swi->st - 1].broken) {
				char iv[32];
				tg_c_printf(&b, "\tswitch (%s) {\n", tg_c_int(p, swi->v, iv));
			} else {
				tg_c_switch(p, &b, swi);
			}
		}
	}
	if (p->fail_reason == NULL && !p->c_returns_twice) tg_c_fold(p, &b, decl, body);
	tg_c_puts(&b, "}\n");
	if (p->fail_reason == NULL) {
		// Printing the header registers its record types, so wait until the body succeeds.
		tg_c_proto(m, &m->c_procs, p->sym, p);
		tg_array_add_elems(&m->c_procs, b.data, b.count);
		m->c_uses |= p->c_uses;
	} else {
		m->c_fwd_calls.count = fwd_calls;
	}
	tg_array_free(&b);
	return p->fail_reason == NULL;
}

////////////////////////////////////////////////////////////////
// The translation unit
////////////////////////////////////////////////////////////////

// Appends m->c_procs to out, deciding each call tg_c_call_expr marked: by the callee's name
// where its prototype, final now, has the call's signature, else through the pointer printed
// after the marker.
TG_INTERNAL void tg_c_write_procs(tgModule *m, tgBytes *out) {
	char const *s = (char const *)m->c_procs.data, *end = s + m->c_procs.count;
	while (s < end) {
		char const *mark = (char const *)memchr(s, '\001', (usize)(end - s));
		if (mark == NULL) mark = end;
		tg_array_add_elems(out, s, mark - s);
		if (mark == end) break;
		isize i = 0;
		for (s = mark + 1; *s != '\002'; s++) i = i * 10 + (*s - '0');
		s++;
		TG_ASSERT(i < m->c_fwd_calls.count && s + m->c_fwd_calls.data[i].len <= end);
		tgCFwdCall const *f = &m->c_fwd_calls.data[i];
		if (tg_c_call_direct(m, f->sym, f->sig, NULL)) {
			tg_c_puts(out, tg_c_sym_name(m, f->sym).text);
			s += f->len;
		}
	}
}

// One Mach-O symbol directive for an alias, see TYG_MACHO_DIR.
TG_INTERNAL void tg_c_macho_dir(tgBytes *b, char const *dir, tgString name) {
	tg_c_printf(b, "TYG_MACHO_DIR(\"%s\", ", dir);
	tg_c_string(b, name);
	tg_c_puts(b, ")\n");
}

TG_INTERNAL bool tg_write_c(tgModule *m, tgBytes *out) {
	tgBytes structs, decls, defs, aliases;
	memset(&aliases, 0, sizeof(aliases));
	memset(&structs, 0, sizeof(structs));
	memset(&decls, 0, sizeof(decls));
	memset(&defs, 0, sizeof(defs));
	tgCRelocRef *sorted_relocs = NULL;
	isize nrelocs = m->relocs.count;
	if (nrelocs > 0) {
		sorted_relocs = (tgCRelocRef *)tg_c_malloc((usize)nrelocs * sizeof(tgCRelocRef));
		for (isize i = 0; i < nrelocs; i++) {
			sorted_relocs[i].section = m->relocs.data[i].section;
			sorted_relocs[i].offset = m->relocs.data[i].offset;
			sorted_relocs[i].index = (i32)i;
		}
		qsort(sorted_relocs, (usize)nrelocs, sizeof(tgCRelocRef), tg_c_reloc_cmp);
	}
	bool ok = true;
	for (i32 i = 0; i < (i32)m->symbols.count && ok; i++) {
		tgSymbol const *s = &m->symbols.data[i];
		i32 data = s->alias_of != 0 ? (i32)(tg_alias_target(m, i) - m->symbols.data) : i;
		if (s->flags & tgSymbolFlag_Declared) continue; // the header declares it
		// C23 has no tentative definition of a thread local: a static one is only defined,
		// which is before the procedures, and no data's initializer can name it
		bool own_tls = (s->flags & tgSymbolFlag_TLS) && !(s->flags & tgSymbolFlag_Global) && s->alias_of == 0 &&
			s->common_align == 0 && s->section != tgSection_Undef && !tg_c_is_func(m, i);
		if (tg_c_is_func(m, data)) {
			tg_c_proto(m, &decls, i, NULL);
		} else if (!own_tls) {
			tg_c_data_decl(m, &decls, i, data, false);
		}
		if (s->alias_of != 0) {
			tg_c_puts(&decls, " TYG_ALIAS(");
			tg_c_string(&decls, tg_c_sym_name(m, data));
			tg_c_puts(&decls, ")");
		}
		if (!own_tls) tg_c_puts(&decls, ";\n");
		if (s->alias_of != 0) {
			// Mach-O: the real linker names, as an asm label may rename the C ones
			tg_c_puts(&aliases, "TYG_MACHO_ALIAS(");
			tg_c_string(&aliases, s->name);
			tg_c_puts(&aliases, ", ");
			tg_c_string(&aliases, m->symbols.data[data].name);
			tg_c_puts(&aliases, ")\n");
			// the Mach-O writer's rule: only a global alias is external, private when hidden and not exported
			if (s->flags & tgSymbolFlag_Global) {
				bool priv = (s->flags & tgSymbolFlag_Hidden) && !(s->flags & tgSymbolFlag_Export);
				tg_c_macho_dir(&aliases, priv ? ".private_extern" : ".globl", s->name);
				if (s->flags & tgSymbolFlag_Weak) tg_c_macho_dir(&aliases, ".weak_definition", s->name);
			}
		}
		if (s->alias_of != 0) {
			// MSVC binds aliases via /alternatename
			tg_c_printf(&decls, "TYG_ALTERNATE_NAME(%s, ", tg_c_sym_name(m, i).text);
			tg_c_string(&decls, tg_c_sym_name(m, data));
			tg_c_puts(&decls, ")\n");
		} else if (s->section == tgSection_Undef && s->common_align == 0 && tg_c_sym_name(m, i).text != s->name.text) {
			// MSVC has no asm labels
			tg_c_printf(&decls, "TYG_ALTERNATE_NAME(%s, ", tg_c_sym_name(m, i).text);
			tg_c_string(&decls, s->name);
			tg_c_puts(&decls, ")\n");
		}
		if (s->alias_of != 0 || s->common_align != 0 || s->section == tgSection_Undef || tg_c_is_func(m, i)) continue;
		tg_c_data_decl(m, &defs, i, i, true);
		if (tg_section_is_nobits(m, s->section)) tg_c_puts(&defs, " = {0}");
		else ok = tg_c_data_struct(m, &structs, &defs, i, sorted_relocs, nrelocs);
		tg_c_puts(&defs, ";\n");
	}
	free(sorted_relocs);
	if (ok) {
		static char const *const archs[] = {"X64", "ARM64", NULL};
		static char const *const oses[] = {"LINUX", "DARWIN", "WINDOWS", NULL};
		tg_c_puts(out, "/* Generated by tinygen. */\n");
		if (m->target.arch < TYG_ARCH_ANY && archs[m->target.arch] != NULL) {
			tg_c_printf(out, "#define TYG_TARGET_%s 1\n", archs[m->target.arch]);
		}
		if (m->target.os < TYG_OS_ANY && oses[m->target.os] != NULL) {
			tg_c_printf(out, "#define TYG_TARGET_%s 1\n", oses[m->target.os]);
		}
		tg_c_puts(out, tg_c_prelude_1);
		tg_c_puts(out, tg_c_prelude_1b);
		tg_c_puts(out, tg_c_prelude_2);
		if (m->c_uses & tgCUse_Atomics) tg_c_atomics_prelude(out);
		if (m->c_uses & tgCUse_Intrin) tg_c_puts(out, tg_c_intrin_prelude);
		if (m->c_uses & tgCUse_Ovf) tg_c_ovf_prelude(out);
		if (m->c_uses & tgCUse_Va) {
			// C99 has no alignof, so check the offset after a single byte.
			tg_c_puts(out, "struct tyg_va_probe { char pad; va_list ap; };\n");
			tg_c_printf(out, "typedef char tyg_va_size[sizeof(va_list) <= %lld ? 1 : -1];\n", (long long)tyg_va_list_size(m));
			tg_c_printf(out, "typedef char tyg_va_align[offsetof(struct tyg_va_probe, ap) <= %lld ? 1 : -1];\n", (long long)tyg_va_list_align(m));
		}
		if (m->c_uses & tgCUse_Ld) {
			// the C compiler's long double has the size the module laid it out with
			tg_c_printf(out, "typedef char tyg_f80_size[sizeof(TYG_F80) == %lld ? 1 : -1];\n", (long long)tyg_type_size(tyg_type_scalar(m, TYG_F80)));
			tg_c_puts(out, tg_c_ld_prelude);
		}
		tg_array_add_elems(out, m->c_header.data, m->c_header.count);
		tg_array_add_elems(out, m->c_types.data, m->c_types.count);
		if (m->c_dtypes.count > 0) tg_c_puts(out, "/* the debug types */\n");
		tg_array_add_elems(out, m->c_dtypes.data, m->c_dtypes.count);
		if (structs.count > 0) {
			tg_c_puts(out, "#pragma pack(push, 1)\n");
			tg_array_add_elems(out, structs.data, structs.count);
			tg_c_puts(out, "#pragma pack(pop)\n");
		}
		tg_array_add_elems(out, decls.data, decls.count);
		tg_array_add_elems(out, defs.data, defs.count);
		tg_c_write_procs(m, out);
		tg_array_add_elems(out, aliases.data, aliases.count);
	}
	tg_array_free(&aliases);
	tg_array_free(&structs);
	tg_array_free(&decls);
	tg_array_free(&defs);
	return ok;
}
