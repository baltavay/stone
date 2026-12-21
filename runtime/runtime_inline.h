#ifndef STONE_RUNTIME_INLINE_H
#define STONE_RUNTIME_INLINE_H

#include "runtime.h"
#include "runtime_arena.h"
#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__))
#include <emmintrin.h>
#endif

/* Inline array fast paths for generated C. Bounds failures fall back to the
   out-of-line panic path in runtime.c. Native tinygen objects link against
   the external stone_array_*_fast definitions instead. */
static inline int64_t stone_array_get_fast(void *array, int64_t index) {
    StoneArray *a = (StoneArray *)array;
    if (STONE_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        return a->data[index];
    }
    stone_array_oob(array, index);
}

static inline void stone_array_set_fast(void *array, int64_t index, int64_t value) {
    StoneArray *a = (StoneArray *)array;
    if (STONE_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        a->data[index] = value;
        return;
    }
    stone_array_oob(array, index);
}

static inline int64_t stone_array_get_unchecked(void *array, int64_t index) {
    StoneArray *a = (StoneArray *)array;
    return a->data[index];
}

static inline void stone_array_set_unchecked(void *array, int64_t index, int64_t value) {
    StoneArray *a = (StoneArray *)array;
    a->data[index] = value;
}

static inline int64_t stone_array_len_fast(void *array) {
    StoneArray *a = (StoneArray *)array;
    return a != NULL ? a->len : 0;
}

static STONE_FORCE_INLINE void *stone_inline_alloc(size_t size) {
    StoneArenaChunk *c = stone_arena_fast_cur;
    if (STONE_LIKELY(c != NULL)) {
        if (size == 0) size = 1;
        size = (size + 15u) & ~(size_t)15u;
        if (STONE_LIKELY(size <= c->cap - c->used)) {
            void *out = c->data + c->used;
            c->used += size;
            return out;
        }
    }
    return stone_mem_alloc_raw(size);
}

static STONE_FORCE_INLINE void *stone_str_concat_fast(void *a, void *b) {
    StoneString *sa = (StoneString *)a;
    StoneString *sb = (StoneString *)b;
    int64_t la = sa != NULL ? sa->len : 0;
    int64_t lb = sb != NULL ? sb->len : 0;
    if (la == 0) return b;
    if (lb == 0) return a;
    void *mem = stone_inline_alloc(sizeof(StoneString) + (size_t)(la + lb) + 1);
    StoneString *s = (StoneString *)mem;
    char *buf = (char *)(s + 1);
    memcpy(buf, sa->data, (size_t)la);
    memcpy(buf + la, sb->data, (size_t)lb);
    buf[la + lb] = '\0';
    s->len = la + lb;
    s->data = buf;
    s->hash = 0;
    s->json_cache = NULL;
    return s;
}

static STONE_FORCE_INLINE int8_t stone_str_eq_fast(void *a, void *b) {
    StoneString *sa = (StoneString *)a;
    StoneString *sb = (StoneString *)b;
    if (sa == sb) return 1;
    if (sa == NULL || sb == NULL || sa->len != sb->len) return 0;
    int64_t n = sa->len;
    const char *pa = sa->data;
    const char *pb = sb->data;
    if (n == 0) return 1;
    if (n >= 8) {
        uint64_t x, y;
        memcpy(&x, pa, 8);
        memcpy(&y, pb, 8);
        if (x != y) return 0;
        if (n > 16) return memcmp(pa + 8, pb + 8, (size_t)n - 8) == 0 ? 1 : 0;
        memcpy(&x, pa + n - 8, 8);
        memcpy(&y, pb + n - 8, 8);
        return x == y ? 1 : 0;
    }
    if (n >= 4) {
        uint32_t x, y;
        memcpy(&x, pa, 4);
        memcpy(&y, pb, 4);
        if (x != y) return 0;
        memcpy(&x, pa + n - 4, 4);
        memcpy(&y, pb + n - 4, 4);
        return x == y ? 1 : 0;
    }
    if (n >= 2) {
        uint16_t x, y;
        memcpy(&x, pa, 2);
        memcpy(&y, pb, 2);
        if (x != y) return 0;
        return pa[n - 1] == pb[n - 1] ? 1 : 0;
    }
    return pa[0] == pb[0] ? 1 : 0;
}

