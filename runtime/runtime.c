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
    TashString *s = (TashString *)GC_MALLOC(sizeof(TashString));
    if (s == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
    char *buf = (char *)GC_MALLOC_ATOMIC((size_t)len + 1);
    if (buf == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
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
    int64_t la = sa->len;
    int64_t lb = sb->len;
    TashString *s = (TashString *)GC_MALLOC(sizeof(TashString));
    char *buf = (char *)GC_MALLOC_ATOMIC((size_t)(la + lb) + 1);
    if (s == NULL || buf == NULL) {
        fputs("tash: out of memory\n", stderr);
        abort();
    }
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
}

void tash_puts_i64(int64_t value) {
    printf("%" PRId64 "\n", value);
}

void tash_puts_f64(double value) {
    printf("%.15g\n", value);
}

void tash_puts_bool(int8_t value) {
    puts(value != 0 ? "true" : "false");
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
