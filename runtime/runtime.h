#ifndef TASH_RUNTIME_H
#define TASH_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include <setjmp.h>

#if defined(__GNUC__) || defined(__clang__)
#define TASH_NORETURN __attribute__((noreturn))
#define TASH_COLD __attribute__((cold))
#define TASH_LIKELY(x) __builtin_expect(!!(x), 1)
#else
#define TASH_NORETURN
#define TASH_COLD
#define TASH_LIKELY(x) (x)
#endif

#if defined(__GNUC__) || defined(__clang__)
#define TASH_FORCE_INLINE __attribute__((always_inline)) inline
#else
#define TASH_FORCE_INLINE inline
#endif

#ifdef __cplusplus
extern "C" {
#endif

void *tash_alloc(int64_t size);

void *tash_str_new(const char *data, int64_t len);
void *tash_str_alloc_capacity(int64_t capacity, char **out_data);
void tash_str_finish(void *str, int64_t len, int64_t capacity);
void *tash_str_empty(void);
void *tash_str_concat(void *a, void *b);
void *tash_str_wrap(char *data, int64_t len);
void *tash_str_concat3(void *a, void *b, void *c);
void *tash_str_concat4(void *a, void *b, void *c, void *d);
int8_t tash_str_eq(void *a, void *b);
int64_t tash_str_hash(void *s);
int64_t tash_str_len(void *s);
const char *tash_str_data(void *s);
int64_t tash_sm_byte_at(void *s, int64_t index);
void *tash_sm_substring(void *s, int64_t start, int64_t len);
int8_t tash_sm_contains(void *s, void *needle);
int8_t tash_sm_starts_with(void *s, void *needle);
int8_t tash_sm_ends_with(void *s, void *needle);
int64_t tash_sm_index_of(void *s, void *needle);
void *tash_sm_strip(void *s);
int8_t tash_sm_blank(void *s);
void *tash_sm_collapse_ws(void *s);
void *tash_sm_downcase(void *s);
int64_t tash_sm_to_i(void *s);
void *tash_int_to_str(int64_t value);
void *tash_float_to_str(double value);
void *tash_bool_to_str(int8_t value);

void tash_puts_str(void *s);
void tash_puts_i64(int64_t value);
void tash_puts_f64(double value);
void tash_puts_bool(int8_t value);

typedef struct TashString {
    int64_t len;
    char *data;
    uint64_t hash;
    void *json_cache;
} TashString;

typedef struct TashArray {
    int64_t len;
    int64_t cap;
    int64_t *data;
} TashArray;

void *tash_array_new(void);
void *tash_array_empty_int(void);
void *tash_array_with_len(int64_t length, int64_t value);
void *tash_array_with_len_atomic(int64_t length, int64_t value);
void tash_array_push(void *array, int64_t value);
int64_t tash_array_get(void *array, int64_t index);
void tash_array_set(void *array, int64_t index, int64_t value);
TASH_NORETURN TASH_COLD void tash_array_oob(void *array, int64_t index);
int64_t tash_array_len(void *array);
int64_t tash_array_pop(void *array);
void tash_array_clear(void *array);
void *tash_slice_new(void *array, int64_t start, int64_t len);
int64_t tash_slice_len(void *slice);
int64_t tash_slice_get(void *slice, int64_t index);
void tash_slice_set(void *slice, int64_t index, int64_t value);
void *tash_hash_new(void);
int8_t tash_hash_has(void *hash, int64_t key, int64_t key_kind);
int64_t tash_hash_get(void *hash, int64_t key, int64_t key_kind);
int8_t tash_hash_delete(void *hash, int64_t key, int64_t key_kind);
void tash_hash_set(void *hash, int64_t key, int64_t value, int64_t key_kind);
int64_t tash_hash_len(void *hash);
int64_t tash_hash_key_at(void *hash, int64_t index);
int64_t tash_hash_value_at(void *hash, int64_t index);
void tash_hash_clear(void *hash);

void *tash_proc_new(void *fn, void *env);
void tash_proc_call_void(void *proc);
void tash_proc_call_int(void *proc, int64_t arg);

/* BEAM-style terms (runtime/std_runtime.c). */
int64_t tash_term_atom(void *value);
int64_t tash_term_string(void *value);
int64_t tash_term_binary(void *value);
int64_t tash_term_int(int64_t value);
int64_t tash_term_float(double value);
int64_t tash_term_pid(int64_t value);
int64_t tash_term_tuple_new(void);
int64_t tash_term_list_new(void);
int64_t tash_term_map_new(void);
int8_t tash_term_tuple_add(int64_t handle, int64_t item);
int8_t tash_term_list_add(int64_t handle, int64_t item);
int8_t tash_term_map_put(int64_t handle, int64_t key, int64_t value);
int8_t tash_term_is_atom(int64_t h);
int8_t tash_term_is_int(int64_t h);
int8_t tash_term_is_float(int64_t h);
int8_t tash_term_is_string(int64_t h);
int8_t tash_term_is_binary(int64_t h);
int8_t tash_term_is_pid(int64_t h);
int8_t tash_term_is_tuple(int64_t h);
int8_t tash_term_is_list(int64_t h);
int8_t tash_term_is_map(int64_t h);
void *tash_term_as_atom(int64_t h);
void *tash_term_as_string(int64_t h);
void *tash_term_as_binary(int64_t h);
int64_t tash_term_as_int(int64_t h);
double tash_term_as_float(int64_t h);
int64_t tash_term_as_pid(int64_t h);
int64_t tash_term_tuple_len(int64_t h);
int64_t tash_term_tuple_get(int64_t h, int64_t index);
int64_t tash_term_list_len(int64_t h);
int64_t tash_term_list_get(int64_t h, int64_t index);
int64_t tash_term_map_len(int64_t h);
int64_t tash_term_map_key(int64_t h, int64_t index);
int64_t tash_term_map_value(int64_t h, int64_t index);
void *tash_term_map_get(int64_t h, int64_t key);
int8_t tash_term_equal(int64_t a, int64_t b);
void *tash_term_clone(void *handle);
void *tash_term_serialize(int64_t handle);
int64_t tash_term_deserialize(void *bytes);
void *tash_node_start(void *name, void *host, int64_t port);
void *tash_node_connect(void *name, void *host, int64_t port);
int8_t tash_node_send(void *name, void *process, void *message);
int8_t tash_node_send_term(void *name, void *process, int64_t term);
int8_t tash_node_disconnect(void *name);
int8_t tash_node_stop(void);
void *tash_node_local_name(void);

/* BEAM-inspired process runtime (runtime/process_runtime.c). */
int64_t tash_process_spawn_raw(void *proc);
int64_t tash_process_spawn_dirty_raw(void *proc);
int64_t tash_process_spawn_dirty_named_raw(void *name, void *proc);
int64_t tash_process_spawn_named_raw(void *name, void *proc);
int64_t tash_process_spawn_link_raw(void *proc);
int8_t tash_process_link_raw(int64_t pid);
int8_t tash_process_unlink_raw(int64_t pid);
int8_t tash_process_trap_exit_raw(int8_t enabled);
int8_t tash_process_exit_raw(int64_t pid, void *reason);
void tash_process_exit_self_raw(void *reason);
int64_t tash_process_self(void);
int8_t tash_process_send_raw(int64_t pid, void *message);
int8_t tash_process_send_named_raw(void *name, void *message);
int8_t tash_process_send_term_raw(int64_t pid, int64_t term);
int8_t tash_process_send_named_term_raw(void *name, int64_t term);
int64_t tash_process_receive_term_raw(void);
void *tash_process_try_receive_term_raw(void);
void *tash_process_receive_term_timeout_raw(int64_t ms);
void *tash_process_receive_term_if_timeout_raw(void *predicate, int64_t ms);
int64_t tash_process_receive_term_if_raw(void *predicate);
void *tash_process_receive_raw(void);
void *tash_process_try_receive_raw(void);
void *tash_process_receive_timeout_raw(int64_t ms);
void *tash_process_receive_if_raw(void *predicate);
void *tash_process_receive_if_timeout_raw(void *predicate, int64_t ms);
void *tash_process_whereis_raw(void *name);
void tash_process_sleep_raw(int64_t ms);
void tash_process_yield_raw(void);
int8_t tash_process_alive_raw(int64_t pid);
int8_t tash_process_failed_raw(int64_t pid);
int8_t tash_process_monitor_raw(int64_t pid);
int8_t tash_process_demonitor_raw(int64_t pid);
int64_t tash_process_monitor_ref_raw(int64_t pid);
int8_t tash_process_demonitor_ref_raw(int64_t ref);
int64_t tash_process_info_raw(int64_t pid);
int8_t tash_process_register_factory_raw(void *name, void *proc);
int8_t tash_process_unregister_factory_raw(void *name);
int64_t tash_process_spawn_factory_raw(void *name);
int64_t tash_process_blocking_call(int64_t (*fn)(void *), void *arg);
void *tash_process_put_raw(void *key, void *value);
void *tash_process_get_raw(void *key);

typedef struct TashOwned {
    struct TashOwned *next;
    void (*free_fn)(void *);
} TashOwned;

void tash_process_own(void *ptr, void (*free_fn)(void *));
void tash_process_hold_gc(void *ptr);
void *tash_process_detach_owned(void);
void tash_owned_free_list(void *list);
int tash_process_steal_owned(void *ctx, int (*match)(void *, void *));
void *tash_process_erase_raw(void *key);
void tash_process_erase_all_raw(void);
int64_t tash_process_send_after_raw(int64_t ms, int64_t pid, void *message);
int8_t tash_process_cancel_timer_raw(int64_t id);
int64_t tash_process_count_raw(void);
int8_t tash_process_run_isolated(void *proc);
int64_t tash_process_spawn_cleanup_raw(void *proc, void (*cleanup)(void *, int), void *cleanup_arg);
int64_t tash_process_spawn_arena_cleanup_raw(void *proc, void (*cleanup)(void *, int), void *cleanup_arg);
void *tash_process_detach_arena(void);
void tash_arena_free_detached(void *arena);
void *tash_arena_alloc_raw(size_t size);
int tash_arena_try_grow(void *ptr, size_t old_size, size_t new_size);
int tash_arena_owns(const void *ptr);
int tash_arena_active(void);
void *tash_mem_alloc(size_t size, int zero);
void *tash_mem_alloc_raw(size_t size);
void *tash_mem_realloc(void *p, size_t old_size, size_t new_size);
int tash_mem_is_arena(const void *p);
void *tash_str_gc_copy(void *s);
void *tash_str_gc_wrap_malloc(char *data, int64_t len);
int tash_str_is_malloc_data(void *s);
void *tash_str_new_gc(const char *data, int64_t len);
void *tash_str_wrap_arena(char *data, int64_t len);
void *tash_buf_take_string(int64_t buffer);
int64_t tash_json_gc_clone(int64_t handle);
void tash_process_kill_pid(int64_t pid);
int tash_process_await_fd(int fd, int events, int timeout_ms);
extern _Thread_local int *tash_tick_reductions;
extern _Thread_local uintptr_t tash_tick_stack_guard;
extern _Thread_local uintptr_t *tash_tick_peak;
extern _Thread_local int *tash_tick_pending_fail;
void tash_process_tick(void);
void tash_process_tick_slow(void);

static TASH_FORCE_INLINE void tash_process_tick_fast(void) {
    int *red = tash_tick_reductions;
    if (TASH_LIKELY(red == NULL)) return;
    int marker = 0;
    uintptr_t cur = (uintptr_t)&marker;
    if (__builtin_expect(cur < tash_tick_stack_guard, 0)) {
        tash_process_tick_slow();
        return;
    }
    if (__builtin_expect(*red <= 0 || *tash_tick_pending_fail != 0, 0)) {
        tash_process_tick_slow();
        return;
    }
    (*red)--;
    uintptr_t peak = *tash_tick_peak;
    if (cur < peak) *tash_tick_peak = cur;
}

/* ETS-style in-memory term tables. */
int64_t tash_ets_create(void *name, void *kind);
int64_t tash_ets_find(void *name);
int8_t tash_ets_delete(int64_t id);
void *tash_ets_name(int64_t id);
void *tash_ets_kind(int64_t id);
int8_t tash_ets_insert(int64_t id, int64_t term);
int64_t tash_ets_lookup_count(int64_t id, int64_t key);
int64_t tash_ets_lookup_at(int64_t id, int64_t key, int64_t index);
int64_t tash_ets_get(int64_t id, int64_t key);
int8_t tash_ets_member(int64_t id, int64_t key);
int64_t tash_ets_count(int64_t id);
int64_t tash_ets_delete_key(int64_t id, int64_t key);
int8_t tash_ets_delete_term(int64_t id, int64_t term);
int64_t tash_ets_delete_all(int64_t id);
int64_t tash_ets_all_count(int64_t id);
int64_t tash_ets_all_at(int64_t id, int64_t index);
void *tash_proc_fn(void *proc);
void *tash_proc_env(void *proc);

void *tash_try_begin(void);
void tash_try_end(void *env);
void tash_exc_raise(void *value);
void *tash_exc_state_new(void);
void tash_exc_state_set(void *state);
void tash_process_fail_current(void *reason);
void *tash_exc_take(void);
void tash_exc_reraise(void);
void tash_exc_pop(void);

void *tash_union_new(int32_t tag, void *obj);
void *tash_trait_new(void *data, int64_t type_id);
void *tash_trait_data(void *box);
int64_t tash_trait_type(void *box);

void *tash_result_new(int32_t tag, int64_t payload);
int32_t tash_result_tag(void *box);
int64_t tash_result_payload(void *box);
TASH_NORETURN void tash_panic(void *message);

/* JSON values are opaque GC-managed handles passed around as Int64. */
void *tash_json_parse(void *s);
void *tash_json_stringify(int64_t value);
int64_t tash_json_kind(int64_t value);
void tash_json_bad_handle(void);
int8_t tash_json_is_null(int64_t value);
int8_t tash_json_is_bool(int64_t value);
int8_t tash_json_is_int(int64_t value);
int8_t tash_json_is_float(int64_t value);
int8_t tash_json_is_string(int64_t value);
int8_t tash_json_is_array(int64_t value);
int8_t tash_json_is_object(int64_t value);

static TASH_FORCE_INLINE int8_t tash_json_is_null_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { tash_json_bad_handle(); return 0; }
    return ((const int *)(intptr_t)value)[0] == 0;
}
static TASH_FORCE_INLINE int8_t tash_json_is_bool_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { tash_json_bad_handle(); return 0; }
    return ((const int *)(intptr_t)value)[0] == 1;
}
static TASH_FORCE_INLINE int8_t tash_json_is_int_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { tash_json_bad_handle(); return 0; }
    return ((const int *)(intptr_t)value)[0] == 2;
}
static TASH_FORCE_INLINE int8_t tash_json_is_float_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { tash_json_bad_handle(); return 0; }
    return ((const int *)(intptr_t)value)[0] == 3;
}
static TASH_FORCE_INLINE int8_t tash_json_is_string_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { tash_json_bad_handle(); return 0; }
    return ((const int *)(intptr_t)value)[0] == 4;
}
static TASH_FORCE_INLINE int8_t tash_json_is_array_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { tash_json_bad_handle(); return 0; }
    return ((const int *)(intptr_t)value)[0] == 5;
}
static TASH_FORCE_INLINE int8_t tash_json_is_object_fast(int64_t value) {
    if (__builtin_expect(value == 0, 0)) { tash_json_bad_handle(); return 0; }
    return ((const int *)(intptr_t)value)[0] == 6;
}
int8_t tash_json_as_bool(int64_t value);
int64_t tash_json_as_int(int64_t value);
double tash_json_as_float(int64_t value);
void *tash_json_as_string(int64_t value);
int64_t tash_json_array_len(int64_t value);
int64_t tash_json_array_get(int64_t value, int64_t index);
int64_t tash_json_object_len(int64_t value);
void *tash_json_object_key(int64_t value, int64_t index);
int64_t tash_json_object_value(int64_t value, int64_t index);
void *tash_json_get(int64_t value, void *key);
int64_t tash_json_lookup(int64_t value, void *key);
void *tash_json_rb_jstr(int64_t value, void *key, void *fallback);
void *tash_json_rb_to_s(int64_t value);
int64_t tash_json_field(int64_t value, void *key);
int64_t tash_json_marker(int64_t value);
int8_t tash_json_truthy(int64_t value);
void *tash_json_get_str(int64_t value, void *key);
int64_t tash_json_get_int(int64_t value, void *key, int64_t fallback);
int8_t tash_json_get_bool(int64_t value, void *key, int8_t fallback);
int64_t tash_json_get_obj(int64_t value, void *key);
int64_t tash_json_get_arr(int64_t value, void *key);
int8_t tash_json_has(int64_t value, void *key);
int64_t tash_json_null(void);
int64_t tash_json_from_bool(int8_t value);
int64_t tash_json_from_int(int64_t value);
int64_t tash_json_from_float(double value);
int64_t tash_json_from_string(void *value);
int64_t tash_json_array_new(void);
void tash_json_array_push(int64_t array, int64_t item);
int64_t tash_json_object_new(void);
int64_t tash_json_object_new_capacity(int64_t capacity);
void tash_json_object_set(int64_t object, void *key, int64_t item);
void tash_json_object_append(int64_t object, void *key, int64_t item);
void *tash_json_escape(void *s);
int64_t tash_json_merge(int64_t base, int64_t overlay);