static STONE_FORCE_INLINE int64_t stone_json_from_string_fast(void *value) {
    if (value != NULL) {
        StoneString *ts = (StoneString *)value;
        void *cached = __atomic_load_n(&ts->json_cache, __ATOMIC_ACQUIRE);
        if (STONE_LIKELY(cached != NULL)) return (int64_t)(intptr_t)cached;
    }
    return stone_json_from_string(value);
}

static STONE_FORCE_INLINE int64_t stone_str_hash_fast(void *s) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || str->data == NULL) return 0;
    uint64_t cached = __atomic_load_n(&str->hash, __ATOMIC_RELAXED);
    if (STONE_LIKELY(cached != 0 && cached != UINT64_C(0xffffffffffffffff))) return (int64_t)cached;
    return stone_str_hash(s);
}

static STONE_FORCE_INLINE int64_t stone_str_len_fast(void *s) {
    StoneString *str = (StoneString *)s;
    return str != NULL ? str->len : 0;
}

static STONE_FORCE_INLINE const char *stone_str_data_fast(void *s) {
    StoneString *str = (StoneString *)s;
    return str != NULL ? str->data : "";
}

static STONE_FORCE_INLINE void stone_copy_small(char *dst, const char *src, size_t n) {
    if (STONE_LIKELY(n >= 16)) {
        uint64_t a, b;
        memcpy(&a, src, 8);
        memcpy(&b, src + 8, 8);
        memcpy(dst, &a, 8);
        memcpy(dst + 8, &b, 8);
        if (n > 16) {
            memcpy(&a, src + n - 16, 8);
            memcpy(&b, src + n - 8, 8);
            memcpy(dst + n - 16, &a, 8);
            memcpy(dst + n - 8, &b, 8);
        }
    } else if (n >= 8) {
        uint64_t a, b;
        memcpy(&a, src, 8);
        memcpy(&b, src + n - 8, 8);
        memcpy(dst, &a, 8);
        memcpy(dst + n - 8, &b, 8);
    } else if (n >= 4) {
        uint32_t a, b;
        memcpy(&a, src, 4);
        memcpy(&b, src + n - 4, 4);
        memcpy(dst, &a, 4);
        memcpy(dst + n - 4, &b, 4);
    } else if (n >= 2) {
        uint16_t a, b;
        memcpy(&a, src, 2);
        memcpy(&b, src + n - 2, 2);
        memcpy(dst, &a, 2);
        memcpy(dst + n - 2, &b, 2);
    } else if (n == 1) {
        dst[0] = src[0];
    }
}

typedef struct StoneBufFast {
    StoneOwned owned;
    char *data;
    char *detached;
    size_t detached_cap;
    size_t len;
    size_t cap;
} StoneBufFast;

static STONE_FORCE_INLINE void stone_buf_append_fast(int64_t handle, void *s) {
    StoneBufFast *b = (StoneBufFast *)(intptr_t)handle;
    StoneString *ts = (StoneString *)s;
    if (STONE_LIKELY(b != NULL && b->data != NULL && ts != NULL && ts->len > 0 &&
                    (size_t)ts->len < b->cap - b->len)) {
        size_t n = (size_t)ts->len;
        if (STONE_LIKELY(n <= 32)) stone_copy_small(b->data + b->len, ts->data, n);
        else memcpy(b->data + b->len, ts->data, n);
        b->len += n;
        b->data[b->len] = '\0';
        return;
    }
    stone_buf_append(handle, s);
}

static STONE_FORCE_INLINE uint64_t stone_html_swar_eq(uint64_t v, unsigned char c) {
    const uint64_t ones = UINT64_C(0x0101010101010101);
    const uint64_t highs = UINT64_C(0x8080808080808080);
    uint64_t x = v ^ (ones * (uint64_t)c);
    return (x - ones) & ~x & highs;
}

static STONE_FORCE_INLINE int64_t stone_html_scan_plain_fast(const char *p, int64_t n) {
    int64_t i = 0;
#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__))
    __m128i amp = _mm_set1_epi8('&');
    __m128i lt = _mm_set1_epi8('<');
    __m128i gt = _mm_set1_epi8('>');
    __m128i dq = _mm_set1_epi8('"');
    __m128i sq = _mm_set1_epi8('\'');
    while (i + 16 <= n) {
        __m128i v = _mm_loadu_si128((const __m128i *)(p + i));
        __m128i m = _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v, amp), _mm_cmpeq_epi8(v, lt)),
                                 _mm_or_si128(_mm_cmpeq_epi8(v, gt),
                                              _mm_or_si128(_mm_cmpeq_epi8(v, dq), _mm_cmpeq_epi8(v, sq))));
        int mask = _mm_movemask_epi8(m);
        if (mask != 0) return i + (int64_t)__builtin_ctz((unsigned)mask);
        i += 16;
    }
