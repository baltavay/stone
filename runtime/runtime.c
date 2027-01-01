#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_arena.h"

#include <gc.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STONE_STR_HASH_MALLOC UINT64_C(0xffffffffffffffff)

static StoneString stone_empty_string = { 0, (char *)"", 0, NULL };

void *stone_str_empty(void) {
    return &stone_empty_string;
}

int64_t stone_pow_int(int64_t base, int64_t exp) {
    if (exp < 0) return 0;
    int64_t result = 1;
    while (exp > 0) {
        if (exp & 1) result *= base;
        base *= base;
        exp >>= 1;
    }
    return result;
}

double stone_pow_f64(double base, double exp) {
    return pow(base, exp);
}

typedef struct StoneUnionBox {
    int32_t tag;
    int32_t pad;
    void *obj;
} StoneUnionBox;

typedef struct StoneResultBox {
    int32_t tag;
    int32_t pad;
    int64_t payload;
} StoneResultBox;

static void *stone_oom(void) {
    fputs("stone: out of memory\n", stderr);
    abort();
    return NULL;
}

static STONE_FORCE_INLINE void *stone_arena_alloc_fast(size_t size) {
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
    return NULL;
}

void *stone_mem_alloc_raw(size_t size) {
    void *p = stone_arena_alloc_fast(size);
    if (p != NULL) return p;
    p = stone_arena_alloc_raw(size);
    if (p != NULL) return p;
    p = GC_MALLOC(size);
    if (p == NULL) stone_oom();
    return p;
}

void *stone_mem_alloc(size_t size, int zero) {
    void *p = stone_arena_alloc_fast(size);
    if (p != NULL) {
        if (zero) memset(p, 0, size);
        return p;
    }
    p = stone_arena_alloc_raw(size);
    if (p != NULL) {
        if (zero) memset(p, 0, size);
        return p;
    }
    p = GC_MALLOC(size);
    if (p == NULL) stone_oom();
    return p;
}

void *stone_mem_realloc(void *p, size_t old_size, size_t new_size) {
    if (new_size == 0) new_size = 1;
    if (p == NULL) return stone_mem_alloc_raw(new_size);
    if (stone_arena_owns(p)) {
        if (stone_arena_try_grow(p, old_size, new_size)) return p;
        void *np = stone_mem_alloc_raw(new_size);
        size_t copy = old_size < new_size ? old_size : new_size;
        if (copy > 0) memcpy(np, p, copy);
        return np;
    }
    void *np = GC_REALLOC(p, new_size);
    if (np == NULL) stone_oom();
    return np;
}

int stone_mem_is_arena(const void *p) {
    return stone_arena_owns(p);
}

void *stone_alloc(int64_t size) {
    if (size < 0) size = 0;
    return stone_mem_alloc((size_t)size, 1);
}

void *stone_str_new_gc(const char *data, int64_t len) {
    if (len < 0) len = 0;
    StoneString *s = (StoneString *)GC_MALLOC(sizeof(StoneString) + (size_t)len + 1);
    if (s == NULL) stone_oom();
    char *buf = (char *)(s + 1);
    if (len > 0 && data != NULL) memcpy(buf, data, (size_t)len);
    buf[len] = '\0';
    s->len = len;
    s->data = buf;
    s->hash = 0;
    s->json_cache = NULL;
    return s;
}

void *stone_str_gc_copy(void *str) {
    if (str == NULL) return &stone_empty_string;
    StoneString *s = (StoneString *)str;
    return stone_str_new_gc(s->data, s->len);
}

void *stone_str_gc_wrap_malloc(char *data, int64_t len) {
    StoneString *s = (StoneString *)GC_MALLOC(sizeof(StoneString));
    if (s == NULL) stone_oom();
    s->len = len < 0 ? 0 : len;
    s->data = data != NULL ? data : (char *)"";
    s->hash = 0;
    s->json_cache = NULL;
    return s;
}

void *stone_str_wrap_arena(char *data, int64_t len) {
    StoneString *s = (StoneString *)stone_alloc((int64_t)sizeof(StoneString));
    s->len = len < 0 ? 0 : len;
    s->data = data != NULL ? data : (char *)"";
    s->hash = STONE_STR_HASH_MALLOC;
    s->json_cache = NULL;
    return s;
}

int stone_str_is_malloc_data(void *str) {
    if (str == NULL) return 0;
    StoneString *s = (StoneString *)str;
    return __atomic_load_n(&s->hash, __ATOMIC_RELAXED) == STONE_STR_HASH_MALLOC;
}