/* Web/string-building helpers for std applications. */
int64_t tash_buf_new(void);
void tash_buf_reserve(int64_t buffer, int64_t capacity);
void tash_buf_append(int64_t buffer, void *s);
void tash_buf_append_int(int64_t buffer, int64_t value);
void tash_buf_append_byte(int64_t buffer, int64_t byte);
void tash_buf_append_escaped(int64_t buffer, void *s);
void tash_buf_append_attr(int64_t buffer, void *name, void *value);
void tash_buf_append_expr(int64_t buffer, int64_t value);
void tash_buf_append_raw_expr(int64_t buffer, int64_t value);
void tash_buf_append_opts_attrs(int64_t buffer, int64_t opts);
void *tash_buf_to_string(int64_t buffer);
void *tash_html_escape(void *s);
void *tash_url_decode(void *s);
void *tash_url_encode(void *s);
void *tash_url_query_get(void *query, void *key);
void *tash_crypto_sha256_hex(void *data);
void *tash_crypto_hmac_sha256_hex(void *key, void *data);
void *tash_crypto_hmac_sha1_hex(void *key, void *data);
void *tash_crypto_pbkdf2_hmac_sha1(void *password, void *salt, int64_t iterations, int64_t key_len);
void *tash_crypto_pbkdf2_hmac_sha256(void *password, void *salt, int64_t iterations, int64_t key_len);
void *tash_crypto_sha1_hex(void *data);
void *tash_crypto_random_hex(int64_t bytes);
void *tash_crypto_aes_encrypt(void *password, void *nonce, void *plaintext);
void *tash_crypto_aes_decrypt(void *password, void *nonce, void *data);
void *tash_base64_encode(void *data);
void *tash_base64_decode(void *data);
void *tash_gzip_compress(void *data);
int64_t tash_crc32(void *data);
int64_t tash_content_hash(void *data);
int64_t tash_now_ms(void);
void *tash_time_year_str(void);
void tash_sleep_ms(int64_t ms);
/* Spec test framework runtime state and runner. */
void tash_spec_begin_group(void *name);
void tash_spec_end_group(void);
void tash_spec_add_example(void *name, void *proc);
void tash_spec_before_each(void *proc);
void tash_spec_after_each(void *proc);
void tash_spec_before_all(void *proc);
void tash_spec_after_all(void *proc);
void tash_spec_fail(void *message);
void tash_spec_pending(void *message);
int tash_spec_finish(void);
void *tash_env_get(void *name);
void tash_env_set(void *name, void *value);
int64_t tash_env_int(void *name, int64_t fallback);
void tash_app_configure(int64_t db, void *root);
int64_t tash_app_db(void);
void *tash_cache_get(void *key);
void tash_cache_set(void *key, void *value);
void tash_cache_clear(void);
void tash_cache_clear_prefix(void *prefix);
int64_t tash_handle_cache_get(void *key);
void tash_handle_cache_set(void *key, int64_t value);
void *tash_app_root(void);
void tash_web_set_application(void *app);
void *tash_web_application(void);
int8_t tash_bcrypt_verify(void *password, void *hash);
void *tash_bcrypt_hash(void *password);
void *tash_session_create(int64_t user_id, int64_t ttl_seconds);
int64_t tash_session_user(void *token);
void tash_session_destroy(void *token);
void *tash_fs_write(void *path, void *data);
void *tash_fs_read(void *path);
void *tash_fs_remove(void *path);
void *tash_fs_mkdirs(void *path);
int8_t tash_fs_run(void *cmd);
void *tash_fs_capture(void *cmd);
int8_t tash_fs_exists(void *path);
int8_t tash_fs_copy(void *src, void *dst);
void *tash_fs_list(void *path);
int64_t tash_fs_size(void *path);
void *tash_image_generate(void *src_path, void *out_dir, void *stem, void *ext, void *desktop_json, void *mobile_json);