#endif
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    while (i + 8 <= n) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        uint64_t m = stone_html_swar_eq(v, '&') | stone_html_swar_eq(v, '<') | stone_html_swar_eq(v, '>') |
                     stone_html_swar_eq(v, '"') | stone_html_swar_eq(v, '\'');
        if (m != 0) return i + (int64_t)(__builtin_ctzll(m) >> 3);
        i += 8;
    }
#endif
    while (i < n) {
        unsigned char c = (unsigned char)p[i];
        if (c == '&' || c == '<' || c == '>' || c == '"' || c == '\'') return i;
        i++;
    }
    return i;
}

static STONE_FORCE_INLINE void stone_buf_append_escaped_fast(int64_t handle, void *s) {
    StoneBufFast *b = (StoneBufFast *)(intptr_t)handle;
    StoneString *ts = (StoneString *)s;
    if (STONE_LIKELY(b != NULL && b->data != NULL && ts != NULL && ts->len > 0 &&
                    (size_t)ts->len < b->cap - b->len)) {
        int64_t n = ts->len;
        int64_t plain = stone_html_scan_plain_fast(ts->data, n);
        if (STONE_LIKELY(plain == n)) {
            if (STONE_LIKELY((size_t)n <= 32)) stone_copy_small(b->data + b->len, ts->data, (size_t)n);
            else memcpy(b->data + b->len, ts->data, (size_t)n);
            b->len += (size_t)n;
            b->data[b->len] = '\0';
            return;
        }
    }
    stone_buf_append_escaped(handle, s);
}

typedef struct StoneJsonNodeFast {
    int kind;
    int pad0;
    int64_t ival;
    double fval;
    int bval;
    int pad1;
    void *sval;
    int count;
    int cap;
    void *items;
    void *keys;
    void *index;
    int index_cap;
} StoneJsonNodeFast;

static STONE_FORCE_INLINE int64_t stone_json_lookup_fast(int64_t value, void *key) {
    if (STONE_LIKELY(value != 0 && key != NULL)) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
        if (STONE_LIKELY(n->kind == 6)) {
            const StoneString *ks = (const StoneString *)key;
            uint64_t h = ks->hash;
            if (STONE_LIKELY(h != 0 && h != UINT64_MAX)) {
                void **keys = (void **)n->keys;
                void **items = (void **)n->items;
                if (n->index != NULL) {
                    int cap = n->index_cap;
                    int mask = cap - 1;
                    int slot = (int)(h & (uint64_t)mask);
                    int *idx = (int *)n->index;
                    for (;;) {
                        int v = idx[slot];
                        if (v == 0) return 0;
                        int i = v - 1;
                        void *k = keys[i];
                        if (k == key) return (int64_t)(intptr_t)items[i];
                        const StoneString *sk = (const StoneString *)k;
                        if (sk != NULL && sk->hash == h && sk->len == ks->len &&
                            (ks->len == 0 || memcmp(sk->data, ks->data, (size_t)ks->len) == 0)) {
                            return (int64_t)(intptr_t)items[i];
                        }
                        slot = (slot + 1) & mask;
                    }
                }
                int cnt = n->count;
                if (STONE_LIKELY(cnt <= 8)) {
                    for (int i = 0; i < cnt; i++) {
                        if (keys[i] == key) return (int64_t)(intptr_t)items[i];
                    }
                    for (int i = 0; i < cnt; i++) {
                        const StoneString *sk = (const StoneString *)keys[i];
                        if (sk == NULL) continue;
                        if (sk->hash == 0 || sk->hash == UINT64_MAX) return stone_json_lookup(value, key);
                        if (sk->hash == h && sk->len == ks->len &&
                            (ks->len == 0 || memcmp(sk->data, ks->data, (size_t)ks->len) == 0)) {
                            return (int64_t)(intptr_t)items[i];
                        }
                    }
                    return 0;
                }
            }
        } else {
            return 0;
        }
    }
    return stone_json_lookup(value, key);
}

extern void *stone_json_null_ptr;
static STONE_FORCE_INLINE int64_t stone_json_field_fast(int64_t value, void *key) {
    int64_t v = stone_json_lookup_fast(value, key);
    if (STONE_LIKELY(v != 0)) return v;
    return (int64_t)(intptr_t)stone_json_null_ptr;
}