void *stone_str_new(const char *data, int64_t len) {
    if (len < 0) len = 0;
    StoneString *s = (StoneString *)stone_mem_alloc(sizeof(StoneString) + (size_t)len + 1, 0);
    char *buf = (char *)(s + 1);
    if (len > 0 && data != NULL) memcpy(buf, data, (size_t)len);
    buf[len] = '\0';
    s->len = len;
    s->data = buf;
    s->hash = 0;
    s->json_cache = NULL;
    return s;
}

void *stone_str_alloc_capacity(int64_t capacity, char **out_data) {
    if (capacity < 0) capacity = 0;
    StoneString *s = (StoneString *)stone_mem_alloc(sizeof(StoneString) + (size_t)capacity + 1, 0);
    char *buf = (char *)(s + 1);
    s->len = 0;
    s->data = buf;
    s->hash = 0;
    s->json_cache = NULL;
    buf[capacity] = '\0';
    if (out_data != NULL) *out_data = buf;
    return s;
}

void stone_str_finish(void *str, int64_t len, int64_t capacity) {
    if (str == NULL) return;
    StoneString *s = (StoneString *)str;
    if (len < 0) len = 0;
    s->len = len;
    s->hash = 0;
    s->json_cache = NULL;
    s->data[len] = '\0';
    if (capacity > len) {
        memset(s->data + len + 1, 0, (size_t)(capacity - len));
    }
}

void *stone_str_wrap(char *data, int64_t len) {
    StoneString *s = (StoneString *)stone_mem_alloc(sizeof(StoneString), 1);
    s->len = len < 0 ? 0 : len;
    s->data = data != NULL ? data : (char *)"";
    s->hash = 0;
    s->json_cache = NULL;
    return s;
}

void *stone_str_concat(void *a, void *b) {
    StoneString *sa = (StoneString *)a;
    StoneString *sb = (StoneString *)b;
    int64_t la = sa != NULL ? sa->len : 0;
    int64_t lb = sb != NULL ? sb->len : 0;
    if (la == 0) return b;
    if (lb == 0) return a;
    StoneString *s = (StoneString *)stone_mem_alloc(sizeof(StoneString) + (size_t)(la + lb) + 1, 0);
    char *buf = (char *)(s + 1);
    if (la > 0) {
        memcpy(buf, sa->data, (size_t)la);
    }
    if (lb > 0) {
        memcpy(buf + la, sb->data, (size_t)lb);
    }
    buf[la + lb] = '\0';
    s->len = la + lb;
    s->data = buf;
    s->hash = 0;
    s->json_cache = NULL;
    return s;
}

static void *stone_str_concat_many(void *a, void *b, void *c, void *d, int count) {
    void *parts[4] = { a, b, c, d };
    int64_t total = 0;
    for (int i = 0; i < count; i++) {
        StoneString *s = (StoneString *)parts[i];
        total += s != NULL ? s->len : 0;
    }
    StoneString *out = (StoneString *)stone_mem_alloc(sizeof(StoneString) + (size_t)total + 1, 0);
    char *buf = (char *)(out + 1);
    int64_t off = 0;
    for (int i = 0; i < count; i++) {
        StoneString *s = (StoneString *)parts[i];
        if (s != NULL && s->len > 0) {
            memcpy(buf + off, s->data, (size_t)s->len);
            off += s->len;
        }
    }
    buf[total] = '\0';
    out->len = total;
    out->data = buf;
    out->hash = 0;
    out->json_cache = NULL;
    return out;
}

void *stone_str_concat3(void *a, void *b, void *c) {
    return stone_str_concat_many(a, b, c, NULL, 3);
}

void *stone_str_concat4(void *a, void *b, void *c, void *d) {
    return stone_str_concat_many(a, b, c, d, 4);
}

int64_t stone_str_len(void *s) {
    StoneString *str = (StoneString *)s;
    return str != NULL ? str->len : 0;
}

const char *stone_str_data(void *s) {
    StoneString *str = (StoneString *)s;
    return (str != NULL && str->data != NULL) ? str->data : "";
}

int64_t stone_sm_byte_at(void *s, int64_t index) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || index < 0 || index >= str->len) {
        stone_panic(stone_str_new("String#byte_at index out of range", 33));
    }
    return (unsigned char)str->data[index];
}

void *stone_sm_substring(void *s, int64_t start, int64_t len) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || start < 0 || len < 0 || start > str->len || len > str->len - start) {
        stone_panic(stone_str_new("String#substring range out of bounds", 36));
    }
    return stone_str_new(str->data + start, len);
}

