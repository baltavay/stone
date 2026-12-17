// Primitives the rest of tinygen is written in: sized integers, strings, the
// arena, growable arrays, byte buffers and hash maps.
//
// tinygen is a unity build: tinygen.c includes every other .c file, so everything
// that is not public API is static. Names start with tg_ (types with tg) where the code is
// shared, and with x64_ or a64_ in the files of one architecture.
#ifndef TG_BASE_H
#define TG_BASE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <setjmp.h>

typedef int8_t    i8;
typedef int16_t   i16;
typedef int32_t   i32;
typedef int64_t   i64;
typedef uint8_t   u8;
typedef uint16_t  u16;
typedef uint32_t  u32;
typedef uint64_t  u64;
typedef ptrdiff_t isize;
typedef size_t    usize;
typedef float     f32;
typedef double    f64;

#define tg_cast(T) (T)
#define tg_count_of(a) ((isize)(sizeof(a)/sizeof((a)[0])))

#if defined(_MSC_VER)
	#if defined(__clang__) // clang-cl
		#define TG_INTERNAL static __attribute__((unused))
	#else
		#define TG_INTERNAL static
	#endif
	#define TG_NORETURN __declspec(noreturn)
	#define TG_FORCEINLINE static __forceinline
	#define TG_FALLTHROUGH ((void)0)
#else
	#define TG_INTERNAL static __attribute__((unused))
	#define TG_NORETURN __attribute__((noreturn))
	#define TG_FORCEINLINE static inline __attribute__((always_inline, unused))
	#if defined(__has_attribute)
		#if __has_attribute(fallthrough)
			#define TG_FALLTHROUGH __attribute__((fallthrough))
		#else
			#define TG_FALLTHROUGH ((void)0)
		#endif
	#else
		#define TG_FALLTHROUGH ((void)0)
	#endif
#endif

// Out of memory and broken internal limits abort: every malloc, calloc and realloc is checked
// with TG_ASSERT, which ends here. An embedder that wants another policy (longjmp out, log and
// exit) defines TG_ABORT before including tinygen.c. It must not return.
#ifndef TG_ABORT
#define TG_ABORT() abort()
#endif

TG_NORETURN TG_INTERNAL void tg_assert_fail(char const *file, int line, char const *cond, char const *msg) {
	fprintf(stderr, "tinygen: %s:%d: assertion failed: %s%s%s\n", file, line, cond, msg ? ": " : "", msg ? msg : "");
	TG_ABORT();
	abort(); // a TG_ABORT that returns is a bug; this keeps the function noreturn
}

#define TG_ASSERT(c) do { if (!(c)) tg_assert_fail(__FILE__, __LINE__, #c, NULL); } while (0)
#define TG_ASSERT_MSG(c, msg) do { if (!(c)) tg_assert_fail(__FILE__, __LINE__, #c, (msg)); } while (0)
#define TG_PANIC(msg) tg_assert_fail(__FILE__, __LINE__, "panic", (msg))

#define tg_max(a, b) ((a) > (b) ? (a) : (b))
#define tg_min(a, b) ((a) < (b) ? (a) : (b))
#define tg_clamp(x, lo, hi) tg_min(tg_max((x), (lo)), (hi))
#define tg_swap(T, a, b) do { T tg__swap_tmp = (a); (a) = (b); (b) = tg__swap_tmp; } while (0)

TG_INTERNAL i64 tg_align_up(i64 x, i64 a) { return (x + a - 1) & ~(a - 1); }
// x rounded up to a multiple of a, which need not be a power of two. Unlike tg_align_up, a
// negative x rounds toward zero.
TG_INTERNAL i64 tg_round_up(i64 x, i64 a) { return (x + a - 1) / a * a; }
TG_INTERNAL bool tg_is_pow2(i64 x) { return x > 0 && (x & (x - 1)) == 0; }
TG_INTERNAL i64 tg_next_pow2(i64 x) {
	if (x <= 1) return 1;
	if (x > ((i64)1 << 62)) return (i64)1 << 62;
	i64 p = 1;
	while (p < x) p <<= 1;
	return p;
}