static STONE_FORCE_INLINE int8_t stone_json_has_fast(int64_t value, void *key) {
    return stone_json_lookup_fast(value, key) != 0 ? 1 : 0;
}

static STONE_FORCE_INLINE int64_t stone_json_marker_fast(int64_t value) {
    if (value == 0) return 0;
    const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
    if (n->kind != 6) return 0;
    if (n->bval >= 0) return n->bval;
    return stone_json_marker(value);
}

static STONE_FORCE_INLINE int8_t stone_json_truthy_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { stone_json_bad_handle(); return 0; }
    const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
    if (n->kind == 0) return 0;
    if (n->kind == 1) return n->bval != 0 ? 1 : 0;
    return 1;
}

static STONE_FORCE_INLINE void *stone_json_as_string_fast(int64_t value) {
    if (value != 0) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
        if (STONE_LIKELY(n->kind == 4 && n->sval != NULL)) return n->sval;
    }
    return stone_json_as_string(value);
}

static STONE_FORCE_INLINE void stone_json_object_append_fast(int64_t object, void *key, int64_t item) {
    if (STONE_LIKELY(object != 0 && item != 0)) {
        StoneJsonNodeFast *n = (StoneJsonNodeFast *)(intptr_t)object;
        if (STONE_LIKELY(n->kind == 6 && n->count < n->cap && n->keys != NULL && n->items != NULL)) {
            ((void **)n->keys)[n->count] = key;
            ((void **)n->items)[n->count] = (void *)(intptr_t)item;
            n->count++;
            if (n->bval == 0 && key != NULL) {
                const StoneString *ks = (const StoneString *)key;
                if (ks->len >= 2 && ks->data != NULL && ks->data[0] == '_' && ks->data[1] == '_') n->bval = -1;
            }
            n->index = NULL;
            n->index_cap = 0;
            return;
        }
    }
    stone_json_object_append(object, key, item);
}

static STONE_FORCE_INLINE void stone_array_push_fast(void *array, int64_t value) {
    StoneArray *a = (StoneArray *)array;
    if (STONE_LIKELY(a != NULL && a->len < a->cap)) {
        a->data[a->len++] = value;
        return;
    }
    stone_array_push(array, value);
}

static STONE_FORCE_INLINE int8_t stone_sm_starts_with_fast(void *s, void *needle) {
    StoneString *a = (StoneString *)s;
    StoneString *b = (StoneString *)needle;
    if (STONE_LIKELY(a != NULL && b != NULL && b->len <= a->len && b->len > 0 && b->len <= 4)) {
        int64_t n = b->len;
        if (a->data[0] != b->data[0]) return 0;
        if (n == 1) return 1;
        if (a->data[1] != b->data[1]) return 0;
        if (n == 2) return 1;
        if (a->data[2] != b->data[2]) return 0;
        if (n == 3) return 1;
        return a->data[3] == b->data[3] ? 1 : 0;
    }
    return stone_sm_starts_with(s, needle);
}

static STONE_FORCE_INLINE int8_t stone_sm_ends_with_fast(void *s, void *needle) {
    StoneString *a = (StoneString *)s;
    StoneString *b = (StoneString *)needle;
    if (STONE_LIKELY(a != NULL && b != NULL && b->len <= a->len && b->len > 0 && b->len <= 4)) {
        int64_t n = b->len;
        const char *p = a->data + a->len - n;
        if (p[0] != b->data[0]) return 0;
        if (n == 1) return 1;
        if (p[1] != b->data[1]) return 0;
        if (n == 2) return 1;
        if (p[2] != b->data[2]) return 0;
        if (n == 3) return 1;
        return p[3] == b->data[3] ? 1 : 0;
    }
    return stone_sm_ends_with(s, needle);
}

static STONE_FORCE_INLINE int64_t stone_sm_byte_at_fast(void *s, int64_t i) {
    StoneString *a = (StoneString *)s;
    if (STONE_LIKELY(a != NULL && i >= 0 && i < a->len)) return (unsigned char)a->data[i];
    return stone_sm_byte_at(s, i);
}

static STONE_FORCE_INLINE void *stone_json_rb_jstr_fast(int64_t value, void *key, void *fallback) {
    int64_t v = stone_json_lookup_fast(value, key);
    if (STONE_LIKELY(v != 0)) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)v;
        if (STONE_LIKELY(n->kind == 4 && n->sval != NULL)) return n->sval;
        if (n->kind == 0) return stone_str_empty();
    } else {
        return fallback;
    }
    return stone_json_rb_jstr(value, key, fallback);
}