static inline int bytes_eq_short(const char *a, const char *b, int64_t n) {
    if (n == 0) return 1;
    if (n >= 8) {
        uint64_t x, y;
        memcpy(&x, a, 8); memcpy(&y, b, 8);
        if (x != y) return 0;
        if (n > 16) return memcmp(a + 8, b + 8, (size_t)n - 8) == 0;
        memcpy(&x, a + n - 8, 8); memcpy(&y, b + n - 8, 8);
        return x == y;
    }
    if (n >= 4) {
        uint32_t x, y;
        memcpy(&x, a, 4); memcpy(&y, b, 4);
        if (x != y) return 0;
        memcpy(&x, a + n - 4, 4); memcpy(&y, b + n - 4, 4);
        return x == y;
    }
    if (n >= 2) {
        uint16_t x, y;
        memcpy(&x, a, 2); memcpy(&y, b, 2);
        if (x != y) return 0;
        return a[n - 1] == b[n - 1];
    }
    return a[0] == b[0];
}

int8_t stone_sm_contains(void *s, void *needle) {
    StoneString *str = (StoneString *)s;
    StoneString *n = (StoneString *)needle;
    if (str == NULL || n == NULL) return 0;
    if (n->len == 0) return 1;
    if (n->len > str->len) return 0;
    if (n->len == 1) return memchr(str->data, n->data[0], (size_t)str->len) != NULL ? 1 : 0;
    return memmem(str->data, (size_t)str->len, n->data, (size_t)n->len) != NULL ? 1 : 0;
}

int8_t stone_sm_starts_with(void *s, void *needle) {
    StoneString *str = (StoneString *)s;
    StoneString *n = (StoneString *)needle;
    if (str == NULL || n == NULL) return 0;
    if (n->len > str->len) return 0;
    return bytes_eq_short(str->data, n->data, n->len) ? 1 : 0;
}

int8_t stone_sm_ends_with(void *s, void *needle) {
    StoneString *str = (StoneString *)s;
    StoneString *n = (StoneString *)needle;
    if (str == NULL || n == NULL) return 0;
    if (n->len > str->len) return 0;
    return bytes_eq_short(str->data + str->len - n->len, n->data, n->len) ? 1 : 0;
}

void *stone_sm_collapse_ws(void *s) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || str->len == 0) return stone_str_empty();
    char *buf = NULL;
    StoneString *out = (StoneString *)stone_str_alloc_capacity(str->len, &buf);
    int64_t o = 0;
    int in_ws = 0;
    for (int64_t i = 0; i < str->len; i++) {
        unsigned char c = (unsigned char)str->data[i];
        int ws = c == 32 || c == 9 || c == 10 || c == 11 || c == 12 || c == 13;
        if (ws) {
            in_ws = 1;
            continue;
        }
        if (in_ws && o > 0) buf[o++] = ' ';
        buf[o++] = (char)c;
        in_ws = 0;
    }
    buf[o] = '\0';
    out->len = o;
    out->hash = 0;
    out->json_cache = NULL;
    return out;
}

int8_t stone_sm_blank(void *s) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || str->len == 0) return 1;
    for (int64_t i = 0; i < str->len; i++) {
        if ((unsigned char)str->data[i] > ' ') return 0;
    }
    return 1;
}

void *stone_sm_strip(void *s) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || str->len == 0) return stone_str_new("", 0);
    int64_t start = 0;
    int64_t end = str->len;
    while (start < end && (unsigned char)str->data[start] <= ' ') start++;
    while (end > start && (unsigned char)str->data[end - 1] <= ' ') end--;
    if (start == 0 && end == str->len) return s;
    return stone_str_new(str->data + start, end - start);
}

void *stone_sm_downcase(void *s) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || str->len == 0) return s;
    int has_upper = 0;
    for (int64_t i = 0; i < str->len && !has_upper; i++) {
        unsigned char c = (unsigned char)str->data[i];
        if ((c >= 'A' && c <= 'Z') ||
            (c == 0xD0 && i + 1 < str->len && (unsigned char)str->data[i + 1] >= 0x90 && (unsigned char)str->data[i + 1] <= 0xAF) ||
            (c == 0xD0 && i + 1 < str->len && (unsigned char)str->data[i + 1] == 0x81)) {
            has_upper = 1;
        }
    }
    if (!has_upper) return s;
    void *out = stone_str_new(str->data, str->len);
    StoneString *o = (StoneString *)out;
    int64_t i = 0;
    while (i < o->len) {
        unsigned char c = (unsigned char)o->data[i];
        if (c >= 'A' && c <= 'Z') {
            o->data[i] = (char)(c + 32);
            i++;
        } else if (c == 0xD0 && i + 1 < o->len) {
            unsigned char d = (unsigned char)o->data[i + 1];
            if (d == 0x81) { o->data[i] = (char)0xD1; o->data[i + 1] = (char)0x91; }
            else if (d >= 0x90 && d <= 0x9F) { o->data[i + 1] = (char)(d + 0x20); }
            else if (d >= 0xA0 && d <= 0xAF) { o->data[i] = (char)0xD1; o->data[i + 1] = (char)(d - 0x20); }
            i += 2;
        } else if (c == 0xD1 && i + 1 < o->len) {
            i += 2;
        } else if (c == 0xD2 && i + 1 < o->len) {
            unsigned char d = (unsigned char)o->data[i + 1];
            if (d >= 0xA0 && d <= 0xAE) { o->data[i + 1] = (char)(d + 1); }
            i += 2;
        } else if (c == 0xD3 && i + 1 < o->len) {
            unsigned char d = (unsigned char)o->data[i + 1];
            if (d >= 0x80 && d <= 0xAE && d != 0x81) { o->data[i + 1] = (char)(d + 1); }
            i += 2;
        } else {
            i++;
        }
    }
    return out;
}