////////////////////////////////////////////////////////////////
// Strings: not owned, not zero terminated
////////////////////////////////////////////////////////////////

typedef struct tgString {
	char const *text;
	isize       len;
} tgString;

#define tg_str_lit(s) tg_str_make((s), (isize)(sizeof(s) - 1))

TG_INTERNAL tgString tg_str(char const *s) { tgString r; r.text = s; r.len = s ? (isize)strlen(s) : 0; return r; }
TG_INTERNAL tgString tg_str_make(char const *s, isize len) { tgString r; r.text = s; r.len = len; return r; }
TG_INTERNAL bool tg_str_eq(tgString a, tgString b) { return a.len == b.len && (a.len == 0 || memcmp(a.text, b.text, (usize)a.len) == 0); }
TG_INTERNAL bool tg_str_has_prefix(tgString s, tgString p) { return s.len >= p.len && memcmp(s.text, p.text, (usize)p.len) == 0; }

// MurmurHash64A, eight bytes a step: mangled names are long.
TG_INTERNAL u64 tg_hash_bytes(void const *data, isize len) {
	u64 const k_m = 0xc6a4a7935bd1e995ull;
	u64 h = 0x9747b28cull ^ ((u64)len * k_m);
	u8 const *p = (u8 const *)data;
	for (isize i = 0; i + 8 <= len; i += 8) {
		u64 k;
		memcpy(&k, p + i, 8);
		k *= k_m;
		k ^= k >> 47;
		k *= k_m;
		h ^= k;
		h *= k_m;
	}
	p += len & ~(isize)7;
	switch (len & 7) {
	case 7: h ^= (u64)p[6] << 48; TG_FALLTHROUGH;
	case 6: h ^= (u64)p[5] << 40; TG_FALLTHROUGH;
	case 5: h ^= (u64)p[4] << 32; TG_FALLTHROUGH;
	case 4: h ^= (u64)p[3] << 24; TG_FALLTHROUGH;
	case 3: h ^= (u64)p[2] << 16; TG_FALLTHROUGH;
	case 2: h ^= (u64)p[1] << 8;  TG_FALLTHROUGH;
	case 1: h ^= (u64)p[0]; h *= k_m;
	}
	h ^= h >> 47;
	h *= k_m;
	h ^= h >> 47;
	return h;
}

TG_INTERNAL u64 tg_hash_u64(u64 x) {
	x ^= x >> 33; x *= 0xff51afd7ed558ccdull;
	x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ull;
	x ^= x >> 33;
	return x;
}

////////////////////////////////////////////////////////////////
// Arena: a bump allocator for everything that lives while one procedure is
// built and lowered. Reset keeps the memory. Memory comes back zeroed.
////////////////////////////////////////////////////////////////

typedef struct tgArenaChunk {
	u8 *  base;
	isize size;
} tgArenaChunk;

typedef struct tgArena {
	tgArenaChunk *chunks;
	isize          chunk_count;
	isize          chunk_cap;
	isize          curr;
	isize          used;
	isize          chunk_size; // 0: 4 MB
} tgArena;

typedef struct tgArenaMark {
	isize curr;
	isize used;
} tgArenaMark;

TG_INTERNAL void *tg_arena_alloc_raw(tgArena *a, isize size, isize align) {
	if (align < 1) align = 1;
	// the chunk size below is size + align (and the in-chunk offsets add to size): keep them from overflowing
	if (size < 0 || size > (isize)(((usize)-1 >> 2)) || align > (isize)(((usize)-1 >> 2))) TG_PANIC("allocation too large");
	for (;;) {
		if (a->curr < a->chunk_count) {
			tgArenaChunk *c = &a->chunks[a->curr];
			uintptr_t cur = (uintptr_t)(c->base + a->used);
			uintptr_t aligned = (cur + (uintptr_t)align - 1) & ~((uintptr_t)align - 1);
			isize start = a->used + (isize)(aligned - cur);
			if (start + size <= c->size) {
				a->used = start + size;
				return c->base + start;
			}
			a->curr += 1;
			a->used = 0;
			continue;
		}
		if (a->chunk_count == a->chunk_cap) {
			a->chunk_cap = a->chunk_cap ? 2*a->chunk_cap : 16;
			a->chunks = (tgArenaChunk *)realloc(a->chunks, (usize)a->chunk_cap * sizeof(tgArenaChunk));
			TG_ASSERT_MSG(a->chunks != NULL, "out of memory");
		}
		tgArenaChunk c;
		c.size = tg_max(size + align, a->chunk_size ? a->chunk_size : (isize)(4 << 20));
		c.base = (u8 *)malloc((usize)c.size);
		TG_ASSERT_MSG(c.base != NULL, "out of memory");
		a->chunks[a->chunk_count++] = c;
	}
}

