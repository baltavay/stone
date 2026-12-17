#ifndef TASH_RUNTIME_H
#define TASH_RUNTIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void *tash_alloc(int64_t size);

void *tash_str_new(const char *data, int64_t len);
void *tash_str_concat(void *a, void *b);
int8_t tash_str_eq(void *a, void *b);
void *tash_int_to_str(int64_t value);
void *tash_float_to_str(double value);
void *tash_bool_to_str(int8_t value);

void tash_puts_str(void *s);
void tash_puts_i64(int64_t value);
void tash_puts_f64(double value);
void tash_puts_bool(int8_t value);

void *tash_union_new(int32_t tag, void *obj);

void *tash_result_new(int32_t tag, int64_t payload);
int32_t tash_result_tag(void *box);
int64_t tash_result_payload(void *box);
void tash_panic(void *message);

#ifdef __cplusplus
}
#endif

#endif