int64_t stone_sm_to_i(void *s) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || str->len == 0) return 0;
    const char *p = str->data;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    int64_t v = 0;
    int any = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
        any = 1;
    }
    if (!any) return 0;
    return neg ? -v : v;
}

int64_t stone_sm_index_of(void *s, void *needle) {
    StoneString *str = (StoneString *)s;
    StoneString *n = (StoneString *)needle;
    if (str == NULL || n == NULL) return -1;
    if (n->len == 0) return 0;
    if (n->len > str->len) return -1;
    if (n->len == 1) {
        const char *p = (const char *)memchr(str->data, n->data[0], (size_t)str->len);
        return p != NULL ? (int64_t)(p - str->data) : -1;
    }
    const char *p = (const char *)memmem(str->data, (size_t)str->len, n->data, (size_t)n->len);
    return p != NULL ? (int64_t)(p - str->data) : -1;
}

int64_t stone_str_hash(void *s) {
    StoneString *str = (StoneString *)s;
    if (str == NULL || str->data == NULL) return 0;
    uint64_t cached = __atomic_load_n(&str->hash, __ATOMIC_RELAXED);
    int malloc_data = cached == STONE_STR_HASH_MALLOC;
    if (malloc_data) cached = 0;
    else if (cached != 0) return (int64_t)cached;
    uint64_t h = UINT64_C(14695981039346656037);
    for (int64_t i = 0; i < str->len; i++) {
        h ^= (unsigned char)str->data[i];
        h *= UINT64_C(1099511628211);
    }
    if (!malloc_data && h != 0) __atomic_store_n(&str->hash, h, __ATOMIC_RELAXED);
    return (int64_t)h;
}

int8_t stone_str_eq(void *a, void *b) {
    StoneString *sa = (StoneString *)a;
    StoneString *sb = (StoneString *)b;
    if (sa == sb) {
        return 1;
    }
    if (sa == NULL || sb == NULL || sa->len != sb->len) {
        return 0;
    }
    if (sa->len == 0) {
        return 1;
    }
    return memcmp(sa->data, sb->data, (size_t)sa->len) == 0 ? 1 : 0;
}

void *stone_int_to_str(int64_t value) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRId64, value);
    if (n < 0) {
        n = 0;
    }
    return stone_str_new(buf, (int64_t)n);
}

void *stone_float_to_str(double value) {
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%.15g", value);
    if (n < 0) {
        n = 0;
    }
    return stone_str_new(buf, (int64_t)n);
}

void *stone_bool_to_str(int8_t value) {
    if (value != 0) {
        return stone_str_new("true", 4);
    }
    return stone_str_new("false", 5);
}

void *stone_bool_to_sql_str(int8_t value) {
    if (value != 0) {
        return stone_str_new("1", 1);
    }
    return stone_str_new("0", 1);
}

void stone_puts_str(void *s) {
    StoneString *str = (StoneString *)s;
    if (str != NULL && str->len > 0) {
        fwrite(str->data, 1, (size_t)str->len, stdout);
    }
    fputc('\n', stdout);
    fflush(stdout);
}

void stone_puts_i64(int64_t value) {
    printf("%" PRId64 "\n", value);
    fflush(stdout);
}

void stone_puts_f64(double value) {
    printf("%.15g\n", value);
    fflush(stdout);
}

void stone_puts_bool(int8_t value) {
    puts(value != 0 ? "true" : "false");
    fflush(stdout);
}

void *stone_union_new(int32_t tag, void *obj) {
    StoneUnionBox *box = (StoneUnionBox *)GC_MALLOC(sizeof(StoneUnionBox));
    if (box == NULL) {
        fputs("stone: out of memory\n", stderr);
        abort();
    }
    box->tag = tag;
    box->pad = 0;
    box->obj = obj;
    return box;
}

typedef struct StoneTraitBox {
    void *data;
    int64_t type_id;
} StoneTraitBox;