TG_INTERNAL void *tg_arena_alloc(tgArena *a, isize size, isize align) {
	void *p = tg_arena_alloc_raw(a, size, align);
	if (size > 0) memset(p, 0, (usize)size);
	return p;
}

// The new size of an allocation; the part past the old size is not zeroed. The last
// allocation grows in place.
TG_INTERNAL void *tg_arena_resize(tgArena *a, void *old_memory, isize old_size, isize size, isize align) {
	if (old_memory != NULL && a->curr < a->chunk_count) {
		tgArenaChunk *c = &a->chunks[a->curr];
		uintptr_t om = (uintptr_t)old_memory, base = (uintptr_t)c->base;
		if (om >= base && om <= base + (uintptr_t)c->size) {
			isize start = (isize)(om - base);
			if (start + old_size == a->used && size >= 0 && size <= c->size - start) {
				a->used = start + size;
				return old_memory;
			}
		}
	}
	u8 *p = (u8 *)tg_arena_alloc_raw(a, size, align);
	isize copy = tg_min(old_size, size);
	if (old_memory != NULL && copy > 0) memmove(p, old_memory, (usize)copy);
	return p;
}

TG_INTERNAL void tg_arena_reset(tgArena *a) { a->curr = 0; a->used = 0; }
TG_INTERNAL tgArenaMark tg_arena_mark(tgArena *a) { tgArenaMark m; m.curr = a->curr; m.used = a->used; return m; }
// Frees everything allocated since the mark.
TG_INTERNAL void tg_arena_release(tgArena *a, tgArenaMark m) { a->curr = m.curr; a->used = m.used; }

TG_INTERNAL void tg_arena_free(tgArena *a) {
	for (isize i = 0; i < a->chunk_count; i++) free(a->chunks[i].base);
	free(a->chunks);
	memset(a, 0, sizeof(*a));
}

#define tg_alloc_item(a, T) ((T *)tg_arena_alloc((a), (isize)sizeof(T), 16))
#define tg_alloc_items(a, T, n) ((T *)tg_arena_alloc((a), (isize)sizeof(T)*(isize)(n), 16))

// A copy of the string in the given arena, zero terminated.
TG_INTERNAL tgString tg_str_dup_arena(tgArena *a, tgString s) {
	char *p = (char *)tg_arena_alloc(a, s.len + 1, 1);
	if (s.len) memcpy(p, s.text, (usize)s.len);
	return tg_str_make(p, s.len);
}

////////////////////////////////////////////////////////////////
// Growable arrays
//
// Declare an array type with TG_ARRAY(Name, T). Its memory comes from `arena`
// when that is set, else from the heap. Index with a.data[i]. Growing leaves the new
// capacity as it is: items past the count are not zeroed until they are added.
////////////////////////////////////////////////////////////////

#define TG_ARRAY(Name, T) typedef struct Name { T *data; isize count; isize cap; tgArena *arena; } Name

// The largest item count of an array of this item size, so that cap * elem_size fits an isize.
TG_INTERNAL isize tg__array_max_cap(isize elem_size) {
	return (isize)(((usize)-1 >> 1) / (usize)elem_size);
}

