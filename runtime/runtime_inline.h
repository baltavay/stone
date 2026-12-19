#ifndef TASH_RUNTIME_INLINE_H
#define TASH_RUNTIME_INLINE_H

#include "runtime.h"

/* Inline array fast paths for generated C. Bounds failures fall back to the
   out-of-line panic path in runtime.c. Native tinygen objects link against
   the external tash_array_*_fast definitions instead. */
static inline int64_t tash_array_get_fast(void *array, int64_t index) {
    TashArray *a = (TashArray *)array;
    if (a != NULL && index >= 0 && index < a->len) {
        return a->data[index];
    }
    return tash_array_get(array, index);
}

static inline void tash_array_set_fast(void *array, int64_t index, int64_t value) {
    TashArray *a = (TashArray *)array;
    if (a != NULL && index >= 0 && index < a->len) {
        a->data[index] = value;
        return;
    }
    tash_array_set(array, index, value);
}

#endif