void *stone_trait_new(void *data, int64_t type_id) {
    StoneTraitBox *box = (StoneTraitBox *)GC_MALLOC(sizeof(StoneTraitBox));
    if (box == NULL) {
        fputs("stone: out of memory\n", stderr);
        abort();
    }
    box->data = data;
    box->type_id = type_id;
    return box;
}

void *stone_trait_data(void *box) {
    return ((StoneTraitBox *)box)->data;
}

int64_t stone_trait_type(void *box) {
    return ((StoneTraitBox *)box)->type_id;
}

void *stone_result_new(int32_t tag, int64_t payload) {
    StoneResultBox *box = (StoneResultBox *)stone_alloc((int64_t)sizeof(StoneResultBox));
    if (box == NULL) {
        fputs("stone: out of memory\n", stderr);
        abort();
    }
    box->tag = tag;
    box->pad = 0;
    box->payload = payload;
    return box;
}

int32_t stone_result_tag(void *box) {
    StoneResultBox *b = (StoneResultBox *)box;
    return b != NULL ? b->tag : -1;
}

int64_t stone_result_payload(void *box) {
    StoneResultBox *b = (StoneResultBox *)box;
    return b != NULL ? b->payload : 0;
}

typedef struct StoneSlice {
    StoneArray *array;
    int64_t start;
    int64_t len;
} StoneSlice;

typedef struct StoneHashEntry {
    int64_t key;
    int64_t value;
    int8_t used;
} StoneHashEntry;

typedef struct StoneHash {
    int64_t len;
    int64_t slots;
    int64_t cap;
    StoneHashEntry *entries;
} StoneHash;

static void *stone_gc_realloc(void *p, size_t size) {
    void *out = GC_REALLOC(p, size);
    if (out == NULL && size > 0) {
        fputs("stone: out of memory\n", stderr);
        abort();
    }
    return out;
}

static void *stone_array_realloc(StoneArray *a, void *old, size_t old_size, size_t new_size) {
    (void)old_size;
    if (stone_arena_owns(a)) return stone_mem_alloc_raw(new_size);
    return stone_gc_realloc(old, new_size);
}

void *stone_array_new(void) {
    StoneArray *a = (StoneArray *)stone_alloc((int64_t)sizeof(StoneArray));
    return a;
}

/* Shared immutable empty Int array for zero-argument call sites.
 * Callers must not mutate the returned array. */
static StoneArray g_stone_empty_int_array = { 0, 0, NULL };
void *stone_array_empty_int_ptr = &g_stone_empty_int_array;

void *stone_array_empty_int(void) {
    return &g_stone_empty_int_array;
}

static void *stone_array_alloc_filled(int64_t length, int64_t value, int atomic) {
    if (length < 0) {
        stone_panic(stone_str_new("Array.new length must be non-negative", 37));
    }
    if ((uint64_t)length > (uint64_t)(SIZE_MAX / sizeof(int64_t))) {
        stone_panic(stone_str_new("Array.new length is too large", 29));
    }
    StoneArray *a = (StoneArray *)stone_alloc((int64_t)sizeof(StoneArray));
    a->len = length;
    a->cap = length;
    if (length == 0) {
        a->data = NULL;
        return a;
    }
    size_t bytes = (size_t)length * sizeof(int64_t);
    if (stone_arena_owns(a)) {
        a->data = (int64_t *)stone_mem_alloc_raw(bytes);
    } else {
        a->data = (int64_t *)(atomic ? GC_MALLOC_ATOMIC(bytes) : GC_MALLOC(bytes));
    }
    if (a->data == NULL) {
        fputs("stone: out of memory\n", stderr);
        abort();
    }
    if (value == 0) {
        memset(a->data, 0, bytes);
    } else {
        for (int64_t i = 0; i < length; i++) a->data[i] = value;
    }
    return a;
}

void *stone_array_with_len(int64_t length, int64_t value) {
    return stone_array_alloc_filled(length, value, 0);
}

void *stone_array_with_len_atomic(int64_t length, int64_t value) {
    return stone_array_alloc_filled(length, value, 1);
}

void stone_array_push(void *array, int64_t value) {
    StoneArray *a = (StoneArray *)array;
    if (a == NULL) return;
    if (a->len == a->cap) {
        int64_t ncap = a->cap ? a->cap * 2 : 8;
        size_t old_size = (size_t)a->cap * sizeof(int64_t);
        size_t new_size = (size_t)ncap * sizeof(int64_t);
        if (stone_arena_owns(a)) {
            int64_t *nd = (int64_t *)stone_array_realloc(a, a->data, old_size, new_size);
            if (a->cap > 0 && a->data != NULL) memcpy(nd, a->data, old_size);
            a->data = nd;
        } else {
            a->data = (int64_t *)stone_gc_realloc(a->data, new_size);
        }
        a->cap = ncap;
    }
    a->data[a->len++] = value;
}