TG_INTERNAL void tg__array_grow(void **data, isize *cap, tgArena *arena, isize need, isize elem_size, isize elem_align) {
	if (need <= *cap) return;
	isize max_cap = tg__array_max_cap(elem_size);
	if (need > max_cap) TG_PANIC("array too large");
	// double until it fits; never past max_cap, so the doubling cannot overflow
	isize new_cap = *cap ? *cap : 8;
	while (new_cap < need) new_cap = new_cap > max_cap / 2 ? max_cap : new_cap * 2;
	if (arena) {
		*data = tg_arena_resize(arena, *data, *cap * elem_size, new_cap * elem_size, elem_align);
	} else {
		void *p = realloc(*data, (usize)(new_cap * elem_size));
		TG_ASSERT_MSG(p != NULL, "out of memory");
		*data = p;
	}
	*cap = new_cap;
}

// The capacity check is inline: appends call this for every item.
#define tg_array_reserve(a, n) \
	((n) > (a)->cap ? tg__array_grow((void **)&(a)->data, &(a)->cap, (a)->arena, (n), (isize)sizeof(*(a)->data), 16) : (void)0)

#define tg_array_add(a, v) \
	(tg_array_reserve((a), (a)->count + 1), (a)->data[(a)->count++] = (v))

TG_INTERNAL void *tg__array_push_zero(void **data, isize *count, isize *cap, tgArena *arena, isize n, isize elem_size) {
	if (n <= 0) return *data ? (u8 *)*data + (*count) * elem_size : NULL;
	if (*count + n > *cap) tg__array_grow(data, cap, arena, *count + n, elem_size, 16);
	void *p = (u8 *)*data + (*count) * elem_size;
	memset(p, 0, (usize)(elem_size * n));
	*count += n;
	return p;
}

TG_INTERNAL void tg__array_add_elems(void **data, isize *count, isize *cap, tgArena *arena, void const *ptr, isize n, isize elem_size) {
	if (n <= 0) return;
	if (*count + n > *cap) tg__array_grow(data, cap, arena, *count + n, elem_size, 16);
	memcpy((u8 *)*data + (*count) * elem_size, ptr, (usize)(elem_size * n));
	*count += n;
}

// Appends n zeroed items and returns a pointer to the first.
#define tg_array_push_zero(a, n) \
	tg__array_push_zero((void **)&(a)->data, &(a)->count, &(a)->cap, (a)->arena, (n), (isize)sizeof(*(a)->data))

#define tg_array_add_elems(a, ptr, n) \
	tg__array_add_elems((void **)&(a)->data, &(a)->count, &(a)->cap, (a)->arena, (ptr), (n), (isize)sizeof(*(a)->data))

// Sets the count; new items are zeroed.
#define tg_array_resize(a, n) do { \
	isize tg__n = (n); \
	tg_array_reserve((a), tg__n); \
	if (tg__n > (a)->count) memset(&(a)->data[(a)->count], 0, sizeof(*(a)->data) * (usize)(tg__n - (a)->count)); \
	(a)->count = tg__n; \
} while (0)

#define tg_array_pop(a)   ((a)->data[--(a)->count])
#define tg_array_last(a)  (&(a)->data[(a)->count - 1])
#define tg_array_clear(a) ((a)->count = 0)
#define tg_array_free(a)  do { if (!(a)->arena) free((a)->data); (a)->data = NULL; (a)->count = (a)->cap = 0; } while (0)

// An array of n zeroed items in the given arena (or heap when arena is NULL).
#define tg_array_make(ar, a, n) do { \
	memset((a), 0, sizeof(*(a))); \
	(a)->arena = (ar); \
	tg_array_resize((a), (n)); \
} while (0)

// An array of n items the caller fills, in the given arena (or heap when arena is NULL).
#define tg_array_make_uninit(ar, a, n) do { \
	isize tg__un = (n); \
	memset((a), 0, sizeof(*(a))); \
	(a)->arena = (ar); \
	tg_array_reserve((a), tg__un); \
	(a)->count = tg__un; \
} while (0)

// tg_array_make_uninit with every byte 0xff: -1 in each item of a signed integer array.
#define tg_array_make_ones(ar, a, n) do { \
	tg_array_make_uninit((ar), (a), (n)); \
	if ((a)->count > 0) memset((a)->data, 0xff, sizeof(*(a)->data) * (usize)(a)->count); \
} while (0)

