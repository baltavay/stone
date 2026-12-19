#ifndef TASH_RUNTIME_INLINE_H
#define TASH_RUNTIME_INLINE_H

#include "runtime.h"

/* Inline array fast paths for generated C. Bounds failures fall back to the
   out-of-line panic path in runtime.c. Native tinygen objects link against
   the external tash_array_*_fast definitions instead. */
static inline int64_t tash_array_get_fast(void *array, int64_t index) {
    TashArray *a = (TashArray *)array;
    if (TASH_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        return a->data[index];
    }
    tash_array_oob(array, index);
}

static inline void tash_array_set_fast(void *array, int64_t index, int64_t value) {
    TashArray *a = (TashArray *)array;
    if (TASH_LIKELY(a != NULL && (uint64_t)index < (uint64_t)a->len)) {
        a->data[index] = value;
        return;
    }
    tash_array_oob(array, index);
}

static inline int64_t tash_array_get_unchecked(void *array, int64_t index) {
    TashArray *a = (TashArray *)array;
    return a->data[index];
}

static inline void tash_array_set_unchecked(void *array, int64_t index, int64_t value) {
    TashArray *a = (TashArray *)array;
    a->data[index] = value;
}

static inline int64_t tash_array_len_fast(void *array) {
    TashArray *a = (TashArray *)array;
    return a != NULL ? a->len : 0;
}

#endif
