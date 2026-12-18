#include "runtime.h"

#include <gc.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    return tash_str_new(str->data + start, end - start);
}

void *tash_sm_downcase(void *s) {
    TashString *str = (TashString *)s;
    if (str == NULL || str->len == 0) return tash_str_new("", 0);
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

void tash_panic(void *message) {
    TashString *str = (TashString *)message;
    fputs("panic: ", stderr);
    if (str != NULL && str->len > 0) {
        fwrite(str->data, 1, (size_t)str->len, stderr);
    }
    fputc('\n', stderr);
    exit(1);
}

extern int64_t tash_main(void);

int main(void) {
    GC_INIT();
    return (int)tash_main();
}