// An array of n zeroed items in the given arena, with room for c.
#define tg_array_make_cap(ar, a, n, c) do { \
	tg_array_make((ar), (a), (n)); \
	tg_array_reserve((a), (c)); \
} while (0)

// A view of items owned elsewhere.
#define TG_SLICE(Name, T) typedef struct Name { T *data; isize count; } Name

// A copy of an array's items in the given arena, as a slice of type SliceT.
#define tg_slice_from_array(ar, SliceT, a, out) do { \
	(out)->count = (a)->count; \
	(out)->data = NULL; \
	if ((a)->count) { \
		*(void **)&(out)->data = tg_arena_alloc((ar), (isize)sizeof(*(a)->data) * (a)->count, 16); \
		memcpy((out)->data, (a)->data, sizeof(*(a)->data) * (usize)(a)->count); \
	} \
} while (0)

TG_ARRAY(tgBytes, u8);
TG_ARRAY(tgI8Array, i8);
TG_ARRAY(tgI32Array, i32);
TG_ARRAY(tgI64Array, i64);
TG_ARRAY(tgU32Array, u32);
TG_ARRAY(tgBoolArray, bool);
TG_ARRAY(tgIsizeArray, isize);
TG_ARRAY(tgStringArray, tgString);
TG_SLICE(tgI32Slice, i32);
TG_SLICE(tgI64Slice, i64);
TG_SLICE(tgU8Slice, u8);

////////////////////////////////////////////////////////////////
// Byte buffers: tgb_ appends to a tgBytes, little endian. The object and debug info
// writers are written in these.
////////////////////////////////////////////////////////////////

TG_INTERNAL void tg_put_u16(u8 *p, u16 v) {
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
}
TG_INTERNAL void tg_put_u32(u8 *p, u32 v) {
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}
TG_INTERNAL void tg_put_u64(u8 *p, u64 v) {
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
	p[4] = (u8)(v >> 32);
	p[5] = (u8)(v >> 40);
	p[6] = (u8)(v >> 48);
	p[7] = (u8)(v >> 56);
}
TG_INTERNAL u32 tg_get_u32(u8 const *p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

TG_INTERNAL void tgb_u8 (tgBytes *b, u8  v) { tg_array_add(b, v); }
TG_INTERNAL void tgb_u16(tgBytes *b, u16 v) {
	u8 buf[2];
	tg_put_u16(buf, v);
	tg_array_add_elems(b, buf, 2);
}
TG_INTERNAL void tgb_u32(tgBytes *b, u32 v) {
	u8 buf[4];
	tg_put_u32(buf, v);
	tg_array_add_elems(b, buf, 4);
}
TG_INTERNAL void tgb_u64(tgBytes *b, u64 v) {
	u8 buf[8];
	tg_put_u64(buf, v);
	tg_array_add_elems(b, buf, 8);
}
TG_INTERNAL void tgb_bytes(tgBytes *b, void const *p, isize n) { if (n > 0) tg_array_add_elems(b, (u8 const *)p, n); }
TG_INTERNAL void tgb_str(tgBytes *b, tgString s) {
	tgb_bytes(b, s.text, s.len);
	tg_array_add(b, (u8)0);
}
TG_INTERNAL void tgb_cstr(tgBytes *b, char const *s) {
	tgb_str(b, tg_str(s));
}
TG_INTERNAL void tgb_uleb(tgBytes *b, u64 v) {
	do {
		u8 byte = v & 0x7f;
		v >>= 7;
		if (v != 0) byte |= 0x80;
		tg_array_add(b, byte);
	} while (v != 0);
}
TG_INTERNAL void tgb_sleb(tgBytes *b, i64 v) {
	bool more = true;
	while (more) {
		u8 byte = v & 0x7f;
		v >>= 7;
		if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0)) {
			more = false;
		} else {
			byte |= 0x80;
		}
		tg_array_add(b, byte);
	}
}
TG_INTERNAL void tgb_align(tgBytes *b, isize align, u8 fill) {
	if (align <= 1) return;
	isize rem = b->count % align;
	if (rem == 0) return;
	isize pad = align - rem;
	tg_array_reserve(b, b->count + pad);
	memset(b->data + b->count, fill, (usize)pad);
	b->count += pad;
}
TG_INTERNAL void tgb_patch_u32(tgBytes *b, isize at, u32 v) {
	b->data[at + 0] = (u8)v;
	b->data[at + 1] = (u8)(v >> 8);
	b->data[at + 2] = (u8)(v >> 16);
	b->data[at + 3] = (u8)(v >> 24);
}