int64_t stone_array_get(void *array, int64_t index) {
    StoneArray *a = (StoneArray *)array;
    if (a == NULL || index < 0 || index >= a->len) {
        stone_panic(stone_str_new("Array index out of bounds", 25));
    }
    return a->data[index];
}

void stone_array_set(void *array, int64_t index, int64_t value) {
    StoneArray *a = (StoneArray *)array;
    if (a == NULL || index < 0 || index >= a->len) {
        stone_panic(stone_str_new("Array index out of bounds", 25));
    }
    a->data[index] = value;
}

void stone_array_oob(void *array, int64_t index) {
    (void)array;
    (void)index;
    stone_panic(stone_str_new("Array index out of bounds", 25));
}

int64_t stone_array_get_fast(void *array, int64_t index) {
    StoneArray *a = (StoneArray *)array;
    if (STONE_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        return a->data[index];
    }
    stone_array_oob(array, index);
}

void stone_array_set_fast(void *array, int64_t index, int64_t value) {
    StoneArray *a = (StoneArray *)array;
    if (STONE_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        a->data[index] = value;
        return;
    }
    stone_array_oob(array, index);
}

int64_t stone_array_get_unchecked(void *array, int64_t index) {
    StoneArray *a = (StoneArray *)array;
    return a->data[index];
}

void stone_array_set_unchecked(void *array, int64_t index, int64_t value) {
    StoneArray *a = (StoneArray *)array;
    a->data[index] = value;
}

int64_t stone_array_len(void *array) {
    StoneArray *a = (StoneArray *)array;
    return a != NULL ? a->len : 0;
}

int64_t stone_array_len_fast(void *array) {
    StoneArray *a = (StoneArray *)array;
    return a != NULL ? a->len : 0;
}

int64_t stone_array_pop(void *array) {
    StoneArray *a = (StoneArray *)array;
    if (a == NULL || a->len == 0) {
        stone_panic(stone_str_new("Array pop on empty array", 24));
    }
    return a->data[--a->len];
}

void stone_array_clear(void *array) {
    StoneArray *a = (StoneArray *)array;
    if (a != NULL) a->len = 0;
}

void *stone_slice_new(void *array, int64_t start, int64_t len) {
    StoneArray *a = (StoneArray *)array;
    if (a == NULL || start < 0 || len < 0 || start > a->len || len > a->len - start) {
        stone_panic(stone_str_new("Slice range out of bounds", 25));
    }
    StoneSlice *s = (StoneSlice *)stone_alloc((int64_t)sizeof(StoneSlice));
    s->array = a;
    s->start = start;
    s->len = len;
    return s;
}

int64_t stone_slice_len(void *slice) {
    StoneSlice *s = (StoneSlice *)slice;
    return s != NULL ? s->len : 0;
}

int64_t stone_slice_get(void *slice, int64_t index) {
    StoneSlice *s = (StoneSlice *)slice;
    if (s == NULL || index < 0 || index >= s->len) {
        stone_panic(stone_str_new("Slice index out of bounds", 25));
    }
    return s->array->data[s->start + index];
}

void stone_slice_set(void *slice, int64_t index, int64_t value) {
    StoneSlice *s = (StoneSlice *)slice;
    if (s == NULL || index < 0 || index >= s->len) {
        stone_panic(stone_str_new("Slice index out of bounds", 25));
    }
    s->array->data[s->start + index] = value;
}

static int8_t stone_hash_key_eq(int64_t a, int64_t b, int64_t key_kind) {
    if (key_kind == 1) {
        StoneString *sa = (StoneString *)(intptr_t)a;
        StoneString *sb = (StoneString *)(intptr_t)b;
        if (sa == sb) return 1;
        if (sa == NULL || sb == NULL) return 0;
        if (sa->len != sb->len) return 0;
        return memcmp(sa->data, sb->data, (size_t)sa->len) == 0;
    }
    return a == b;
}

void *stone_hash_new(void) {
    StoneHash *h = (StoneHash *)stone_alloc((int64_t)sizeof(StoneHash));
    return h;
}

static StoneHashEntry *stone_hash_find(StoneHash *h, int64_t key, int64_t key_kind, int64_t *out_slot) {
    if (h == NULL) return NULL;
    for (int64_t i = 0; i < h->slots; i++) {
        if (h->entries[i].used && stone_hash_key_eq(h->entries[i].key, key, key_kind)) {
            if (out_slot) *out_slot = i;
            return &h->entries[i];
        }
    }
    return NULL;
}

