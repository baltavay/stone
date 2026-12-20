#include "runtime.h"

#include <gc.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct TashString {
    int64_t len;
    char *data;
} TashString;

static TashString tash_empty_string = { 0, (char *)"" };

void *tash_str_empty(void) {
    return &tash_empty_string;
}

typedef struct TashUnionBox {
    int32_t tag;
    int32_t pad;
    void *obj;
} TashUnionBox;

typedef struct TashResultBox {
    int32_t tag;
    int32_t pad;
    int64_t payload;
} TashResultBox;

void *tash_alloc(int64_t size) {
    if (size < 0) {
        size = 0;
    }
    void *p = GC_MALLOC((size_t)size);
    if (p == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    memset(p, 0, (size_t)size);
    return p;
}

void *tash_str_new(const char *data, int64_t len) {
    if (len < 0) {
        len = 0;
    }
    TashString *s = (TashString *)GC_MALLOC(sizeof(TashString) + (size_t)len + 1);
    if (s == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    char *buf = (char *)(s + 1);
    if (len > 0 && data != NULL) {
        memcpy(buf, data, (size_t)len);
    }
    buf[len] = '\0';
    s->len = len;
    s->data = buf;
    return s;
}

void *tash_str_alloc_capacity(int64_t capacity, char **out_data) {
    if (capacity < 0) {
        capacity = 0;
    }
    TashString *s = (TashString *)GC_MALLOC(sizeof(TashString) + (size_t)capacity + 1);
    if (s == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    char *buf = (char *)(s + 1);
    s->len = 0;
    s->data = buf;
    buf[capacity] = '\0';
    if (out_data != NULL) {
        *out_data = buf;
    }
    return s;
}

void tash_str_finish(void *str, int64_t len, int64_t capacity) {
    if (str == NULL) return;
    TashString *s = (TashString *)str;
    if (len < 0) len = 0;
    s->len = len;
    s->data[len] = '\0';
    if (capacity > len) {
        memset(s->data + len + 1, 0, (size_t)(capacity - len));
    }
}

void *tash_str_wrap(char *data, int64_t len) {
    TashString *s = (TashString *)GC_MALLOC(sizeof(TashString));
    if (s == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    s->len = len < 0 ? 0 : len;
    s->data = data != NULL ? data : (char *)"";
    return s;
}

void *tash_str_concat(void *a, void *b) {
    TashString *sa = (TashString *)a;
    TashString *sb = (TashString *)b;
    int64_t la = sa != NULL ? sa->len : 0;
    int64_t lb = sb != NULL ? sb->len : 0;
    if (la == 0) return b;
    if (lb == 0) return a;
    TashString *s = (TashString *)GC_MALLOC(sizeof(TashString) + (size_t)(la + lb) + 1);
    if (s == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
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
    return s;
}

static void *tash_str_concat_many(void *a, void *b, void *c, void *d, int count) {
    void *parts[4] = { a, b, c, d };
    int64_t total = 0;
    for (int i = 0; i < count; i++) {
        TashString *s = (TashString *)parts[i];
        total += s != NULL ? s->len : 0;
    }
    TashString *out = (TashString *)GC_MALLOC(sizeof(TashString) + (size_t)total + 1);
    if (out == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    char *buf = (char *)(out + 1);
    int64_t off = 0;
    for (int i = 0; i < count; i++) {
        TashString *s = (TashString *)parts[i];
        if (s != NULL && s->len > 0) {
            memcpy(buf + off, s->data, (size_t)s->len);
            off += s->len;
        }
    }
    buf[total] = '\0';
    out->len = total;
    out->data = buf;
    return out;
}

void *tash_str_concat3(void *a, void *b, void *c) {
    return tash_str_concat_many(a, b, c, NULL, 3);
}

void *tash_str_concat4(void *a, void *b, void *c, void *d) {
    return tash_str_concat_many(a, b, c, d, 4);
}

int64_t tash_str_len(void *s) {
    TashString *str = (TashString *)s;
    return str != NULL ? str->len : 0;
}

const char *tash_str_data(void *s) {
    TashString *str = (TashString *)s;
    return (str != NULL && str->data != NULL) ? str->data : "";
}

int64_t tash_sm_byte_at(void *s, int64_t index) {
    TashString *str = (TashString *)s;
    if (str == NULL || index < 0 || index >= str->len) {
        tash_panic(tash_str_new("String#byte_at index out of range", 33));
    }
    return (unsigned char)str->data[index];
}

void *tash_sm_substring(void *s, int64_t start, int64_t len) {
    TashString *str = (TashString *)s;
    if (str == NULL || start < 0 || len < 0 || start > str->len || len > str->len - start) {
        tash_panic(tash_str_new("String#substring range out of bounds", 36));
    }
    return tash_str_new(str->data + start, len);
}

int8_t tash_sm_contains(void *s, void *needle) {
    TashString *str = (TashString *)s;
    TashString *n = (TashString *)needle;
    if (str == NULL || n == NULL) return 0;
    if (n->len == 0) return 1;
    if (n->len > str->len) return 0;
    for (int64_t i = 0; i + n->len <= str->len; i++) {
        if (memcmp(str->data + i, n->data, (size_t)n->len) == 0) return 1;
    }
    return 0;
}

int8_t tash_sm_starts_with(void *s, void *needle) {
    TashString *str = (TashString *)s;
    TashString *n = (TashString *)needle;
    if (str == NULL || n == NULL) return 0;
    if (n->len > str->len) return 0;
    return (n->len == 0 || memcmp(str->data, n->data, (size_t)n->len) == 0) ? 1 : 0;
}

int8_t tash_sm_ends_with(void *s, void *needle) {
    TashString *str = (TashString *)s;
    TashString *n = (TashString *)needle;
    if (str == NULL || n == NULL) return 0;
    if (n->len > str->len) return 0;
    return (n->len == 0 || memcmp(str->data + str->len - n->len, n->data, (size_t)n->len) == 0) ? 1 : 0;
}

void *tash_sm_strip(void *s) {
    TashString *str = (TashString *)s;
    if (str == NULL || str->len == 0) return tash_str_new("", 0);
    int64_t start = 0;
    int64_t end = str->len;
    while (start < end && (unsigned char)str->data[start] <= ' ') start++;
    while (end > start && (unsigned char)str->data[end - 1] <= ' ') end--;
    if (start == 0 && end == str->len) return s;
    return tash_str_new(str->data + start, end - start);
}

void *tash_sm_downcase(void *s) {
    TashString *str = (TashString *)s;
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
    void *out = tash_str_new(str->data, str->len);
    TashString *o = (TashString *)out;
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

int64_t tash_sm_to_i(void *s) {
    TashString *str = (TashString *)s;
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

int64_t tash_sm_index_of(void *s, void *needle) {
    TashString *str = (TashString *)s;
    TashString *n = (TashString *)needle;
    if (str == NULL || n == NULL) return -1;
    if (n->len == 0) return 0;
    if (n->len > str->len) return -1;
    for (int64_t i = 0; i + n->len <= str->len; i++) {
        if (memcmp(str->data + i, n->data, (size_t)n->len) == 0) return i;
    }
    return -1;
}

int64_t tash_str_hash(void *s) {
    TashString *str = (TashString *)s;
    if (str == NULL || str->data == NULL) return 0;
    uint64_t h = UINT64_C(14695981039346656037);
    for (int64_t i = 0; i < str->len; i++) {
        h ^= (unsigned char)str->data[i];
        h *= UINT64_C(1099511628211);
    }
    return (int64_t)h;
}

int8_t tash_str_eq(void *a, void *b) {
    TashString *sa = (TashString *)a;
    TashString *sb = (TashString *)b;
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

void *tash_int_to_str(int64_t value) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRId64, value);
    if (n < 0) {
        n = 0;
    }
    return tash_str_new(buf, (int64_t)n);
}

void *tash_float_to_str(double value) {
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%.15g", value);
    if (n < 0) {
        n = 0;
    }
    return tash_str_new(buf, (int64_t)n);
}

void *tash_bool_to_str(int8_t value) {
    if (value != 0) {
        return tash_str_new("true", 4);
    }
    return tash_str_new("false", 5);
}

void tash_puts_str(void *s) {
    TashString *str = (TashString *)s;
    if (str != NULL && str->len > 0) {
        fwrite(str->data, 1, (size_t)str->len, stdout);
    }
    fputc('\n', stdout);
    fflush(stdout);
}

void tash_puts_i64(int64_t value) {
    printf("%" PRId64 "\n", value);
    fflush(stdout);
}

void tash_puts_f64(double value) {
    printf("%.15g\n", value);
    fflush(stdout);
}

void tash_puts_bool(int8_t value) {
    puts(value != 0 ? "true" : "false");
    fflush(stdout);
}

void *tash_union_new(int32_t tag, void *obj) {
    TashUnionBox *box = (TashUnionBox *)GC_MALLOC(sizeof(TashUnionBox));
    if (box == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    box->tag = tag;
    box->pad = 0;
    box->obj = obj;
    return box;
}

typedef struct TashTraitBox {
    void *data;
    int64_t type_id;
} TashTraitBox;

void *tash_trait_new(void *data, int64_t type_id) {
    TashTraitBox *box = (TashTraitBox *)GC_MALLOC(sizeof(TashTraitBox));
    if (box == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    box->data = data;
    box->type_id = type_id;
    return box;
}

void *tash_trait_data(void *box) {
    return ((TashTraitBox *)box)->data;
}

int64_t tash_trait_type(void *box) {
    return ((TashTraitBox *)box)->type_id;
}

void *tash_result_new(int32_t tag, int64_t payload) {
    TashResultBox *box = (TashResultBox *)GC_MALLOC(sizeof(TashResultBox));
    if (box == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    box->tag = tag;
    box->pad = 0;
    box->payload = payload;
    return box;
}

int32_t tash_result_tag(void *box) {
    TashResultBox *b = (TashResultBox *)box;
    return b != NULL ? b->tag : -1;
}

int64_t tash_result_payload(void *box) {
    TashResultBox *b = (TashResultBox *)box;
    return b != NULL ? b->payload : 0;
}

typedef struct TashSlice {
    TashArray *array;
    int64_t start;
    int64_t len;
} TashSlice;

typedef struct TashHashEntry {
    int64_t key;
    int64_t value;
    int8_t used;
} TashHashEntry;

typedef struct TashHash {
    int64_t len;
    int64_t slots;
    int64_t cap;
    TashHashEntry *entries;
} TashHash;

static void *tash_gc_realloc(void *p, size_t size) {
    void *out = GC_REALLOC(p, size);
    if (out == NULL && size > 0) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    return out;
}

void *tash_array_new(void) {
    TashArray *a = (TashArray *)tash_alloc((int64_t)sizeof(TashArray));
    return a;
}

/* Shared immutable empty Int array for zero-argument call sites.
 * Callers must not mutate the returned array. */
void *tash_array_empty_int(void) {
    static TashArray empty = { 0, 0, NULL };
    return &empty;
}

static void *tash_array_alloc_filled(int64_t length, int64_t value, int atomic) {
    if (length < 0) {
        tash_panic(tash_str_new("Array.new length must be non-negative", 37));
    }
    if ((uint64_t)length > (uint64_t)(SIZE_MAX / sizeof(int64_t))) {
        tash_panic(tash_str_new("Array.new length is too large", 29));
    }
    TashArray *a = (TashArray *)tash_alloc((int64_t)sizeof(TashArray));
    a->len = length;
    a->cap = length;
    if (length == 0) {
        a->data = NULL;
        return a;
    }
    size_t bytes = (size_t)length * sizeof(int64_t);
    a->data = (int64_t *)(atomic ? GC_MALLOC_ATOMIC(bytes) : GC_MALLOC(bytes));
    if (a->data == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    if (value == 0) {
        memset(a->data, 0, bytes);
    } else {
        for (int64_t i = 0; i < length; i++) a->data[i] = value;
    }
    return a;
}

void *tash_array_with_len(int64_t length, int64_t value) {
    return tash_array_alloc_filled(length, value, 0);
}

void *tash_array_with_len_atomic(int64_t length, int64_t value) {
    return tash_array_alloc_filled(length, value, 1);
}

void tash_array_push(void *array, int64_t value) {
    TashArray *a = (TashArray *)array;
    if (a == NULL) return;
    if (a->len == a->cap) {
        int64_t ncap = a->cap ? a->cap * 2 : 8;
        a->data = (int64_t *)tash_gc_realloc(a->data, (size_t)ncap * sizeof(int64_t));
        a->cap = ncap;
    }
    a->data[a->len++] = value;
}

int64_t tash_array_get(void *array, int64_t index) {
    TashArray *a = (TashArray *)array;
    if (a == NULL || index < 0 || index >= a->len) {
        tash_panic(tash_str_new("Array index out of bounds", 25));
    }
    return a->data[index];
}

void tash_array_set(void *array, int64_t index, int64_t value) {
    TashArray *a = (TashArray *)array;
    if (a == NULL || index < 0 || index >= a->len) {
        tash_panic(tash_str_new("Array index out of bounds", 25));
    }
    a->data[index] = value;
}

void tash_array_oob(void *array, int64_t index) {
    (void)array;
    (void)index;
    tash_panic(tash_str_new("Array index out of bounds", 25));
}

int64_t tash_array_get_fast(void *array, int64_t index) {
    TashArray *a = (TashArray *)array;
    if (TASH_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        return a->data[index];
    }
    tash_array_oob(array, index);
}

void tash_array_set_fast(void *array, int64_t index, int64_t value) {
    TashArray *a = (TashArray *)array;
    if (TASH_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        a->data[index] = value;
        return;
    }
    tash_array_oob(array, index);
}

int64_t tash_array_get_unchecked(void *array, int64_t index) {
    TashArray *a = (TashArray *)array;
    return a->data[index];
}

void tash_array_set_unchecked(void *array, int64_t index, int64_t value) {
    TashArray *a = (TashArray *)array;
    a->data[index] = value;
}

int64_t tash_array_len(void *array) {
    TashArray *a = (TashArray *)array;
    return a != NULL ? a->len : 0;
}

int64_t tash_array_len_fast(void *array) {
    TashArray *a = (TashArray *)array;
    return a != NULL ? a->len : 0;
}

int64_t tash_array_pop(void *array) {
    TashArray *a = (TashArray *)array;
    if (a == NULL || a->len == 0) {
        tash_panic(tash_str_new("Array pop on empty array", 24));
    }
    return a->data[--a->len];
}

void tash_array_clear(void *array) {
    TashArray *a = (TashArray *)array;
    if (a != NULL) a->len = 0;
}

void *tash_slice_new(void *array, int64_t start, int64_t len) {
    TashArray *a = (TashArray *)array;
    if (a == NULL || start < 0 || len < 0 || start > a->len || len > a->len - start) {
        tash_panic(tash_str_new("Slice range out of bounds", 25));
    }
    TashSlice *s = (TashSlice *)tash_alloc((int64_t)sizeof(TashSlice));
    s->array = a;
    s->start = start;
    s->len = len;
    return s;
}

int64_t tash_slice_len(void *slice) {
    TashSlice *s = (TashSlice *)slice;
    return s != NULL ? s->len : 0;
}

int64_t tash_slice_get(void *slice, int64_t index) {
    TashSlice *s = (TashSlice *)slice;
    if (s == NULL || index < 0 || index >= s->len) {
        tash_panic(tash_str_new("Slice index out of bounds", 25));
    }
    return s->array->data[s->start + index];
}

void tash_slice_set(void *slice, int64_t index, int64_t value) {
    TashSlice *s = (TashSlice *)slice;
    if (s == NULL || index < 0 || index >= s->len) {
        tash_panic(tash_str_new("Slice index out of bounds", 25));
    }
    s->array->data[s->start + index] = value;
}

static int8_t tash_hash_key_eq(int64_t a, int64_t b, int64_t key_kind) {
    if (key_kind == 1) {
        TashString *sa = (TashString *)(intptr_t)a;
        TashString *sb = (TashString *)(intptr_t)b;
        if (sa == sb) return 1;
        if (sa == NULL || sb == NULL) return 0;
        if (sa->len != sb->len) return 0;
        return memcmp(sa->data, sb->data, (size_t)sa->len) == 0;
    }
    return a == b;
}

void *tash_hash_new(void) {
    TashHash *h = (TashHash *)tash_alloc((int64_t)sizeof(TashHash));
    return h;
}

static TashHashEntry *tash_hash_find(TashHash *h, int64_t key, int64_t key_kind, int64_t *out_slot) {
    if (h == NULL) return NULL;
    for (int64_t i = 0; i < h->slots; i++) {
        if (h->entries[i].used && tash_hash_key_eq(h->entries[i].key, key, key_kind)) {
            if (out_slot) *out_slot = i;
            return &h->entries[i];
        }
    }
    return NULL;
}

int8_t tash_hash_has(void *hash, int64_t key, int64_t key_kind) {
    return tash_hash_find((TashHash *)hash, key, key_kind, NULL) != NULL;
}

int64_t tash_hash_get(void *hash, int64_t key, int64_t key_kind) {
    TashHashEntry *e = tash_hash_find((TashHash *)hash, key, key_kind, NULL);
    if (e == NULL) {
        tash_panic(tash_str_new("Hash key not found", 18));
    }
    return e->value;
}

void tash_hash_set(void *hash, int64_t key, int64_t value, int64_t key_kind) {
    TashHash *h = (TashHash *)hash;
    if (h == NULL) return;
    TashHashEntry *e = tash_hash_find(h, key, key_kind, NULL);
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
            h->entries = (TashHashEntry *)tash_gc_realloc(h->entries, (size_t)ncap * sizeof(TashHashEntry));
            memset(h->entries + h->cap, 0, (size_t)(ncap - h->cap) * sizeof(TashHashEntry));
            h->cap = ncap;
        }
        slot = h->slots++;
    }
    h->entries[slot].key = key;
    h->entries[slot].value = value;
    h->entries[slot].used = 1;
    h->len++;
}

int8_t tash_hash_delete(void *hash, int64_t key, int64_t key_kind) {
    TashHash *h = (TashHash *)hash;
    int64_t slot = -1;
    TashHashEntry *e = tash_hash_find(h, key, key_kind, &slot);
    if (e == NULL) return 0;
    e->used = 0;
    e->key = 0;
    e->value = 0;
    h->len--;
    (void)slot;
    return 1;
}

int64_t tash_hash_len(void *hash) {
    TashHash *h = (TashHash *)hash;
    return h != NULL ? h->len : 0;
}

static TashHashEntry *tash_hash_nth(TashHash *h, int64_t index) {
    if (h == NULL || index < 0) return NULL;
    int64_t seen = 0;
    for (int64_t i = 0; i < h->slots; i++) {
        if (!h->entries[i].used) continue;
        if (seen == index) return &h->entries[i];
        seen++;
    }
    return NULL;
}

int64_t tash_hash_key_at(void *hash, int64_t index) {
    TashHashEntry *e = tash_hash_nth((TashHash *)hash, index);
    if (e == NULL) tash_panic(tash_str_new("Hash index out of bounds", 24));
    return e->key;
}

int64_t tash_hash_value_at(void *hash, int64_t index) {
    TashHashEntry *e = tash_hash_nth((TashHash *)hash, index);
    if (e == NULL) tash_panic(tash_str_new("Hash index out of bounds", 24));
    return e->value;
}

void tash_hash_clear(void *hash) {
    TashHash *h = (TashHash *)hash;
    if (h != NULL) {
        h->len = 0;
        h->slots = 0;
    }
}

typedef struct TashProc {
    void *fn;
    void *env;
} TashProc;

void *tash_proc_new(void *fn, void *env) {
    TashProc *p = (TashProc *)tash_alloc((int64_t)sizeof(TashProc));
    p->fn = fn;
    p->env = env;
    return p;
}

void *tash_proc_fn(void *proc) {
    TashProc *p = (TashProc *)proc;
    return p != NULL ? p->fn : NULL;
}

void *tash_proc_env(void *proc) {
    TashProc *p = (TashProc *)proc;
    return p != NULL ? p->env : NULL;
}

void tash_proc_call_void(void *proc) {
    TashProc *p = (TashProc *)proc;
    if (p != NULL && p->fn != NULL) {
        ((void (*)(void *))p->fn)(p->env);
    }
}

void tash_proc_call_int(void *proc, int64_t arg) {
    TashProc *p = (TashProc *)proc;
    if (p != NULL && p->fn != NULL) {
        ((void (*)(int64_t, void *))p->fn)(arg, p->env);
    }
}

typedef struct TashHandler {
    jmp_buf env;
    struct TashHandler *prev;
} TashHandler;

#define TASH_EXC_STACK_DEPTH 16

typedef struct TashExcState {
    TashHandler *handlers;
    void *exception;
    void *exc_stack[TASH_EXC_STACK_DEPTH];
    int exc_depth;
} TashExcState;

static _Thread_local TashExcState tash_default_exc_state;
static _Thread_local TashExcState *tash_exc_current = NULL;

static TashExcState *tash_exc_cur(void) {
    return tash_exc_current != NULL ? tash_exc_current : &tash_default_exc_state;
}

void *tash_exc_state_new(void) {
    TashExcState *s = (TashExcState *)GC_MALLOC(sizeof(TashExcState));
    if (s == NULL) abort();
    memset(s, 0, sizeof(*s));
    return s;
}

void tash_exc_state_set(void *state) {
    tash_exc_current = (TashExcState *)state;
}

void *tash_try_begin(void) {
    TashExcState *cur = tash_exc_cur();
    TashHandler *h = (TashHandler *)tash_alloc((int64_t)sizeof(TashHandler));
    h->prev = cur->handlers;
    cur->handlers = h;
    return (void *)&h->env;
}

void tash_try_end(void *env) {
    TashHandler *h = (TashHandler *)env;
    TashExcState *cur = tash_exc_cur();
    TashHandler **p = &cur->handlers;
    while (*p != NULL) {
        if (*p == h) {
            *p = h->prev;
            return;
        }
        p = &(*p)->prev;
    }
}

void tash_exc_raise(void *value) {
    TashExcState *cur = tash_exc_cur();
    cur->exception = value;
    if (cur->handlers != NULL) {
        TashHandler *h = cur->handlers;
        cur->handlers = h->prev;
        longjmp(h->env, 1);
    }
    TashString *s = (TashString *)value;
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
    tash_process_fail_current(value);
    exit(1);
}

void *tash_exc_take(void) {
    TashExcState *cur = tash_exc_cur();
    void *v = cur->exception;
    cur->exception = NULL;
    if (v != NULL && cur->exc_depth < TASH_EXC_STACK_DEPTH) {
        cur->exc_stack[cur->exc_depth++] = v;
    }
    return v;
}

void tash_exc_reraise(void) {
    TashExcState *cur = tash_exc_cur();
    void *v = cur->exception != NULL ? cur->exception
                                     : (cur->exc_depth > 0 ? cur->exc_stack[cur->exc_depth - 1] : NULL);
    cur->exception = NULL;
    tash_exc_raise(v);
}

void tash_exc_pop(void) {
    TashExcState *cur = tash_exc_cur();
    if (cur->exc_depth > 0) cur->exc_depth--;
}

void tash_panic(void *message) {
    TashString *str = (TashString *)message;
    ssize_t wr = write(2, "panic: ", 7);
    if (str != NULL && str->len > 0) {
        wr = write(2, str->data, (size_t)str->len);
    }
    wr = write(2, "\n", 1);
    (void)wr;
    tash_process_fail_current(message);
    exit(1);
}

extern int64_t tash_main(void);
extern int tash_spec_finish(void);

int main(void) {
    GC_INIT();
    /* The default free-space divisor (3) makes Boehm collect very often under
     * request-scoped allocation churn. Allow more heap growth before a
     * collection; this trades some RSS for significantly lower GC overhead. */
    const char *fsd_env = getenv("TASH_GC_FREE_SPACE_DIVISOR");
    long fsd = fsd_env != NULL ? atol(fsd_env) : 1;
    if (fsd < 1) fsd = 1;
    GC_set_free_space_divisor((GC_word)fsd);
    int64_t rc = tash_main();
    int spec_rc = tash_spec_finish();
    if (spec_rc != 0) return spec_rc;
    return (int)rc;
}