////////////////////////////////////////////////////////////////
// Hash maps: u64 keys (integers, pointers) and string keys, i64 values.
// Open addressing with linear probing. The heap holds them.
////////////////////////////////////////////////////////////////

typedef struct tgMapSlot {
	u64  key;
	i64  value;
	bool used;
} tgMapSlot;

typedef struct tgMap {
	tgMapSlot *slots;
	isize       cap;   // a power of two, or 0
	isize       count;
} tgMap;

TG_INTERNAL void tg_map_set(tgMap *m, u64 key, i64 value);

TG_INTERNAL void tg__map_grow(tgMap *m) {
	tgMapSlot *old = m->slots;
	isize old_cap = m->cap;
	m->cap = old_cap ? old_cap * 2 : 16;
	m->slots = (tgMapSlot *)calloc((usize)m->cap, sizeof(tgMapSlot));
	TG_ASSERT_MSG(m->slots != NULL, "out of memory");
	m->count = 0;
	for (isize i = 0; i < old_cap; i++) {
		if (old[i].used) tg_map_set(m, old[i].key, old[i].value);
	}
	free(old);
}

TG_INTERNAL i64 *tg_map_get(tgMap *m, u64 key) {
	if (m->cap == 0) return NULL;
	isize mask = m->cap - 1;
	for (isize i = (isize)(tg_hash_u64(key) & (u64)mask);; i = (i + 1) & mask) {
		tgMapSlot *s = &m->slots[i];
		if (!s->used) return NULL;
		if (s->key == key) return &s->value;
	}
}

TG_INTERNAL void tg_map_set(tgMap *m, u64 key, i64 value) {
	if ((m->count + 1) * 4 >= m->cap * 3) tg__map_grow(m);
	isize mask = m->cap - 1;
	for (isize i = (isize)(tg_hash_u64(key) & (u64)mask);; i = (i + 1) & mask) {
		tgMapSlot *s = &m->slots[i];
		if (!s->used) { s->used = true; s->key = key; s->value = value; m->count++; return; }
		if (s->key == key) { s->value = value; return; }
	}
}

TG_INTERNAL void tg_map_clear(tgMap *m) {
	if (m->slots) memset(m->slots, 0, (usize)m->cap * sizeof(tgMapSlot));
	m->count = 0;
}

TG_INTERNAL void tg_map_free(tgMap *m) { free(m->slots); memset(m, 0, sizeof(*m)); }

// String keys: the entries are dense, in insertion order, and the table only holds a tag of
// each hash and the entry's index. Probing reads 8 bytes a slot, and growing rebuilds only
// the table.
typedef struct tgStrMapEntry {
	tgString key;   // in the map's arena
	u64      hash;
	i64      value;
} tgStrMapEntry;

typedef struct tgStrMapSlot {
	u32 tag;   // the hash's high half
	u32 entry; // index + 1, 0 when empty
} tgStrMapSlot;

typedef struct tgStrMap {
	tgStrMapSlot * slots;
	isize          cap;     // a power of two, or 0
	tgStrMapEntry *entries;
	isize          count;
	isize          entry_cap;
	tgArena        keys;
} tgStrMap;

TG_INTERNAL u64 tg_strmap_hash(tgString key) { return tg_hash_bytes(key.text, key.len); }

// Lookups and inserts by a hash from tg_strmap_hash, for a caller that does both.
TG_INTERNAL i64 *tg_strmap_get_hashed(tgStrMap *m, tgString key, u64 h) {
	if (m->cap == 0) return NULL;
	isize mask = m->cap - 1;
	u32 tag = (u32)(h >> 32);
	for (isize i = (isize)(h & (u64)mask);; i = (i + 1) & mask) {
		tgStrMapSlot s = m->slots[i];
		if (s.entry == 0) return NULL;
		if (s.tag == tag) {
			tgStrMapEntry *e = &m->entries[s.entry - 1];
			if (e->hash == h && tg_str_eq(e->key, key)) return &e->value;
		}
	}
}