int8_t stone_hash_has(void *hash, int64_t key, int64_t key_kind) {
    return stone_hash_find((StoneHash *)hash, key, key_kind, NULL) != NULL;
}

int64_t stone_hash_get(void *hash, int64_t key, int64_t key_kind) {
    StoneHashEntry *e = stone_hash_find((StoneHash *)hash, key, key_kind, NULL);
    if (e == NULL) {
        stone_panic(stone_str_new("Hash key not found", 18));
    }
    return e->value;
}

void stone_hash_set(void *hash, int64_t key, int64_t value, int64_t key_kind) {
    StoneHash *h = (StoneHash *)hash;
    if (h == NULL) return;
    StoneHashEntry *e = stone_hash_find(h, key, key_kind, NULL);
    if (e != NULL) {
        e->value = value;
        return;
    }
    int64_t slot = -1;
    for (int64_t i = 0; i < h->slots; i++) {
        if (!h->entries[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        if (h->slots == h->cap) {
            int64_t ncap = h->cap ? h->cap * 2 : 8;
            size_t old_size = (size_t)h->cap * sizeof(StoneHashEntry);
            size_t new_size = (size_t)ncap * sizeof(StoneHashEntry);
            if (stone_arena_owns(h)) {
                StoneHashEntry *ne = (StoneHashEntry *)stone_mem_alloc_raw(new_size);
                if (h->cap > 0 && h->entries != NULL) memcpy(ne, h->entries, old_size);
                memset(ne + h->cap, 0, new_size - old_size);
                h->entries = ne;
            } else {
                h->entries = (StoneHashEntry *)stone_gc_realloc(h->entries, new_size);
                memset(h->entries + h->cap, 0, new_size - old_size);
            }
            h->cap = ncap;
        }
        slot = h->slots++;
    }
    h->entries[slot].key = key;
    h->entries[slot].value = value;
    h->entries[slot].used = 1;
    h->len++;
}

int8_t stone_hash_delete(void *hash, int64_t key, int64_t key_kind) {
    StoneHash *h = (StoneHash *)hash;
    int64_t slot = -1;
    StoneHashEntry *e = stone_hash_find(h, key, key_kind, &slot);
    if (e == NULL) return 0;
    e->used = 0;
    e->key = 0;
    e->value = 0;
    h->len--;
    (void)slot;
    return 1;
}

int64_t stone_hash_len(void *hash) {
    StoneHash *h = (StoneHash *)hash;
    return h != NULL ? h->len : 0;
}

static StoneHashEntry *stone_hash_nth(StoneHash *h, int64_t index) {
    if (h == NULL || index < 0) return NULL;
    int64_t seen = 0;
    for (int64_t i = 0; i < h->slots; i++) {
        if (!h->entries[i].used) continue;
        if (seen == index) return &h->entries[i];
        seen++;
    }
    return NULL;
}

int64_t stone_hash_key_at(void *hash, int64_t index) {
    StoneHashEntry *e = stone_hash_nth((StoneHash *)hash, index);
    if (e == NULL) stone_panic(stone_str_new("Hash index out of bounds", 24));
    return e->key;
}

int64_t stone_hash_value_at(void *hash, int64_t index) {
    StoneHashEntry *e = stone_hash_nth((StoneHash *)hash, index);
    if (e == NULL) stone_panic(stone_str_new("Hash index out of bounds", 24));
    return e->value;
}

void stone_hash_clear(void *hash) {
    StoneHash *h = (StoneHash *)hash;
    if (h != NULL) {
        h->len = 0;
        h->slots = 0;
    }
}

typedef struct StoneProc {
    void *fn;
    void *env;
} StoneProc;

void *stone_proc_new(void *fn, void *env) {
    StoneProc *p = (StoneProc *)stone_alloc((int64_t)sizeof(StoneProc));
    p->fn = fn;
    p->env = env;
    return p;
}

void *stone_proc_fn(void *proc) {
    StoneProc *p = (StoneProc *)proc;
    return p != NULL ? p->fn : NULL;
}

void *stone_proc_env(void *proc) {
    StoneProc *p = (StoneProc *)proc;
    return p != NULL ? p->env : NULL;
}

void stone_proc_call_void(void *proc) {
    StoneProc *p = (StoneProc *)proc;
    if (p != NULL && p->fn != NULL) {
        ((void (*)(void *))p->fn)(p->env);
    }
}

void stone_proc_call_int(void *proc, int64_t arg) {
    StoneProc *p = (StoneProc *)proc;
    if (p != NULL && p->fn != NULL) {
        ((void (*)(int64_t, void *))p->fn)(arg, p->env);
    }
}

typedef struct StoneHandler {
    jmp_buf env;
    struct StoneHandler *prev;
} StoneHandler;

#define STONE_EXC_STACK_DEPTH 16

typedef struct StoneExcState {
    StoneHandler *handlers;
    void *exception;
    void *exc_stack[STONE_EXC_STACK_DEPTH];
    int exc_depth;
} StoneExcState;

static _Thread_local StoneExcState stone_default_exc_state;
static _Thread_local StoneExcState *stone_exc_current = NULL;

static StoneExcState *stone_exc_cur(void) {
    return stone_exc_current != NULL ? stone_exc_current : &stone_default_exc_state;
}

void *stone_exc_state_new(void) {
    StoneExcState *s = (StoneExcState *)GC_MALLOC(sizeof(StoneExcState));
    if (s == NULL) abort();
    memset(s, 0, sizeof(*s));
    return s;
}

void stone_exc_state_set(void *state) {
    stone_exc_current = (StoneExcState *)state;
}

void *stone_try_begin(void) {
    StoneExcState *cur = stone_exc_cur();
    StoneHandler *h = (StoneHandler *)stone_alloc((int64_t)sizeof(StoneHandler));
    h->prev = cur->handlers;
    cur->handlers = h;
    return (void *)&h->env;
}

void stone_try_end(void *env) {
    StoneHandler *h = (StoneHandler *)env;
    StoneExcState *cur = stone_exc_cur();
    StoneHandler **p = &cur->handlers;
    while (*p != NULL) {
        if (*p == h) {
            *p = h->prev;
            return;
        }
        p = &(*p)->prev;
    }
}

void stone_exc_raise(void *value) {
    StoneExcState *cur = stone_exc_cur();
    cur->exception = value;
    if (cur->handlers != NULL) {
        StoneHandler *h = cur->handlers;
        cur->handlers = h->prev;
        longjmp(h->env, 1);
    }
    StoneString *s = (StoneString *)value;
    if (s != NULL) {
        const char *prefix = "Unhandled exception: ";
        ssize_t wr = write(2, prefix, 21);
        if (s->len > 0) wr = write(2, s->data, (size_t)s->len);
        wr = write(2, "\n", 1);
        (void)wr;
    } else {
        ssize_t wr = write(2, "Unhandled exception\n", 21);
        (void)wr;
    }
    stone_process_fail_current(value);
    exit(1);
}

void *stone_exc_take(void) {
    StoneExcState *cur = stone_exc_cur();
    void *v = cur->exception;
    cur->exception = NULL;
    if (v != NULL && cur->exc_depth < STONE_EXC_STACK_DEPTH) {
        cur->exc_stack[cur->exc_depth++] = v;
    }
    return v;
}

void stone_exc_reraise(void) {
    StoneExcState *cur = stone_exc_cur();
    void *v = cur->exception != NULL ? cur->exception
                                     : (cur->exc_depth > 0 ? cur->exc_stack[cur->exc_depth - 1] : NULL);
    cur->exception = NULL;
    stone_exc_raise(v);
}

void stone_exc_pop(void) {
    StoneExcState *cur = stone_exc_cur();
    if (cur->exc_depth > 0) cur->exc_depth--;
}

void stone_panic(void *message) {
    StoneString *str = (StoneString *)message;
    ssize_t wr = write(2, "panic: ", 7);
    if (str != NULL && str->len > 0) {
        wr = write(2, str->data, (size_t)str->len);
    }
    wr = write(2, "\n", 1);
    (void)wr;
    stone_process_fail_current(message);
    exit(1);
}

extern int64_t stone_main(void);
extern int stone_spec_finish(void);

static int g_stone_process_argc = 0;
static char **g_stone_process_argv = NULL;

int stone_process_argc(void) {
    return g_stone_process_argc;
}

const char *stone_process_argv(int index) {
    if (g_stone_process_argv == NULL || index < 0 || index >= g_stone_process_argc) return "";
    return g_stone_process_argv[index] ? g_stone_process_argv[index] : "";
}

int main(int argc, char **argv) {
    g_stone_process_argc = argc;
    g_stone_process_argv = argv;
    GC_INIT();
    /* The default free-space divisor (3) makes Boehm collect very often under
     * request-scoped allocation churn. Allow more heap growth before a
     * collection; this trades some RSS for significantly lower GC overhead. */
    const char *fsd_env = getenv("STONE_GC_FREE_SPACE_DIVISOR");
    long fsd = fsd_env != NULL ? atol(fsd_env) : 1;
    if (fsd < 1) fsd = 1;
    GC_set_free_space_divisor((GC_word)fsd);
    int64_t rc = stone_main();
    int spec_rc = stone_spec_finish();
    if (spec_rc != 0) return spec_rc;
    return (int)rc;
}