/* SQLite and Redis handles are opaque runtime objects passed as Int64. */
void *tash_sqlite_open(void *path);
void tash_sqlite_close(int64_t db);
void *tash_sqlite_exec(int64_t db, void *sql);
void *tash_sqlite_query(int64_t db, void *sql);
int64_t tash_sqlite_rows(int64_t result);
int64_t tash_sqlite_cols(int64_t result);
void *tash_sqlite_get(int64_t result, int64_t row, int64_t col);
int64_t tash_sqlite_get_int(int64_t result, int64_t row, int64_t col);
int8_t tash_sqlite_is_null(int64_t result, int64_t row, int64_t col);
void tash_sqlite_free_result(int64_t result);
void *tash_sqlite_quote(void *s);

void *tash_redis_connect(void *host, int64_t port);
void tash_redis_close(int64_t conn);
void *tash_redis_cmd(int64_t conn, void *command);
void *tash_redis_get(int64_t conn, void *key);
void *tash_redis_set(int64_t conn, void *key, void *value);
void *tash_redis_del(int64_t conn, void *key);

/* HTTP server handle; a context handler serves requests, run() blocks. */
 int64_t tash_http_server_with_handler(void *handler);
void *tash_http_bind_tcp(int64_t server, int64_t port);
void tash_http_run(int64_t server, int64_t max_requests);
void tash_http_close(int64_t server);
int8_t tash_http_serve_static(void *ctx, void *root, void *path);
int8_t tash_http_stream_start(void *ctx, void *proc, void *content_type, void *headers);
int8_t tash_http_websocket_start(void *ctx, void *proc);
int8_t tash_http_stream_write(int64_t stream, void *data);
int8_t tash_http_stream_close(int64_t stream);
int8_t tash_http_stream_closed(int64_t stream);
int8_t tash_http_ws_send_text(int64_t stream, void *data);
int8_t tash_http_ws_send_binary(int64_t stream, void *data);
void *tash_http_ws_recv(int64_t stream);
int8_t tash_http_ws_close(int64_t stream, int64_t code, void *reason);
void tash_http_enable_http2(int64_t server, int8_t enabled);
void tash_http_enable_page_cache(int64_t server, void *prefix);
void *tash_http_fast_cache_key(void *ctx);

#ifdef __cplusplus
}
#endif

#endif