TG_INTERNAL i64 *tg_strmap_get(tgStrMap *m, tgString key) {
	return tg_strmap_get_hashed(m, key, tg_strmap_hash(key));
}

TG_INTERNAL void tg__strmap_place(tgStrMap *m, u64 h, u32 entry) {
	isize mask = m->cap - 1;
	for (isize i = (isize)(h & (u64)mask);; i = (i + 1) & mask) {
		if (m->slots[i].entry == 0) {
			m->slots[i].tag = (u32)(h >> 32);
			m->slots[i].entry = entry;
			return;
		}
	}
}

TG_INTERNAL void tg__strmap_set(tgStrMap *m, tgString key, u64 h, i64 value, bool copy_key) {
	if ((m->count + 1) * 4 >= m->cap * 3) {
		free(m->slots);
		m->cap = m->cap ? m->cap * 2 : 16;
		m->slots = (tgStrMapSlot *)calloc((usize)m->cap, sizeof(tgStrMapSlot));
		TG_ASSERT_MSG(m->slots != NULL, "out of memory");
		for (isize i = 0; i < m->count; i++) tg__strmap_place(m, m->entries[i].hash, (u32)(i + 1));
	}
	u32 tag = (u32)(h >> 32);
	isize mask = m->cap - 1;
	isize slot = (isize)(h & (u64)mask);
	for (;; slot = (slot + 1) & mask) {
		u32 entry = m->slots[slot].entry;
		if (entry == 0) break;
		if (m->slots[slot].tag != tag) continue;
		tgStrMapEntry *e = &m->entries[entry - 1];
		if (e->key.len == key.len && (key.len == 0 || memcmp(e->key.text, key.text, (usize)key.len) == 0)) {
			e->value = value;
			return;
		}
	}
	if (m->count == m->entry_cap) {
		m->entry_cap = m->entry_cap ? m->entry_cap * 2 : 16;
		m->entries = (tgStrMapEntry *)realloc(m->entries, (usize)m->entry_cap * sizeof(tgStrMapEntry));
		TG_ASSERT_MSG(m->entries != NULL, "out of memory");
	}
	tgString stored = key;
	if (copy_key) {
		if (m->keys.chunk_size == 0) m->keys.chunk_size = 64 << 10;
		char *text = (char *)tg_arena_alloc_raw(&m->keys, key.len + 1, 1);
		if (key.len) memcpy(text, key.text, (usize)key.len);
		text[key.len] = 0;
		stored = tg_str_make(text, key.len);
	}
	tgStrMapEntry *e = &m->entries[m->count];
	e->key = stored;
	e->hash = h;
	e->value = value;
	m->count += 1;
	m->slots[slot].tag = tag;
	m->slots[slot].entry = (u32)m->count;
}

TG_INTERNAL void tg_strmap_set_hashed(tgStrMap *m, tgString key, u64 h, i64 value) {
	tg__strmap_set(m, key, h, value, true);
}

TG_INTERNAL void tg_strmap_set_owned_hashed(tgStrMap *m, tgString key, u64 h, i64 value) {
	tg__strmap_set(m, key, h, value, false);
}

TG_INTERNAL void tg_strmap_set(tgStrMap *m, tgString key, i64 value) {
	tg_strmap_set_hashed(m, key, tg_strmap_hash(key), value);
}

TG_INTERNAL void tg_strmap_free(tgStrMap *m) {
	free(m->slots);
	free(m->entries);
	tg_arena_free(&m->keys);
	memset(m, 0, sizeof(*m));
}

////////////////////////////////////////////////////////////////
// Sorting
////////////////////////////////////////////////////////////////

typedef int (*tgCompareProc)(void const *a, void const *b);
#define tg_sort(data, count, cmp) qsort((data), (usize)(count), sizeof(*(data)), (cmp))

#endif