static STONE_FORCE_INLINE void *stone_json_rb_to_s_fast(int64_t value) {
    if (STONE_LIKELY(value != 0)) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
        if (STONE_LIKELY(n->kind == 4 && n->sval != NULL)) return n->sval;
        if (n->kind == 0) return stone_str_empty();
    }
    return stone_json_rb_to_s(value);
}

static STONE_FORCE_INLINE int8_t stone_json_as_bool_fast(int64_t value) {
    if (value != 0) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
        if (STONE_LIKELY(n->kind == 1)) return n->bval != 0 ? 1 : 0;
    }
    return stone_json_as_bool(value);
}

static STONE_FORCE_INLINE int64_t stone_json_as_int_fast(int64_t value) {
    if (value != 0) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
        if (STONE_LIKELY(n->kind == 2)) return n->ival;
        if (n->kind == 3) return (int64_t)n->fval;
    }
    return stone_json_as_int(value);
}

static STONE_FORCE_INLINE int64_t stone_json_object_len_fast(int64_t value) {
    if (value != 0) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
        if (STONE_LIKELY(n->kind == 6)) return n->count;
    }
    return stone_json_object_len(value);
}

static STONE_FORCE_INLINE int64_t stone_json_array_len_fast(int64_t value) {
    if (value != 0) {
        const StoneJsonNodeFast *n = (const StoneJsonNodeFast *)(intptr_t)value;
        if (STONE_LIKELY(n->kind == 5)) return n->count;
    }
    return stone_json_array_len(value);
}

extern void *stone_json_null_ptr;
extern void *stone_json_true_ptr;
extern void *stone_json_false_ptr;
extern void *stone_array_empty_int_ptr;

static STONE_FORCE_INLINE void *stone_array_empty_int_fast(void) {
    return stone_array_empty_int_ptr;
}

static STONE_FORCE_INLINE int64_t stone_json_null_fast(void) {
    return (int64_t)(intptr_t)stone_json_null_ptr;
}

static STONE_FORCE_INLINE int64_t stone_json_from_bool_fast(int8_t value) {
    return (int64_t)(intptr_t)(value ? stone_json_true_ptr : stone_json_false_ptr);
}

/* Generated C prefers inline fast paths; native tinygen objects link the
   out-of-line runtime symbols of the same names. */
#define stone_str_eq stone_str_eq_fast
#define stone_str_hash stone_str_hash_fast
#define stone_str_len stone_str_len_fast
#define stone_str_data stone_str_data_fast
#define stone_buf_append stone_buf_append_fast
#define stone_buf_append_escaped stone_buf_append_escaped_fast
#define stone_json_null stone_json_null_fast
#define stone_json_from_bool stone_json_from_bool_fast
#define stone_array_empty_int stone_array_empty_int_fast
#define stone_json_from_string stone_json_from_string_fast
#define stone_process_tick stone_process_tick_fast
#define stone_json_is_null stone_json_is_null_fast
#define stone_json_is_bool stone_json_is_bool_fast
#define stone_json_is_int stone_json_is_int_fast
#define stone_json_is_float stone_json_is_float_fast
#define stone_json_is_string stone_json_is_string_fast
#define stone_json_is_array stone_json_is_array_fast
#define stone_json_is_object stone_json_is_object_fast
#define stone_json_lookup stone_json_lookup_fast
#define stone_json_field stone_json_field_fast
#define stone_json_has stone_json_has_fast
#define stone_json_marker stone_json_marker_fast
#define stone_json_truthy stone_json_truthy_fast
#define stone_json_as_string stone_json_as_string_fast
#define stone_json_as_bool stone_json_as_bool_fast
#define stone_json_as_int stone_json_as_int_fast
#define stone_json_object_len stone_json_object_len_fast
#define stone_json_array_len stone_json_array_len_fast
#define stone_json_rb_jstr stone_json_rb_jstr_fast
#define stone_json_rb_to_s stone_json_rb_to_s_fast
#define stone_json_object_append stone_json_object_append_fast
#define stone_array_push stone_array_push_fast
#define stone_sm_starts_with stone_sm_starts_with_fast
#define stone_sm_ends_with stone_sm_ends_with_fast
#define stone_sm_byte_at stone_sm_byte_at_fast
#define stone_str_concat stone_str_concat_fast
#define stone_array_len stone_array_len_fast

#endif
