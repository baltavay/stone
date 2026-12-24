#define _GNU_SOURCE
#ifndef GC_THREADS
#define GC_THREADS
#endif
#include "runtime.h"
#include "runtime_arena.h"

#include <arpa/inet.h>
#include <crypt.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif
#if (defined(__x86_64__) || defined(__i386__))
#include <nmmintrin.h>
#endif
#include <gc.h>
#include <inttypes.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <nghttp2/nghttp2.h>
#include <openssl/evp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

/* ================================================================== */
/* Common helpers                                                     */
/* ================================================================== */

static const char *str_data(void *s) {
    return s != NULL ? stone_str_data(s) : "";
}

static int64_t str_len(void *s) {
    return s != NULL ? stone_str_len(s) : 0;
}

static void std_panicf(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    stone_panic(stone_str_new(buf, n));
    abort();
}

static void *res_ok_int(int64_t value) {
    return stone_result_new(0, value);
}

static void *res_err_str(void *str) {
    if (stone_arena_active()) stone_process_hold_gc(str);
    return stone_result_new(1, (int64_t)(intptr_t)str);
}

static void *res_err_c(const char *msg) {
    return res_err_str(stone_str_new(msg, (int64_t)strlen(msg)));
}

static void *res_ok_str(void *str) {
    if (stone_arena_active()) stone_process_hold_gc(str);
    return stone_result_new(0, (int64_t)(intptr_t)str);
}

/* ================================================================== */
/* Web/string building helpers                                        */
/* ================================================================== */

typedef struct StoneBuf {
    StoneOwned owned;
    char *data;
    char *detached;
    size_t detached_cap;
    size_t len;
    size_t cap;
} StoneBuf;

static void buf_data_free(char *data, size_t cap) {
    (void)cap;
    if (data == NULL) return;
    free(data);
}

static void stone_buf_free_data(void *ptr) {
    StoneBuf *b = (StoneBuf *)ptr;
    if (b == NULL) return;
    buf_data_free(b->data, b->cap);
    buf_data_free(b->detached, b->detached_cap);
    b->data = NULL;
    b->detached = NULL;
    b->detached_cap = 0;
    b->len = 0;
    b->cap = 0;
}

static int buf_detached_match(void *owned_ptr, void *data) {
    StoneBuf *b = (StoneBuf *)owned_ptr;
    if (b == NULL || b->owned.free_fn != stone_buf_free_data) return 0;
    if (b->detached != (char *)data) return 0;
    b->detached = NULL;
    b->detached_cap = 0;
    return 1;
}

int64_t stone_buf_new(void) {
    StoneBuf *b = (StoneBuf *)stone_alloc((int64_t)sizeof(StoneBuf));
    if (b == NULL) std_panicf("Std::Buf: out of memory");
    b->data = NULL;
    b->detached = NULL;
    b->detached_cap = 0;
    b->len = 0;
    b->cap = 0;
    stone_process_own(b, stone_buf_free_data);
    return (int64_t)(intptr_t)b;
}

static StoneBuf *buf_from_handle(int64_t h) {
    if (h == 0) std_panicf("Std::Buf: invalid handle");
    return (StoneBuf *)(intptr_t)h;
}

static void buf_grow(StoneBuf *b, size_t newcap) {
    char *p = (char *)realloc(b->data, newcap);
    if (p == NULL) std_panicf("Std::Buf: out of memory");
    b->data = p;
    b->cap = newcap;
}

static STONE_FORCE_INLINE void buf_reserve(StoneBuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra + 1) cap *= 2;
    buf_grow(b, cap);
}

static STONE_FORCE_INLINE void buf_copy_bytes(char *dst, const char *src, size_t n) {
    if (STONE_LIKELY(n >= 16)) {
        uint64_t a, b;
        memcpy(&a, src, 8); memcpy(&b, src + 8, 8);
        memcpy(dst, &a, 8); memcpy(dst + 8, &b, 8);
        if (n > 16) {
            memcpy(&a, src + n - 16, 8); memcpy(&b, src + n - 8, 8);
            memcpy(dst + n - 16, &a, 8); memcpy(dst + n - 8, &b, 8);
        }
    } else if (n >= 8) {
        uint64_t a, b;
        memcpy(&a, src, 8); memcpy(&b, src + n - 8, 8);
        memcpy(dst, &a, 8); memcpy(dst + n - 8, &b, 8);
    } else if (n >= 4) {
        uint32_t a, b;
        memcpy(&a, src, 4); memcpy(&b, src + n - 4, 4);
        memcpy(dst, &a, 4); memcpy(dst + n - 4, &b, 4);
    } else if (n >= 2) {
        uint16_t a, b;
        memcpy(&a, src, 2); memcpy(&b, src + n - 2, 2);
        memcpy(dst, &a, 2); memcpy(dst + n - 2, &b, 2);
    } else if (n == 1) dst[0] = src[0];
}

static STONE_FORCE_INLINE void buf_append_raw(StoneBuf *b, const char *data, size_t n) {
    if (n == 0) return;
    buf_reserve(b, n);
    if (STONE_LIKELY(n <= 32)) buf_copy_bytes(b->data + b->len, data, n);
    else memcpy(b->data + b->len, data, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static inline int html_is_special(unsigned char c) {
    return c == '&' || c == '<' || c == '>' || c == '"' || c == '\'';
}

static const unsigned char g_html_special[256] = {
    ['&'] = 1, ['<'] = 1, ['>'] = 1, ['"'] = 1, ['\''] = 1
};

static inline uint64_t html_swar_eq(uint64_t v, unsigned char c) {
    const uint64_t ones = UINT64_C(0x0101010101010101);
    const uint64_t highs = UINT64_C(0x8080808080808080);
    uint64_t x = v ^ (ones * (uint64_t)c);
    return (x - ones) & ~x & highs;
}

static size_t html_scan_plain(const char *in, size_t n) {
    size_t i = 0;
#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__))
    __m128i amp = _mm_set1_epi8('&');
    __m128i lt = _mm_set1_epi8('<');
    __m128i gt = _mm_set1_epi8('>');
    __m128i dq = _mm_set1_epi8('"');
    __m128i sq = _mm_set1_epi8('\'');
    while (i + 16 <= n) {
        __m128i v = _mm_loadu_si128((const __m128i *)(in + i));
        __m128i m = _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v, amp), _mm_cmpeq_epi8(v, lt)),
                                 _mm_or_si128(_mm_cmpeq_epi8(v, gt),
                                              _mm_or_si128(_mm_cmpeq_epi8(v, dq), _mm_cmpeq_epi8(v, sq))));
        int mask = _mm_movemask_epi8(m);
        if (mask != 0) return i + (size_t)__builtin_ctz((unsigned)mask);
        i += 16;
    }
#endif
#if defined(__SSE2__)
    const __m128i c_amp  = _mm_set1_epi8('&');
    const __m128i c_lt   = _mm_set1_epi8('<');
    const __m128i c_gt   = _mm_set1_epi8('>');
    const __m128i c_quot = _mm_set1_epi8('"');
    const __m128i c_apos = _mm_set1_epi8('\'');
    while (i + 32 <= n) {
        __m128i v0 = _mm_loadu_si128((const __m128i *)(in + i));
        __m128i v1 = _mm_loadu_si128((const __m128i *)(in + i + 16));
        __m128i m0 = _mm_or_si128(
            _mm_or_si128(_mm_cmpeq_epi8(v0, c_amp), _mm_cmpeq_epi8(v0, c_lt)),
            _mm_or_si128(_mm_cmpeq_epi8(v0, c_gt),
                _mm_or_si128(_mm_cmpeq_epi8(v0, c_quot), _mm_cmpeq_epi8(v0, c_apos))));
        int mask0 = _mm_movemask_epi8(m0);
        if (mask0 != 0) return i + (size_t)__builtin_ctz((unsigned)mask0);
        __m128i m1 = _mm_or_si128(
            _mm_or_si128(_mm_cmpeq_epi8(v1, c_amp), _mm_cmpeq_epi8(v1, c_lt)),
            _mm_or_si128(_mm_cmpeq_epi8(v1, c_gt),
                _mm_or_si128(_mm_cmpeq_epi8(v1, c_quot), _mm_cmpeq_epi8(v1, c_apos))));
        int mask1 = _mm_movemask_epi8(m1);
        if (mask1 != 0) return i + 16 + (size_t)__builtin_ctz((unsigned)mask1);
        i += 32;
    }
    if (i + 16 <= n) {
        __m128i v = _mm_loadu_si128((const __m128i *)(in + i));
        __m128i m = _mm_or_si128(
            _mm_or_si128(_mm_cmpeq_epi8(v, c_amp), _mm_cmpeq_epi8(v, c_lt)),
            _mm_or_si128(_mm_cmpeq_epi8(v, c_gt),
                _mm_or_si128(_mm_cmpeq_epi8(v, c_quot), _mm_cmpeq_epi8(v, c_apos))));
        int mask = _mm_movemask_epi8(m);
        if (mask != 0) return i + (size_t)__builtin_ctz((unsigned)mask);
        i += 16;
    }
#endif
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    while (i + 8 <= n) {
        uint64_t v;
        memcpy(&v, in + i, 8);
        uint64_t m = html_swar_eq(v, '&') | html_swar_eq(v, '<') | html_swar_eq(v, '>') |
                     html_swar_eq(v, '"') | html_swar_eq(v, '\'');
        if (m != 0) return i + (size_t)(__builtin_ctzll(m) >> 3);
        i += 8;
    }
#endif
    while (i < n && !g_html_special[(unsigned char)in[i]]) i++;
    return i;
}

static size_t html_escape_into(char *out, const char *in, size_t n) {
    size_t i = 0;
    size_t o = 0;
    while (i < n) {
        size_t plain = html_scan_plain(in + i, n - i);
        size_t start = i;
        i += plain;
        if (i > start) {
            memcpy(out + o, in + start, i - start);
            o += i - start;
        }
        if (i >= n) break;
        unsigned char c = (unsigned char)in[i++];
        switch (c) {
            case '&': memcpy(out + o, "&amp;", 5); o += 5; break;
            case '<': memcpy(out + o, "&lt;", 4); o += 4; break;
            case '>': memcpy(out + o, "&gt;", 4); o += 4; break;
            case '"': memcpy(out + o, "&quot;", 6); o += 6; break;
            default: memcpy(out + o, "&#39;", 5); o += 5; break;
        }
    }
    return o;
}

static size_t html_escaped_len(const char *in, size_t n) {
    size_t len = n;
    size_t i = 0;
    while (i < n) {
        i += html_scan_plain(in + i, n - i);
        if (i >= n) break;
        unsigned char c = (unsigned char)in[i++];
        if (c == '&') len += 4;
        else if (c == '"') len += 5;
        else if (c == '\'') len += 4;
        else len += 3;
    }
    return len;
}

static void html_append_escaped(StoneBuf *b, const char *in, size_t n) {
    size_t i = 0;
    while (i < n) {
        size_t plain = html_scan_plain(in + i, n - i);
        if (plain > 0) {
            buf_append_raw(b, in + i, plain);
            i += plain;
        }
        if (i >= n) break;
        unsigned char c = (unsigned char)in[i++];
        const char *rep;
        size_t rl;
        switch (c) {
            case '&': rep = "&amp;"; rl = 5; break;
            case '<': rep = "&lt;"; rl = 4; break;
            case '>': rep = "&gt;"; rl = 4; break;
            case '"': rep = "&quot;"; rl = 6; break;
            default: rep = "&#39;"; rl = 5; break;
        }
        buf_append_raw(b, rep, rl);
    }
}

void stone_buf_reserve(int64_t handle, int64_t capacity) {
    StoneBuf *b = buf_from_handle(handle);
    if (capacity <= 0) return;
    if ((size_t)capacity <= b->cap) return;
    size_t cap = (size_t)capacity + 1;
    buf_grow(b, cap);
    b->data[b->len] = '\0';
}

void stone_buf_append(int64_t handle, void *s) {
    StoneBuf *b = buf_from_handle(handle);
    int64_t n = str_len(s);
    if (n <= 0) return;
    buf_append_raw(b, str_data(s), (size_t)n);
}

void stone_buf_append_escaped(int64_t handle, void *s) {
    StoneBuf *b = buf_from_handle(handle);
    int64_t n = str_len(s);
    if (n <= 0) return;
    const char *in = str_data(s);
    size_t plain = html_scan_plain(in, (size_t)n);
    if (plain == (size_t)n) {
        buf_append_raw(b, in, (size_t)n);
        return;
    }
    buf_append_raw(b, in, plain);
    html_append_escaped(b, in + plain, (size_t)n - plain);
}

void stone_buf_append_attr(int64_t handle, void *name, void *value) {
    StoneBuf *b = buf_from_handle(handle);
    int64_t nn = str_len(name);
    int64_t vn = str_len(value);
    if (vn < 0) vn = 0;
    const char *v = str_data(value);
    size_t plain = html_scan_plain(v, (size_t)vn);
    if (plain == (size_t)vn) {
        buf_reserve(b, (size_t)nn + (size_t)vn + 4);
        char *p = b->data + b->len;
        *p++ = ' ';
        if (nn > 0) {
            memcpy(p, str_data(name), (size_t)nn);
            p += nn;
        }
        *p++ = '=';
        *p++ = '"';
        if (vn > 0) {
            memcpy(p, v, (size_t)vn);
            p += vn;
        }
        *p++ = '"';
        *p = '\0';
        b->len = (size_t)(p - b->data);
        return;
    }
    buf_append_raw(b, " ", 1);
    if (nn > 0) buf_append_raw(b, str_data(name), (size_t)nn);
    buf_append_raw(b, "=\"", 2);
    buf_append_raw(b, v, plain);
    html_append_escaped(b, v + plain, (size_t)vn - plain);
    buf_append_raw(b, "\"", 1);
}

void stone_buf_append_byte(int64_t handle, int64_t value) {
    StoneBuf *b = buf_from_handle(handle);
    buf_reserve(b, 1);
    b->data[b->len++] = (char)value;
    b->data[b->len] = '\0';
}

void stone_buf_append_int(int64_t handle, int64_t value) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%" PRId64, value);
    if (n < 0) n = 0;
    buf_append_raw(buf_from_handle(handle), tmp, (size_t)n);
}

/* Copies the buffer into an immutable GC string. Later appends to the buffer
 * do not affect the returned snapshot. Buffer storage itself is malloc-backed
 * and released when the owning process exits (stone_process_own). */
void *stone_buf_to_string(int64_t handle) {
    StoneBuf *b = buf_from_handle(handle);
    if (b->len == 0 || b->data == NULL) return stone_str_empty();
    return stone_str_new(b->data, (int64_t)b->len);
}

/* Consumes an arena-backed buffer without copying its bytes. Used by compiled
 * view captures whose buffer is dead immediately after conversion. */
void *stone_buf_take_string(int64_t handle) {
    StoneBuf *b = buf_from_handle(handle);
    if (b->len == 0 || b->data == NULL) return stone_str_empty();
    if (!stone_mem_is_arena(b)) return stone_buf_to_string(handle);
    void *s = stone_str_wrap_arena(b->data, (int64_t)b->len);
    if (b->detached != NULL) buf_data_free(b->detached, b->detached_cap);
    b->detached = b->data;
    b->detached_cap = b->cap;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return s;
}

void *stone_html_escape(void *s) {
    const char *in = str_data(s);
    int64_t n = str_len(s);
    char stack_buf[1024];
    size_t need = html_escaped_len(in, (size_t)n) + 1;
    char *out = need <= sizeof(stack_buf) ? stack_buf : (char *)malloc(need);
    if (out == NULL) std_panicf("Std::Html.escape: out of memory");
    size_t o = html_escape_into(out, in, (size_t)n);
    void *res = stone_str_new(out, (int64_t)o);
    if (out != stack_buf) free(out);
    return res;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void *url_decode_impl(const char *in, size_t n, int plus_space) {
    char *out = (char *)malloc(n + 1);
    if (out == NULL) std_panicf("Std::Url.decode: out of memory");
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (in[i] == '%' && i + 2 < n) {
            int hi = hexval((unsigned char)in[i + 1]);
            int lo = hexval((unsigned char)in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out[o++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        if (plus_space && in[i] == '+') out[o++] = ' ';
        else out[o++] = in[i];
    }
    void *res = stone_str_new(out, (int64_t)o);
    free(out);
    return res;
}

void *stone_url_decode(void *s) {
    const char *in = str_data(s);
    size_t n = (size_t)str_len(s);
    if (memchr(in, '%', n) == NULL) return s;
    return url_decode_impl(in, n, 0);
}

void *stone_url_encode(void *s) {
    const char *in = str_data(s);
    size_t n = (size_t)str_len(s);
    char *out = (char *)malloc(n * 3 + 1);
    if (out == NULL) std_panicf("Std::Url.encode: out of memory");
    size_t o = 0;
    static const char *hex = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    void *res = stone_str_new(out, (int64_t)o);
    free(out);
    return res;
}

void *stone_url_query_get(void *query, void *key) {
    const char *q = str_data(query);
    size_t qlen = (size_t)str_len(query);
    const char *k = str_data(key);
    size_t klen = (size_t)str_len(key);
    size_t pos = 0;
    while (pos <= qlen) {
        size_t end = pos;
        while (end < qlen && q[end] != '&') end++;
        size_t eq = pos;
        while (eq < end && q[eq] != '=') eq++;
        void *dec_key = url_decode_impl(q + pos, eq - pos, 1);
        if ((size_t)str_len(dec_key) == klen && memcmp(str_data(dec_key), k, klen) == 0) {
            if (eq + 1 <= end) {
                return url_decode_impl(q + eq + 1, end - (eq + 1), 1);
            }
            return stone_str_new("", 0);
        }
        if (end >= qlen) break;
        pos = end + 1;
    }
    return stone_str_new("", 0);
}

/* ================================================================== */
/* Auth/session/filesystem helpers                                    */
/* ================================================================== */

static int8_t bcrypt_verify_impl(void *password, void *hash) {
    if (password == NULL || hash == NULL) return 0;
    struct crypt_data data;
    memset(&data, 0, sizeof(data));
    char *got = crypt_r(str_data(password), str_data(hash), &data);
    if (got == NULL) return 0;
    return strcmp(got, str_data(hash)) == 0 ? 1 : 0;
}

typedef struct BcryptVerifyJob {
    void *password;
    void *hash;
} BcryptVerifyJob;

static int64_t bcrypt_verify_block(void *arg) {
    BcryptVerifyJob *job = (BcryptVerifyJob *)arg;
    return bcrypt_verify_impl(job->password, job->hash);
}

int8_t stone_bcrypt_verify(void *password, void *hash) {
    BcryptVerifyJob job;
    job.password = password;
    job.hash = hash;
    return (int8_t)stone_process_blocking_call(bcrypt_verify_block, &job);
}

static void *bcrypt_hash_impl(void *password) {
    if (password == NULL) return stone_str_new("", 0);
    char salt[128];
    if (crypt_gensalt_rn("$2b$", 10, NULL, 0, salt, (int)sizeof(salt)) == NULL) {
        return stone_str_new("", 0);
    }
    struct crypt_data data;
    memset(&data, 0, sizeof(data));
    char *got = crypt_r(str_data(password), salt, &data);
    if (got == NULL) return stone_str_new("", 0);
    return stone_str_new(got, (int64_t)strlen(got));
}

static int64_t bcrypt_hash_block(void *arg) {
    return (int64_t)(intptr_t)bcrypt_hash_impl(arg);
}

void *stone_bcrypt_hash(void *password) {
    return (void *)(intptr_t)stone_process_blocking_call(bcrypt_hash_block, password);
}

typedef struct StoneSession {
    char token[65];
    int64_t user_id;
    int64_t expires_at;
    struct StoneSession *next;
} StoneSession;

static pthread_mutex_t g_session_lock = PTHREAD_MUTEX_INITIALIZER;
static StoneSession *g_sessions = NULL;

static void session_fill_token(char *out, size_t len) {
    unsigned char raw[32];
    ssize_t got = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        got = read(fd, raw, sizeof(raw));
        close(fd);
    }
    if (got < 16) {
        uint64_t seed = (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 32);
        for (size_t i = 0; i < sizeof(raw); i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            raw[i] = (unsigned char)(seed >> 33);
        }
    }
    static const char *hex = "0123456789abcdef";
    size_t n = (len - 1) / 2;
    if (n > sizeof(raw)) n = sizeof(raw);
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hex[raw[i] >> 4];
        out[i * 2 + 1] = hex[raw[i] & 15];
    }
    out[n * 2] = '\0';
}

void *stone_session_create(int64_t user_id, int64_t ttl_seconds) {
    StoneSession *s = (StoneSession *)GC_MALLOC(sizeof(StoneSession));
    if (s == NULL) std_panicf("Std::Session: out of memory");
    session_fill_token(s->token, 33);
    s->user_id = user_id;
    s->expires_at = (int64_t)time(NULL) + (ttl_seconds > 0 ? ttl_seconds : 2592000);
    pthread_mutex_lock(&g_session_lock);
    s->next = g_sessions;
    g_sessions = s;
    pthread_mutex_unlock(&g_session_lock);
    return stone_str_new(s->token, (int64_t)strlen(s->token));
}

int64_t stone_session_user(void *token) {
    if (token == NULL) return 0;
    const char *tok = str_data(token);
    int64_t now = (int64_t)time(NULL);
    int64_t uid = 0;
    pthread_mutex_lock(&g_session_lock);
    StoneSession **pp = &g_sessions;
    while (*pp != NULL) {
        StoneSession *s = *pp;
        if (s->expires_at < now) {
            *pp = s->next;
            continue;
        }
        if (strcmp(s->token, tok) == 0) {
            uid = s->user_id;
            break;
        }
        pp = &s->next;
    }
    pthread_mutex_unlock(&g_session_lock);
    return uid;
}

void stone_session_destroy(void *token) {
    if (token == NULL) return;
    const char *tok = str_data(token);
    pthread_mutex_lock(&g_session_lock);
    StoneSession **pp = &g_sessions;
    while (*pp != NULL) {
        StoneSession *s = *pp;
        if (strcmp(s->token, tok) == 0) {
            *pp = s->next;
            break;
        }
        pp = &s->next;
    }
    pthread_mutex_unlock(&g_session_lock);
}

static void *stone_fs_write_impl(void *path, void *data) {
    const char *p = str_data(path);
    FILE *f = fopen(p, "wb");
    if (f == NULL) return res_err_c(strerror(errno));
    int64_t n = str_len(data);
    if (n > 0 && fwrite(str_data(data), 1, (size_t)n, f) != (size_t)n) {
        int err = errno;
        fclose(f);
        return res_err_c(strerror(err ? err : EIO));
    }
    if (fclose(f) != 0) return res_err_c(strerror(errno));
    return res_ok_int(n);
}

static void *stone_fs_read_impl(void *path) {
    if (path == NULL) return stone_str_new("", 0);
    FILE *f = fopen(str_data(path), "rb");
    if (f == NULL) return stone_str_new("", 0);
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return stone_str_new("", 0); }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return stone_str_new("", 0); }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (buf == NULL) { fclose(f); return stone_str_new("", 0); }
    size_t n = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    void *out = stone_str_new(buf, (int64_t)n);
    free(buf);
    return out;
}

static void *stone_fs_remove_impl(void *path) {
    const char *p = str_data(path);
    if (unlink(p) == 0) return res_ok_int(1);
    if (errno == ENOENT) return res_ok_int(0);
    return res_err_c(strerror(errno));
}

static int8_t stone_fs_run_impl(void *cmd) {
    if (cmd == NULL) return 0;
    int rc = system(str_data(cmd));
    return rc == 0 ? 1 : 0;
}

static void *stone_fs_capture_impl(void *cmd) {
    if (cmd == NULL) return stone_str_new("", 0);
    FILE *f = popen(str_data(cmd), "r");
    if (f == NULL) return stone_str_new("", 0);
    size_t cap = 4096, len = 0;
    char *buf = (char *)malloc(cap);
    if (buf == NULL) {
        pclose(f);
        return stone_str_new("", 0);
    }
    for (;;) {
        if (len + 4096 > cap) {
            cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (nb == NULL) break;
            buf = nb;
        }
        size_t n = fread(buf + len, 1, cap - len, f);
        len += n;
        if (n == 0) break;
    }
    pclose(f);
    void *out = stone_str_new(buf, (int64_t)len);
    free(buf);
    return out;
}

int8_t stone_fs_exists(void *path) {
    if (path == NULL) return 0;
    struct stat st;
    return stat(str_data(path), &st) == 0 ? 1 : 0;
}

static int8_t stone_fs_copy_impl(void *src, void *dst) {
    if (src == NULL || dst == NULL) return 0;
    FILE *in = fopen(str_data(src), "rb");
    if (in == NULL) return 0;
    FILE *out = fopen(str_data(dst), "wb");
    if (out == NULL) {
        fclose(in);
        return 0;
    }
    char buf[65536];
    int ok = 1;
    for (;;) {
        size_t n = fread(buf, 1, sizeof(buf), in);
        if (n > 0 && fwrite(buf, 1, n, out) != n) {
            ok = 0;
            break;
        }
        if (n < sizeof(buf)) {
            if (ferror(in)) ok = 0;
            break;
        }
    }
    if (fclose(out) != 0) ok = 0;
    fclose(in);
    return ok ? 1 : 0;
}

static void *stone_fs_list_impl(void *path) {
    if (path == NULL) return stone_str_new("", 0);
    DIR *dir = opendir(str_data(path));
    if (dir == NULL) return stone_str_new("", 0);
    char **names = NULL;
    size_t count = 0, cap = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (count >= cap) {
            cap = cap ? cap * 2 : 32;
            names = (char **)realloc(names, cap * sizeof(char *));
        }
        names[count++] = strdup(ent->d_name);
    }
    closedir(dir);
    for (size_t i = 1; i < count; i++) {
        char *key = names[i];
        size_t j = i;
        while (j > 0 && strcmp(names[j - 1], key) < 0) {
            names[j] = names[j - 1];
            j--;
        }
        names[j] = key;
    }
    size_t total = 0;
    for (size_t i = 0; i < count; i++) total += strlen(names[i]) + (i ? 1 : 0);
    char *out = (char *)malloc(total + 1);
    size_t off = 0;
    for (size_t i = 0; i < count; i++) {
        if (i) out[off++] = '\n';
        size_t l = strlen(names[i]);
        memcpy(out + off, names[i], l);
        off += l;
        free(names[i]);
    }
    out[off] = '\0';
    free(names);
    void *res = stone_str_new(out, (int64_t)off);
    free(out);
    return res;
}

typedef struct { void *path; void *data; } StoneFsWriteArgs;
typedef struct { void *src; void *dst; } StoneFsCopyArgs;

static int64_t fs_write_block(void *raw) {
    StoneFsWriteArgs *a = (StoneFsWriteArgs *)raw;
    return (int64_t)(intptr_t)stone_fs_write_impl(a->path, a->data);
}

void *stone_fs_write(void *path, void *data) {
    StoneFsWriteArgs a;
    a.path = path;
    a.data = data;
    return (void *)(intptr_t)stone_process_blocking_call(fs_write_block, &a);
}

static int64_t fs_read_block(void *raw) {
    StoneFsWriteArgs *a = (StoneFsWriteArgs *)raw;
    return (int64_t)(intptr_t)stone_fs_read_impl(a->path);
}

void *stone_fs_read(void *path) {
    StoneFsWriteArgs a;
    a.path = path;
    a.data = NULL;
    return (void *)(intptr_t)stone_process_blocking_call(fs_read_block, &a);
}

static int64_t fs_remove_block(void *raw) {
    StoneFsWriteArgs *a = (StoneFsWriteArgs *)raw;
    return (int64_t)(intptr_t)stone_fs_remove_impl(a->path);
}

void *stone_fs_remove(void *path) {
    StoneFsWriteArgs a;
    a.path = path;
    a.data = NULL;
    return (void *)(intptr_t)stone_process_blocking_call(fs_remove_block, &a);
}

static int64_t fs_run_block(void *raw) {
    StoneFsWriteArgs *a = (StoneFsWriteArgs *)raw;
    return (int64_t)stone_fs_run_impl(a->path);
}

int8_t stone_fs_run(void *cmd) {
    StoneFsWriteArgs a;
    a.path = cmd;
    a.data = NULL;
    return (int8_t)stone_process_blocking_call(fs_run_block, &a);
}

static int64_t fs_capture_block(void *raw) {
    StoneFsWriteArgs *a = (StoneFsWriteArgs *)raw;
    return (int64_t)(intptr_t)stone_fs_capture_impl(a->path);
}

void *stone_fs_capture(void *cmd) {
    StoneFsWriteArgs a;
    a.path = cmd;
    a.data = NULL;
    return (void *)(intptr_t)stone_process_blocking_call(fs_capture_block, &a);
}

static int64_t fs_copy_block(void *raw) {
    StoneFsCopyArgs *a = (StoneFsCopyArgs *)raw;
    return (int64_t)stone_fs_copy_impl(a->src, a->dst);
}

int8_t stone_fs_copy(void *src, void *dst) {
    StoneFsCopyArgs a;
    a.src = src;
    a.dst = dst;
    return (int8_t)stone_process_blocking_call(fs_copy_block, &a);
}

static int64_t fs_list_block(void *raw) {
    StoneFsWriteArgs *a = (StoneFsWriteArgs *)raw;
    return (int64_t)(intptr_t)stone_fs_list_impl(a->path);
}

void *stone_fs_list(void *path) {
    StoneFsWriteArgs a;
    a.path = path;
    a.data = NULL;
    return (void *)(intptr_t)stone_process_blocking_call(fs_list_block, &a);
}

int64_t stone_fs_size(void *path) {
    if (path == NULL) return 0;
    struct stat st;
    if (stat(str_data(path), &st) != 0) return 0;
    return (int64_t)st.st_size;
}

void *stone_fs_mkdirs(void *path) {
    char buf[4096];
    size_t n = (size_t)str_len(path);
    if (n == 0 || n >= sizeof(buf)) return res_err_c("path too long");
    memcpy(buf, str_data(path), n + 1);
    while (n > 1 && buf[n - 1] == '/') buf[--n] = '\0';
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) return res_err_c(strerror(errno));
            *p = '/';
        }
    }
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) return res_err_c(strerror(errno));
    return res_ok_int(1);
}

void stone_env_set(void *name, void *value) {
    if (name == NULL || value == NULL) return;
    setenv(str_data(name), str_data(value), 1);
}


/* ── SHA-256 / HMAC-SHA256 for signed session cookies ───────────────────── */
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} StoneSha256;

static const uint32_t stone_sha256_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t stone_rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

static void stone_sha256_transform(StoneSha256 *ctx, const uint8_t data[64]) {
    uint32_t m[64];
    for (int i = 0; i < 16; i++) {
        m[i] = ((uint32_t)data[i * 4] << 24) | ((uint32_t)data[i * 4 + 1] << 16) |
               ((uint32_t)data[i * 4 + 2] << 8) | (uint32_t)data[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = stone_rotr32(m[i - 15], 7) ^ stone_rotr32(m[i - 15], 18) ^ (m[i - 15] >> 3);
        uint32_t s1 = stone_rotr32(m[i - 2], 17) ^ stone_rotr32(m[i - 2], 19) ^ (m[i - 2] >> 10);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = stone_rotr32(e, 6) ^ stone_rotr32(e, 11) ^ stone_rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + stone_sha256_k[i] + m[i];
        uint32_t S0 = stone_rotr32(a, 2) ^ stone_rotr32(a, 13) ^ stone_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void stone_sha256_init(StoneSha256 *ctx) {
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
}

static void stone_sha256_update(StoneSha256 *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64) {
            stone_sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static void stone_sha256_final(StoneSha256 *ctx, uint8_t hash[32]) {
    size_t i = ctx->datalen;
    if (i < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) ctx->data[i++] = 0;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) ctx->data[i++] = 0;
        stone_sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }
    ctx->bitlen += (uint64_t)ctx->datalen * 8u;
    for (int j = 0; j < 8; j++) {
        ctx->data[63 - j] = (uint8_t)(ctx->bitlen >> (j * 8));
    }
    stone_sha256_transform(ctx, ctx->data);
    for (int j = 0; j < 4; j++) {
        for (int k = 0; k < 8; k++) {
            hash[k * 4 + j] = (uint8_t)((ctx->state[k] >> (24 - j * 8)) & 0xffu);
        }
    }
}

static void stone_sha256_hex_bytes(const uint8_t *data, size_t len, char out[65]) {
    static const char hex[] = "0123456789abcdef";
    StoneSha256 ctx;
    stone_sha256_init(&ctx);
    stone_sha256_update(&ctx, data, len);
    uint8_t digest[32];
    stone_sha256_final(&ctx, digest);
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    out[64] = '\0';
}

static void stone_hmac_sha256_hex_bytes(const uint8_t *key, size_t keylen,
                                        const uint8_t *msg, size_t msglen, char out[65]) {
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (keylen > 64) {
        StoneSha256 kctx;
        stone_sha256_init(&kctx);
        stone_sha256_update(&kctx, key, keylen);
        stone_sha256_final(&kctx, k);
    } else if (keylen > 0) {
        memcpy(k, key, keylen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36u);
        opad[i] = (uint8_t)(k[i] ^ 0x5cu);
    }
    uint8_t inner[32];
    StoneSha256 ictx;
    stone_sha256_init(&ictx);
    stone_sha256_update(&ictx, ipad, 64);
    stone_sha256_update(&ictx, msg, msglen);
    stone_sha256_final(&ictx, inner);
    uint8_t outer[32];
    StoneSha256 octx;
    stone_sha256_init(&octx);
    stone_sha256_update(&octx, opad, 64);
    stone_sha256_update(&octx, inner, 32);
    stone_sha256_final(&octx, outer);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[outer[i] >> 4];
        out[i * 2 + 1] = hex[outer[i] & 0x0f];
    }
    out[64] = '\0';
}

/* ── SHA-1 / HMAC-SHA1 / PBKDF2 for Rails message verifier compatibility ── */
typedef struct {
    uint32_t state[5];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} StoneSha1;

static uint32_t stone_rotl32(uint32_t x, uint32_t n) { return (x << n) | (x >> (32 - n)); }

static void stone_sha1_transform(StoneSha1 *ctx, const uint8_t data[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)data[i * 4] << 24) | ((uint32_t)data[i * 4 + 1] << 16) |
               ((uint32_t)data[i * 4 + 2] << 8) | (uint32_t)data[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++) {
        w[i] = stone_rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3], e = ctx->state[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
        uint32_t temp = stone_rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = stone_rotl32(b, 30); b = a; a = temp;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d; ctx->state[4] += e;
}

static void stone_sha1_init(StoneSha1 *ctx) {
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x67452301u; ctx->state[1] = 0xEFCDAB89u;
    ctx->state[2] = 0x98BADCFEu; ctx->state[3] = 0x10325476u; ctx->state[4] = 0xC3D2E1F0u;
}

static void stone_sha1_update(StoneSha1 *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64) {
            stone_sha1_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static void stone_sha1_final(StoneSha1 *ctx, uint8_t hash[20]) {
    size_t i = ctx->datalen;
    if (i < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) ctx->data[i++] = 0;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) ctx->data[i++] = 0;
        stone_sha1_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }
    ctx->bitlen += (uint64_t)ctx->datalen * 8u;
    for (int j = 0; j < 8; j++) {
        ctx->data[63 - j] = (uint8_t)(ctx->bitlen >> (j * 8));
    }
    stone_sha1_transform(ctx, ctx->data);
    for (int j = 0; j < 4; j++) {
        for (int k = 0; k < 5; k++) {
            hash[k * 4 + j] = (uint8_t)((ctx->state[k] >> (24 - j * 8)) & 0xffu);
        }
    }
}

static void stone_hmac_sha1_bytes(const uint8_t *key, size_t keylen,
                                 const uint8_t *msg, size_t msglen, uint8_t out[20]) {
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (keylen > 64) {
        StoneSha1 kctx;
        stone_sha1_init(&kctx);
        stone_sha1_update(&kctx, key, keylen);
        stone_sha1_final(&kctx, k);
    } else if (keylen > 0) {
        memcpy(k, key, keylen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36u);
        opad[i] = (uint8_t)(k[i] ^ 0x5cu);
    }
    uint8_t inner[20];
    StoneSha1 ictx;
    stone_sha1_init(&ictx);
    stone_sha1_update(&ictx, ipad, 64);
    stone_sha1_update(&ictx, msg, msglen);
    stone_sha1_final(&ictx, inner);
    StoneSha1 octx;
    stone_sha1_init(&octx);
    stone_sha1_update(&octx, opad, 64);
    stone_sha1_update(&octx, inner, 20);
    stone_sha1_final(&octx, out);
}

void *stone_crypto_hmac_sha1_hex(void *key, void *data) {
    uint8_t mac[20];
    stone_hmac_sha1_bytes((const uint8_t *)str_data(key), (size_t)str_len(key),
                         (const uint8_t *)str_data(data), (size_t)str_len(data), mac);
    static const char hex[] = "0123456789abcdef";
    char out[41];
    for (int i = 0; i < 20; i++) {
        out[i * 2] = hex[mac[i] >> 4];
        out[i * 2 + 1] = hex[mac[i] & 0x0f];
    }
    out[40] = '\0';
    return stone_str_new(out, 40);
}

static void stone_hmac_sha256_raw(const uint8_t *key, size_t keylen,
                                 const uint8_t *msg, size_t msglen, uint8_t out[32]) {
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (keylen > 64) {
        StoneSha256 kctx;
        stone_sha256_init(&kctx);
        stone_sha256_update(&kctx, key, keylen);
        stone_sha256_final(&kctx, k);
    } else if (keylen > 0) {
        memcpy(k, key, keylen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36u);
        opad[i] = (uint8_t)(k[i] ^ 0x5cu);
    }
    uint8_t inner[32];
    StoneSha256 ictx;
    stone_sha256_init(&ictx);
    stone_sha256_update(&ictx, ipad, 64);
    stone_sha256_update(&ictx, msg, msglen);
    stone_sha256_final(&ictx, inner);
    StoneSha256 octx;
    stone_sha256_init(&octx);
    stone_sha256_update(&octx, opad, 64);
    stone_sha256_update(&octx, inner, 32);
    stone_sha256_final(&octx, out);
}

void *stone_crypto_pbkdf2_hmac_sha256(void *password, void *salt, int64_t iterations, int64_t key_len) {
    if (iterations < 1) iterations = 1;
    if (key_len < 0) key_len = 0;
    const uint8_t *pw = (const uint8_t *)str_data(password);
    size_t pwlen = (size_t)str_len(password);
    const uint8_t *sl = (const uint8_t *)str_data(salt);
    size_t sllen = (size_t)str_len(salt);
    uint8_t *out = (uint8_t *)malloc((size_t)key_len + 1);
    if (out == NULL) std_panicf("Std::Crypto.pbkdf2_hmac_sha256: out of memory");
    size_t produced = 0;
    uint32_t block = 1;
    uint8_t *buf = (uint8_t *)malloc(sllen + 4);
    if (buf == NULL) {
        free(out);
        std_panicf("Std::Crypto.pbkdf2_hmac_sha256: out of memory");
    }
    if (sllen > 0) memcpy(buf, sl, sllen);
    while (produced < (size_t)key_len) {
        buf[sllen] = (uint8_t)(block >> 24);
        buf[sllen + 1] = (uint8_t)(block >> 16);
        buf[sllen + 2] = (uint8_t)(block >> 8);
        buf[sllen + 3] = (uint8_t)block;
        uint8_t u[32], t[32];
        stone_hmac_sha256_raw(pw, pwlen, buf, sllen + 4, u);
        memcpy(t, u, 32);
        for (int64_t it = 1; it < iterations; it++) {
            stone_hmac_sha256_raw(pw, pwlen, u, 32, u);
            for (int j = 0; j < 32; j++) t[j] ^= u[j];
        }
        size_t take = (size_t)key_len - produced;
        if (take > 32) take = 32;
        memcpy(out + produced, t, take);
        produced += take;
        block++;
    }
    free(buf);
    void *res = stone_str_new((const char *)out, (int64_t)key_len);
    free(out);
    return res;
}

void *stone_crypto_pbkdf2_hmac_sha1(void *password, void *salt, int64_t iterations, int64_t key_len) {
    if (iterations < 1) iterations = 1;
    if (key_len < 0) key_len = 0;
    const uint8_t *pw = (const uint8_t *)str_data(password);
    size_t pwlen = (size_t)str_len(password);
    const uint8_t *sl = (const uint8_t *)str_data(salt);
    size_t sllen = (size_t)str_len(salt);
    uint8_t *out = (uint8_t *)malloc((size_t)key_len + 1);
    if (out == NULL) std_panicf("Std::Crypto.pbkdf2_hmac_sha1: out of memory");
    size_t produced = 0;
    uint32_t block = 1;
    uint8_t *buf = (uint8_t *)malloc(sllen + 4);
    if (buf == NULL) {
        free(out);
        std_panicf("Std::Crypto.pbkdf2_hmac_sha1: out of memory");
    }
    if (sllen > 0) memcpy(buf, sl, sllen);
    while (produced < (size_t)key_len) {
        buf[sllen] = (uint8_t)(block >> 24);
        buf[sllen + 1] = (uint8_t)(block >> 16);
        buf[sllen + 2] = (uint8_t)(block >> 8);
        buf[sllen + 3] = (uint8_t)block;
        uint8_t u[20], t[20];
        stone_hmac_sha1_bytes(pw, pwlen, buf, sllen + 4, u);
        memcpy(t, u, 20);
        for (int64_t it = 1; it < iterations; it++) {
            stone_hmac_sha1_bytes(pw, pwlen, u, 20, u);
            for (int j = 0; j < 20; j++) t[j] ^= u[j];
        }
        size_t take = (size_t)key_len - produced;
        if (take > 20) take = 20;
        memcpy(out + produced, t, take);
        produced += take;
        block++;
    }
    free(buf);
    void *res = stone_str_new((const char *)out, (int64_t)key_len);
    free(out);
    return res;
}

void *stone_base64_encode(void *data) {
    const uint8_t *in = (const uint8_t *)str_data(data);
    size_t n = (size_t)str_len(data);
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t olen = ((n + 2) / 3) * 4;
    char *out = (char *)malloc(olen + 1);
    if (out == NULL) std_panicf("Std::Crypto.base64_encode: out of memory");
    size_t i = 0, o = 0;
    while (i + 2 < n) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | (uint32_t)in[i + 2];
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
        out[o++] = tbl[v & 63];
        i += 3;
    }
    if (i < n) {
        uint32_t v = ((uint32_t)in[i] << 16);
        if (i + 1 < n) v |= ((uint32_t)in[i + 1] << 8);
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? tbl[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = '\0';
    void *res = stone_str_new(out, (int64_t)o);
    free(out);
    return res;
}

static int b64_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

void *stone_base64_decode(void *data) {
    if (data == NULL) return stone_str_new("", 0);
    const char *src = str_data(data);
    size_t n = (size_t)str_len(data);
    char *out = (char *)malloc(n + 1);
    if (out == NULL) return stone_str_new("", 0);
    size_t o = 0;
    int acc = 0, bits = 0;
    for (size_t i = 0; i < n; i++) {
        int v = b64_val((unsigned char)src[i]);
        if (v < 0) continue;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (char)((acc >> bits) & 0xFF);
        }
    }
    void *res = stone_str_new(out, (int64_t)o);
    free(out);
    return res;
}

void *stone_crypto_sha256_hex(void *data) {
    char hex[65];
    stone_sha256_hex_bytes((const uint8_t *)str_data(data), (size_t)str_len(data), hex);
    return stone_str_new(hex, 64);
}

void *stone_crypto_hmac_sha256_hex(void *key, void *data) {
    char hex[65];
    stone_hmac_sha256_hex_bytes((const uint8_t *)str_data(key), (size_t)str_len(key),
                               (const uint8_t *)str_data(data), (size_t)str_len(data), hex);
    return stone_str_new(hex, 64);
}

void *stone_crypto_sha1_hex(void *data) {
    uint8_t digest[20];
    StoneSha1 ctx;
    stone_sha1_init(&ctx);
    stone_sha1_update(&ctx, (const uint8_t *)str_data(data), (size_t)str_len(data));
    stone_sha1_final(&ctx, digest);
    static const char hex[] = "0123456789abcdef";
    char out[41];
    for (int i = 0; i < 20; i++) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    out[40] = '\0';
    return stone_str_new(out, 40);
}

void *stone_crypto_random_hex(int64_t bytes) {
    if (bytes < 0) bytes = 0;
    if (bytes > 256) bytes = 256;
    uint8_t raw[256];
    ssize_t got = getrandom(raw, (size_t)bytes, 0);
    if (got < bytes) {
        int fd = open("/dev/urandom", O_RDONLY);
        if (fd >= 0) {
            ssize_t n = read(fd, raw + (got > 0 ? got : 0), (size_t)(bytes - (got > 0 ? got : 0)));
            if (n > 0) got += n;
            close(fd);
        }
    }
    if (got < 0) got = 0;
    static const char hex[] = "0123456789abcdef";
    char out[513];
    for (int64_t i = 0; i < bytes; i++) {
        uint8_t b = i < got ? raw[i] : (uint8_t)(i * 131 + 17);
        out[i * 2] = hex[b >> 4];
        out[i * 2 + 1] = hex[b & 0x0f];
    }
    return stone_str_new(out, bytes * 2);
}

static void stone_aes_key_nonce(void *password, void *nonce,
                               uint8_t key[32], uint8_t iv[12]) {
    uint8_t digest[32];
    StoneSha256 ctx;
    stone_sha256_init(&ctx);
    stone_sha256_update(&ctx, (const uint8_t *)str_data(password), (size_t)str_len(password));
    stone_sha256_final(&ctx, digest);
    memcpy(key, digest, 32);
    stone_sha256_init(&ctx);
    stone_sha256_update(&ctx, (const uint8_t *)str_data(nonce), (size_t)str_len(nonce));
    stone_sha256_final(&ctx, digest);
    memcpy(iv, digest, 12);
}

void *stone_crypto_aes_encrypt(void *password, void *nonce, void *plaintext) {
    uint8_t key[32], iv[12];
    stone_aes_key_nonce(password, nonce, key, iv);
    const uint8_t *pt = (const uint8_t *)str_data(plaintext);
    int ptlen = (int)str_len(plaintext);
    if (ptlen < 0) ptlen = 0;
    uint8_t *out = (uint8_t *)malloc((size_t)ptlen + 16 + 16);
    if (out == NULL) std_panicf("Std::Crypto.aes_encrypt: out of memory");
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (ctx == NULL) {
        free(out);
        std_panicf("Std::Crypto.aes_encrypt: cipher context failed");
    }
    int len = 0, total = 0;
    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1 ||
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) != 1 ||
        EVP_EncryptUpdate(ctx, out, &len, pt, ptlen) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        free(out);
        std_panicf("Std::Crypto.aes_encrypt: encryption failed");
    }
    total = len;
    if (EVP_EncryptFinal_ex(ctx, out + total, &len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        free(out);
        std_panicf("Std::Crypto.aes_encrypt: finalization failed");
    }
    total += len;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, out + total) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        free(out);
        std_panicf("Std::Crypto.aes_encrypt: tag failed");
    }
    EVP_CIPHER_CTX_free(ctx);
    void *res = stone_str_new((const char *)out, (int64_t)(total + 16));
    free(out);
    return res;
}

void *stone_crypto_aes_decrypt(void *password, void *nonce, void *data) {
    uint8_t key[32], iv[12];
    stone_aes_key_nonce(password, nonce, key, iv);
    int64_t dlen = str_len(data);
    if (dlen < 16) return stone_str_new("", 0);
    const uint8_t *in = (const uint8_t *)str_data(data);
    int ctlen = (int)(dlen - 16);
    uint8_t *out = (uint8_t *)malloc((size_t)ctlen + 1);
    if (out == NULL) return stone_str_new("", 0);
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (ctx == NULL) {
        free(out);
        return stone_str_new("", 0);
    }
    int len = 0, total = 0, ok = 1;
    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1 ||
        EVP_DecryptInit_ex(ctx, NULL, NULL, key, iv) != 1 ||
        EVP_DecryptUpdate(ctx, out, &len, in, ctlen) != 1) {
        ok = 0;
    }
    total = len;
    if (ok) {
        if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, (void *)(in + ctlen)) != 1 ||
            EVP_DecryptFinal_ex(ctx, out + total, &len) != 1) {
            ok = 0;
        }
    }
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) {
        free(out);
        return stone_str_new("", 0);
    }
    total += len;
    void *res = stone_str_new((const char *)out, total);
    free(out);
    return res;
}

void *stone_time_year_str(void) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char buf[16];
    int n = snprintf(buf, sizeof(buf), "%d", tmv.tm_year + 1900);
    if (n < 0) n = 0;
    return stone_str_new(buf, n);
}

int64_t stone_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

void stone_sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000);
    ts.tv_nsec = (long)((ms % 1000) * 1000000);
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
}

void *stone_env_get(void *name) {
    const char *v = getenv(str_data(name));
    if (v == NULL) return stone_str_new("", 0);
    return stone_str_new(v, (int64_t)strlen(v));
}

void *stone_env_args(void) {
    void *arr = stone_array_new();
    int argc = stone_process_argc();
    for (int i = 0; i < argc; i++) {
        const char *a = stone_process_argv(i);
        if (a == NULL) a = "";
        void *s = stone_str_new(a, (int64_t)strlen(a));
        stone_array_push(arr, (int64_t)(intptr_t)s);
    }
    return arr;
}

static int64_t g_app_db_handle = 0;
static char g_app_public_root[4096] = "public";
static char g_app_db_path[4096] = "";
static _Thread_local sqlite3 *tls_app_thread_db = NULL;
static _Thread_local char tls_app_thread_path[4096] = "";

static void sqlite_configure_app_connection(sqlite3 *db) {
    if (db == NULL) return;
    sqlite3_exec(db,
        "PRAGMA busy_timeout=5000; PRAGMA synchronous=NORMAL;"
        "PRAGMA foreign_keys=ON; PRAGMA mmap_size=134217728;",
        NULL, NULL, NULL);
}

/* One app-database connection per OS thread.
 *
 * The app database handle is passed through stone values and may be used by a
 * blocking worker (or the main thread) rather than the thread that created the
 * handle. Opening a connection per thread keeps SQLite connections on a single
 * owner thread at all times, avoids NOMUTEX races, and keeps concurrent reads
 * parallel under WAL without serializing every request through one connection. */
static sqlite3 *sqlite_app_thread_db(void) {
    if (g_app_db_path[0] == '\0') return NULL;
    if (tls_app_thread_db != NULL && strcmp(tls_app_thread_path, g_app_db_path) == 0) {
        return tls_app_thread_db;
    }
    if (tls_app_thread_db != NULL) {
        sqlite3_close(tls_app_thread_db);
        tls_app_thread_db = NULL;
        tls_app_thread_path[0] = '\0';
    }
    sqlite3 *opened = NULL;
    int rc = sqlite3_open_v2(g_app_db_path, &opened,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX,
                             NULL);
    if (rc == SQLITE_OK && opened != NULL) {
        sqlite_configure_app_connection(opened);
        tls_app_thread_db = opened;
        snprintf(tls_app_thread_path, sizeof(tls_app_thread_path), "%s", g_app_db_path);
        return opened;
    }
    if (opened != NULL) sqlite3_close(opened);
    return NULL;
}

void stone_app_configure(int64_t db, void *root) {
    g_app_db_handle = db;
    g_app_db_path[0] = '\0';
    if (db != 0) {
        sqlite3 *main_db = (sqlite3 *)(intptr_t)db;
        const char *filename = sqlite3_db_filename(main_db, "main");
        if (filename != NULL && *filename != '\0') {
            snprintf(g_app_db_path, sizeof(g_app_db_path), "%s", filename);
        }
    }
    const char *r = str_data(root);
    if (r == NULL || *r == '\0') r = "public";
    snprintf(g_app_public_root, sizeof(g_app_public_root), "%s", r);
}

int64_t stone_app_db(void) {
    return g_app_db_handle;
}

void *stone_app_root(void) {
    return stone_str_new(g_app_public_root, (int64_t)strlen(g_app_public_root));
}

/* Current web framework application installed by Std::Web::Application#run.
 * The HTTP server handler block cannot capture locals, so the framework
 * dispatches through this process-wide pointer. */
static void *g_web_application = NULL;

void stone_web_set_application(void *app) {
    g_web_application = app;
}

void *stone_web_application(void) {
    return g_web_application;
}

/* In-process TTL cache for anonymous GET pages and application handles.
 * Entries are GC-managed nodes rooted from static bucket/LRU pointers. The
 * cache is bounded by entry count and total key/value bytes; least-recently
 * used entries are evicted so memory stays bounded. Lookups are hash-bucketed
 * instead of scanning a fixed open-addressed table. */
#define STONE_CACHE_BUCKETS 1024
#define STONE_CACHE_BUCKET_MASK (STONE_CACHE_BUCKETS - 1)
#define STONE_CACHE_MAX_ENTRIES 4096
#define STONE_CACHE_MAX_BYTES ((size_t)32 * 1024 * 1024)
#define STONE_CACHE_TTL 3600

typedef struct STONECacheEntry {
    void *key;
    void *value;
    int64_t expires;
    size_t key_len;
    size_t value_len;
    uint64_t hash;
    struct STONECacheEntry *hash_next;
    struct STONECacheEntry *lru_prev;
    struct STONECacheEntry *lru_next;
} STONECacheEntry;

typedef struct StoneHandleCacheEntry {
    void *key;
    void *value;
    int64_t expires;
    size_t key_len;
    uint64_t hash;
    struct StoneHandleCacheEntry *hash_next;
    struct StoneHandleCacheEntry *lru_prev;
    struct StoneHandleCacheEntry *lru_next;
} StoneHandleCacheEntry;

static pthread_mutex_t g_cache_lock = PTHREAD_MUTEX_INITIALIZER;
static STONECacheEntry *g_cache_buckets[STONE_CACHE_BUCKETS];
static STONECacheEntry *g_cache_head = NULL;
static STONECacheEntry *g_cache_tail = NULL;
static size_t g_cache_count = 0;
static size_t g_cache_bytes = 0;
static StoneHandleCacheEntry *g_handle_cache_buckets[STONE_CACHE_BUCKETS];
static StoneHandleCacheEntry *g_handle_cache_head = NULL;
static StoneHandleCacheEntry *g_handle_cache_tail = NULL;
static size_t g_handle_cache_count = 0;

static uint64_t stone_cache_hash_bytes(const char *d, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) {
        h ^= (unsigned char)d[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t stone_cache_hash(void *key) {
    const char *d = stone_str_data(key);
    int64_t n = stone_str_len(key);
    return stone_cache_hash_bytes(d, (size_t)n);
}

static int stone_cache_key_eq(void *a, void *b) {
    if (a == b) return 1;
    if (a == NULL || b == NULL) return 0;
    int64_t la = stone_str_len(a);
    int64_t lb = stone_str_len(b);
    if (la != lb) return 0;
    if (la == 0) return 1;
    return memcmp(stone_str_data(a), stone_str_data(b), (size_t)la) == 0;
}

static void stone_cache_lru_unlink_locked(STONECacheEntry *e) {
    if (e->lru_prev != NULL) e->lru_prev->lru_next = e->lru_next;
    else if (g_cache_head == e) g_cache_head = e->lru_next;
    if (e->lru_next != NULL) e->lru_next->lru_prev = e->lru_prev;
    else if (g_cache_tail == e) g_cache_tail = e->lru_prev;
    e->lru_prev = NULL;
    e->lru_next = NULL;
}

static void stone_cache_lru_push_front_locked(STONECacheEntry *e) {
    e->lru_prev = NULL;
    e->lru_next = g_cache_head;
    if (g_cache_head != NULL) g_cache_head->lru_prev = e;
    else g_cache_tail = e;
    g_cache_head = e;
}

static void stone_cache_remove_locked(STONECacheEntry *e) {
    STONECacheEntry **pp = &g_cache_buckets[(size_t)e->hash & STONE_CACHE_BUCKET_MASK];
    while (*pp != NULL) {
        if (*pp == e) {
            *pp = e->hash_next;
            break;
        }
        pp = &(*pp)->hash_next;
    }
    stone_cache_lru_unlink_locked(e);
    if (g_cache_count > 0) g_cache_count--;
    size_t bytes = e->key_len + e->value_len;
    if (g_cache_bytes >= bytes) g_cache_bytes -= bytes;
    else g_cache_bytes = 0;
    e->key = NULL;
    e->value = NULL;
    e->expires = 0;
    e->hash_next = NULL;
}

static void stone_cache_evict_locked(void) {
    while (g_cache_tail != NULL &&
           (g_cache_count > STONE_CACHE_MAX_ENTRIES || g_cache_bytes > STONE_CACHE_MAX_BYTES)) {
        stone_cache_remove_locked(g_cache_tail);
    }
}

static STONECacheEntry *stone_cache_find_entry_locked(const char *data, size_t len,
                                                      void *key, uint64_t hash, int64_t now) {
    STONECacheEntry **pp = &g_cache_buckets[(size_t)hash & STONE_CACHE_BUCKET_MASK];
    while (*pp != NULL) {
        STONECacheEntry *e = *pp;
        if (e->expires < now) {
            stone_cache_remove_locked(e);
            continue;
        }
        if (key != NULL) {
            if (stone_cache_key_eq(e->key, key)) return e;
        } else if (e->key_len == len &&
                   (len == 0 || memcmp(stone_str_data(e->key), data, len) == 0)) {
            return e;
        }
        pp = &e->hash_next;
    }
    return NULL;
}

void *stone_cache_get(void *key) {
    if (key == NULL) return stone_str_empty();
    int64_t now = (int64_t)time(NULL);
    uint64_t hash = stone_cache_hash(key);
    void *found = NULL;
    pthread_mutex_lock(&g_cache_lock);
    STONECacheEntry *e = stone_cache_find_entry_locked(NULL, 0, key, hash, now);
    if (e != NULL) {
        found = e->value;
        stone_cache_lru_unlink_locked(e);
        stone_cache_lru_push_front_locked(e);
    }
    pthread_mutex_unlock(&g_cache_lock);
    if (found == NULL) return stone_str_empty();
    if (stone_arena_active()) stone_process_hold_gc(found);
    return found;
}

/* Looks up a cache entry without allocating a stone string key. Used by the
 * HTTP worker's pre-process page-cache fast path. */
static void *stone_cache_get_bytes(const char *data, size_t len) {
    if (data == NULL) return stone_str_empty();
    int64_t now = (int64_t)time(NULL);
    uint64_t hash = stone_cache_hash_bytes(data, len);
    void *found = NULL;
    pthread_mutex_lock(&g_cache_lock);
    STONECacheEntry *e = stone_cache_find_entry_locked(data, len, NULL, hash, now);
    if (e != NULL) {
        found = e->value;
        stone_cache_lru_unlink_locked(e);
        stone_cache_lru_push_front_locked(e);
    }
    pthread_mutex_unlock(&g_cache_lock);
    return found != NULL ? found : stone_str_empty();
}

void stone_cache_set(void *key, void *value) {
    if (key == NULL || value == NULL) return;
    if (stone_mem_is_arena(key)) key = stone_str_gc_copy(key);
    if (stone_mem_is_arena(value)) value = stone_str_gc_copy(value);
    size_t klen = (size_t)stone_str_len(key);
    size_t vlen = (size_t)stone_str_len(value);
    if (klen > STONE_CACHE_MAX_BYTES || vlen > STONE_CACHE_MAX_BYTES - klen) return;
    uint64_t hash = stone_cache_hash(key);
    int64_t now = (int64_t)time(NULL);
    STONECacheEntry *node = (STONECacheEntry *)GC_MALLOC(sizeof(STONECacheEntry));
    if (node == NULL) return;
    memset(node, 0, sizeof(*node));
    pthread_mutex_lock(&g_cache_lock);
    STONECacheEntry *e = stone_cache_find_entry_locked(NULL, 0, key, hash, now);
    if (e != NULL) {
        size_t old_bytes = e->key_len + e->value_len;
        if (g_cache_bytes >= old_bytes) g_cache_bytes -= old_bytes;
        else g_cache_bytes = 0;
        e->key = key;
        e->value = value;
        e->key_len = klen;
        e->value_len = vlen;
        e->expires = now + STONE_CACHE_TTL;
        g_cache_bytes += klen + vlen;
        stone_cache_lru_unlink_locked(e);
        stone_cache_lru_push_front_locked(e);
        stone_cache_evict_locked();
        pthread_mutex_unlock(&g_cache_lock);
        return;
    }
    node->key = key;
    node->value = value;
    node->expires = now + STONE_CACHE_TTL;
    node->key_len = klen;
    node->value_len = vlen;
    node->hash = hash;
    size_t bucket = (size_t)hash & STONE_CACHE_BUCKET_MASK;
    node->hash_next = g_cache_buckets[bucket];
    g_cache_buckets[bucket] = node;
    stone_cache_lru_push_front_locked(node);
    g_cache_count++;
    g_cache_bytes += klen + vlen;
    stone_cache_evict_locked();
    pthread_mutex_unlock(&g_cache_lock);
}

void stone_cache_clear(void) {
    pthread_mutex_lock(&g_cache_lock);
    memset(g_cache_buckets, 0, sizeof(g_cache_buckets));
    g_cache_head = NULL;
    g_cache_tail = NULL;
    g_cache_count = 0;
    g_cache_bytes = 0;
    memset(g_handle_cache_buckets, 0, sizeof(g_handle_cache_buckets));
    g_handle_cache_head = NULL;
    g_handle_cache_tail = NULL;
    g_handle_cache_count = 0;
    pthread_mutex_unlock(&g_cache_lock);
}

static int stone_cache_key_has_prefix(void *key, const char *prefix, size_t plen) {
    if (key == NULL || plen == 0) return 0;
    StoneString *k = (StoneString *)key;
    if (k->len < (int64_t)plen || k->data == NULL) return 0;
    return memcmp(k->data, prefix, plen) == 0;
}

void stone_cache_clear_prefix(void *prefix) {
    if (prefix == NULL) return;
    StoneString *p = (StoneString *)prefix;
    if (p->len <= 0 || p->data == NULL) return;
    size_t plen = (size_t)p->len;
    pthread_mutex_lock(&g_cache_lock);
    for (int b = 0; b < STONE_CACHE_BUCKETS; b++) {
        STONECacheEntry *e = g_cache_buckets[b];
        while (e != NULL) {
            STONECacheEntry *next = e->hash_next;
            if (stone_cache_key_has_prefix(e->key, p->data, plen)) {
                stone_cache_remove_locked(e);
            }
            e = next;
        }
    }
    for (int b = 0; b < STONE_CACHE_BUCKETS; b++) {
        StoneHandleCacheEntry *e = g_handle_cache_buckets[b];
        while (e != NULL) {
            StoneHandleCacheEntry *next = e->hash_next;
            if (stone_cache_key_has_prefix(e->key, p->data, plen)) {
                StoneHandleCacheEntry **pp = &g_handle_cache_buckets[b];
                while (*pp != NULL) {
                    if (*pp == e) {
                        *pp = e->hash_next;
                        break;
                    }
                    pp = &(*pp)->hash_next;
                }
                if (e->lru_prev != NULL) e->lru_prev->lru_next = e->lru_next;
                else if (g_handle_cache_head == e) g_handle_cache_head = e->lru_next;
                if (e->lru_next != NULL) e->lru_next->lru_prev = e->lru_prev;
                else if (g_handle_cache_tail == e) g_handle_cache_tail = e->lru_prev;
                if (g_handle_cache_count > 0) g_handle_cache_count--;
                e->key = NULL;
                e->value = NULL;
                e->hash_next = NULL;
                e->lru_prev = NULL;
                e->lru_next = NULL;
            }
            e = next;
        }
    }
    pthread_mutex_unlock(&g_cache_lock);
}

int64_t stone_handle_cache_get(void *key) {
    if (key == NULL) return 0;
    int64_t now = (int64_t)time(NULL);
    uint64_t hash = stone_cache_hash(key);
    int64_t found = 0;
    pthread_mutex_lock(&g_cache_lock);
    StoneHandleCacheEntry **pp = &g_handle_cache_buckets[(size_t)hash & STONE_CACHE_BUCKET_MASK];
    while (*pp != NULL) {
        StoneHandleCacheEntry *e = *pp;
        if (e->expires < now) {
            *pp = e->hash_next;
            if (e->lru_prev != NULL) e->lru_prev->lru_next = e->lru_next;
            else if (g_handle_cache_head == e) g_handle_cache_head = e->lru_next;
            if (e->lru_next != NULL) e->lru_next->lru_prev = e->lru_prev;
            else if (g_handle_cache_tail == e) g_handle_cache_tail = e->lru_prev;
            if (g_handle_cache_count > 0) g_handle_cache_count--;
            e->key = NULL;
            e->value = NULL;
            e->hash_next = NULL;
            e->lru_prev = NULL;
            e->lru_next = NULL;
            continue;
        }
        if (stone_cache_key_eq(e->key, key)) {
            found = (int64_t)(intptr_t)e->value;
            if (e->lru_prev != NULL) e->lru_prev->lru_next = e->lru_next;
            else if (g_handle_cache_head == e) g_handle_cache_head = e->lru_next;
            if (e->lru_next != NULL) e->lru_next->lru_prev = e->lru_prev;
            else if (g_handle_cache_tail == e) g_handle_cache_tail = e->lru_prev;
            e->lru_prev = NULL;
            e->lru_next = g_handle_cache_head;
            if (g_handle_cache_head != NULL) g_handle_cache_head->lru_prev = e;
            else g_handle_cache_tail = e;
            g_handle_cache_head = e;
            break;
        }
        pp = &e->hash_next;
    }
    pthread_mutex_unlock(&g_cache_lock);
    if (found != 0 && stone_arena_active()) {
        stone_process_hold_gc((void *)(intptr_t)found);
    }
    return found;
}

void stone_handle_cache_set(void *key, int64_t value) {
    if (key == NULL || value == 0) return;
    if (stone_mem_is_arena(key)) key = stone_str_gc_copy(key);
    value = stone_json_gc_clone(value);
    if (value == 0) return;
    size_t klen = (size_t)stone_str_len(key);
    if (klen > STONE_CACHE_MAX_BYTES) return;
    uint64_t hash = stone_cache_hash(key);
    int64_t now = (int64_t)time(NULL);
    StoneHandleCacheEntry *node =
        (StoneHandleCacheEntry *)GC_MALLOC(sizeof(StoneHandleCacheEntry));
    if (node == NULL) return;
    memset(node, 0, sizeof(*node));
    pthread_mutex_lock(&g_cache_lock);
    StoneHandleCacheEntry *e =
        g_handle_cache_buckets[(size_t)hash & STONE_CACHE_BUCKET_MASK];
    while (e != NULL) {
        if (e->expires < now) {
            e = e->hash_next;
            continue;
        }
        if (stone_cache_key_eq(e->key, key)) {
            e->key = key;
            e->key_len = klen;
            e->value = (void *)(intptr_t)value;
            e->expires = now + STONE_CACHE_TTL;
            if (e->lru_prev != NULL) e->lru_prev->lru_next = e->lru_next;
            else if (g_handle_cache_head == e) g_handle_cache_head = e->lru_next;
            if (e->lru_next != NULL) e->lru_next->lru_prev = e->lru_prev;
            else if (g_handle_cache_tail == e) g_handle_cache_tail = e->lru_prev;
            e->lru_prev = NULL;
            e->lru_next = g_handle_cache_head;
            if (g_handle_cache_head != NULL) g_handle_cache_head->lru_prev = e;
            else g_handle_cache_tail = e;
            g_handle_cache_head = e;
            pthread_mutex_unlock(&g_cache_lock);
            return;
        }
        e = e->hash_next;
    }
    node->key = key;
    node->key_len = klen;
    node->value = (void *)(intptr_t)value;
    node->expires = now + STONE_CACHE_TTL;
    node->hash = hash;
    size_t bucket = (size_t)hash & STONE_CACHE_BUCKET_MASK;
    node->hash_next = g_handle_cache_buckets[bucket];
    g_handle_cache_buckets[bucket] = node;
    node->lru_prev = NULL;
    node->lru_next = g_handle_cache_head;
    if (g_handle_cache_head != NULL) g_handle_cache_head->lru_prev = node;
    else g_handle_cache_tail = node;
    g_handle_cache_head = node;
    g_handle_cache_count++;
    while (g_handle_cache_count > STONE_CACHE_MAX_ENTRIES && g_handle_cache_tail != NULL) {
        StoneHandleCacheEntry *victim = g_handle_cache_tail;
        StoneHandleCacheEntry **vp =
            &g_handle_cache_buckets[(size_t)victim->hash & STONE_CACHE_BUCKET_MASK];
        while (*vp != NULL) {
            if (*vp == victim) {
                *vp = victim->hash_next;
                break;
            }
            vp = &(*vp)->hash_next;
        }
        if (victim->lru_prev != NULL) victim->lru_prev->lru_next = victim->lru_next;
        else if (g_handle_cache_head == victim) g_handle_cache_head = victim->lru_next;
        if (victim->lru_next != NULL) victim->lru_next->lru_prev = victim->lru_prev;
        else if (g_handle_cache_tail == victim) g_handle_cache_tail = victim->lru_prev;
        if (g_handle_cache_count > 0) g_handle_cache_count--;
        victim->key = NULL;
        victim->value = NULL;
        victim->hash_next = NULL;
        victim->lru_prev = NULL;
        victim->lru_next = NULL;
    }
    pthread_mutex_unlock(&g_cache_lock);
}

#if defined(__x86_64__) || defined(__i386__)
__attribute__((target("sse4.2")))
static uint64_t content_hash_sse42(const unsigned char *p, size_t n) {
    uint64_t crc = ~0ULL;
    size_t i = 0;
    while (i + 8 <= n) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        crc = (uint64_t)_mm_crc32_u64(crc, v);
        i += 8;
    }
    while (i < n) {
        crc = (uint64_t)_mm_crc32_u8((unsigned int)crc, p[i]);
        i++;
    }
    return crc;
}
#endif

int64_t stone_content_hash(void *data) {
    if (data == NULL) return 0;
    const unsigned char *src = (const unsigned char *)stone_str_data(data);
    size_t len = (size_t)stone_str_len(data);
#if defined(__x86_64__) || defined(__i386__)
    if (__builtin_cpu_supports("sse4.2")) {
        uint64_t h = content_hash_sse42(src, len);
        return (int64_t)(uint32_t)h;
    }
#endif
    uLong crc = crc32(0L, Z_NULL, 0);
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > 0x40000000U) chunk = 0x40000000U;
        crc = crc32(crc, src + off, (uInt)chunk);
        off += chunk;
    }
    return (int64_t)((uint32_t)crc ^ (uint32_t)(len * 2654435761u));
}

int64_t stone_crc32(void *data) {
    if (data == NULL) return 0;
    const unsigned char *src = (const unsigned char *)stone_str_data(data);
    int64_t len = stone_str_len(data);
    if (len <= 0) return (int64_t)crc32(0L, Z_NULL, 0);
    uLong crc = crc32(0L, Z_NULL, 0);
    while (len > 0) {
        uInt chunk = (len > 0x40000000LL) ? 0x40000000U : (uInt)len;
        crc = crc32(crc, src, chunk);
        src += chunk;
        len -= (int64_t)chunk;
    }
    return (int64_t)(uint32_t)crc;
}

void *stone_gzip_compress(void *data) {
    if (data == NULL) return stone_str_empty();
    const char *src = stone_str_data(data);
    int64_t srclen = stone_str_len(data);
    if (srclen <= 0) return stone_str_empty();
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return stone_str_empty();
    }
    uLong bound = deflateBound(&zs, (uLong)srclen);
    char *out = (char *)malloc((size_t)bound);
    if (out == NULL) {
        deflateEnd(&zs);
        return stone_str_empty();
    }
    zs.next_in = (Bytef *)src;
    zs.avail_in = (uInt)srclen;
    zs.next_out = (Bytef *)out;
    zs.avail_out = (uInt)bound;
    int rc = deflate(&zs, Z_FINISH);
    uLong outlen = zs.total_out;
    deflateEnd(&zs);
    if (rc != Z_STREAM_END) {
        free(out);
        return stone_str_empty();
    }
    void *res = stone_str_new(out, (int64_t)outlen);
    free(out);
    return res;
}

int64_t stone_env_int(void *name, int64_t fallback) {
    const char *v = getenv(str_data(name));
    if (v == NULL || *v == '\0') return fallback;
    char *end = NULL;
    long long n = strtoll(v, &end, 10);
    if (end == v) return fallback;
    return (int64_t)n;
}

/* ================================================================== */
/* JSON                                                               */
/* ================================================================== */

enum {
    JSON_NULL = 0,
    JSON_BOOL = 1,
    JSON_INT = 2,
    JSON_FLOAT = 3,
    JSON_STRING = 4,
    JSON_ARRAY = 5,
    JSON_OBJECT = 6,
};

static STONE_FORCE_INLINE void *std_json_alloc(size_t size) {
    StoneArenaChunk *c = stone_arena_fast_cur;
    if (STONE_LIKELY(c != NULL)) {
        if (size == 0) size = 1;
        size = (size + 15u) & ~(size_t)15u;
        if (STONE_LIKELY(size <= c->cap - c->used)) {
            void *out = c->data + c->used;
            c->used += size;
            memset(out, 0, size);
            return out;
        }
    }
    return stone_mem_alloc(size, 1);
}

typedef struct JsonNode {
    int kind;
    int64_t ival;
    double fval;
    int bval;
    void *sval; /* StoneString* */
    int count;
    int cap;
    struct JsonNode **items;
    void **keys; /* StoneString* for objects */
    int *index;
    int index_cap;
} JsonNode;

static JsonNode *json_node(int kind) {
    JsonNode *n = (JsonNode *)std_json_alloc(sizeof(JsonNode));
    if (n == NULL) std_panicf("Std::Json: out of memory");
    n->kind = kind;
    return n;
}

#define JSON_INLINE_CAP 4

static JsonNode *json_object_node_new(int capacity) {
    JsonNode *n = (JsonNode *)std_json_alloc(sizeof(JsonNode) +
        (size_t)JSON_INLINE_CAP * (sizeof(JsonNode *) + sizeof(void *)));
    if (n == NULL) std_panicf("Std::Json: out of memory");
    n->kind = JSON_OBJECT;
    n->bval = 0;
    n->cap = JSON_INLINE_CAP;
    n->keys = (void **)(n + 1);
    n->items = (JsonNode **)(n->keys + JSON_INLINE_CAP);
    if (capacity > JSON_INLINE_CAP && capacity < 1000000) {
        if (stone_mem_is_arena(n)) {
            n->items = (JsonNode **)stone_mem_alloc_raw(sizeof(JsonNode *) * (size_t)capacity);
            n->keys = (void **)stone_mem_alloc_raw(sizeof(void *) * (size_t)capacity);
        } else {
            n->items = (JsonNode **)GC_MALLOC(sizeof(JsonNode *) * (size_t)capacity);
            n->keys = (void **)GC_MALLOC(sizeof(void *) * (size_t)capacity);
        }
        if (n->items == NULL || n->keys == NULL) std_panicf("Std::Json: out of memory");
        n->cap = capacity;
    }
    return n;
}

static JsonNode *json_array_node_new(int capacity) {
    JsonNode *n = (JsonNode *)std_json_alloc(sizeof(JsonNode) +
        (size_t)JSON_INLINE_CAP * sizeof(JsonNode *));
    if (n == NULL) std_panicf("Std::Json: out of memory");
    n->kind = JSON_ARRAY;
    n->cap = JSON_INLINE_CAP;
    n->items = (JsonNode **)(n + 1);
    if (capacity > JSON_INLINE_CAP && capacity < 1000000) {
        if (stone_mem_is_arena(n)) {
            n->items = (JsonNode **)stone_mem_alloc_raw(sizeof(JsonNode *) * (size_t)capacity);
        } else {
            n->items = (JsonNode **)GC_MALLOC(sizeof(JsonNode *) * (size_t)capacity);
        }
        if (n->items == NULL) std_panicf("Std::Json: out of memory");
        n->cap = capacity;
    }
    return n;
}

static JsonNode *json_from_handle(int64_t h) {
    if (h == 0) std_panicf("Std::Json: null handle");
    return (JsonNode *)(intptr_t)h;
}

static int64_t json_to_handle(JsonNode *n) {
    return (int64_t)(intptr_t)n;
}

static void json_object_build_index(JsonNode *n, int use_gc);
static inline int json_key_marker_like(void *key);

static JsonNode *json_gc_clone_node(JsonNode *src) {
    if (src == NULL) return NULL;
    size_t extra = 0;
    if (src->kind == JSON_ARRAY) {
        extra = (size_t)JSON_INLINE_CAP * sizeof(JsonNode *);
    } else if (src->kind == JSON_OBJECT) {
        extra = (size_t)JSON_INLINE_CAP * (sizeof(JsonNode *) + sizeof(void *));
    }
    JsonNode *dst = (JsonNode *)GC_MALLOC(sizeof(JsonNode) + extra);
    if (dst == NULL) std_panicf("Std::Json: out of memory");
    dst->kind = src->kind;
    dst->ival = src->ival;
    dst->fval = src->fval;
    dst->bval = src->bval;
    dst->count = 0;
    dst->cap = 0;
    dst->items = NULL;
    dst->keys = NULL;
    dst->index = NULL;
    dst->index_cap = 0;
    if (src->kind == JSON_STRING) {
        dst->sval = (src->sval != NULL && stone_mem_is_arena(src->sval))
                        ? stone_str_gc_copy(src->sval) : src->sval;
        return dst;
    }
    if (src->kind == JSON_ARRAY) {
        dst->cap = JSON_INLINE_CAP;
        dst->items = (JsonNode **)(dst + 1);
        if (src->cap > JSON_INLINE_CAP && src->cap < 1000000) {
            dst->cap = src->cap;
            dst->items = (JsonNode **)GC_MALLOC(sizeof(JsonNode *) * (size_t)src->cap);
            if (dst->items == NULL) std_panicf("Std::Json: out of memory");
        }
        dst->count = src->count;
        for (int i = 0; i < src->count; i++) dst->items[i] = json_gc_clone_node(src->items[i]);
        return dst;
    }
    if (src->kind == JSON_OBJECT) {
        dst->cap = JSON_INLINE_CAP;
        dst->keys = (void **)(dst + 1);
        dst->items = (JsonNode **)(dst->keys + JSON_INLINE_CAP);
        if (src->cap > JSON_INLINE_CAP && src->cap < 1000000) {
            dst->cap = src->cap;
            dst->keys = (void **)GC_MALLOC(sizeof(void *) * (size_t)src->cap);
            dst->items = (JsonNode **)GC_MALLOC(sizeof(JsonNode *) * (size_t)src->cap);
            if (dst->keys == NULL || dst->items == NULL) std_panicf("Std::Json: out of memory");
        }
        dst->count = src->count;
        for (int i = 0; i < src->count; i++) {
            void *k = src->keys[i];
            dst->keys[i] = (k != NULL && stone_mem_is_arena(k)) ? stone_str_gc_copy(k) : k;
            dst->items[i] = json_gc_clone_node(src->items[i]);
        }
        if (dst->count >= 8) json_object_build_index(dst, 1);
        return dst;
    }
    return dst;
}

int64_t stone_json_gc_clone(int64_t handle) {
    if (handle == 0) return 0;
    return json_to_handle(json_gc_clone_node((JsonNode *)(intptr_t)handle));
}

static JsonNode g_json_null_node = { .kind = JSON_NULL };
static JsonNode g_json_bool_true = { .kind = JSON_BOOL, .bval = 1 };
static JsonNode g_json_bool_false = { .kind = JSON_BOOL, .bval = 0 };
void *stone_json_null_ptr = &g_json_null_node;
void *stone_json_true_ptr = &g_json_bool_true;
void *stone_json_false_ptr = &g_json_bool_false;

/* Cache immutable JSON string nodes for static string literals. Every request
 * template reuses the same literal StoneString pointers, so this removes a
 * large fraction of per-request GC allocations without retaining dynamic
 * strings (GC_is_heap_ptr rejects GC-managed strings). */
#define JSON_STR_CACHE_SIZE 8192
#define JSON_STR_CACHE_PROBES 64
static _Atomic(void *) g_json_str_cache_keys[JSON_STR_CACHE_SIZE];
static JsonNode g_json_str_cache_nodes[JSON_STR_CACHE_SIZE];

static JsonNode *json_string_cached(void *value) {
    if (value == NULL) return NULL;
    uintptr_t p = (uintptr_t)value;
    size_t h = (size_t)((p >> 4) * UINT64_C(11400714819323198485));
    for (size_t i = 0; i < JSON_STR_CACHE_PROBES; i++) {
        size_t idx = (h + i) & (JSON_STR_CACHE_SIZE - 1);
        void *k = atomic_load_explicit(&g_json_str_cache_keys[idx], memory_order_acquire);
        if (k == (void *)1) {
            while ((k = atomic_load_explicit(&g_json_str_cache_keys[idx], memory_order_acquire)) == (void *)1) {
                sched_yield();
            }
        }
        if (k == NULL) {
            if (stone_mem_is_arena(value) || GC_is_heap_ptr(value)) return NULL;
            void *expected = NULL;
            if (atomic_compare_exchange_strong_explicit(
                    &g_json_str_cache_keys[idx], &expected, (void *)1,
                    memory_order_acq_rel, memory_order_acquire)) {
                JsonNode *n = &g_json_str_cache_nodes[idx];
                n->kind = JSON_STRING;
                n->bval = 0;
                n->ival = 0;
                n->fval = 0.0;
                n->sval = value;
                n->count = 0;
                n->cap = 0;
                n->items = NULL;
                n->keys = NULL;
                n->index = NULL;
                n->index_cap = 0;
                atomic_store_explicit(&g_json_str_cache_keys[idx], value, memory_order_release);
                return n;
            }
            k = expected;
        }
        if (k == value) return &g_json_str_cache_nodes[idx];
    }
    return NULL;
}

typedef struct {
    const char *data;
    int64_t len;
    int64_t pos;
    int depth;
    char err[256];
} JsonParser;

static void jp_error(JsonParser *p, const char *msg) {
    if (p->err[0] == '\0') {
        snprintf(p->err, sizeof(p->err), "JSON error at byte %" PRId64 ": %s", p->pos, msg);
    }
}

static void jp_skip_ws(JsonParser *p) {
    while (p->pos < p->len) {
        char c = p->data[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') p->pos++;
        else break;
    }
}

static JsonNode *jp_value(JsonParser *p);

static void utf8_append(char *buf, size_t *len, uint32_t cp) {
    if (cp <= 0x7F) {
        buf[(*len)++] = (char)cp;
    } else if (cp <= 0x7FF) {
        buf[(*len)++] = (char)(0xC0 | (cp >> 6));
        buf[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        buf[(*len)++] = (char)(0xE0 | (cp >> 12));
        buf[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        buf[(*len)++] = (char)(0xF0 | (cp >> 18));
        buf[(*len)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        buf[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[(*len)++] = (char)(0x80 | (cp & 0x3F));
    }
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void *jp_string(JsonParser *p);
extern void *stone_app_strlits[] __attribute__((weak));
static _Atomic int g_lit_intern_state = 0;
static StoneString **g_lit_intern_table = NULL;
static size_t g_lit_intern_mask = 0;

static uint64_t json_fnv_bytes(const char *data, int64_t len) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (int64_t i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static void lit_intern_build(void) {
    int count = 0;
    void **raw = (void **)stone_app_strlits;
    if (raw != NULL) {
        while (raw[count] != NULL) count++;
    }
    size_t cap = 16;
    while (cap < (size_t)count * 2 + 16) cap <<= 1;
    StoneString **tbl = (StoneString **)calloc(cap, sizeof(StoneString *));
    if (tbl == NULL) {
        g_lit_intern_mask = 0;
    } else {
        size_t mask = cap - 1;
        for (int i = 0; i < count; i++) {
            StoneString *lit = (StoneString *)raw[i];
            if (lit == NULL || lit->data == NULL) continue;
            uint64_t h = lit->hash;
            if (h == 0 || h == UINT64_C(0xffffffffffffffff)) h = json_fnv_bytes(lit->data, lit->len);
            size_t idx = (size_t)h & mask;
            while (tbl[idx] != NULL) idx = (idx + 1) & mask;
            tbl[idx] = lit;
        }
        g_lit_intern_table = tbl;
        g_lit_intern_mask = mask;
    }
    atomic_store_explicit(&g_lit_intern_state, 2, memory_order_release);
}

static void lit_intern_ensure(void) {
    int st = atomic_load_explicit(&g_lit_intern_state, memory_order_acquire);
    if (STONE_LIKELY(st == 2)) return;
    int expected = 0;
    if (atomic_compare_exchange_strong_explicit(&g_lit_intern_state, &expected, 1,
            memory_order_acq_rel, memory_order_acquire)) {
        lit_intern_build();
        return;
    }
    while (atomic_load_explicit(&g_lit_intern_state, memory_order_acquire) != 2) {
        sched_yield();
    }
}

static void *lit_intern_lookup_raw(const char *data, int64_t len) {
    if (g_lit_intern_table == NULL || g_lit_intern_mask == 0) return NULL;
    uint64_t h = json_fnv_bytes(data, len);
    size_t idx = (size_t)h & g_lit_intern_mask;
    for (;;) {
        StoneString *lit = g_lit_intern_table[idx];
        if (lit == NULL) return NULL;
        if (lit->len == len && (len == 0 || memcmp(lit->data, data, (size_t)len) == 0)) return lit;
        idx = (idx + 1) & g_lit_intern_mask;
    }
}

static void *lit_intern_lookup(void *key) {
    StoneString *k = (StoneString *)key;
    if (k == NULL || k->data == NULL) return key;
    lit_intern_ensure();
    void *found = lit_intern_lookup_raw(k->data, k->len);
    return found != NULL ? found : key;
}

static void *jp_key(JsonParser *p) {
    if (p->pos >= p->len || p->data[p->pos] != '"') return jp_string(p);
    int64_t start = p->pos + 1;
    int64_t scan = start;
    while (scan < p->len) {
        unsigned char c = (unsigned char)p->data[scan];
        if (c == '"') {
            int64_t len = scan - start;
            p->pos = scan + 1;
            lit_intern_ensure();
            void *lit = lit_intern_lookup_raw(p->data + start, len);
            if (lit != NULL) return lit;
            return stone_str_new(p->data + start, len);
        }
        if (c == '\\' || c < 0x20) break;
        scan++;
    }
    void *k = jp_string(p);
    if (k == NULL) return NULL;
    return lit_intern_lookup(k);
}

static void *jp_string(JsonParser *p) {
    if (p->pos >= p->len || p->data[p->pos] != '"') {
        jp_error(p, "expected string");
        return NULL;
    }
    int64_t start = p->pos + 1;
    int64_t scan = start;
    while (scan < p->len) {
        unsigned char c = (unsigned char)p->data[scan];
        if (c == '"') break;
        if (c == '\\') {
            scan += 2;
            continue;
        }
        scan++;
    }
    if (scan >= p->len) {
        p->pos = scan;
        jp_error(p, "unterminated string");
        return NULL;
    }
    int64_t capacity = scan - start;
    char *buf = NULL;
    void *out = stone_str_alloc_capacity(capacity, &buf);
    size_t len = 0;
    p->pos = start;
    while (p->pos < scan) {
        unsigned char c = (unsigned char)p->data[p->pos++];
        if (c < 0x20) {
            jp_error(p, "unescaped control character in string");
            return NULL;
        }
        if (c != '\\') {
            buf[len++] = (char)c;
            continue;
        }
        if (p->pos >= scan) {
            jp_error(p, "unterminated escape sequence");
            return NULL;
        }
        char esc = p->data[p->pos++];
        switch (esc) {
            case '"': buf[len++] = '"'; break;
            case '\\': buf[len++] = '\\'; break;
            case '/': buf[len++] = '/'; break;
            case 'b': buf[len++] = '\b'; break;
            case 'f': buf[len++] = '\f'; break;
            case 'n': buf[len++] = '\n'; break;
            case 'r': buf[len++] = '\r'; break;
            case 't': buf[len++] = '\t'; break;
            case 'u': {
                if (p->pos + 4 > scan) {
                    jp_error(p, "short unicode escape");
                    return NULL;
                }
                uint32_t cp = 0;
                for (int i = 0; i < 4; i++) {
                    int d = hex_digit(p->data[p->pos + i]);
                    if (d < 0) {
                        jp_error(p, "invalid unicode escape");
                        return NULL;
                    }
                    cp = (cp << 4) | (uint32_t)d;
                }
                p->pos += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && p->pos + 6 <= scan &&
                    p->data[p->pos] == '\\' && p->data[p->pos + 1] == 'u') {
                    uint32_t lo = 0;
                    int ok = 1;
                    for (int i = 0; i < 4; i++) {
                        int d = hex_digit(p->data[p->pos + 2 + i]);
                        if (d < 0) { ok = 0; break; }
                        lo = (lo << 4) | (uint32_t)d;
                    }
                    if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p->pos += 6;
                    }
                }
                utf8_append(buf, &len, cp);
                break;
            }
            default:
                jp_error(p, "invalid escape sequence");
                return NULL;
        }
    }
    p->pos = scan + 1;
    stone_str_finish(out, (int64_t)len, capacity);
    return out;
}

static JsonNode *jp_number(JsonParser *p) {
    int64_t start = p->pos;
    int is_float = 0;
    if (p->pos < p->len && p->data[p->pos] == '-') p->pos++;
    if (p->pos >= p->len || !isdigit((unsigned char)p->data[p->pos])) {
        jp_error(p, "invalid number");
        return NULL;
    }
    if (p->data[p->pos] == '0') {
        p->pos++;
    } else {
        while (p->pos < p->len && isdigit((unsigned char)p->data[p->pos])) p->pos++;
    }
    if (p->pos < p->len && p->data[p->pos] == '.') {
        is_float = 1;
        p->pos++;
        if (p->pos >= p->len || !isdigit((unsigned char)p->data[p->pos])) {
            jp_error(p, "invalid fraction");
            return NULL;
        }
        while (p->pos < p->len && isdigit((unsigned char)p->data[p->pos])) p->pos++;
    }
    if (p->pos < p->len && (p->data[p->pos] == 'e' || p->data[p->pos] == 'E')) {
        is_float = 1;
        p->pos++;
        if (p->pos < p->len && (p->data[p->pos] == '+' || p->data[p->pos] == '-')) p->pos++;
        if (p->pos >= p->len || !isdigit((unsigned char)p->data[p->pos])) {
            jp_error(p, "invalid exponent");
            return NULL;
        }
        while (p->pos < p->len && isdigit((unsigned char)p->data[p->pos])) p->pos++;
    }
    int64_t nlen = p->pos - start;
    if (!is_float) {
        char stackbuf[64];
        char *tmp = nlen < (int64_t)sizeof(stackbuf) ? stackbuf : malloc((size_t)nlen + 1);
        if (tmp == NULL) abort();
        memcpy(tmp, p->data + start, (size_t)nlen);
        tmp[nlen] = '\0';
        errno = 0;
        char *end = NULL;
        long long iv = strtoll(tmp, &end, 10);
        int overflow = (errno == ERANGE || end != tmp + nlen);
        if (tmp != stackbuf) free(tmp);
        if (!overflow) {
            JsonNode *n = json_node(JSON_INT);
            n->ival = (int64_t)iv;
            return n;
        }
    }
    char *tmp = malloc((size_t)nlen + 1);
    if (tmp == NULL) abort();
    memcpy(tmp, p->data + start, (size_t)nlen);
    tmp[nlen] = '\0';
    double fv = strtod(tmp, NULL);
    free(tmp);
    JsonNode *n = json_node(JSON_FLOAT);
    n->fval = fv;
    return n;
}

static void *json_node_alloc_for(JsonNode *n, size_t bytes) {
    if (n != NULL && stone_mem_is_arena(n)) return stone_mem_alloc_raw(bytes);
    return GC_MALLOC(bytes);
}

static void *json_node_realloc_for(JsonNode *n, void *old, size_t old_bytes, size_t new_bytes) {
    if (n != NULL && stone_mem_is_arena(n)) {
        void *p = stone_mem_alloc_raw(new_bytes);
        if (p != NULL && old != NULL && old_bytes > 0) {
            memcpy(p, old, old_bytes < new_bytes ? old_bytes : new_bytes);
        }
        return p;
    }
    return GC_REALLOC(old, new_bytes);
}

static int json_array_grow(JsonNode *n) {
    if (n->count < n->cap) return 1;
    int newcap = n->cap ? n->cap * 2 : 4;
    if (n->items == (JsonNode **)(n + 1)) {
        JsonNode **items = (JsonNode **)json_node_alloc_for(n, sizeof(JsonNode *) * (size_t)newcap);
        if (items == NULL) return 0;
        if (n->count > 0) memcpy(items, n->items, sizeof(JsonNode *) * (size_t)n->count);
        n->items = items;
    } else {
        JsonNode **items = (JsonNode **)json_node_realloc_for(
            n, n->items, sizeof(JsonNode *) * (size_t)n->cap, sizeof(JsonNode *) * (size_t)newcap);
        if (items == NULL) return 0;
        n->items = items;
    }
    n->cap = newcap;
    return 1;
}

static int json_object_grow(JsonNode *n) {
    if (n->count < n->cap) return 1;
    int newcap = n->cap ? n->cap * 2 : 4;
    if (n->keys == (void **)(n + 1)) {
        JsonNode **items = (JsonNode **)json_node_alloc_for(n, sizeof(JsonNode *) * (size_t)newcap);
        void **keys = (void **)json_node_alloc_for(n, sizeof(void *) * (size_t)newcap);
        if (items == NULL || keys == NULL) return 0;
        if (n->count > 0) {
            memcpy(items, n->items, sizeof(JsonNode *) * (size_t)n->count);
            memcpy(keys, n->keys, sizeof(void *) * (size_t)n->count);
        }
        n->items = items;
        n->keys = keys;
    } else {
        JsonNode **items = (JsonNode **)json_node_realloc_for(
            n, n->items, sizeof(JsonNode *) * (size_t)n->cap, sizeof(JsonNode *) * (size_t)newcap);
        if (items == NULL) return 0;
        void **keys = (void **)json_node_realloc_for(
            n, n->keys, sizeof(void *) * (size_t)n->cap, sizeof(void *) * (size_t)newcap);
        if (keys == NULL) return 0;
        n->items = items;
        n->keys = keys;
    }
    n->cap = newcap;
    return 1;
}

static JsonNode *jp_array(JsonParser *p) {
    p->pos++;
    JsonNode *n = json_array_node_new(0);
    jp_skip_ws(p);
    if (p->pos < p->len && p->data[p->pos] == ']') {
        p->pos++;
        return n;
    }
    for (;;) {
        jp_skip_ws(p);
        JsonNode *item = jp_value(p);
        if (item == NULL) return NULL;
        if (!json_array_grow(n)) {
            jp_error(p, "out of memory");
            return NULL;
        }
        n->items[n->count++] = item;
        jp_skip_ws(p);
        if (p->pos >= p->len) {
            jp_error(p, "unterminated array");
            return NULL;
        }
        char c = p->data[p->pos++];
        if (c == ']') return n;
        if (c != ',') {
            p->pos--;
            jp_error(p, "expected ',' or ']' in array");
            return NULL;
        }
    }
}

static JsonNode *jp_object(JsonParser *p) {
    p->pos++;
    JsonNode *n = json_object_node_new(0);
    jp_skip_ws(p);
    if (p->pos < p->len && p->data[p->pos] == '}') {
        p->pos++;
        return n;
    }
    for (;;) {
        jp_skip_ws(p);
        void *key = jp_key(p);
        if (key == NULL) return NULL;
        jp_skip_ws(p);
        if (p->pos >= p->len || p->data[p->pos] != ':') {
            jp_error(p, "expected ':' after object key");
            return NULL;
        }
        p->pos++;
        jp_skip_ws(p);
        JsonNode *item = jp_value(p);
        if (item == NULL) return NULL;
        if (!json_object_grow(n)) {
            jp_error(p, "out of memory");
            return NULL;
        }
        n->keys[n->count] = key;
        n->items[n->count] = item;
        n->count++;
        if (n->bval == 0 && json_key_marker_like(key)) n->bval = -1;
        jp_skip_ws(p);
        if (p->pos >= p->len) {
            jp_error(p, "unterminated object");
            return NULL;
        }
        char c = p->data[p->pos++];
        if (c == '}') return n;
        if (c != ',') {
            p->pos--;
            jp_error(p, "expected ',' or '}' in object");
            return NULL;
        }
    }
}

static JsonNode *jp_value(JsonParser *p) {
    jp_skip_ws(p);
    if (p->depth > 512) {
        jp_error(p, "nesting too deep");
        return NULL;
    }
    if (p->pos >= p->len) {
        jp_error(p, "unexpected end of input");
        return NULL;
    }
    char c = p->data[p->pos];
    if (c == '"') {
        void *s = jp_string(p);
        if (s == NULL) return NULL;
        JsonNode *n = json_node(JSON_STRING);
        n->sval = s;
        return n;
    }
    if (c == '-' || isdigit((unsigned char)c)) return jp_number(p);
    if (c == '[') {
        p->depth++;
        JsonNode *n = jp_array(p);
        p->depth--;
        return n;
    }
    if (c == '{') {
        p->depth++;
        JsonNode *n = jp_object(p);
        p->depth--;
        return n;
    }
    if (p->pos + 4 <= p->len && memcmp(p->data + p->pos, "true", 4) == 0) {
        p->pos += 4;
        JsonNode *n = json_node(JSON_BOOL);
        n->bval = 1;
        return n;
    }
    if (p->pos + 5 <= p->len && memcmp(p->data + p->pos, "false", 5) == 0) {
        p->pos += 5;
        JsonNode *n = json_node(JSON_BOOL);
        n->bval = 0;
        return n;
    }
    if (p->pos + 4 <= p->len && memcmp(p->data + p->pos, "null", 4) == 0) {
        p->pos += 4;
        return json_node(JSON_NULL);
    }
    jp_error(p, "unexpected character");
    return NULL;
}

void *stone_json_parse(void *s) {
    JsonParser p;
    memset(&p, 0, sizeof(p));
    p.data = str_data(s);
    p.len = str_len(s);
    JsonNode *n = jp_value(&p);
    if (n != NULL) {
        jp_skip_ws(&p);
        if (p.pos != p.len) {
            jp_error(&p, "trailing characters");
            n = NULL;
        }
    }
    if (n == NULL) {
        return res_err_c(p.err[0] ? p.err : "invalid JSON");
    }
    return res_ok_int(json_to_handle(n));
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} JsonBuf;

static void jb_write(JsonBuf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 64;
        while (cap < b->len + n + 1) cap *= 2;
        b->data = realloc(b->data, cap);
        if (b->data == NULL) abort();
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void jb_putc(JsonBuf *b, char c) {
    jb_write(b, &c, 1);
}

static void jb_puts(JsonBuf *b, const char *s) {
    jb_write(b, s, strlen(s));
}

static void jb_string(JsonBuf *b, void *str) {
    const char *s = str_data(str);
    int64_t len = str_len(str);
    jb_putc(b, '"');
    for (int64_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': jb_puts(b, "\\\""); break;
            case '\\': jb_puts(b, "\\\\"); break;
            case '\b': jb_puts(b, "\\b"); break;
            case '\f': jb_puts(b, "\\f"); break;
            case '\n': jb_puts(b, "\\n"); break;
            case '\r': jb_puts(b, "\\r"); break;
            case '\t': jb_puts(b, "\\t"); break;
            default:
                if (c < 0x20) {
                    char tmp[8];
                    snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                    jb_puts(b, tmp);
                } else {
                    jb_putc(b, (char)c);
                }
        }
    }
    jb_putc(b, '"');
}

static void json_write_value(JsonBuf *b, JsonNode *n, int depth) {
    if (depth > 512) std_panicf("Std::Json: nesting too deep");
    switch (n->kind) {
        case JSON_NULL: jb_puts(b, "null"); break;
        case JSON_BOOL: jb_puts(b, n->bval ? "true" : "false"); break;
        case JSON_INT: {
            char tmp[32];
            snprintf(tmp, sizeof(tmp), "%" PRId64, n->ival);
            jb_puts(b, tmp);
            break;
        }
        case JSON_FLOAT: {
            char tmp[64];
            if (n->fval != n->fval || n->fval == (double)INFINITY || n->fval == -(double)INFINITY) {
                jb_puts(b, "null");
            } else {
                snprintf(tmp, sizeof(tmp), "%.17g", n->fval);
                jb_puts(b, tmp);
            }
            break;
        }
        case JSON_STRING:
            jb_string(b, n->sval);
            break;
        case JSON_ARRAY:
            jb_putc(b, '[');
            for (int i = 0; i < n->count; i++) {
                if (i > 0) jb_putc(b, ',');
                json_write_value(b, n->items[i], depth + 1);
            }
            jb_putc(b, ']');
            break;
        case JSON_OBJECT:
            jb_putc(b, '{');
            for (int i = 0; i < n->count; i++) {
                if (i > 0) jb_putc(b, ',');
                jb_string(b, n->keys[i]);
                jb_putc(b, ':');
                json_write_value(b, n->items[i], depth + 1);
            }
            jb_putc(b, '}');
            break;
        default:
            std_panicf("Std::Json: invalid node kind");
    }
}

void *stone_json_stringify(int64_t value) {
    JsonNode *n = json_from_handle(value);
    JsonBuf b;
    memset(&b, 0, sizeof(b));
    json_write_value(&b, n, 0);
    void *s = stone_str_new(b.data, (int64_t)b.len);
    free(b.data);
    return s;
}

int64_t stone_json_kind(int64_t value) {
    return json_from_handle(value)->kind;
}

void stone_json_bad_handle(void) {
    std_panicf("Std::Json: null handle");
}

static int8_t json_is_kind(int64_t value, int kind) {
    JsonNode *n = json_from_handle(value);
    return n->kind == kind ? 1 : 0;
}

int8_t stone_json_is_null(int64_t value) { return json_is_kind(value, JSON_NULL); }
int8_t stone_json_is_bool(int64_t value) { return json_is_kind(value, JSON_BOOL); }
int8_t stone_json_is_int(int64_t value) { return json_is_kind(value, JSON_INT); }
int8_t stone_json_is_float(int64_t value) { return json_is_kind(value, JSON_FLOAT); }
int8_t stone_json_is_string(int64_t value) { return json_is_kind(value, JSON_STRING); }
int8_t stone_json_is_array(int64_t value) { return json_is_kind(value, JSON_ARRAY); }
int8_t stone_json_is_object(int64_t value) { return json_is_kind(value, JSON_OBJECT); }

int8_t stone_json_as_bool(int64_t value) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_BOOL) std_panicf("Std::Json.as_bool: value is not a bool");
    return (int8_t)n->bval;
}

int64_t stone_json_as_int(int64_t value) {
    JsonNode *n = json_from_handle(value);
    if (n->kind == JSON_FLOAT) return (int64_t)n->fval;
    if (n->kind != JSON_INT) std_panicf("Std::Json.as_int: value is not an integer");
    return n->ival;
}

double stone_json_as_float(int64_t value) {
    JsonNode *n = json_from_handle(value);
    if (n->kind == JSON_FLOAT) return n->fval;
    if (n->kind == JSON_INT) return (double)n->ival;
    std_panicf("Std::Json.as_float: value is not a number");
    return 0.0;
}

void *stone_json_as_string(int64_t value) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_STRING || n->sval == NULL) std_panicf("Std::Json.as_string: value is not a string");
    return n->sval;
}

int64_t stone_json_array_len(int64_t value) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_ARRAY) std_panicf("Std::Json.array_len: value is not an array");
    return n->count;
}

int64_t stone_json_array_get(int64_t value, int64_t index) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_ARRAY) std_panicf("Std::Json.array_get: value is not an array");
    if (index < 0 || index >= n->count) std_panicf("Std::Json.array_get: index out of bounds");
    return json_to_handle(n->items[index]);
}

int64_t stone_json_object_len(int64_t value) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_OBJECT) std_panicf("Std::Json.object_len: value is not an object");
    return n->count;
}

void *stone_json_object_key(int64_t value, int64_t index) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_OBJECT) std_panicf("Std::Json.object_key: value is not an object");
    if (index < 0 || index >= n->count) std_panicf("Std::Json.object_key: index out of bounds");
    return n->keys[index];
}

int64_t stone_json_object_value(int64_t value, int64_t index) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_OBJECT) std_panicf("Std::Json.object_value: value is not an object");
    if (index < 0 || index >= n->count) std_panicf("Std::Json.object_value: index out of bounds");
    return json_to_handle(n->items[index]);
}

static inline int json_key_marker_like(void *key) {
    StoneString *ks = (StoneString *)key;
    return ks != NULL && ks->data != NULL && ks->len >= 2 && ks->data[0] == '_' && ks->data[1] == '_';
}

static inline int64_t json_key_hash(void *key) {
    StoneString *str = (StoneString *)key;
    if (str == NULL || str->data == NULL) return 0;
    uint64_t h = __atomic_load_n(&str->hash, __ATOMIC_RELAXED);
    if (STONE_LIKELY(h != 0 && h != UINT64_C(0xffffffffffffffff))) return (int64_t)h;
    return stone_str_hash(key);
}

static inline int json_str_eq(void *a, void *b) {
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
        if (n > 16) return memcmp(pa + 8, pb + 8, (size_t)n - 8) == 0;
        memcpy(&x, pa + n - 8, 8);
        memcpy(&y, pb + n - 8, 8);
        return x == y;
    }
    if (n >= 4) {
        uint32_t x, y;
        memcpy(&x, pa, 4);
        memcpy(&y, pb, 4);
        if (x != y) return 0;
        memcpy(&x, pa + n - 4, 4);
        memcpy(&y, pb + n - 4, 4);
        return x == y;
    }
    if (n >= 2) {
        uint16_t x, y;
        memcpy(&x, pa, 2);
        memcpy(&y, pb, 2);
        if (x != y) return 0;
        return pa[n - 1] == pb[n - 1];
    }
    return pa[0] == pb[0];
}

#define JSON_INDEX_MIN 8

static void json_object_build_index(JsonNode *n, int use_gc) {
    if (n == NULL || n->index != NULL || n->index_cap != 0) return;
    int cap = 16;
    while (cap < n->count * 2) cap <<= 1;
    int *idx = use_gc ? (int *)GC_MALLOC(sizeof(int) * (size_t)cap)
                      : (int *)stone_mem_alloc_raw(sizeof(int) * (size_t)cap);
    if (idx == NULL) return;
    memset(idx, 0, sizeof(int) * (size_t)cap);
    int mask = cap - 1;
    for (int i = 0; i < n->count; i++) {
        int64_t h = json_key_hash(n->keys[i]);
        int slot = (int)((uint64_t)h & (uint64_t)mask);
        while (idx[slot] != 0) slot = (slot + 1) & mask;
        idx[slot] = i + 1;
    }
    n->index = idx;
    n->index_cap = cap;
}

static JsonNode *json_find_key(JsonNode *n, void *key) {
    if (n == NULL || n->kind != JSON_OBJECT || n->count <= 0) return NULL;
    if (n->count >= JSON_INDEX_MIN && n->index == NULL && stone_mem_is_arena(n)) {
        json_object_build_index(n, 0);
    }
    if (n->index != NULL) {
        int64_t h = json_key_hash(key);
        int mask = n->index_cap - 1;
        int slot = (int)((uint64_t)h & (uint64_t)mask);
        for (;;) {
            int v = n->index[slot];
            if (v == 0) return NULL;
            int i = v - 1;
            void *k = n->keys[i];
            if (k == key || (json_key_hash(k) == h && json_str_eq(k, key))) return n->items[i];
            slot = (slot + 1) & mask;
        }
    }
    for (int i = 0; i < n->count; i++) {
        if (n->keys[i] == key) return n->items[i];
    }
    int64_t h = json_key_hash(key);
    for (int i = 0; i < n->count; i++) {
        void *k = n->keys[i];
        if (k != key && json_key_hash(k) == h && json_str_eq(k, key)) return n->items[i];
    }
    return NULL;
}

void *stone_json_get(int64_t value, void *key) {
    JsonNode *n = json_from_handle(value);
    if (n->kind != JSON_OBJECT) std_panicf("Std::Json.get: value is not an object");
    JsonNode *found = json_find_key(n, key);
    if (found != NULL) return stone_result_new(0, json_to_handle(found));
    return stone_result_new(1, 0);
}

int64_t stone_json_lookup(int64_t value, void *key) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    if (n == NULL || n->kind != JSON_OBJECT) return 0;
    JsonNode *found = json_find_key(n, key);
    return found != NULL ? json_to_handle(found) : 0;
}

int64_t stone_json_field(int64_t value, void *key) {
    int64_t v = stone_json_lookup(value, key);
    if (v != 0) return v;
    return stone_json_null();
}

static int json_marker_compute(JsonNode *n) {
    for (int i = 0; i < n->count; i++) {
        StoneString *ks = (StoneString *)n->keys[i];
        if (ks == NULL || ks->data == NULL) continue;
        int64_t len = ks->len;
        const char *k = ks->data;
        if (len < 6 || k[0] != '_' || k[1] != '_') continue;
        if (len == 6) {
            if (memcmp(k, "__safe", 6) == 0) return 1;
            if (memcmp(k, "__to_s", 6) == 0) return 2;
            if (memcmp(k, "__comp", 6) == 0) return 4;
            if (memcmp(k, "__form", 6) == 0) return 7;
            if (memcmp(k, "__blob", 6) == 0) return 11;
        } else if (len == 7) {
            if (memcmp(k, "__const", 7) == 0) return 6;
            if (memcmp(k, "__model", 7) == 0) return 8;
        } else if (len == 9) {
            if (memcmp(k, "__request", 9) == 0) return 9;
            if (memcmp(k, "__builder", 9) == 0) return 14;
        } else if (len == 10) {
            if (memcmp(k, "__richtext", 10) == 0) return 3;
            if (memcmp(k, "__filename", 10) == 0) return 12;
            if (memcmp(k, "__response", 10) == 0) return 13;
        } else if (len == 12) {
            if (memcmp(k, "__attachment", 12) == 0) return 10;
        } else if (len == 13) {
            if (memcmp(k, "__tag_builder", 13) == 0) return 5;
        }
    }
    return 0;
}

int64_t stone_json_marker(int64_t value) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    if (n == NULL || n->kind != JSON_OBJECT) return 0;
    if (n->bval >= 0) return n->bval;
    int m = json_marker_compute(n);
    n->bval = m;
    return m;
}

int8_t stone_json_truthy(int64_t value) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    if (n == NULL) return 0;
    if (n->kind == JSON_NULL) return 0;
    if (n->kind == JSON_BOOL) return n->bval != 0 ? 1 : 0;
    return 1;
}


static STONE_FORCE_INLINE void buf_append_escaped_ts(StoneBuf *b, StoneString *ts) {
    if (ts == NULL || ts->len <= 0 || ts->data == NULL) return;
    const char *in = ts->data;
    size_t n = (size_t)ts->len;
    size_t plain = html_scan_plain(in, n);
    if (STONE_LIKELY(plain == n)) {
        if (STONE_LIKELY(b->data != NULL && n < b->cap - b->len)) {
            if (STONE_LIKELY(n <= 32)) buf_copy_bytes(b->data + b->len, in, n);
            else memcpy(b->data + b->len, in, n);
            b->len += n;
            b->data[b->len] = '\0';
            return;
        }
        buf_append_raw(b, in, n);
        return;
    }
    buf_append_raw(b, in, plain);
    html_append_escaped(b, in + plain, n - plain);
}

static StoneString *json_obj_literal_str(JsonNode *v, const char *lit, int64_t len) {
    if (v == NULL || v->kind != JSON_OBJECT) return NULL;
    for (int i = 0; i < v->count; i++) {
        StoneString *k = (StoneString *)v->keys[i];
        int eq = k != NULL && k->len == len && k->data != NULL;
        if (eq) {
            for (int64_t q = 0; q < len; q++) {
                if (k->data[q] != lit[q]) { eq = 0; break; }
            }
        }
        if (eq) {
            JsonNode *val = v->items[i];
            if (val != NULL && val->kind == JSON_STRING) return (StoneString *)val->sval;
            return NULL;
        }
    }
    return NULL;
}

static void buf_append_json_to_s(StoneBuf *b, JsonNode *v, int escape);

static void *json_rb_to_s_node(JsonNode *v) {
    if (v == NULL || v->kind == JSON_NULL) return stone_str_empty();
    if (v->kind == JSON_STRING) return v->sval != NULL ? (void *)v->sval : stone_str_empty();
    if (v->kind == JSON_BOOL) return stone_str_new(v->bval ? "true" : "false", v->bval ? 4 : 5);
    if (v->kind == JSON_INT) {
        char tmp[32];
        int n = snprintf(tmp, sizeof(tmp), "%" PRId64, v->ival);
        if (n < 0) n = 0;
        return stone_str_new(tmp, n);
    }
    if (v->kind == JSON_FLOAT) {
        StoneString *fs = (StoneString *)stone_float_to_str(v->fval);
        if (fs == NULL || fs->data == NULL) return stone_str_empty();
        int has_dot = 0;
        for (int64_t i = 0; i < fs->len; i++) {
            char c = fs->data[i];
            if (c == '.' || c == 'e' || c == 'E') { has_dot = 1; break; }
        }
        if (!has_dot) return stone_str_concat(fs, stone_str_new(".0", 2));
        return fs;
    }
    if (v->kind == JSON_OBJECT) {
        int m = v->bval;
        if (m < 0) m = (int)stone_json_marker(json_to_handle(v));
        if (m == 1) {
            StoneString *f = json_obj_literal_str(v, "__safe", 6);
            return f != NULL ? (void *)f : stone_str_empty();
        }
        if (m == 3) {
            StoneString *f = json_obj_literal_str(v, "html", 4);
            return f != NULL ? (void *)f : stone_str_empty();
        }
        if (m == 2) {
            StoneString *f = json_obj_literal_str(v, "__to_s", 6);
            return f != NULL ? (void *)f : stone_str_empty();
        }
    }
    void *str = stone_json_stringify(json_to_handle(v));
    return str != NULL ? str : stone_str_empty();
}

void *stone_json_rb_jstr(int64_t value, void *key, void *fallback) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    JsonNode *found = json_find_key(n, key);
    if (found == NULL) return fallback;
    return json_rb_to_s_node(found);
}

void *stone_json_rb_to_s(int64_t value) {
    JsonNode *v = (JsonNode *)(intptr_t)value;
    return json_rb_to_s_node(v);
}

static STONE_FORCE_INLINE void buf_append_json_to_s_escaped(StoneBuf *b, JsonNode *v) {
    if (STONE_LIKELY(v != NULL && v->kind == JSON_STRING)) {
        StoneString *ts = (StoneString *)v->sval;
        if (ts != NULL && ts->len > 0 && ts->data != NULL) buf_append_escaped_ts(b, ts);
        return;
    }
    buf_append_json_to_s(b, v, 1);
}

static void buf_append_json_to_s(StoneBuf *b, JsonNode *v, int escape) {
    if (v == NULL || v->kind == JSON_NULL) return;
    if (v->kind == JSON_STRING) {
        StoneString *ts = (StoneString *)v->sval;
        if (ts == NULL || ts->len <= 0 || ts->data == NULL) return;
        if (escape) buf_append_escaped_ts(b, ts);
        else buf_append_raw(b, ts->data, (size_t)ts->len);
        return;
    }
    if (v->kind == JSON_INT) {
        char tmp[32];
        int n = snprintf(tmp, sizeof(tmp), "%" PRId64, v->ival);
        if (n > 0) buf_append_raw(b, tmp, (size_t)n);
        return;
    }
    if (v->kind == JSON_BOOL) {
        if (v->bval) buf_append_raw(b, "true", 4);
        else buf_append_raw(b, "false", 5);
        return;
    }
    if (v->kind == JSON_FLOAT) {
        StoneString *fs = (StoneString *)stone_float_to_str(v->fval);
        if (fs != NULL && fs->data != NULL) {
            int has_dot = 0;
            for (int64_t i = 0; i < fs->len; i++) {
                char c = fs->data[i];
                if (c == '.' || c == 'e' || c == 'E') { has_dot = 1; break; }
            }
            if (escape) buf_append_escaped_ts(b, fs);
            else buf_append_raw(b, fs->data, (size_t)fs->len);
            if (!has_dot) buf_append_raw(b, ".0", 2);
        }
        return;
    }
    if (v->kind == JSON_OBJECT) {
        int m = v->bval;
        if (m < 0) m = (int)stone_json_marker(json_to_handle(v));
        if (m == 1 || m == 3 || m == 2) {
            const char *lit = m == 1 ? "__safe" : (m == 3 ? "html" : "__to_s");
            int64_t ll = m == 1 ? 6 : (m == 3 ? 4 : 6);
            StoneString *found = json_obj_literal_str(v, lit, ll);
            if (found != NULL) {
                if (escape) buf_append_escaped_ts(b, found);
                else if (found->len > 0 && found->data != NULL) buf_append_raw(b, found->data, (size_t)found->len);
            }
            return;
        }
        void *str = stone_json_stringify(json_to_handle(v));
        if (str != NULL) {
            if (escape) buf_append_escaped_ts(b, (StoneString *)str);
            else {
                StoneString *ts = (StoneString *)str;
                if (ts->len > 0) buf_append_raw(b, ts->data, (size_t)ts->len);
            }
        }
        return;
    }
    void *str = stone_json_stringify(json_to_handle(v));
    if (str != NULL) {
        StoneString *ts = (StoneString *)str;
        if (escape) buf_append_escaped_ts(b, ts);
        else if (ts->len > 0) buf_append_raw(b, ts->data, (size_t)ts->len);
    }
}

static int json_bool_attr_key(StoneString *k) {
    if (k == NULL || k->data == NULL) return 0;
    uint64_t h = (uint64_t)json_key_hash(k);
    switch (h) {
        case UINT64_C(17371440559097631735): return k->len == 15 && memcmp(k->data, "allowfullscreen", 15) == 0;
        case UINT64_C(8244113706180130863): return k->len == 5 && memcmp(k->data, "async", 5) == 0;
        case UINT64_C(13295878867807385434): return k->len == 9 && memcmp(k->data, "autofocus", 9) == 0;
        case UINT64_C(3132881932252203336): return k->len == 8 && memcmp(k->data, "autoplay", 8) == 0;
        case UINT64_C(11537471423366477414): return k->len == 7 && memcmp(k->data, "checked", 7) == 0;
        case UINT64_C(6270155962352560262): return k->len == 7 && memcmp(k->data, "compact", 7) == 0;
        case UINT64_C(15321269636683178455): return k->len == 8 && memcmp(k->data, "controls", 8) == 0;
        case UINT64_C(5872319017975890277): return k->len == 7 && memcmp(k->data, "declare", 7) == 0;
        case UINT64_C(16982411286042166782): return k->len == 7 && memcmp(k->data, "default", 7) == 0;
        case UINT64_C(15388595069153590447): return k->len == 14 && memcmp(k->data, "defaultchecked", 14) == 0;
        case UINT64_C(3404849431112222849): return k->len == 12 && memcmp(k->data, "defaultmuted", 12) == 0;
        case UINT64_C(6127959737237819847): return k->len == 15 && memcmp(k->data, "defaultselected", 15) == 0;
        case UINT64_C(18093980567233218619): return k->len == 5 && memcmp(k->data, "defer", 5) == 0;
        case UINT64_C(1126807131552367653): return k->len == 8 && memcmp(k->data, "disabled", 8) == 0;
        case UINT64_C(8131395913820547230): return k->len == 7 && memcmp(k->data, "enabled", 7) == 0;
        case UINT64_C(9864818412069420778): return k->len == 14 && memcmp(k->data, "formnovalidate", 14) == 0;
        case UINT64_C(11529431508713810105): return k->len == 6 && memcmp(k->data, "hidden", 6) == 0;
        case UINT64_C(1181762182826318040): return k->len == 13 && memcmp(k->data, "indeterminate", 13) == 0;
        case UINT64_C(10264762997190170727): return k->len == 5 && memcmp(k->data, "inert", 5) == 0;
        case UINT64_C(13226746628050902145): return k->len == 5 && memcmp(k->data, "ismap", 5) == 0;
        case UINT64_C(6673961055171169762): return k->len == 9 && memcmp(k->data, "itemscope", 9) == 0;
        case UINT64_C(14838486305852456427): return k->len == 4 && memcmp(k->data, "loop", 4) == 0;
        case UINT64_C(5360854783551888097): return k->len == 8 && memcmp(k->data, "multiple", 8) == 0;
        case UINT64_C(15424629985205250928): return k->len == 5 && memcmp(k->data, "muted", 5) == 0;
        case UINT64_C(2162075684808052983): return k->len == 6 && memcmp(k->data, "nohref", 6) == 0;
        case UINT64_C(12994276978864817150): return k->len == 8 && memcmp(k->data, "noresize", 8) == 0;
        case UINT64_C(6634619227211395987): return k->len == 7 && memcmp(k->data, "noshade", 7) == 0;
        case UINT64_C(1865807981824940468): return k->len == 10 && memcmp(k->data, "novalidate", 10) == 0;
        case UINT64_C(49427684717134366): return k->len == 6 && memcmp(k->data, "nowrap", 6) == 0;
        case UINT64_C(17892686645580689641): return k->len == 4 && memcmp(k->data, "open", 4) == 0;
        case UINT64_C(1828595695455021896): return k->len == 11 && memcmp(k->data, "pauseonexit", 11) == 0;
        case UINT64_C(11389206710689427095): return k->len == 8 && memcmp(k->data, "readonly", 8) == 0;
        case UINT64_C(4160101248123522816): return k->len == 8 && memcmp(k->data, "required", 8) == 0;
        case UINT64_C(9922039119802503859): return k->len == 8 && memcmp(k->data, "reversed", 8) == 0;
        case UINT64_C(17244590884182342621): return k->len == 6 && memcmp(k->data, "scoped", 6) == 0;
        case UINT64_C(11305414455751680614): return k->len == 8 && memcmp(k->data, "seamless", 8) == 0;
        case UINT64_C(271429125968069076): return k->len == 8 && memcmp(k->data, "selected", 8) == 0;
        case UINT64_C(7759135550754861553): return k->len == 8 && memcmp(k->data, "sortable", 8) == 0;
        case UINT64_C(4344570164592415680): return k->len == 9 && memcmp(k->data, "truespeed", 9) == 0;
        case UINT64_C(14099250715444918689): return k->len == 13 && memcmp(k->data, "typemustmatch", 13) == 0;
        case UINT64_C(17257192937063639073): return k->len == 7 && memcmp(k->data, "visible", 7) == 0;
        default: return 0;
    }
}

void stone_buf_append_opts_attrs(int64_t handle, int64_t opts) {
    StoneBuf *b = buf_from_handle(handle);
    JsonNode *n = (JsonNode *)(intptr_t)opts;
    if (n == NULL || n->kind != JSON_OBJECT) return;
    if (n->bval == 1 || n->bval == 3) return;
    if (n->bval < 0) {
        int om = (int)stone_json_marker(opts);
        if (om == 1 || om == 3) return;
    }
    for (int i = 0; i < n->count; i++) {
        void *key = n->keys[i];
        JsonNode *val = n->items[i];
        if (val == NULL || val->kind == JSON_NULL) continue;
        StoneString *ks = (StoneString *)key;
        int k_len4 = ks != NULL && ks->len == 4 && ks->data != NULL;
        if (k_len4 && ks->data[0] == 'd' && memcmp(ks->data, "data", 4) == 0 && val->kind == JSON_OBJECT) {
            int vm = val->bval;
            if (vm < 0) vm = (int)stone_json_marker(json_to_handle(val));
            if (vm == 1 || vm == 3) goto normal_attr;
            for (int j = 0; j < val->count; j++) {
                JsonNode *dv = val->items[j];
                if (dv == NULL || dv->kind == JSON_NULL) continue;
                StoneString *dk = (StoneString *)val->keys[j];
                buf_append_raw(b, " data-", 6);
                if (dk != NULL && dk->data != NULL) {
                    buf_reserve(b, (size_t)dk->len);
                    char *p = b->data + b->len;
                    for (int64_t q = 0; q < dk->len; q++) {
                        char c = dk->data[q];
                        p[q] = c == '_' ? '-' : c;
                    }
                    b->len += (size_t)dk->len;
                    b->data[b->len] = '\0';
                }
                buf_append_raw(b, "=\"", 2);
                buf_append_json_to_s_escaped(b, dv);
                buf_append_raw(b, "\"", 1);
            }
            continue;
        }
        if (k_len4 && ks->data[0] == 'a' && memcmp(ks->data, "aria", 4) == 0 && val->kind == JSON_OBJECT) {
            int vm = val->bval;
            if (vm < 0) vm = (int)stone_json_marker(json_to_handle(val));
            if (vm == 1 || vm == 3) goto normal_attr;
            for (int j = 0; j < val->count; j++) {
                JsonNode *av = val->items[j];
                if (av == NULL || av->kind == JSON_NULL) continue;
                StoneString *ak = (StoneString *)val->keys[j];
                buf_append_raw(b, " aria-", 6);
                if (ak != NULL && ak->data != NULL) {
                    buf_reserve(b, (size_t)ak->len);
                    char *p = b->data + b->len;
                    for (int64_t q = 0; q < ak->len; q++) {
                        char c = ak->data[q];
                        p[q] = c == '_' ? '-' : c;
                    }
                    b->len += (size_t)ak->len;
                    b->data[b->len] = '\0';
                }
                buf_append_raw(b, "=\"", 2);
                buf_append_json_to_s_escaped(b, av);
                buf_append_raw(b, "\"", 1);
            }
            continue;
        }
normal_attr: ;
        if (ks != NULL && ks->data != NULL && json_bool_attr_key(ks)) {
            int truthy = 1;
            if (val->kind == JSON_BOOL && !val->bval) truthy = 0;
            if (!truthy) continue;
            size_t klen = (size_t)ks->len;
            size_t add = 1 + klen + 2 + klen + 1;
            buf_reserve(b, add);
            char *p = b->data + b->len;
            *p++ = ' ';
            if (klen > 0) { memcpy(p, ks->data, klen); p += klen; }
            *p++ = '='; *p++ = '"';
            if (klen > 0) { memcpy(p, ks->data, klen); p += klen; }
            *p++ = '"';
            b->len += add;
            *p = '\0';
            continue;
        }
        if (ks != NULL && ks->data != NULL && val->kind == JSON_STRING) {
            StoneString *vs = (StoneString *)val->sval;
            if (vs == NULL || vs->data == NULL || vs->len <= 0 ||
                html_scan_plain(vs->data, (size_t)vs->len) == (size_t)vs->len) {
                size_t klen = (size_t)ks->len;
                size_t vlen = (vs != NULL && vs->len > 0) ? (size_t)vs->len : 0;
                size_t add = 1 + klen + 2 + vlen + 1;
                buf_reserve(b, add);
                char *p = b->data + b->len;
                *p++ = ' ';
                if (klen > 0) { memcpy(p, ks->data, klen); p += klen; }
                *p++ = '='; *p++ = '"';
                if (vlen > 0) { memcpy(p, vs->data, vlen); p += vlen; }
                *p++ = '"';
                b->len += add;
                *p = '\0';
                continue;
            }
        }
        buf_append_raw(b, " ", 1);
        if (ks != NULL && ks->data != NULL) buf_append_raw(b, ks->data, (size_t)ks->len);
        buf_append_raw(b, "=\"", 2);
        if (val->kind == JSON_ARRAY) {
            for (int j = 0; j < val->count; j++) {
                if (j > 0) buf_append_raw(b, " ", 1);
                buf_append_json_to_s_escaped(b, val->items[j]);
            }
        } else {
            buf_append_json_to_s_escaped(b, val);
        }
        buf_append_raw(b, "\"", 1);
    }
}

void stone_buf_append_expr(int64_t handle, int64_t value) {
    StoneBuf *b = buf_from_handle(handle);
    JsonNode *v = (JsonNode *)(intptr_t)value;
    if (v == NULL) return;
    if (v->kind == JSON_STRING) {
        buf_append_escaped_ts(b, (StoneString *)v->sval);
        return;
    }
    if (v->kind == JSON_NULL) return;
    if (v->kind == JSON_INT) {
        char tmp[32];
        int n = snprintf(tmp, sizeof(tmp), "%" PRId64, v->ival);
        if (n > 0) buf_append_raw(b, tmp, (size_t)n);
        return;
    }
    if (v->kind == JSON_BOOL) {
        if (v->bval) buf_append_raw(b, "true", 4);
        else buf_append_raw(b, "false", 5);
        return;
    }
    if (v->kind == JSON_OBJECT) {
        int m = v->bval;
        if (m < 0) m = (int)stone_json_marker(value);
        if (m == 1 || m == 3) {
            const char *lit = m == 1 ? "__safe" : "html";
            int64_t ll = m == 1 ? 6 : 4;
            StoneString *found = json_obj_literal_str(v, lit, ll);
            if (found != NULL && found->len > 0 && found->data != NULL) {
                buf_append_raw(b, found->data, (size_t)found->len);
            }
            return;
        }
    }
    buf_append_json_to_s(b, v, 1);
}

void stone_buf_append_raw_expr(int64_t handle, int64_t value) {
    StoneBuf *b = buf_from_handle(handle);
    JsonNode *v = (JsonNode *)(intptr_t)value;
    if (v == NULL || v->kind == JSON_NULL) return;
    if (STONE_LIKELY(v->kind == JSON_STRING)) {
        StoneString *ts = (StoneString *)v->sval;
        if (ts != NULL && ts->len > 0 && ts->data != NULL) buf_append_raw(b, ts->data, (size_t)ts->len);
        return;
    }
    buf_append_json_to_s(b, v, 0);
}

static JsonNode g_json_empty_object = { .kind = JSON_OBJECT, .bval = -1 };
static JsonNode g_json_empty_array = { .kind = JSON_ARRAY };

void *stone_json_get_str(int64_t value, void *key) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    JsonNode *found = json_find_key(n, key);
    if (found != NULL && found->kind == JSON_STRING && found->sval != NULL) return found->sval;
    return stone_str_empty();
}

int64_t stone_json_get_int(int64_t value, void *key, int64_t fallback) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    JsonNode *found = json_find_key(n, key);
    if (found == NULL) return fallback;
    if (found->kind == JSON_INT) return found->ival;
    if (found->kind == JSON_STRING && found->sval != NULL) {
        const char *s = str_data(found->sval);
        char *end = NULL;
        long long v = strtoll(s, &end, 10);
        if (end != s) return (int64_t)v;
    }
    return fallback;
}

int8_t stone_json_get_bool(int64_t value, void *key, int8_t fallback) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    JsonNode *found = json_find_key(n, key);
    if (found != NULL && found->kind == JSON_BOOL) return found->bval ? 1 : 0;
    return fallback ? 1 : 0;
}

int64_t stone_json_get_obj(int64_t value, void *key) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    JsonNode *found = json_find_key(n, key);
    if (found != NULL && found->kind == JSON_OBJECT) return json_to_handle(found);
    return json_to_handle(&g_json_empty_object);
}

int64_t stone_json_get_arr(int64_t value, void *key) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    JsonNode *found = json_find_key(n, key);
    if (found != NULL && found->kind == JSON_ARRAY) return json_to_handle(found);
    return json_to_handle(&g_json_empty_array);
}

int8_t stone_json_has(int64_t value, void *key) {
    JsonNode *n = (JsonNode *)(intptr_t)value;
    return json_find_key(n, key) != NULL ? 1 : 0;
}

int64_t stone_json_null(void) { return json_to_handle(&g_json_null_node); }

int64_t stone_json_from_bool(int8_t value) {
    return json_to_handle(value != 0 ? &g_json_bool_true : &g_json_bool_false);
}

int64_t stone_json_from_int(int64_t value) {
    JsonNode *n = json_node(JSON_INT);
    n->ival = value;
    return json_to_handle(n);
}

int64_t stone_json_from_float(double value) {
    JsonNode *n = json_node(JSON_FLOAT);
    n->fval = value;
    return json_to_handle(n);
}

int64_t stone_json_from_string(void *value) {
    if (value != NULL) {
        StoneString *ts = (StoneString *)value;
        void *cached = __atomic_load_n(&ts->json_cache, __ATOMIC_ACQUIRE);
        if (cached != NULL) return (int64_t)(intptr_t)cached;
    }
    JsonNode *cached = json_string_cached(value);
    if (cached != NULL) {
        if (value != NULL) {
            __atomic_store_n(&((StoneString *)value)->json_cache, cached, __ATOMIC_RELEASE);
        }
        return json_to_handle(cached);
    }
    JsonNode *n = json_node(JSON_STRING);
    n->sval = value;
    return json_to_handle(n);
}

int64_t stone_json_array_new(void) { return json_to_handle(json_array_node_new(0)); }

void stone_json_array_push(int64_t array, int64_t item) {
    JsonNode *n = json_from_handle(array);
    if (n->kind != JSON_ARRAY) std_panicf("Std::Json.array_push: value is not an array");
    if (!json_array_grow(n)) std_panicf("Std::Json.array_push: out of memory");
    n->items[n->count++] = json_from_handle(item);
}

int64_t stone_json_object_new(void) { return json_to_handle(json_object_node_new(0)); }

int64_t stone_json_object_new_capacity(int64_t capacity) {
    if (capacity < 0) capacity = 0;
    if (capacity > 1000000) capacity = 1000000;
    return json_to_handle(json_object_node_new((int)capacity));
}

void stone_json_object_append(int64_t object, void *key, int64_t item) {
    JsonNode *n = json_from_handle(object);
    if (n->kind != JSON_OBJECT) std_panicf("Std::Json.object_append: value is not an object");
    JsonNode *v = json_from_handle(item);
    if (n->count >= n->cap && !json_object_grow(n)) std_panicf("Std::Json.object_append: out of memory");
    n->keys[n->count] = key;
    n->items[n->count] = v;
    n->count++;
    if (n->bval == 0 && json_key_marker_like(key)) n->bval = -1;
    n->index = NULL;
    n->index_cap = 0;
}

void stone_json_object_set(int64_t object, void *key, int64_t item) {
    JsonNode *n = json_from_handle(object);
    if (n->kind != JSON_OBJECT) std_panicf("Std::Json.object_set: value is not an object");
    JsonNode *v = json_from_handle(item);
    int64_t h = 0;
    int have_h = 0;
    for (int i = 0; i < n->count; i++) {
        void *k = n->keys[i];
        if (k == key) {
            n->items[i] = v;
            return;
        }
        if (!have_h) { h = json_key_hash(key); have_h = 1; }
        if (json_key_hash(k) == h && json_str_eq(k, key)) {
            n->items[i] = v;
            return;
        }
    }
    if (n->count >= n->cap && !json_object_grow(n)) std_panicf("Std::Json.object_set: out of memory");
    n->keys[n->count] = key;
    n->items[n->count] = v;
    n->count++;
    if (n->bval == 0 && json_key_marker_like(key)) n->bval = -1;
    n->index = NULL;
    n->index_cap = 0;
}

static int json_blank(JsonNode *n) {
    if (n == NULL) return 1;
    if (n->kind == JSON_STRING) return str_len(n->sval) == 0;
    if (n->kind == JSON_ARRAY) return n->count == 0;
    if (n->kind == JSON_OBJECT) return n->count == 0;
    return 0;
}

static JsonNode *json_merge_nodes(JsonNode *base, JsonNode *over) {
    if (base != NULL && over != NULL && base->kind == JSON_OBJECT && over->kind == JSON_OBJECT) {
        JsonNode *out = json_object_node_new(0);
        out->bval = -1;
        for (int i = 0; i < base->count; i++) {
            if (!json_object_grow(out)) break;
            out->keys[out->count] = base->keys[i];
            out->items[out->count] = base->items[i];
            out->count++;
        }
        for (int i = 0; i < over->count; i++) {
            if (json_blank(over->items[i])) continue;
            int found = -1;
            for (int j = 0; j < out->count; j++) {
                if (json_str_eq(out->keys[j], over->keys[i])) { found = j; break; }
            }
            if (found >= 0) out->items[found] = json_merge_nodes(out->items[found], over->items[i]);
            else {
                if (!json_object_grow(out)) break;
                out->keys[out->count] = over->keys[i];
                out->items[out->count] = over->items[i];
                out->count++;
            }
        }
        return out;
    }
    if (base != NULL && over != NULL && base->kind == JSON_ARRAY && over->kind == JSON_ARRAY) {
        JsonNode *out = json_array_node_new(0);
        for (int i = 0; i < over->count; i++) {
            if (!json_array_grow(out)) break;
            if (i < base->count) out->items[out->count++] = json_merge_nodes(base->items[i], over->items[i]);
            else out->items[out->count++] = over->items[i];
        }
        return out;
    }
    return over;
}

int64_t stone_json_merge(int64_t base_h, int64_t over_h) {
    JsonNode *base = json_from_handle(base_h);
    JsonNode *over = json_from_handle(over_h);
    if (base->kind != JSON_OBJECT) std_panicf("Std::Json.merge: base is not an object");
    if (over->kind != JSON_OBJECT) std_panicf("Std::Json.merge: overlay is not an object");
    JsonNode *out = json_merge_nodes(base, over);
    return json_to_handle(out);
}

void *stone_json_escape(void *s) {
    JsonBuf b;
    memset(&b, 0, sizeof(b));
    jb_string(&b, s);
    void *out = stone_str_new(b.data + 1, (int64_t)(b.len > 1 ? b.len - 2 : 0));
    free(b.data);
    return out;
}

#include "yaml_runtime.c"

/* ================================================================== */
/* BEAM-style terms                                                   */
/* ================================================================== */

#define TERM_KIND_ATOM 1
#define TERM_KIND_INT 2
#define TERM_KIND_FLOAT 3
#define TERM_KIND_STRING 4
#define TERM_KIND_BINARY 5
#define TERM_KIND_PID 6
#define TERM_KIND_TUPLE 7
#define TERM_KIND_LIST 8
#define TERM_KIND_MAP 9

typedef struct StoneTerm {
    int32_t kind;
    int32_t pad;
    int64_t i;
    double f;
    void *str;
    void **keys;
    void **items;
    int64_t len;
    int64_t cap;
} StoneTerm;

static StoneTerm *term_handle(int64_t h) {
    if (h == 0) std_panicf("Std::Term: invalid handle");
    StoneTerm *t = (StoneTerm *)(intptr_t)h;
    if (t->kind < TERM_KIND_ATOM || t->kind > TERM_KIND_MAP) std_panicf("Std::Term: invalid handle");
    return t;
}

static StoneTerm *term_node(int kind) {
    StoneTerm *t = (StoneTerm *)GC_MALLOC(sizeof(StoneTerm));
    if (t == NULL) std_panicf("Std::Term: out of memory");
    memset(t, 0, sizeof(*t));
    t->kind = kind;
    return t;
}

static int64_t term_make_str(int kind, void *value) {
    StoneTerm *t = term_node(kind);
    const char *data = str_data(value);
    int64_t len = str_len(value);
    t->str = stone_str_new_gc(data, len);
    return (int64_t)(intptr_t)t;
}

static void term_ensure_cap(StoneTerm *t, int64_t need) {
    if (need <= t->cap) return;
    int64_t cap = t->cap > 0 ? t->cap : 4;
    while (cap < need) cap *= 2;
    t->items = (void **)GC_REALLOC(t->items, sizeof(void *) * (size_t)cap);
    if (t->items == NULL) std_panicf("Std::Term: out of memory");
    if (t->kind == TERM_KIND_MAP) {
        t->keys = (void **)GC_REALLOC(t->keys, sizeof(void *) * (size_t)cap);
        if (t->keys == NULL) std_panicf("Std::Term: out of memory");
    }
    t->cap = cap;
}

int64_t stone_term_atom(void *value) { return term_make_str(TERM_KIND_ATOM, value); }
int64_t stone_term_string(void *value) { return term_make_str(TERM_KIND_STRING, value); }
int64_t stone_term_binary(void *value) { return term_make_str(TERM_KIND_BINARY, value); }

int64_t stone_term_int(int64_t value) {
    StoneTerm *t = term_node(TERM_KIND_INT);
    t->i = value;
    return (int64_t)(intptr_t)t;
}

int64_t stone_term_float(double value) {
    StoneTerm *t = term_node(TERM_KIND_FLOAT);
    t->f = value;
    return (int64_t)(intptr_t)t;
}

int64_t stone_term_pid(int64_t value) {
    StoneTerm *t = term_node(TERM_KIND_PID);
    t->i = value;
    return (int64_t)(intptr_t)t;
}

int64_t stone_term_tuple_new(void) { return (int64_t)(intptr_t)term_node(TERM_KIND_TUPLE); }
int64_t stone_term_list_new(void) { return (int64_t)(intptr_t)term_node(TERM_KIND_LIST); }
int64_t stone_term_map_new(void) { return (int64_t)(intptr_t)term_node(TERM_KIND_MAP); }

static int8_t term_seq_add(int64_t handle, int64_t item, int expected_kind, const char *name) {
    StoneTerm *t = term_handle(handle);
    if (t->kind != expected_kind) std_panicf("Std::Term.%s: wrong term kind", name);
    if (item == 0) return 0;
    term_ensure_cap(t, t->len + 1);
    t->items[t->len++] = (void *)(intptr_t)item;
    return 1;
}

int8_t stone_term_tuple_add(int64_t handle, int64_t item) {
    return term_seq_add(handle, item, TERM_KIND_TUPLE, "tuple_add");
}

int8_t stone_term_list_add(int64_t handle, int64_t item) {
    return term_seq_add(handle, item, TERM_KIND_LIST, "list_add");
}

static int term_equal_node(StoneTerm *a, StoneTerm *b, int depth) {
    if (a == b) return 1;
    if (a == NULL || b == NULL || depth > 128) return 0;
    if (a->kind != b->kind) return 0;
    switch (a->kind) {
        case TERM_KIND_ATOM:
        case TERM_KIND_STRING:
        case TERM_KIND_BINARY:
            return json_str_eq(a->str, b->str);
        case TERM_KIND_INT:
        case TERM_KIND_PID:
            return a->i == b->i;
        case TERM_KIND_FLOAT:
            return a->f == b->f;
        case TERM_KIND_TUPLE:
        case TERM_KIND_LIST:
            if (a->len != b->len) return 0;
            for (int64_t i = 0; i < a->len; i++) {
                if (!term_equal_node((StoneTerm *)a->items[i], (StoneTerm *)b->items[i], depth + 1)) {
                    return 0;
                }
            }
            return 1;
        case TERM_KIND_MAP: {
            if (a->len != b->len) return 0;
            for (int64_t i = 0; i < a->len; i++) {
                StoneTerm *key = (StoneTerm *)a->keys[i];
                int found = 0;
                for (int64_t j = 0; j < b->len; j++) {
                    if (term_equal_node(key, (StoneTerm *)b->keys[j], depth + 1)) {
                        if (!term_equal_node((StoneTerm *)a->items[i], (StoneTerm *)b->items[j], depth + 1)) {
                            return 0;
                        }
                        found = 1;
                        break;
                    }
                }
                if (!found) return 0;
            }
            return 1;
        }
        default:
            return 0;
    }
}

static int term_map_find(StoneTerm *map, int64_t key_handle, int64_t *index_out) {
    if (map == NULL || map->kind != TERM_KIND_MAP) return 0;
    StoneTerm *key = term_handle(key_handle);
    for (int64_t i = 0; i < map->len; i++) {
        if (term_equal_node((StoneTerm *)map->keys[i], key, 0)) {
            if (index_out != NULL) *index_out = i;
            return 1;
        }
    }
    return 0;
}

int8_t stone_term_map_put(int64_t handle, int64_t key_handle, int64_t value_handle) {
    StoneTerm *t = term_handle(handle);
    if (t->kind != TERM_KIND_MAP) std_panicf("Std::Term.map_put: wrong term kind");
    if (key_handle == 0 || value_handle == 0) return 0;
    int64_t idx = 0;
    if (term_map_find(t, key_handle, &idx)) {
        t->items[idx] = (void *)(intptr_t)value_handle;
        return 1;
    }
    term_ensure_cap(t, t->len + 1);
    t->keys[t->len] = (void *)(intptr_t)key_handle;
    t->items[t->len] = (void *)(intptr_t)value_handle;
    t->len++;
    return 1;
}

int8_t stone_term_is_atom(int64_t h) { return term_handle(h)->kind == TERM_KIND_ATOM ? 1 : 0; }
int8_t stone_term_is_int(int64_t h) { return term_handle(h)->kind == TERM_KIND_INT ? 1 : 0; }
int8_t stone_term_is_float(int64_t h) { return term_handle(h)->kind == TERM_KIND_FLOAT ? 1 : 0; }
int8_t stone_term_is_string(int64_t h) { return term_handle(h)->kind == TERM_KIND_STRING ? 1 : 0; }
int8_t stone_term_is_binary(int64_t h) { return term_handle(h)->kind == TERM_KIND_BINARY ? 1 : 0; }
int8_t stone_term_is_pid(int64_t h) { return term_handle(h)->kind == TERM_KIND_PID ? 1 : 0; }
int8_t stone_term_is_tuple(int64_t h) { return term_handle(h)->kind == TERM_KIND_TUPLE ? 1 : 0; }
int8_t stone_term_is_list(int64_t h) { return term_handle(h)->kind == TERM_KIND_LIST ? 1 : 0; }
int8_t stone_term_is_map(int64_t h) { return term_handle(h)->kind == TERM_KIND_MAP ? 1 : 0; }

static void *term_as_str(int64_t h, int expected, const char *name) {
    StoneTerm *t = term_handle(h);
    if (t->kind != expected || t->str == NULL) std_panicf("Std::Term.%s: wrong term kind", name);
    return t->str;
}

void *stone_term_as_atom(int64_t h) { return term_as_str(h, TERM_KIND_ATOM, "as_atom"); }
void *stone_term_as_string(int64_t h) { return term_as_str(h, TERM_KIND_STRING, "as_string"); }
void *stone_term_as_binary(int64_t h) { return term_as_str(h, TERM_KIND_BINARY, "as_binary"); }

int64_t stone_term_as_int(int64_t h) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_INT) std_panicf("Std::Term.as_int: wrong term kind");
    return t->i;
}

double stone_term_as_float(int64_t h) {
    StoneTerm *t = term_handle(h);
    if (t->kind == TERM_KIND_FLOAT) return t->f;
    if (t->kind == TERM_KIND_INT) return (double)t->i;
    std_panicf("Std::Term.as_float: wrong term kind");
    return 0.0;
}

int64_t stone_term_as_pid(int64_t h) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_PID) std_panicf("Std::Term.as_pid: wrong term kind");
    return t->i;
}

int64_t stone_term_tuple_len(int64_t h) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_TUPLE) std_panicf("Std::Term.tuple_len: wrong term kind");
    return t->len;
}

int64_t stone_term_tuple_get(int64_t h, int64_t index) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_TUPLE) std_panicf("Std::Term.tuple_get: wrong term kind");
    if (index < 0 || index >= t->len) std_panicf("Std::Term.tuple_get: index out of bounds");
    return (int64_t)(intptr_t)t->items[index];
}

int64_t stone_term_list_len(int64_t h) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_LIST) std_panicf("Std::Term.list_len: wrong term kind");
    return t->len;
}

int64_t stone_term_list_get(int64_t h, int64_t index) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_LIST) std_panicf("Std::Term.list_get: wrong term kind");
    if (index < 0 || index >= t->len) std_panicf("Std::Term.list_get: index out of bounds");
    return (int64_t)(intptr_t)t->items[index];
}

int64_t stone_term_map_len(int64_t h) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_MAP) std_panicf("Std::Term.map_len: wrong term kind");
    return t->len;
}

int64_t stone_term_map_key(int64_t h, int64_t index) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_MAP) std_panicf("Std::Term.map_key: wrong term kind");
    if (index < 0 || index >= t->len) std_panicf("Std::Term.map_key: index out of bounds");
    return (int64_t)(intptr_t)t->keys[index];
}

int64_t stone_term_map_value(int64_t h, int64_t index) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_MAP) std_panicf("Std::Term.map_value: wrong term kind");
    if (index < 0 || index >= t->len) std_panicf("Std::Term.map_value: index out of bounds");
    return (int64_t)(intptr_t)t->items[index];
}

void *stone_term_map_get(int64_t h, int64_t key) {
    StoneTerm *t = term_handle(h);
    if (t->kind != TERM_KIND_MAP) std_panicf("Std::Term.map_get: wrong term kind");
    int64_t idx = 0;
    if (term_map_find(t, key, &idx)) {
        return stone_result_new(0, (int64_t)(intptr_t)t->items[idx]);
    }
    return stone_result_new(1, 0);
}

int8_t stone_term_equal(int64_t a, int64_t b) {
    return term_equal_node(term_handle(a), term_handle(b), 0) ? 1 : 0;
}

static StoneTerm *term_clone_node(StoneTerm *src, int depth) {
    if (src == NULL) return NULL;
    if (depth > 128) std_panicf("Std::Term: term nesting too deep");
    StoneTerm *out = term_node(src->kind);
    out->i = src->i;
    out->f = src->f;
    if (src->str != NULL) {
        out->str = stone_str_new(str_data(src->str), str_len(src->str));
    }
    if (src->len > 0) {
        term_ensure_cap(out, src->len);
        if (src->kind == TERM_KIND_MAP && src->keys != NULL) {
            for (int64_t i = 0; i < src->len; i++) {
                out->keys[i] = (void *)term_clone_node((StoneTerm *)src->keys[i], depth + 1);
            }
        }
        for (int64_t i = 0; i < src->len; i++) {
            out->items[i] = (void *)term_clone_node((StoneTerm *)src->items[i], depth + 1);
        }
        out->len = src->len;
    }
    return out;
}

void *stone_term_clone(void *handle) {
    StoneTerm *src = (StoneTerm *)(intptr_t)handle;
    return (void *)term_clone_node(src, 0);
}

typedef struct TermBuf {
    char *data;
    size_t len;
    size_t cap;
    int err;
} TermBuf;

static void term_buf_ensure(TermBuf *b, size_t need) {
    if (b->err || b->len + need <= b->cap) return;
    size_t cap = b->cap > 0 ? b->cap : 256;
    while (cap < b->len + need) cap *= 2;
    char *next = (char *)realloc(b->data, cap);
    if (next == NULL) {
        b->err = 1;
        return;
    }
    b->data = next;
    b->cap = cap;
}

static void term_buf_put(TermBuf *b, const void *data, size_t len) {
    term_buf_ensure(b, len);
    if (b->err) return;
    if (len > 0) memcpy(b->data + b->len, data, len);
    b->len += len;
}

static void term_buf_u8(TermBuf *b, uint8_t v) { term_buf_put(b, &v, 1); }

static void term_buf_i64(TermBuf *b, int64_t v) {
    uint64_t u = (uint64_t)v;
    uint8_t out[8];
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)((u >> (i * 8)) & 0xff);
    term_buf_put(b, out, 8);
}

static void term_encode_node(TermBuf *b, StoneTerm *t, int depth) {
    if (b->err) return;
    if (t == NULL) {
        b->err = 1;
        return;
    }
    if (depth > 128) {
        b->err = 1;
        return;
    }
    term_buf_u8(b, (uint8_t)t->kind);
    switch (t->kind) {
        case TERM_KIND_ATOM:
        case TERM_KIND_STRING:
        case TERM_KIND_BINARY: {
            const char *d = str_data(t->str);
            int64_t l = str_len(t->str);
            term_buf_i64(b, l);
            term_buf_put(b, d, (size_t)l);
            break;
        }
        case TERM_KIND_INT:
        case TERM_KIND_PID:
            term_buf_i64(b, t->i);
            break;
        case TERM_KIND_FLOAT: {
            uint64_t u = 0;
            memcpy(&u, &t->f, sizeof(u));
            term_buf_i64(b, (int64_t)u);
            break;
        }
        case TERM_KIND_TUPLE:
        case TERM_KIND_LIST: {
            term_buf_i64(b, t->len);
            for (int64_t i = 0; i < t->len; i++) {
                term_encode_node(b, (StoneTerm *)t->items[i], depth + 1);
            }
            break;
        }
        case TERM_KIND_MAP: {
            term_buf_i64(b, t->len);
            for (int64_t i = 0; i < t->len; i++) {
                term_encode_node(b, (StoneTerm *)t->keys[i], depth + 1);
                term_encode_node(b, (StoneTerm *)t->items[i], depth + 1);
            }
            break;
        }
        default:
            b->err = 1;
            break;
    }
}

void *stone_term_serialize(int64_t handle) {
    if (handle == 0) return stone_str_new("", 0);
    TermBuf b;
    memset(&b, 0, sizeof(b));
    term_encode_node(&b, term_handle(handle), 0);
    if (b.err) {
        free(b.data);
        return stone_str_new("", 0);
    }
    void *out = stone_str_new(b.data != NULL ? b.data : "", (int64_t)b.len);
    free(b.data);
    return out;
}

typedef struct TermReader {
    const unsigned char *p;
    const unsigned char *end;
} TermReader;

static int term_read_u8(TermReader *r, uint8_t *out) {
    if (r->p >= r->end) return 0;
    *out = *r->p++;
    return 1;
}

static int term_read_i64(TermReader *r, int64_t *out) {
    if ((size_t)(r->end - r->p) < 8) return 0;
    uint64_t u = 0;
    for (int i = 0; i < 8; i++) u |= ((uint64_t)r->p[i]) << (i * 8);
    r->p += 8;
    *out = (int64_t)u;
    return 1;
}

static int64_t term_decode_node(TermReader *r, int depth) {
    if (depth > 128) return 0;
    uint8_t kind = 0;
    if (!term_read_u8(r, &kind)) return 0;
    if (kind < TERM_KIND_ATOM || kind > TERM_KIND_MAP) return 0;
    if (kind == TERM_KIND_ATOM || kind == TERM_KIND_STRING || kind == TERM_KIND_BINARY) {
        int64_t len = 0;
        if (!term_read_i64(r, &len)) return 0;
        if (len < 0 || (uint64_t)len > (size_t)(r->end - r->p)) return 0;
        void *val = stone_str_new((const char *)r->p, len);
        r->p += (size_t)len;
        if (kind == TERM_KIND_ATOM) return stone_term_atom(val);
        if (kind == TERM_KIND_STRING) return stone_term_string(val);
        return stone_term_binary(val);
    }
    if (kind == TERM_KIND_INT) {
        int64_t v = 0;
        if (!term_read_i64(r, &v)) return 0;
        return stone_term_int(v);
    }
    if (kind == TERM_KIND_PID) {
        int64_t v = 0;
        if (!term_read_i64(r, &v)) return 0;
        return stone_term_pid(v);
    }
    if (kind == TERM_KIND_FLOAT) {
        int64_t u = 0;
        if (!term_read_i64(r, &u)) return 0;
        double v = 0;
        uint64_t bits = (uint64_t)u;
        memcpy(&v, &bits, sizeof(v));
        return stone_term_float(v);
    }
    if (kind == TERM_KIND_TUPLE || kind == TERM_KIND_LIST) {
        int64_t len = 0;
        if (!term_read_i64(r, &len)) return 0;
        if (len < 0 || (uint64_t)len > (size_t)(r->end - r->p)) return 0;
        int64_t t = kind == TERM_KIND_TUPLE ? stone_term_tuple_new() : stone_term_list_new();
        for (int64_t i = 0; i < len; i++) {
            int64_t item = term_decode_node(r, depth + 1);
            if (item == 0) return 0;
            if (kind == TERM_KIND_TUPLE) (void)stone_term_tuple_add(t, item);
            else (void)stone_term_list_add(t, item);
        }
        return t;
    }
    if (kind == TERM_KIND_MAP) {
        int64_t len = 0;
        if (!term_read_i64(r, &len)) return 0;
        if (len < 0 || (uint64_t)len > (size_t)(r->end - r->p)) return 0;
        int64_t t = stone_term_map_new();
        for (int64_t i = 0; i < len; i++) {
            int64_t k = term_decode_node(r, depth + 1);
            if (k == 0) return 0;
            int64_t v = term_decode_node(r, depth + 1);
            if (v == 0) return 0;
            (void)stone_term_map_put(t, k, v);
        }
        return t;
    }
    return 0;
}

int64_t stone_term_deserialize(void *bytes) {
    if (bytes == NULL) return 0;
    const unsigned char *data = (const unsigned char *)str_data(bytes);
    int64_t len = str_len(bytes);
    if (len <= 0) return 0;
    TermReader r;
    r.p = data;
    r.end = data + len;
    int64_t handle = term_decode_node(&r, 0);
    if (r.p != r.end) return 0;
    return handle;
}

/* ================================================================== */
/* SQLite                                                             */
/* ================================================================== */

#define SQLITE_RESULT_MAGIC 0x53514C52u

typedef struct SqliteResult {
    uint32_t magic;
    int rows;
    int cols;
    void **cells;      /* StoneString* or NULL for SQL NULL */
    unsigned char *nulls;
} SqliteResult;

static void *stone_sqlite_open_impl(void *path) {
    sqlite3 *db = NULL;
    const char *p = str_data(path);
    int rc = sqlite3_open_v2(p, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
    if (rc != SQLITE_OK) {
        const char *msg = db ? sqlite3_errmsg(db) : "cannot open database";
        void *err = stone_str_new(msg, (int64_t)strlen(msg));
        if (db) sqlite3_close(db);
        return res_err_str(err);
    }
    sqlite3_exec(db,
        "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA busy_timeout=5000;"
        "PRAGMA foreign_keys=ON; PRAGMA mmap_size=134217728;",
        NULL, NULL, NULL);
    return res_ok_int((int64_t)(intptr_t)db);
}

void stone_sqlite_close(int64_t db) {
    if (db != 0) sqlite3_close((sqlite3 *)(intptr_t)db);
}

static void *stone_sqlite_exec_impl(int64_t db, void *sql) {
    if (db == 0) return res_err_c("Std::Sqlite.exec: invalid database handle");
    char *errmsg = NULL;
    int rc = sqlite3_exec((sqlite3 *)(intptr_t)db, str_data(sql), NULL, NULL, &errmsg);
    if (rc != SQLITE_OK) {
        const char *msg = errmsg ? errmsg : sqlite3_errmsg((sqlite3 *)(intptr_t)db);
        void *err = stone_str_new(msg, (int64_t)strlen(msg));
        if (errmsg) sqlite3_free(errmsg);
        return res_err_str(err);
    }
    if (errmsg) sqlite3_free(errmsg);
    return res_ok_int((int64_t)sqlite3_changes((sqlite3 *)(intptr_t)db));
}

static void *stone_sqlite_query_impl(int64_t db, void *sql) {
    if (db == 0) return res_err_c("Std::Sqlite.query: invalid database handle");
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2((sqlite3 *)(intptr_t)db, str_data(sql), -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        const char *msg = sqlite3_errmsg((sqlite3 *)(intptr_t)db);
        return res_err_c(msg);
    }
    SqliteResult *res = (SqliteResult *)GC_MALLOC(sizeof(SqliteResult));
    if (res == NULL) std_panicf("Std::Sqlite.query: out of memory");
    res->magic = SQLITE_RESULT_MAGIC;
    res->cols = sqlite3_column_count(stmt);
    int cap = 16;
    int total = cap * (res->cols > 0 ? res->cols : 1);
    res->cells = (void **)GC_MALLOC(sizeof(void *) * (size_t)total);
    res->nulls = (unsigned char *)GC_MALLOC((size_t)total);
    if (res->cells == NULL || res->nulls == NULL) std_panicf("Std::Sqlite.query: out of memory");
    res->rows = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (res->rows >= cap) {
            int old_total = total;
            cap *= 2;
            total = cap * (res->cols > 0 ? res->cols : 1);
            void **newcells = GC_REALLOC(res->cells, sizeof(void *) * (size_t)total);
            unsigned char *newnulls = GC_REALLOC(res->nulls, (size_t)total);
            if (newcells == NULL || newnulls == NULL) std_panicf("Std::Sqlite.query: out of memory");
            res->cells = newcells;
            res->nulls = newnulls;
            memset(res->cells + old_total, 0, sizeof(void *) * (size_t)(total - old_total));
            memset(res->nulls + old_total, 0, (size_t)(total - old_total));
        }
        for (int c = 0; c < res->cols; c++) {
            int idx = res->rows * res->cols + c;
            if (sqlite3_column_type(stmt, c) == SQLITE_NULL) {
                res->nulls[idx] = 1;
                res->cells[idx] = NULL;
            } else {
                const unsigned char *txt = sqlite3_column_text(stmt, c);
                int n = sqlite3_column_bytes(stmt, c);
                res->cells[idx] = stone_str_new(txt ? (const char *)txt : "", n);
            }
        }
        res->rows++;
    }
    if (rc != SQLITE_DONE) {
        const char *msg = sqlite3_errmsg((sqlite3 *)(intptr_t)db);
        sqlite3_finalize(stmt);
        return res_err_c(msg);
    }
    sqlite3_finalize(stmt);
    return res_ok_int((int64_t)(intptr_t)res);
}

typedef struct { void *path; } StoneSqliteOpenArgs;
typedef struct { int64_t db; void *sql; } StoneSqliteExecArgs;

static int64_t sqlite_open_block(void *raw) {
    StoneSqliteOpenArgs *a = (StoneSqliteOpenArgs *)raw;
    return (int64_t)(intptr_t)stone_sqlite_open_impl(a->path);
}

void *stone_sqlite_open(void *path) {
    StoneSqliteOpenArgs a;
    a.path = path;
    return (void *)(intptr_t)stone_process_blocking_call(sqlite_open_block, &a);
}

static int64_t sqlite_exec_block(void *raw) {
    StoneSqliteExecArgs *a = (StoneSqliteExecArgs *)raw;
    int64_t db = a->db;
    if (db == g_app_db_handle && g_app_db_path[0] != '\0') {
        sqlite3 *thread_db = sqlite_app_thread_db();
        if (thread_db != NULL) db = (int64_t)(intptr_t)thread_db;
    }
    return (int64_t)(intptr_t)stone_sqlite_exec_impl(db, a->sql);
}

void *stone_sqlite_exec(int64_t db, void *sql) {
    StoneSqliteExecArgs a;
    a.db = db;
    a.sql = sql;
    return (void *)(intptr_t)stone_process_blocking_call(sqlite_exec_block, &a);
}

static int64_t sqlite_query_block(void *raw) {
    StoneSqliteExecArgs *a = (StoneSqliteExecArgs *)raw;
    int64_t db = a->db;
    if (db == g_app_db_handle && g_app_db_path[0] != '\0') {
        sqlite3 *thread_db = sqlite_app_thread_db();
        if (thread_db != NULL) db = (int64_t)(intptr_t)thread_db;
    }
    return (int64_t)(intptr_t)stone_sqlite_query_impl(db, a->sql);
}

void *stone_sqlite_query(int64_t db, void *sql) {
    StoneSqliteExecArgs a;
    a.db = db;
    a.sql = sql;
    return (void *)(intptr_t)stone_process_blocking_call(sqlite_query_block, &a);
}

static SqliteResult *sqlite_result(int64_t h) {
    SqliteResult *r = (SqliteResult *)(intptr_t)h;
    if (r == NULL || r->magic != SQLITE_RESULT_MAGIC) {
        std_panicf("Std::Sqlite: invalid result handle");
    }
    return r;
}

int64_t stone_sqlite_rows(int64_t result) {
    return sqlite_result(result)->rows;
}

int64_t stone_sqlite_cols(int64_t result) {
    return sqlite_result(result)->cols;
}

static int sqlite_cell_index(SqliteResult *r, int64_t row, int64_t col) {
    if (row < 0 || row >= r->rows || col < 0 || col >= r->cols) {
        std_panicf("Std::Sqlite: cell index out of bounds");
    }
    return (int)(row * r->cols + col);
}

void *stone_sqlite_get(int64_t result, int64_t row, int64_t col) {
    SqliteResult *r = sqlite_result(result);
    int idx = sqlite_cell_index(r, row, col);
    if (stone_arena_active()) stone_process_hold_gc(r);
    if (r->nulls[idx]) return stone_str_new("", 0);
    void *cell = r->cells[idx];
    if (cell != NULL && stone_arena_active()) stone_process_hold_gc(cell);
    return cell;
}

int64_t stone_sqlite_get_int(int64_t result, int64_t row, int64_t col) {
    SqliteResult *r = sqlite_result(result);
    int idx = sqlite_cell_index(r, row, col);
    if (r->nulls[idx]) return 0;
    const char *s = str_data(r->cells[idx]);
    char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (end == s) return 0;
    return (int64_t)v;
}

int8_t stone_sqlite_is_null(int64_t result, int64_t row, int64_t col) {
    SqliteResult *r = sqlite_result(result);
    int idx = sqlite_cell_index(r, row, col);
    return r->nulls[idx] ? 1 : 0;
}

void stone_sqlite_free_result(int64_t result) {
    SqliteResult *r = (SqliteResult *)(intptr_t)result;
    if (r != NULL && r->magic == SQLITE_RESULT_MAGIC) {
        r->magic = 0;
        GC_FREE(r);
    }
}

void *stone_sqlite_quote(void *s) {
    const char *in = str_data(s);
    size_t n = (size_t)str_len(s);
    char *out = (char *)malloc(n * 2 + 3);
    if (out == NULL) std_panicf("Std::Sqlite.quote: out of memory");
    size_t o = 0;
    out[o++] = '\'';
    for (size_t i = 0; i < n; i++) {
        if (in[i] == '\'') out[o++] = '\'';
        out[o++] = in[i];
    }
    out[o++] = '\'';
    void *res = stone_str_new(out, (int64_t)o);
    free(out);
    return res;
}

/* ================================================================== */
/* Redis (RESP2)                                                      */
/* ================================================================== */

static int redis_send_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int redis_send_command(int fd, int argc, const char **argv, const size_t *lens) {
    size_t cap = 64;
    for (int i = 0; i < argc; i++) cap += lens[i] + 32;
    char *buf = malloc(cap);
    if (buf == NULL) abort();
    size_t off = 0;
    off += (size_t)snprintf(buf + off, cap - off, "*%d\r\n", argc);
    for (int i = 0; i < argc; i++) {
        off += (size_t)snprintf(buf + off, cap - off, "$%zu\r\n", lens[i]);
        memcpy(buf + off, argv[i], lens[i]);
        off += lens[i];
        buf[off++] = '\r';
        buf[off++] = '\n';
    }
    int rc = redis_send_all(fd, buf, off);
    free(buf);
    return rc;
}

static int redis_read_byte(int fd, char *out) {
    for (;;) {
        ssize_t n = recv(fd, out, 1, 0);
        if (n == 1) return 0;
        if (n < 0 && errno == EINTR) continue;
        return -1;
    }
}

static int redis_read_line(int fd, char **out, size_t *outlen) {
    size_t cap = 64, len = 0;
    char *buf = malloc(cap);
    if (buf == NULL) abort();
    for (;;) {
        char c;
        if (redis_read_byte(fd, &c) != 0) {
            free(buf);
            return -1;
        }
        if (c == '\n') {
            if (len > 0 && buf[len - 1] == '\r') len--;
            buf[len] = '\0';
            *out = buf;
            *outlen = len;
            return 0;
        }
        if (len + 2 > cap) {
            cap *= 2;
            buf = realloc(buf, cap);
            if (buf == NULL) abort();
        }
        buf[len++] = c;
    }
}

typedef struct {
    int type; /* 0 string, 1 int, 2 nil, 3 error */
    void *str;
    int64_t ival;
} RedisReply;

static int redis_read_reply(int fd, RedisReply *r) {
    memset(r, 0, sizeof(*r));
    char prefix;
    if (redis_read_byte(fd, &prefix) != 0) return -1;
    if (prefix == '+') {
        char *line = NULL;
        size_t len = 0;
        if (redis_read_line(fd, &line, &len) != 0) return -1;
        r->type = 0;
        r->str = stone_str_new(line, (int64_t)len);
        free(line);
        return 0;
    }
    if (prefix == '-') {
        char *line = NULL;
        size_t len = 0;
        if (redis_read_line(fd, &line, &len) != 0) return -1;
        r->type = 3;
        r->str = stone_str_new(line, (int64_t)len);
        free(line);
        return 0;
    }
    if (prefix == ':') {
        char *line = NULL;
        size_t len = 0;
        if (redis_read_line(fd, &line, &len) != 0) return -1;
        r->type = 1;
        r->ival = strtoll(line, NULL, 10);
        free(line);
        return 0;
    }
    if (prefix == '$') {
        char *line = NULL;
        size_t len = 0;
        if (redis_read_line(fd, &line, &len) != 0) return -1;
        long long n = strtoll(line, NULL, 10);
        free(line);
        if (n < 0) {
            r->type = 2;
            return 0;
        }
        if (n > 64 * 1024 * 1024) return -1;
        char *buf = malloc((size_t)n + 1);
        if (buf == NULL) abort();
        size_t off = 0;
        while (off < (size_t)n) {
            ssize_t got = recv(fd, buf + off, (size_t)n - off, 0);
            if (got < 0) {
                if (errno == EINTR) continue;
                free(buf);
                return -1;
            }
            if (got == 0) {
                free(buf);
                return -1;
            }
            off += (size_t)got;
        }
        char crlf[2];
        if (redis_read_byte(fd, &crlf[0]) != 0 || redis_read_byte(fd, &crlf[1]) != 0) {
            free(buf);
            return -1;
        }
        r->type = 0;
        r->str = stone_str_new(buf, n);
        free(buf);
        return 0;
    }
    r->type = 3;
    r->str = stone_str_new("unsupported RESP reply (arrays are not supported)",
                          (int64_t)strlen("unsupported RESP reply (arrays are not supported)"));
    return 0;
}

static void *redis_result_from_reply(int fd) {
    RedisReply r;
    if (redis_read_reply(fd, &r) != 0) return res_err_c("Std::Redis: incomplete or invalid reply");
    if (r.type == 3) return res_err_str(r.str);
    if (r.type == 1) return res_ok_int(r.ival);
    if (r.type == 2) return res_ok_str(stone_str_new("", 0));
    return res_ok_str(r.str);
}

static void *stone_redis_connect_impl(void *host, int64_t port) {
    if (port <= 0 || port > 65535) return res_err_c("Std::Redis.connect: invalid port");
    signal(SIGPIPE, SIG_IGN);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char portbuf[16];
    snprintf(portbuf, sizeof(portbuf), "%" PRId64, port);
    struct addrinfo *ai = NULL;
    int rc = getaddrinfo(str_data(host), portbuf, &hints, &ai);
    if (rc != 0) return res_err_c(gai_strerror(rc));
    int fd = -1;
    for (struct addrinfo *p = ai; p != NULL; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(ai);
    if (fd < 0) return res_err_c("Std::Redis.connect: connection failed");
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return res_ok_int((int64_t)fd);
}

static void *stone_redis_connect_impl(void *host, int64_t port);
static void *stone_redis_cmd_impl(int64_t conn, void *command);
static void *stone_redis_get_impl(int64_t conn, void *key);
static void *stone_redis_set_impl(int64_t conn, void *key, void *value);
static void *stone_redis_del_impl(int64_t conn, void *key);

typedef struct RedisConnectJob {
    void *host;
    int64_t port;
} RedisConnectJob;

static int64_t redis_connect_block(void *arg) {
    RedisConnectJob *job = (RedisConnectJob *)arg;
    return (int64_t)(intptr_t)stone_redis_connect_impl(job->host, job->port);
}

void *stone_redis_connect(void *host, int64_t port) {
    RedisConnectJob job;
    job.host = host;
    job.port = port;
    return (void *)(intptr_t)stone_process_blocking_call(redis_connect_block, &job);
}

typedef struct RedisCmdJob {
    int64_t conn;
    void *command;
} RedisCmdJob;

static int64_t redis_cmd_block(void *arg) {
    RedisCmdJob *job = (RedisCmdJob *)arg;
    return (int64_t)(intptr_t)stone_redis_cmd_impl(job->conn, job->command);
}

void *stone_redis_cmd(int64_t conn, void *command) {
    RedisCmdJob job;
    job.conn = conn;
    job.command = command;
    return (void *)(intptr_t)stone_process_blocking_call(redis_cmd_block, &job);
}

typedef struct RedisKeyJob {
    int64_t conn;
    void *key;
} RedisKeyJob;

static int64_t redis_get_block(void *arg) {
    RedisKeyJob *job = (RedisKeyJob *)arg;
    return (int64_t)(intptr_t)stone_redis_get_impl(job->conn, job->key);
}

void *stone_redis_get(int64_t conn, void *key) {
    RedisKeyJob job;
    job.conn = conn;
    job.key = key;
    return (void *)(intptr_t)stone_process_blocking_call(redis_get_block, &job);
}

typedef struct RedisSetJob {
    int64_t conn;
    void *key;
    void *value;
} RedisSetJob;

static int64_t redis_set_block(void *arg) {
    RedisSetJob *job = (RedisSetJob *)arg;
    return (int64_t)(intptr_t)stone_redis_set_impl(job->conn, job->key, job->value);
}

void *stone_redis_set(int64_t conn, void *key, void *value) {
    RedisSetJob job;
    job.conn = conn;
    job.key = key;
    job.value = value;
    return (void *)(intptr_t)stone_process_blocking_call(redis_set_block, &job);
}

static int64_t redis_del_block(void *arg) {
    RedisKeyJob *job = (RedisKeyJob *)arg;
    return (int64_t)(intptr_t)stone_redis_del_impl(job->conn, job->key);
}

void *stone_redis_del(int64_t conn, void *key) {
    RedisKeyJob job;
    job.conn = conn;
    job.key = key;
    return (void *)(intptr_t)stone_process_blocking_call(redis_del_block, &job);
}

void stone_redis_close(int64_t conn) {
    if (conn > 0) close((int)conn);
}

static void *stone_redis_cmd_impl(int64_t conn, void *command) {
    if (conn <= 0) return res_err_c("Std::Redis: invalid connection");
    const char *cmd = str_data(command);
    int64_t len = str_len(command);
    const char *argv[128];
    size_t lens[128];
    int argc = 0;
    int64_t i = 0;
    while (i < len) {
        while (i < len && cmd[i] == ' ') i++;
        if (i >= len) break;
        if (argc >= 128) return res_err_c("Std::Redis.cmd: too many arguments");
        int64_t start = i;
        while (i < len && cmd[i] != ' ') i++;
        argv[argc] = cmd + start;
        lens[argc] = (size_t)(i - start);
        argc++;
    }
    if (argc == 0) return res_err_c("Std::Redis.cmd: empty command");
    if (redis_send_command((int)conn, argc, argv, lens) != 0) {
        return res_err_c("Std::Redis.cmd: write failed");
    }
    return redis_result_from_reply((int)conn);
}

static void *stone_redis_get_impl(int64_t conn, void *key) {
    if (conn <= 0) return res_err_c("Std::Redis: invalid connection");
    const char *argv[2] = { "GET", str_data(key) };
    size_t lens[2] = { 3, (size_t)str_len(key) };
    if (redis_send_command((int)conn, 2, argv, lens) != 0) return res_err_c("Std::Redis.get: write failed");
    RedisReply r;
    if (redis_read_reply((int)conn, &r) != 0) return res_err_c("Std::Redis.get: read failed");
    if (r.type == 3) return res_err_str(r.str);
    if (r.type == 2) return res_ok_str(stone_str_new("", 0));
    if (r.type == 1) return res_ok_str(stone_str_new("", 0));
    return res_ok_str(r.str);
}

static void *stone_redis_set_impl(int64_t conn, void *key, void *value) {
    if (conn <= 0) return res_err_c("Std::Redis: invalid connection");
    const char *argv[3] = { "SET", str_data(key), str_data(value) };
    size_t lens[3] = { 3, (size_t)str_len(key), (size_t)str_len(value) };
    if (redis_send_command((int)conn, 3, argv, lens) != 0) return res_err_c("Std::Redis.set: write failed");
    RedisReply r;
    if (redis_read_reply((int)conn, &r) != 0) return res_err_c("Std::Redis.set: read failed");
    if (r.type == 3) return res_err_str(r.str);
    if (r.type == 0) return res_ok_str(r.str);
    return res_ok_str(stone_str_new("OK", 2));
}

static void *stone_redis_del_impl(int64_t conn, void *key) {
    if (conn <= 0) return res_err_c("Std::Redis: invalid connection");
    const char *argv[2] = { "DEL", str_data(key) };
    size_t lens[2] = { 3, (size_t)str_len(key) };
    if (redis_send_command((int)conn, 2, argv, lens) != 0) return res_err_c("Std::Redis.del: write failed");
    RedisReply r;
    if (redis_read_reply((int)conn, &r) != 0) return res_err_c("Std::Redis.del: read failed");
    if (r.type == 3) return res_err_str(r.str);
    if (r.type == 1) return res_ok_int(r.ival);
    return res_ok_int(0);
}

/* ================================================================== */
/* HTTP server (nonblocking epoll, keep-alive, static routes)         */
/* ================================================================== */

#define HTTP_MAGIC 0x54415348u
#define HTTP_RBUF_SIZE 8192
#define HTTP_MAX_BODY (64 * 1024 * 1024)

typedef void (*HttpCtxHandlerFn)(void *ctx);

typedef struct HttpAsyncJob HttpAsyncJob;
typedef struct HttpWorkerShared HttpWorkerShared;

typedef struct StoneStrView {
    int64_t len;
    const char *data;
} StoneStrView;

typedef struct HttpConn {
    int fd;
    char *rbuf;
    size_t rcap;
    char small_resp[1024];
    size_t rlen;
    const char *resp;
    size_t resp_len;
    size_t resp_off;
    int keep_alive;
    int want_write;
    char *owned_resp;
    char *owned_body;
    size_t owned_body_len;
    const char *resp_body;
    size_t resp_body_len;
    size_t resp_body_off;
    char peer_ip[64];
    int streaming_mode;
    void *stream_proc;
    char *stream_content_type;
    char *stream_headers;
    char *stream_ws_accept;
    int http2;
    void *h2;
    HttpAsyncJob *async_job;
    int async_pending;
    int closing;
    int h2_pending_count;
    struct HttpConn *next;
} HttpConn;

typedef struct HttpServer {
    uint32_t magic;
    int listen_fd;
    void *empty_str;
    void *default_content_type;
    HttpCtxHandlerFn ctx_handler;
    int http2_enabled;
    char *page_cache_prefix;
} HttpServer;

typedef struct HttpWorker {
    HttpServer *server;
    int epfd;
    HttpConn *conns;
    HttpWorkerShared *shared;
    int wake_token;
} HttpWorker;

static HttpServer *http_server(int64_t handle) {
    HttpServer *s = (HttpServer *)(intptr_t)handle;
    if (s == NULL || s->magic != HTTP_MAGIC) std_panicf("Std::Http: invalid server handle");
    return s;
}

static const char *http_reason(int status) {
    switch (status) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 303: return "See Other";
        case 307: return "Temporary Redirect";
        case 308: return "Permanent Redirect";
        case 400: return "Bad Request";
        case 409: return "Conflict";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 422: return "Unprocessable Entity";
        case 500: return "Internal Server Error";
        default: return "OK";
    }
}

#define HTTP_MAX_RESPONSE_HEADER ((size_t)256 * 1024)

typedef struct HttpHeaderBuf {
    char *data;
    size_t len;
    size_t cap;
    int failed;
} HttpHeaderBuf;

static int http_hb_reserve(HttpHeaderBuf *b, size_t extra) {
    if (b->failed) return 0;
    if (extra > HTTP_MAX_RESPONSE_HEADER || b->len > HTTP_MAX_RESPONSE_HEADER - extra) {
        b->failed = 1;
        return 0;
    }
    size_t need = b->len + extra;
    if (need <= b->cap) return 1;
    size_t cap = b->cap != 0 ? b->cap : 512;
    while (cap < need) {
        if (cap > HTTP_MAX_RESPONSE_HEADER / 2) {
            cap = HTTP_MAX_RESPONSE_HEADER;
            break;
        }
        cap *= 2;
    }
    if (cap < need) cap = need;
    char *nd = (char *)realloc(b->data, cap);
    if (nd == NULL) {
        b->failed = 1;
        return 0;
    }
    b->data = nd;
    b->cap = cap;
    return 1;
}

static void http_hb_append(HttpHeaderBuf *b, const char *s, size_t n) {
    if (s == NULL || n == 0) return;
    if (!http_hb_reserve(b, n)) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static void http_hb_append_i64(HttpHeaderBuf *b, int64_t value) {
    char tmp[24];
    size_t n = 0;
    uint64_t v;
    if (value < 0) {
        tmp[n++] = '-';
        v = (uint64_t)(-(value + 1)) + 1;
    } else {
        v = (uint64_t)value;
    }
    char digits[24];
    size_t dn = 0;
    do {
        digits[dn++] = (char)('0' + (v % 10));
        v /= 10;
    } while (v != 0);
    while (dn > 0) tmp[n++] = digits[--dn];
    http_hb_append(b, tmp, n);
}

/* Matches a decoded URL-path prefix without allocating. Used to keep the
 * /uploads sandbox CSP and /admin no-store cache rule consistent with static
 * path decoding (including percent-encoded characters). */
static int http_path_decoded_prefix(const char *path, const char *prefix) {
    if (path == NULL || prefix == NULL) return 0;
    size_t qi = 0;
    for (size_t pi = 0; prefix[pi] != '\0'; pi++) {
        unsigned char c = (unsigned char)path[qi];
        if (c == '\0') return 0;
        if (c == '%' && path[qi + 1] != '\0' && path[qi + 2] != '\0') {
            int hi = hexval((unsigned char)path[qi + 1]);
            int lo = hexval((unsigned char)path[qi + 2]);
            if (hi >= 0 && lo >= 0) {
                c = (unsigned char)((hi << 4) | lo);
                qi += 3;
            } else {
                qi++;
            }
        } else {
            qi++;
        }
        if ((unsigned char)prefix[pi] != c) return 0;
    }
    return 1;
}

static void http_prepare_minimal_error(HttpConn *c) {
    if (c->owned_resp != NULL) {
        free(c->owned_resp);
        c->owned_resp = NULL;
    }
    if (c->owned_body != NULL) {
        free(c->owned_body);
        c->owned_body = NULL;
        c->owned_body_len = 0;
    }
    c->resp = NULL;
    c->resp_len = 0;
    c->resp_off = 0;
    c->resp_body = NULL;
    c->resp_body_len = 0;
    c->resp_body_off = 0;
    static const char fallback[] =
        "HTTP/1.1 500 Internal Server Error\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Length: 21\r\n"
        "Connection: keep-alive\r\n\r\n"
        "Internal Server Error";
    size_t len = sizeof(fallback) - 1;
    memcpy(c->small_resp, fallback, len);
    c->resp = c->small_resp;
    c->resp_len = len;
}

static void http_prepare_response(HttpConn *c, int status, void *content_type, void *body,
                                   void *extra_headers, const char *req_path) {
    const char *ct = str_data(content_type);
    size_t ctlen = (size_t)str_len(content_type);
    const char *bd = str_data(body);
    size_t bdlen = (size_t)str_len(body);
    const char *eh = str_data(extra_headers);
    size_t ehlen = (size_t)str_len(extra_headers);
    HttpHeaderBuf hb;
    memset(&hb, 0, sizeof(hb));
    http_hb_append(&hb, "HTTP/1.1 ", 9);
    http_hb_append_i64(&hb, status);
    http_hb_append(&hb, " ", 1);
    const char *reason = http_reason(status);
    http_hb_append(&hb, reason, strlen(reason));
    http_hb_append(&hb, "\r\nContent-Type: ", 16);
    http_hb_append(&hb, ct, ctlen);
    http_hb_append(&hb, "\r\nContent-Length: ", 18);
    http_hb_append_i64(&hb, (int64_t)bdlen);
    static const char sec_headers[] =
        "\r\nX-Content-Type-Options: nosniff\r\n"
        "X-Frame-Options: SAMEORIGIN\r\n"
        "Referrer-Policy: strict-origin-when-cross-origin\r\n";
    http_hb_append(&hb, sec_headers, sizeof(sec_headers) - 1);
    /* CSP is configured by the application (Mountain::CSP). */
    if (req_path != NULL) {
        if (http_path_decoded_prefix(req_path, "/uploads/")) {
            static const char sb[] = "Content-Security-Policy: sandbox\r\n";
            http_hb_append(&hb, sb, sizeof(sb) - 1);
        }
        if (http_path_decoded_prefix(req_path, "/admin")) {
            static const char cc[] = "Cache-Control: private, no-store\r\n";
            http_hb_append(&hb, cc, sizeof(cc) - 1);
        }
    }
    if (ehlen > 0) {
        http_hb_append(&hb, eh, ehlen);
        if (ehlen < 2 || eh[ehlen - 2] != '\r' || eh[ehlen - 1] != '\n') {
            http_hb_append(&hb, "\r\n", 2);
        }
    }
    http_hb_append(&hb, "Connection: keep-alive\r\n\r\n", 26);
    if (hb.failed || hb.data == NULL || bdlen > SIZE_MAX - hb.len) {
        free(hb.data);
        http_prepare_minimal_error(c);
        return;
    }
    size_t hlen = hb.len;
    if (c->owned_resp != NULL) {
        free(c->owned_resp);
        c->owned_resp = NULL;
    }
    if (c->owned_body != NULL) {
        free(c->owned_body);
        c->owned_body = NULL;
        c->owned_body_len = 0;
    }
    c->resp_off = 0;
    c->resp_body = NULL;
    c->resp_body_len = 0;
    c->resp_body_off = 0;
    size_t total = hlen + bdlen;
    if (total <= sizeof(c->small_resp)) {
        memcpy(c->small_resp, hb.data, hlen);
        if (bdlen > 0) memcpy(c->small_resp + hlen, bd, bdlen);
        c->resp = c->small_resp;
        c->resp_len = total;
        free(hb.data);
        return;
    }
    if (hlen <= sizeof(c->small_resp)) {
        memcpy(c->small_resp, hb.data, hlen);
        c->resp = c->small_resp;
    } else {
        char *out = (char *)malloc(hlen);
        if (out == NULL) {
            free(hb.data);
            http_prepare_minimal_error(c);
            return;
        }
        memcpy(out, hb.data, hlen);
        c->owned_resp = out;
        c->resp = out;
    }
    free(hb.data);
    c->resp_len = hlen;
    c->resp_body = bd;
    c->resp_body_len = bdlen;
}

static void http_copy_pending_body(HttpConn *c) {
    if (c->resp_body == NULL) return;
    size_t rem_h = c->resp_len > c->resp_off ? c->resp_len - c->resp_off : 0;
    size_t rem_b = c->resp_body_len > c->resp_body_off ? c->resp_body_len - c->resp_body_off : 0;
    if (rem_b > 0) {
        char *buf = (char *)malloc(rem_h + rem_b);
        if (buf == NULL) abort();
        if (rem_h > 0) memcpy(buf, c->resp + c->resp_off, rem_h);
        memcpy(buf + rem_h, c->resp_body + c->resp_body_off, rem_b);
        if (c->owned_resp != NULL) free(c->owned_resp);
        c->owned_resp = buf;
        c->resp = buf;
        c->resp_len = rem_h + rem_b;
        c->resp_off = 0;
    }
    if (c->owned_body != NULL) {
        free(c->owned_body);
        c->owned_body = NULL;
        c->owned_body_len = 0;
    }
    c->resp_body = NULL;
    c->resp_body_len = 0;
    c->resp_body_off = 0;
}

/* Attempts an immediate non-blocking write while a stone response body is
 * still rooted in the handler frame. Complete writes avoid both copying and
 * an event-loop round trip; partial writes fall back to an owned buffer.
 * Returns 1 when fully sent, 0 when pending (with owned buffer), -1 on error. */
static int http_try_send(HttpWorker *w, HttpConn *c) {
    while (c->resp_off < c->resp_len || c->resp_body_off < c->resp_body_len) {
        struct iovec iov[2];
        int cnt = 0;
        if (c->resp_off < c->resp_len) {
            iov[cnt].iov_base = (void *)(c->resp + c->resp_off);
            iov[cnt].iov_len = c->resp_len - c->resp_off;
            cnt++;
        }
        if (c->resp_body != NULL && c->resp_body_off < c->resp_body_len) {
            iov[cnt].iov_base = (void *)(c->resp_body + c->resp_body_off);
            iov[cnt].iov_len = c->resp_body_len - c->resp_body_off;
            cnt++;
        }
        if (cnt == 0) break;
        ssize_t n = writev(c->fd, iov, cnt);
        if (n > 0) {
            size_t rem = (size_t)n;
            if (c->resp_off < c->resp_len && rem > 0) {
                size_t take = c->resp_len - c->resp_off;
                if (take > rem) take = rem;
                c->resp_off += take;
                rem -= take;
            }
            if (rem > 0 && c->resp_body != NULL && c->resp_body_off < c->resp_body_len) {
                size_t take = c->resp_body_len - c->resp_body_off;
                if (take > rem) take = rem;
                c->resp_body_off += take;
            }
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            http_copy_pending_body(c);
            if (!c->want_write) {
                c->want_write = 1;
                struct epoll_event ev;
                memset(&ev, 0, sizeof(ev));
                ev.events = EPOLLOUT;
                ev.data.ptr = c;
                epoll_ctl(w->epfd, EPOLL_CTL_MOD, c->fd, &ev);
            }
            return 0;
        }
        return -1;
    }
    c->resp_body = NULL;
    c->resp_body_len = 0;
    c->resp_body_off = 0;
    return 1;
}

static int http_bind_listener(const char *label, const char *hostname, int64_t port) {
    if (port <= 0 || port > 65535) std_panicf("Std::Http.%s: invalid port", label);
    signal(SIGPIPE, SIG_IGN);
    char portbuf[16];
    snprintf(portbuf, sizeof(portbuf), "%" PRId64, port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo *ai = NULL;
    int rc = getaddrinfo(hostname[0] ? hostname : NULL, portbuf, &hints, &ai);
    if (rc != 0) std_panicf("Std::Http.%s: %s", label, gai_strerror(rc));
    int fd = -1;
    for (struct addrinfo *p = ai; p != NULL; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, p->ai_protocol);
        if (fd < 0) continue;
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
        setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
        if (bind(fd, p->ai_addr, p->ai_addrlen) == 0 && listen(fd, 4096) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(ai);
    if (fd < 0) std_panicf("Std::Http.%s: cannot bind %s:%" PRId64 ": %s",
                           label, hostname, port, strerror(errno));
    return fd;
}

static HttpServer *http_server_alloc(void) {
    HttpServer *s = (HttpServer *)calloc(1, sizeof(HttpServer));
    if (s == NULL) abort();
    s->magic = HTTP_MAGIC;
    s->listen_fd = -1;
    s->empty_str = stone_str_new("", 0);
    s->default_content_type = stone_str_new("text/plain", 10);
    GC_add_roots(&s->empty_str, &s->default_content_type + 1);
    return s;
}

int64_t stone_http_server_with_handler(void *handler) {
    HttpServer *s = http_server_alloc();
    union { void *obj; HttpCtxHandlerFn fn; } hf;
    hf.obj = handler;
    s->ctx_handler = hf.fn;
    return (int64_t)(intptr_t)s;
}

void *stone_http_bind_tcp(int64_t server, int64_t port) {
    HttpServer *s = http_server(server);
    if (s->listen_fd >= 0) std_panicf("Std::Http::Server#bind_tcp: already bound");
    s->listen_fd = http_bind_listener("bind_tcp", "127.0.0.1", port);
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "127.0.0.1:%" PRId64, port);
    if (n < 0) n = 0;
    return stone_str_new(buf, n);
}

void stone_http_enable_http2(int64_t server, int8_t enabled) {
    HttpServer *s = http_server(server);
    s->http2_enabled = enabled ? 1 : 0;
}

void stone_http_enable_page_cache(int64_t server, void *prefix) {
    HttpServer *s = http_server(server);
    free(s->page_cache_prefix);
    const char *p = str_data(prefix);
    s->page_cache_prefix = strdup(p != NULL ? p : "");
    if (s->page_cache_prefix == NULL) s->page_cache_prefix = strdup("");
}

typedef struct StoneHttpCtxData {
    void *request;
    void *response;
    void *conn;
} StoneHttpCtxData;

typedef struct HttpStream {
    uint32_t magic;
    int fd;
    int chunked;
    int ws;
    int closed;
} HttpStream;

#define HTTP_STREAM_MAGIC 0x48535431u

static HttpStream *http_stream(int64_t handle) {
    HttpStream *s = (HttpStream *)(intptr_t)handle;
    if (s == NULL || s->magic != HTTP_STREAM_MAGIC) return NULL;
    return s;
}

static int http_fd_write_all(int fd, const void *data, size_t len, int *closed) {
    const char *p = (const char *)data;
    size_t off = 0;
    while (off < len) {
        if (closed != NULL && *closed) return -1;
        ssize_t n = write(fd, p + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (stone_process_await_fd(fd, POLLOUT, 30000) <= 0) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

static int http_stream_raw_write(HttpStream *s, const void *data, size_t len) {
    if (s == NULL || s->closed) return -1;
    if (http_fd_write_all(s->fd, data, len, &s->closed) != 0) {
        s->closed = 1;
        return -1;
    }
    return 0;
}

int8_t stone_http_stream_write(int64_t handle, void *data) {
    HttpStream *s = http_stream(handle);
    if (s == NULL || s->closed) return 0;
    const char *d = str_data(data);
    size_t n = (size_t)str_len(data);
    if (n == 0) return 1;
    if (s->ws) {
        /* WebSocket streams use framed writes through ws_send_* helpers. */
        return 0;
    }
    if (s->chunked) {
        char head[40];
        int hl = snprintf(head, sizeof(head), "%zx\r\n", n);
        if (hl < 0) return 0;
        if (http_stream_raw_write(s, head, (size_t)hl) != 0) return 0;
        if (http_stream_raw_write(s, d, n) != 0) return 0;
        return http_stream_raw_write(s, "\r\n", 2) == 0 ? 1 : 0;
    }
    return http_stream_raw_write(s, d, n) == 0 ? 1 : 0;
}

int8_t stone_http_stream_close(int64_t handle) {
    HttpStream *s = http_stream(handle);
    if (s == NULL) return 0;
    if (!s->closed) {
        if (s->ws) {
            unsigned char frame[4] = { 0x88, 0x00, 0, 0 };
            http_stream_raw_write(s, frame, 2);
        } else if (s->chunked) {
            http_stream_raw_write(s, "0\r\n\r\n", 5);
        }
        s->closed = 1;
        close(s->fd);
        s->fd = -1;
    }
    return 1;
}

int8_t stone_http_stream_closed(int64_t handle) {
    HttpStream *s = http_stream(handle);
    if (s == NULL) return 1;
    return s->closed ? 1 : 0;
}

static int http_sha1_accept_key(const char *client_key, char *out, size_t cap) {
    static const char *guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    size_t klen = strlen(client_key);
    size_t total = klen + strlen(guid);
    char *buf = (char *)malloc(total);
    if (buf == NULL) return 0;
    memcpy(buf, client_key, klen);
    memcpy(buf + klen, guid, strlen(guid));
    uint8_t digest[20];
    StoneSha1 sha;
    stone_sha1_init(&sha);
    stone_sha1_update(&sha, (const uint8_t *)buf, total);
    stone_sha1_final(&sha, digest);
    free(buf);
    void *b64 = stone_base64_encode(stone_str_new((const char *)digest, 20));
    const char *text = str_data(b64);
    size_t n = strlen(text);
    if (n + 1 > cap) return 0;
    memcpy(out, text, n + 1);
    return 1;
}

static int http_find_header(const char *headers, size_t hlen, const char *name,
                            char *out, size_t cap) {
    size_t nlen = strlen(name);
    size_t pos = 0;
    while (pos < hlen) {
        size_t end = pos;
        while (end + 1 < hlen && !(headers[end] == '\r' && headers[end + 1] == '\n')) end++;
        size_t len = end - pos;
        if (len >= nlen + 1 && strncasecmp(headers + pos, name, nlen) == 0 &&
            headers[pos + nlen] == ':') {
            size_t i = nlen + 1;
            while (i < len && (headers[pos + i] == ' ' || headers[pos + i] == '\t')) i++;
            size_t vlen = len - i;
            while (vlen > 0 && (headers[pos + i + vlen - 1] == ' ' || headers[pos + i + vlen - 1] == '\t')) vlen--;
            if (vlen >= cap) vlen = cap - 1;
            memcpy(out, headers + pos + i, vlen);
            out[vlen] = '\0';
            return 1;
        }
        pos = end + 2;
    }
    if (cap > 0) out[0] = '\0';
    return 0;
}

int8_t stone_http_stream_start(void *ctx_raw, void *proc, void *content_type, void *headers) {
    StoneHttpCtxData *ctx = (StoneHttpCtxData *)ctx_raw;
    if (ctx == NULL || ctx->conn == NULL || proc == NULL) return 0;
    HttpConn *c = (HttpConn *)ctx->conn;
    if (c->streaming_mode != 0) return 0;
    c->streaming_mode = 1;
    c->stream_proc = proc;
    c->stream_content_type = strdup(str_data(content_type));
    c->stream_headers = strdup(str_data(headers));
    if (c->stream_content_type == NULL || c->stream_headers == NULL) return 0;
    return 1;
}

int8_t stone_http_websocket_start(void *ctx_raw, void *proc) {
    StoneHttpCtxData *ctx = (StoneHttpCtxData *)ctx_raw;
    if (ctx == NULL || ctx->conn == NULL || proc == NULL) return 0;
    HttpConn *c = (HttpConn *)ctx->conn;
    if (c->streaming_mode != 0) return 0;
    char key[512];
    if (!http_find_header(c->rbuf, c->rlen, "sec-websocket-key", key, sizeof(key)) || key[0] == '\0') {
        return 0;
    }
    char accept[256];
    if (!http_sha1_accept_key(key, accept, sizeof(accept))) return 0;
    c->streaming_mode = 2;
    c->stream_proc = proc;
    c->stream_ws_accept = strdup(accept);
    if (c->stream_ws_accept == NULL) return 0;
    return 1;
}

typedef struct HttpStreamIsolatedCall {
    void *proc;
    int64_t stream;
    HttpStream *stream_obj;
    void *detached_arena;
    void *detached_owned;
} HttpStreamIsolatedCall;

static void http_stream_isolated_thunk(void *env) {
    HttpStreamIsolatedCall *call = (HttpStreamIsolatedCall *)env;
    if (call != NULL && call->proc != NULL) stone_proc_call_int(call->proc, call->stream);
}

static void http_stream_cleanup(void *arg, int failed) {
    (void)failed;
    HttpStreamIsolatedCall *call = (HttpStreamIsolatedCall *)arg;
    if (call == NULL) return;
    if (call->stream_obj != NULL) {
        if (!call->stream_obj->closed) {
            stone_http_stream_close((int64_t)(intptr_t)call->stream_obj);
        }
        free(call->stream_obj);
        call->stream_obj = NULL;
    }
    if (call->detached_owned != NULL) {
        stone_owned_free_list(call->detached_owned);
        call->detached_owned = NULL;
    }
    if (call->detached_arena != NULL) {
        stone_arena_free_detached(call->detached_arena);
        call->detached_arena = NULL;
    }
}

static int http_spawn_stream(HttpConn *c, void *detached_arena, void *detached_owned) {
    HttpStream *s = (HttpStream *)calloc(1, sizeof(HttpStream));
    if (s == NULL) {
        stone_owned_free_list(detached_owned);
        stone_arena_free_detached(detached_arena);
        return 0;
    }
    s->magic = HTTP_STREAM_MAGIC;
    s->fd = c->fd;
    s->chunked = c->streaming_mode == 1 ? 1 : 0;
    s->ws = c->streaming_mode == 2 ? 1 : 0;
    s->closed = 0;
    if (c->streaming_mode == 2) {
        char head[1024];
        int n = snprintf(head, sizeof(head),
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",
            c->stream_ws_accept != NULL ? c->stream_ws_accept : "");
        if (n > 0) http_stream_raw_write(s, head, (size_t)n);
    } else {
        char head[4096];
        int n = snprintf(head, sizeof(head),
            "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n%s\r\n",
            c->stream_content_type != NULL ? c->stream_content_type : "text/event-stream",
            c->stream_headers != NULL ? c->stream_headers : "");
        if (n > 0) http_stream_raw_write(s, head, (size_t)n);
    }
    HttpStreamIsolatedCall *call = (HttpStreamIsolatedCall *)GC_MALLOC(sizeof(HttpStreamIsolatedCall));
    if (call == NULL) {
        stone_http_stream_close((int64_t)(intptr_t)s);
        free(s);
        stone_owned_free_list(detached_owned);
        stone_arena_free_detached(detached_arena);
        return 0;
    }
    call->proc = c->stream_proc;
    call->stream = (int64_t)(intptr_t)s;
    call->stream_obj = s;
    call->detached_arena = detached_arena;
    call->detached_owned = detached_owned;
    c->stream_proc = NULL;
    void *wrapped = stone_proc_new((void *)http_stream_isolated_thunk, call);
    if (wrapped == NULL) {
        http_stream_cleanup(call, 1);
        c->fd = -1;
        return 0;
    }
    int64_t pid = stone_process_spawn_cleanup_raw(wrapped, http_stream_cleanup, call);
    if (pid == 0) {
        c->fd = -1;
        return 0;
    }
    free(c->stream_content_type);
    free(c->stream_headers);
    free(c->stream_ws_accept);
    c->stream_content_type = NULL;
    c->stream_headers = NULL;
    c->stream_ws_accept = NULL;
    return 1;
}

static int http_ws_read_exact(HttpStream *s, unsigned char *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        if (s->closed) return 0;
        int pr = stone_process_await_fd(s->fd, POLLIN, 30000);
        if (pr == 0) continue;
        if (pr < 0) {
            s->closed = 1;
            return 0;
        }
        ssize_t got = read(s->fd, buf + off, n - off);
        if (got > 0) {
            off += (size_t)got;
            continue;
        }
        if (got < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        s->closed = 1;
        return 0;
    }
    return 1;
}

static int http_ws_send_frame(HttpStream *s, unsigned char opcode, const void *data, size_t len) {
    if (s == NULL || s->closed || !s->ws) return 0;
    unsigned char head[10];
    size_t hlen = 0;
    head[hlen++] = (unsigned char)(0x80 | opcode);
    if (len < 126) {
        head[hlen++] = (unsigned char)len;
    } else if (len <= 0xffff) {
        head[hlen++] = 126;
        head[hlen++] = (unsigned char)(len >> 8);
        head[hlen++] = (unsigned char)(len & 0xff);
    } else {
        head[hlen++] = 127;
        for (int i = 7; i >= 0; i--) head[hlen++] = (unsigned char)(((uint64_t)len) >> (i * 8));
    }
    if (http_stream_raw_write(s, head, hlen) != 0) return 0;
    if (len > 0 && http_stream_raw_write(s, data, len) != 0) return 0;
    return 1;
}

int8_t stone_http_ws_send_text(int64_t handle, void *data) {
    HttpStream *s = http_stream(handle);
    if (s == NULL) return 0;
    return http_ws_send_frame(s, 0x1, str_data(data), (size_t)str_len(data)) ? 1 : 0;
}

int8_t stone_http_ws_send_binary(int64_t handle, void *data) {
    HttpStream *s = http_stream(handle);
    if (s == NULL) return 0;
    return http_ws_send_frame(s, 0x2, str_data(data), (size_t)str_len(data)) ? 1 : 0;
}

int8_t stone_http_ws_close(int64_t handle, int64_t code, void *reason) {
    HttpStream *s = http_stream(handle);
    if (s == NULL) return 0;
    unsigned char payload[128];
    size_t plen = 0;
    if (code > 0) {
        payload[0] = (unsigned char)((code >> 8) & 0xff);
        payload[1] = (unsigned char)(code & 0xff);
        plen = 2;
        size_t rl = (size_t)str_len(reason);
        if (rl > sizeof(payload) - 2) rl = sizeof(payload) - 2;
        if (rl > 0) memcpy(payload + 2, str_data(reason), rl);
        plen += rl;
    }
    http_ws_send_frame(s, 0x8, payload, plen);
    stone_http_stream_close(handle);
    return 1;
}

void *stone_http_ws_recv(int64_t handle) {
    HttpStream *s = http_stream(handle);
    if (s == NULL || s->closed || !s->ws) return stone_str_new("", 0);
    for (;;) {
        unsigned char hdr[2];
        if (!http_ws_read_exact(s, hdr, 2)) return stone_str_new("", 0);
        int fin = (hdr[0] & 0x80) != 0;
        unsigned char opcode = hdr[0] & 0x0f;
        int masked = (hdr[1] & 0x80) != 0;
        uint64_t plen = hdr[1] & 0x7f;
        if (plen == 126) {
            unsigned char ext[2];
            if (!http_ws_read_exact(s, ext, 2)) return stone_str_new("", 0);
            plen = ((uint64_t)ext[0] << 8) | ext[1];
        } else if (plen == 127) {
            unsigned char ext[8];
            if (!http_ws_read_exact(s, ext, 8)) return stone_str_new("", 0);
            plen = 0;
            for (int i = 0; i < 8; i++) plen = (plen << 8) | ext[i];
        }
        if (plen > 64 * 1024 * 1024) {
            s->closed = 1;
            return stone_str_new("", 0);
        }
        unsigned char mask[4] = { 0, 0, 0, 0 };
        if (masked && !http_ws_read_exact(s, mask, 4)) return stone_str_new("", 0);
        unsigned char *payload = (unsigned char *)malloc((size_t)plen + 1);
        if (payload == NULL) {
            s->closed = 1;
            return stone_str_new("", 0);
        }
        if (plen > 0 && !http_ws_read_exact(s, payload, (size_t)plen)) {
            free(payload);
            return stone_str_new("", 0);
        }
        if (masked) {
            for (uint64_t i = 0; i < plen; i++) payload[i] ^= mask[i & 3];
        }
        if (opcode == 0x8) {
            free(payload);
            if (!s->closed) {
                http_ws_send_frame(s, 0x8, "", 0);
                stone_http_stream_close(handle);
            }
            return stone_str_new("", 0);
        }
        if (opcode == 0x9) {
            http_ws_send_frame(s, 0xA, payload, (size_t)plen);
            free(payload);
            continue;
        }
        if (opcode == 0xA) {
            free(payload);
            continue;
        }
        if (!fin) {
            /* Unfragmented messages are typical for Mountain apps; treat
             * fragments as a complete message if no continuation arrives. */
        }
        void *res = stone_str_new((const char *)payload, (int64_t)plen);
        free(payload);
        return res;
    }
}

static char *find_header_end(char *buf, size_t len) {
    if (len < 4) return NULL;
    for (size_t i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            return buf + i;
        }
    }
    return NULL;
}

static int contains_ci(const char *hay, size_t hlen, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return 1;
    if (nlen > hlen) return 0;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        size_t j = 0;
        while (j < nlen && tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) j++;
        if (j == nlen) return 1;
    }
    return 0;
}

static void conn_remove(HttpWorker *w, HttpConn *c) {
    HttpConn **pp = &w->conns;
    while (*pp != NULL) {
        if (*pp == c) {
            *pp = c->next;
            break;
        }
        pp = &(*pp)->next;
    }
}

static void http_h2_cleanup(HttpConn *c);

static void conn_clear_async(HttpConn *c) {
    if (c == NULL) return;
    if (c->async_job != NULL) {
        GC_remove_roots(&c->async_job, &c->async_job + 1);
        c->async_job = NULL;
    }
    c->async_pending = 0;
}

static void conn_close_final(HttpWorker *w, HttpConn *c) {
    conn_clear_async(c);
    if (c->fd >= 0) {
        epoll_ctl(w->epfd, EPOLL_CTL_DEL, c->fd, NULL);
        close(c->fd);
        c->fd = -1;
    }
    conn_remove(w, c);
    http_h2_cleanup(c);
    if (c->owned_resp != NULL) free(c->owned_resp);
    if (c->owned_body != NULL) free(c->owned_body);
    if (c->rbuf != NULL) free(c->rbuf);
    if (c->stream_content_type != NULL) free(c->stream_content_type);
    if (c->stream_headers != NULL) free(c->stream_headers);
    if (c->stream_ws_accept != NULL) free(c->stream_ws_accept);
    free(c);
}

static void conn_close(HttpWorker *w, HttpConn *c) {
    if (c->h2_pending_count > 0) {
        c->closing = 1;
        if (c->fd >= 0) {
            epoll_ctl(w->epfd, EPOLL_CTL_DEL, c->fd, NULL);
            close(c->fd);
            c->fd = -1;
        }
        return;
    }
    conn_close_final(w, c);
}

static void conn_detach(HttpWorker *w, HttpConn *c) {
    conn_clear_async(c);
    epoll_ctl(w->epfd, EPOLL_CTL_DEL, c->fd, NULL);
    conn_remove(w, c);
    http_h2_cleanup(c);
    if (c->owned_resp != NULL) free(c->owned_resp);
    if (c->owned_body != NULL) free(c->owned_body);
    if (c->rbuf != NULL) free(c->rbuf);
    free(c);
}

typedef struct HttpRequestFraming {
    int64_t content_length;
    int chunked;
    int keep_alive;
    int connection_set;
} HttpRequestFraming;

static int http_header_token_has(const char *value, size_t len, const char *token) {
    size_t tlen = strlen(token);
    size_t i = 0;
    while (i < len) {
        while (i < len && (value[i] == ',' || value[i] == ' ' || value[i] == '\t')) i++;
        size_t start = i;
        while (i < len && value[i] != ',') i++;
        size_t end = i;
        while (end > start && (value[end - 1] == ' ' || value[end - 1] == '\t')) end--;
        if (end - start == tlen && strncasecmp(value + start, token, tlen) == 0) return 1;
    }
    return 0;
}

/* Strictly validates request framing headers: decimal Content-Length only,
 * no duplicates, no CL+TE ambiguity, and chunked as the only supported
 * Transfer-Encoding. Returns 0 on success, -1 on malformed/ambiguous input. */
static int http_scan_framing(const char *headers, size_t hlen, int default_keep_alive,
                             HttpRequestFraming *out) {
    memset(out, 0, sizeof(*out));
    out->keep_alive = default_keep_alive;
    int seen_cl = 0;
    int seen_te = 0;
    size_t first_end = 0;
    while (first_end + 1 < hlen &&
           !(headers[first_end] == '\r' && headers[first_end + 1] == '\n')) {
        first_end++;
    }
    if (first_end + 1 >= hlen) return -1;
    size_t pos = first_end + 2;
    while (pos < hlen) {
        size_t end = pos;
        while (end + 1 < hlen && !(headers[end] == '\r' && headers[end + 1] == '\n')) end++;
        if (end + 1 >= hlen) return -1;
        size_t len = end - pos;
        if (len == 0) break;
        if (headers[pos] == ' ' || headers[pos] == '\t') return -1;
        size_t colon = 0;
        while (colon < len && headers[pos + colon] != ':') colon++;
        if (colon == 0 || colon == len) return -1;
        for (size_t k = 0; k < colon; k++) {
            unsigned char c = (unsigned char)headers[pos + k];
            if (c <= 0x20 || c == 0x7f) return -1;
        }
        const char *name = headers + pos;
        const char *value = headers + pos + colon + 1;
        size_t vlen = len - colon - 1;
        if (colon == 10 && strncasecmp(name, "connection", 10) == 0) {
            if (http_header_token_has(value, vlen, "close")) {
                out->keep_alive = 0;
                out->connection_set = 1;
            } else if (http_header_token_has(value, vlen, "keep-alive")) {
                out->keep_alive = 1;
                out->connection_set = 1;
            }
        } else if (colon == 14 && strncasecmp(name, "content-length", 14) == 0) {
            if (seen_cl) return -1;
            seen_cl = 1;
            size_t i = 0;
            while (i < vlen && (value[i] == ' ' || value[i] == '\t')) i++;
            size_t e = vlen;
            while (e > i && (value[e - 1] == ' ' || value[e - 1] == '\t')) e--;
            if (e == i) return -1;
            int64_t val = 0;
            for (size_t k = i; k < e; k++) {
                unsigned char c = (unsigned char)value[k];
                if (c < '0' || c > '9') return -1;
                int d = (int)(c - '0');
                if (val > ((int64_t)HTTP_MAX_BODY - d) / 10) return -1;
                val = val * 10 + d;
            }
            out->content_length = val;
        } else if (colon == 17 && strncasecmp(name, "transfer-encoding", 17) == 0) {
            if (seen_te) return -1;
            seen_te = 1;
            size_t i = 0;
            while (i < vlen && (value[i] == ' ' || value[i] == '\t')) i++;
            size_t e = vlen;
            while (e > i && (value[e - 1] == ' ' || value[e - 1] == '\t')) e--;
            if (e - i != 7 || strncasecmp(value + i, "chunked", 7) != 0) return -1;
            out->chunked = 1;
        }
        pos = end + 2;
    }
    if (seen_cl && seen_te) return -1;
    return 0;
}

static int http_find_crlf(const char *buf, size_t avail, size_t start, size_t *out_end) {
    if (start > avail) return 0;
    for (size_t i = start; i + 1 < avail; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n') {
            *out_end = i;
            return 1;
        }
    }
    return 0;
}

/* Decodes a complete chunked request body from `buf[start..avail]`.
 * Returns 1 when complete, 0 when more bytes are needed, -1 on malformed
 * framing. The raw byte length consumed (including trailers) is returned so
 * keep-alive pipelining consumes exactly the framed request. */
static int http_parse_chunked_body(const char *buf, size_t avail, size_t start,
                                   size_t *out_raw_len, char **out_body, size_t *out_body_len) {
    size_t p = start;
    char *body = NULL;
    size_t body_len = 0;
    size_t body_cap = 0;
    for (;;) {
        size_t line_end = 0;
        if (!http_find_crlf(buf, avail, p, &line_end)) {
            if (avail >= p && avail - p > 8192) goto invalid;
            free(body);
            return 0;
        }
        size_t line_len = line_end - p;
        if (line_len == 0 || line_len > 4096) goto invalid;
        size_t i = p;
        uint64_t chunk_size = 0;
        int digits = 0;
        while (i < line_end) {
            unsigned char c = (unsigned char)buf[i];
            int hv;
            if (c >= '0' && c <= '9') hv = (int)(c - '0');
            else if (c >= 'a' && c <= 'f') hv = (int)(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F') hv = (int)(c - 'A') + 10;
            else break;
            if (chunk_size > ((uint64_t)HTTP_MAX_BODY >> 4)) goto invalid;
            chunk_size = chunk_size * 16 + (uint64_t)hv;
            if (chunk_size > (uint64_t)HTTP_MAX_BODY) goto invalid;
            digits++;
            i++;
        }
        if (digits == 0) goto invalid;
        if (i < line_end && buf[i] != ';') goto invalid;
        if (body_len > HTTP_MAX_BODY - (size_t)chunk_size) goto invalid;
        p = line_end + 2;
        if (chunk_size == 0) {
            for (;;) {
                size_t trailer_end = 0;
                if (!http_find_crlf(buf, avail, p, &trailer_end)) {
                    if (avail >= p && avail - p > 8192) goto invalid;
                    free(body);
                    return 0;
                }
                size_t tl = trailer_end - p;
                if (tl == 0) {
                    p = trailer_end + 2;
                    *out_raw_len = p - start;
                    *out_body = body;
                    *out_body_len = body_len;
                    return 1;
                }
                if (tl > 8192) goto invalid;
                size_t k = p;
                while (k < trailer_end && buf[k] != ':') k++;
                if (k == trailer_end) goto invalid;
                p = trailer_end + 2;
            }
        }
        if (avail < p || avail - p < (size_t)chunk_size + 2) {
            free(body);
            return 0;
        }
        if (buf[p + (size_t)chunk_size] != '\r' || buf[p + (size_t)chunk_size + 1] != '\n') {
            goto invalid;
        }
        if (body_len + (size_t)chunk_size > body_cap) {
            size_t ncap = body_cap != 0 ? body_cap : 256;
            size_t want = body_len + (size_t)chunk_size;
            while (ncap < want) {
                if (ncap > HTTP_MAX_BODY / 2) {
                    ncap = HTTP_MAX_BODY;
                    break;
                }
                ncap *= 2;
            }
            if (ncap < want) ncap = want;
            char *nb = (char *)realloc(body, ncap);
            if (nb == NULL) goto invalid;
            body = nb;
            body_cap = ncap;
        }
        if (chunk_size > 0) memcpy(body + body_len, buf + p, (size_t)chunk_size);
        body_len += (size_t)chunk_size;
        p += (size_t)chunk_size + 2;
    }
invalid:
    free(body);
    return -1;
}

static size_t http_header_copy(const char *headers, size_t hlen, const char *name, char *out, size_t cap) {
    size_t nlen = strlen(name);
    size_t pos = 0;
    while (pos < hlen) {
        size_t end = pos;
        while (end + 1 < hlen && !(headers[end] == '\r' && headers[end + 1] == '\n')) end++;
        size_t len = end - pos;
        if (len >= nlen + 1 && strncasecmp(headers + pos, name, nlen) == 0 && headers[pos + nlen] == ':') {
            size_t i = nlen + 1;
            while (i < len && (headers[pos + i] == ' ' || headers[pos + i] == '\t')) i++;
            size_t vlen = len - i;
            while (vlen > 0 && (headers[pos + i + vlen - 1] == ' ' || headers[pos + i + vlen - 1] == '\t')) vlen--;
            if (vlen >= cap) vlen = cap - 1;
            memcpy(out, headers + pos + i, vlen);
            out[vlen] = '\0';
            return vlen;
        }
        pos = end + 2;
    }
    if (cap > 0) out[0] = '\0';
    return 0;
}

static const char *http_cookie_locale(const char *headers, size_t hlen) {
    size_t pos = 0;
    while (pos < hlen) {
        size_t end = pos;
        while (end + 1 < hlen && !(headers[end] == '\r' && headers[end + 1] == '\n')) end++;
        size_t len = end - pos;
        if (len >= 7 && strncasecmp(headers + pos, "cookie:", 7) == 0) {
            const char *v = headers + pos + 7;
            size_t vlen = len - 7;
            size_t i = 0;
            while (i < vlen) {
                while (i < vlen && (v[i] == ' ' || v[i] == '\t' || v[i] == ';')) i++;
                size_t start = i;
                while (i < vlen && v[i] != ';') i++;
                size_t flen = i - start;
                if (flen >= 7 && strncasecmp(v + start, "locale=", 7) == 0) {
                    const char *val = v + start + 7;
                    size_t vl = flen - 7;
                    while (vl > 0 && (val[vl - 1] == ' ' || val[vl - 1] == '\t')) vl--;
                    if (vl == 2 && memcmp(val, "kg", 2) == 0) return "kg";
                    if (vl == 2 && memcmp(val, "en", 2) == 0) return "en";
                    if (vl == 2 && memcmp(val, "ru", 2) == 0) return "ru";
                    return "ru";
                }
            }
        }
        pos = end + 2;
    }
    return "ru";
}

typedef struct StoneHttpReqData {
    void *method;
    void *path;
    void *query;
    void *body;
    void *locale;
    void *cookies;
    void *content_type;
    void *referer;
    void *user_agent;
    void *remote_addr;
    void *raw_headers;
} StoneHttpReqData;

typedef struct StoneHttpResData {
    int64_t status;
    void *content_type;
    void *body;
    void *headers;
} StoneHttpResData;

/* ── Pre-process page-cache fast path ──────────────────────────────────
 * Mountain::PageCache stores an extra copy of each cached response under a
 * key derived from the raw request signature (method, path, query, host,
 * cookie, accept-language, accept). The HTTP worker can look that key up
 * before spawning a request process and write the cached response directly;
 * dynamic/missed requests keep full process isolation. */
#define HTTP_FAST_SIG_CAP 16384

typedef struct HttpSigBuilder {
    char *data;
    size_t len;
    size_t cap;
    int failed;
} HttpSigBuilder;

static void http_sig_init(HttpSigBuilder *b, char *buf, size_t cap) {
    b->data = buf;
    b->len = 0;
    b->cap = cap;
    b->failed = 0;
}

static void http_sig_append(HttpSigBuilder *b, const char *data, size_t len) {
    if (b->failed || len == 0) return;
    if (b->len + len >= b->cap) {
        b->failed = 1;
        return;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
}

static void http_sig_field(HttpSigBuilder *b, char tag, const char *val, size_t len) {
    char head[40];
    int n = snprintf(head, sizeof(head), "%c=%zu:", tag, len);
    if (n <= 0 || (size_t)n >= sizeof(head)) {
        b->failed = 1;
        return;
    }
    http_sig_append(b, head, (size_t)n);
    http_sig_append(b, val, len);
    http_sig_append(b, ";", 1);
}

static int http_header_lookup(const char *headers, size_t hlen, const char *want,
                              const char **out_val, size_t *out_len) {
    size_t want_len = strlen(want);
    size_t pos = 0;
    while (pos < hlen) {
        size_t end = pos;
        while (end < hlen && headers[end] != '\r' && headers[end] != '\n') end++;
        size_t ls = pos;
        size_t le = end;
        while (ls < le && (headers[ls] == ' ' || headers[ls] == '\t')) ls++;
        while (le > ls && (headers[le - 1] == ' ' || headers[le - 1] == '\t')) le--;
        const char *colon = (const char *)memchr(headers + ls, ':', le - ls);
        if (colon != NULL) {
            size_t ns = ls;
            size_t ne = (size_t)(colon - headers);
            while (ne > ns && (headers[ne - 1] == ' ' || headers[ne - 1] == '\t')) ne--;
            if (ne - ns == want_len && strncasecmp(headers + ns, want, want_len) == 0) {
                size_t vs = (size_t)(colon - headers) + 1;
                while (vs < le && (headers[vs] == ' ' || headers[vs] == '\t')) vs++;
                size_t ve = le;
                while (ve > vs && (headers[ve - 1] == ' ' || headers[ve - 1] == '\t')) ve--;
                *out_val = headers + vs;
                *out_len = ve - vs;
                return 1;
            }
        }
        pos = end;
        if (pos < hlen && headers[pos] == '\r') {
            pos++;
            if (pos < hlen && headers[pos] == '\n') pos++;
        } else if (pos < hlen && headers[pos] == '\n') {
            pos++;
        }
    }
    *out_val = "";
    *out_len = 0;
    return 0;
}

static void http_sig_build(HttpSigBuilder *b, const char *method, size_t method_len,
                           const char *path, size_t path_len, const char *query,
                           size_t query_len, const char *raw_headers, size_t raw_headers_len) {
    const char *host = "";
    const char *cookie = "";
    const char *lang = "";
    const char *accept = "";
    size_t host_len = 0;
    size_t cookie_len = 0;
    size_t lang_len = 0;
    size_t accept_len = 0;
    http_header_lookup(raw_headers, raw_headers_len, "host", &host, &host_len);
    http_header_lookup(raw_headers, raw_headers_len, "cookie", &cookie, &cookie_len);
    http_header_lookup(raw_headers, raw_headers_len, "accept-language", &lang, &lang_len);
    http_header_lookup(raw_headers, raw_headers_len, "accept", &accept, &accept_len);
    http_sig_field(b, 'm', method, method_len);
    http_sig_field(b, 'p', path, path_len);
    http_sig_field(b, 'q', query, query_len);
    http_sig_field(b, 'h', host, host_len);
    http_sig_field(b, 'c', cookie, cookie_len);
    http_sig_field(b, 'l', lang, lang_len);
    http_sig_field(b, 'a', accept, accept_len);
}

void *stone_http_fast_cache_key(void *ctx_raw) {
    StoneHttpCtxData *ctx = (StoneHttpCtxData *)ctx_raw;
    if (ctx == NULL || ctx->request == NULL) return stone_str_new("", 0);
    StoneHttpReqData *req = (StoneHttpReqData *)ctx->request;
    const char *method = str_data(req->method);
    size_t method_len = (size_t)str_len(req->method);
    const char *path = str_data(req->path);
    size_t path_len = (size_t)str_len(req->path);
    const char *query = str_data(req->query);
    size_t query_len = (size_t)str_len(req->query);
    const char *raw_headers = str_data(req->raw_headers);
    size_t raw_headers_len = (size_t)str_len(req->raw_headers);
    char buf[HTTP_FAST_SIG_CAP];
    HttpSigBuilder b;
    http_sig_init(&b, buf, sizeof(buf));
    http_sig_build(&b, method, method_len, path, path_len, query, query_len,
                   raw_headers, raw_headers_len);
    if (b.failed || b.len == 0) return stone_str_new("", 0);
    return stone_str_new(b.data, (int64_t)b.len);
}

static int http_fast_cache_lookup(HttpServer *s,
                                  const char *method, size_t method_len,
                                  const char *path, size_t path_len,
                                  const char *query, size_t query_len,
                                  const char *raw_headers, size_t raw_headers_len,
                                  void **out_body, void **out_ct, void **out_gz,
                                  void **out_hd, int *out_gz_available) {
    if (s->page_cache_prefix == NULL) return 0;
    if (method_len != 3 || memcmp(method, "GET", 3) != 0) return 0;
    if (query_len != 0) return 0;
    size_t prefix_len = strlen(s->page_cache_prefix);
    if (prefix_len > 512) return 0;
    char sigbuf[HTTP_FAST_SIG_CAP];
    HttpSigBuilder sig;
    http_sig_init(&sig, sigbuf, sizeof(sigbuf));
    http_sig_build(&sig, method, method_len, path, path_len, query, query_len,
                   raw_headers, raw_headers_len);
    if (sig.failed) return 0;
    size_t base_len = 3 + prefix_len + 1 + sig.len;
    if (base_len + 3 > sizeof(sigbuf)) return 0;
    char keybuf[HTTP_FAST_SIG_CAP + 1024];
    if (base_len + 3 > sizeof(keybuf)) return 0;
    size_t off = 0;
    memcpy(keybuf, "fp|", 3);
    off = 3;
    memcpy(keybuf + off, s->page_cache_prefix, prefix_len);
    off += prefix_len;
    keybuf[off++] = '|';
    memcpy(keybuf + off, sig.data, sig.len);
    off += sig.len;
    keybuf[off++] = '|';
    size_t keylen = off + 1;
    keybuf[off] = 'b';
    void *body = stone_cache_get_bytes(keybuf, keylen);
    if (stone_str_len(body) <= 0) return 0;
    keybuf[off] = 'c';
    void *ct = stone_cache_get_bytes(keybuf, keylen);
    if (stone_str_len(ct) <= 0) ct = NULL;
    int accept_gzip = 0;
    const char *ae = "";
    size_t ae_len = 0;
    if (http_header_lookup(raw_headers, raw_headers_len, "accept-encoding", &ae, &ae_len) &&
        contains_ci(ae, ae_len, "gzip")) {
        accept_gzip = 1;
    }
    keybuf[off] = 'g';
    void *stored_gz = stone_cache_get_bytes(keybuf, keylen);
    if (stone_str_len(stored_gz) <= 0) stored_gz = NULL;
    void *gz = accept_gzip ? stored_gz : NULL;
    keybuf[off] = 'h';
    void *hd = stone_cache_get_bytes(keybuf, keylen);
    if (stone_str_len(hd) <= 0) hd = NULL;
    *out_body = body;
    *out_ct = ct;
    *out_gz = gz;
    *out_hd = hd;
    *out_gz_available = stored_gz != NULL ? 1 : 0;
    return 1;
}

static void http_fast_cache_headers(void *ct, void *gz, StoneStrView *ct_view,
                                    StoneStrView *eh_view, void **ct_ptr, void **body_ptr,
                                    void *hd, int gz_available, char **owned_eh) {
    static const char fallback_ct[] = "text/html; charset=utf-8";
    static const char gz_headers[] = "Content-Encoding: gzip\r\nVary: Accept-Encoding\r\n";
    static const char vary_header[] = "Vary: Accept-Encoding\r\n";
    if (ct == NULL) {
        ct_view->len = (int64_t)(sizeof(fallback_ct) - 1);
        ct_view->data = fallback_ct;
        *ct_ptr = ct_view;
    } else {
        *ct_ptr = ct;
    }
    const char *app = hd != NULL ? str_data(hd) : "";
    size_t app_len = hd != NULL ? (size_t)str_len(hd) : 0;
    const char *prefix = gz != NULL ? gz_headers : (gz_available ? vary_header : "");
    size_t prefix_len = gz != NULL ? sizeof(gz_headers) - 1 : (gz_available ? sizeof(vary_header) - 1 : 0);
    *owned_eh = NULL;
    if (prefix_len + app_len > 0) {
        char *buf = (char *)malloc(prefix_len + app_len + 1);
        if (buf != NULL) {
            if (prefix_len > 0) memcpy(buf, prefix, prefix_len);
            if (app_len > 0) memcpy(buf + prefix_len, app, app_len);
            buf[prefix_len + app_len] = '\0';
            *owned_eh = buf;
            eh_view->data = buf;
            eh_view->len = (int64_t)(prefix_len + app_len);
        } else {
            eh_view->data = "";
            eh_view->len = 0;
        }
    } else {
        eh_view->data = "";
        eh_view->len = 0;
    }
    *body_ptr = gz != NULL ? gz : NULL;
}

static int http_fast_cache_serve(HttpWorker *w, HttpConn *c, HttpServer *s,
                                 const char *method, size_t method_len,
                                 const char *path, size_t path_len,
                                 const char *query, size_t query_len,
                                 const char *raw_headers, size_t raw_headers_len,
                                 int keep_alive, size_t consumed) {
    void *body = NULL;
    void *ct = NULL;
    void *gz = NULL;
    void *hd = NULL;
    int gz_available = 0;
    if (!http_fast_cache_lookup(s, method, method_len, path, path_len, query, query_len,
                                raw_headers, raw_headers_len, &body, &ct, &gz, &hd, &gz_available)) {
        return 0;
    }
    StoneStrView ct_view;
    StoneStrView eh_view;
    void *ct_ptr = NULL;
    void *compressed = NULL;
    char *owned_eh = NULL;
    http_fast_cache_headers(ct, gz, &ct_view, &eh_view, &ct_ptr, &compressed, hd, gz_available, &owned_eh);
    void *send_body = compressed != NULL ? compressed : body;
    volatile void *keep_body = body;
    volatile void *keep_ct = ct;
    volatile void *keep_gz = gz;
    volatile void *keep_hd = hd;
    http_prepare_response(c, 200, ct_ptr, send_body, &eh_view, path);
    free(owned_eh);
    if (consumed < c->rlen) {
        memmove(c->rbuf, c->rbuf + consumed, c->rlen - consumed);
        c->rlen -= consumed;
    } else {
        c->rlen = 0;
    }
    c->keep_alive = keep_alive;
    int sent = http_try_send(w, c);
    (void)keep_body;
    (void)keep_ct;
    (void)keep_gz;
    (void)keep_hd;
    if (sent < 0) return -1;
    return sent == 1 ? 1 : 2;
}

struct HttpWorkerShared {
    pthread_mutex_t mu;
    pthread_cond_t cond;
    int wake_fd;
    int closed;
    int inflight;
    HttpAsyncJob *head;
    HttpAsyncJob *tail;
};

struct HttpAsyncJob {
    HttpCtxHandlerFn fn;
    StoneHttpCtxData ctx;
    StoneHttpReqData req;
    StoneHttpResData res;
    StoneStrView method_v;
    StoneStrView path_v;
    StoneStrView query_v;
    StoneStrView locale_v;
    StoneStrView cookies_v;
    StoneStrView ctype_v;
    StoneStrView referer_v;
    StoneStrView user_agent_v;
    StoneStrView remote_addr_v;
    StoneStrView raw_headers_v;
    char method[16];
    char path[4096];
    char query[4096];
    char locale_buf[4];
    char cookie_buf[4096];
    char ctype_buf[512];
    char referer_buf[2048];
    char ua_buf[1024];
    char peer_ip[64];
    void *body_str;
    int keep_alive;
    size_t consumed;
    HttpWorkerShared *shared;
    HttpConn *conn;
    int64_t pid;
    int failed;
    int stream_mode;
    void *stream_proc;
    void *detached_arena;
    void *detached_owned;
    char *owned_body;
    size_t owned_body_len;
    int protocol;
    int32_t stream_id;
    void *h2_conn;
    char raw_headers_buf[8192];
    HttpAsyncJob *next_ready;
};

static void http_async_thunk(void *env) {
    HttpAsyncJob *job = (HttpAsyncJob *)env;
    if (job != NULL && job->fn != NULL) job->fn(&job->ctx);
}

static void http_async_cleanup(void *arg, int failed) {
    HttpAsyncJob *job = (HttpAsyncJob *)arg;
    if (job == NULL) return;
    job->failed = failed;
    if (job->protocol == 0) {
        HttpConn *c = job->conn;
        if (c != NULL) {
            job->stream_mode = c->streaming_mode;
            job->stream_proc = c->stream_proc;
        }
    }
    if (job->res.body != NULL) {
        if (job->protocol == 0 && !job->stream_mode && !job->failed &&
            stone_str_is_malloc_data(job->res.body)) {
            char *data = (char *)stone_str_data(job->res.body);
            int64_t len = stone_str_len(job->res.body);
            if (len > 0 && data != NULL && stone_process_steal_owned(data, buf_detached_match)) {
                job->res.body = stone_str_gc_wrap_malloc(data, len);
                job->owned_body = data;
                job->owned_body_len = (size_t)len;
            } else if (stone_mem_is_arena(job->res.body)) {
                job->res.body = stone_str_gc_copy(job->res.body);
            }
        } else if (stone_mem_is_arena(job->res.body)) {
            job->res.body = stone_str_gc_copy(job->res.body);
        }
    }
    if (job->res.content_type != NULL && stone_mem_is_arena(job->res.content_type)) {
        job->res.content_type = stone_str_gc_copy(job->res.content_type);
    }
    if (job->res.headers != NULL && stone_mem_is_arena(job->res.headers)) {
        job->res.headers = stone_str_gc_copy(job->res.headers);
    }
    if (job->stream_mode != 0 && !job->failed) {
        job->detached_owned = stone_process_detach_owned();
        job->detached_arena = stone_process_detach_arena();
    }
    HttpWorkerShared *sh = job->shared;
    if (sh == NULL) return;
    pthread_mutex_lock(&sh->mu);
    if (sh->inflight > 0) sh->inflight--;
    if (!sh->closed) {
        job->next_ready = NULL;
        if (sh->tail != NULL) sh->tail->next_ready = job;
        else sh->head = job;
        sh->tail = job;
        int wake = sh->wake_fd;
        pthread_mutex_unlock(&sh->mu);
        uint64_t one = 1;
        ssize_t wr = write(wake, &one, sizeof(one));
        (void)wr;
    } else {
        pthread_cond_broadcast(&sh->cond);
        pthread_mutex_unlock(&sh->mu);
    }
}

static const char *http_mime_for(const char *path) {
    const char *ext = strrchr(path, '.');
    if (ext == NULL) return "application/octet-stream";
    if (strcasecmp(ext, ".css") == 0) return "text/css; charset=utf-8";
    if (strcasecmp(ext, ".js") == 0) return "text/javascript; charset=utf-8";
    if (strcasecmp(ext, ".json") == 0) return "application/json; charset=utf-8";
    if (strcasecmp(ext, ".html") == 0 || strcasecmp(ext, ".htm") == 0) return "text/html; charset=utf-8";
    if (strcasecmp(ext, ".txt") == 0) return "text/plain; charset=utf-8";
    if (strcasecmp(ext, ".xml") == 0) return "application/xml; charset=utf-8";
    if (strcasecmp(ext, ".png") == 0) return "image/png";
    if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0) return "image/jpeg";
    if (strcasecmp(ext, ".gif") == 0) return "image/gif";
    if (strcasecmp(ext, ".webp") == 0) return "image/webp";
    if (strcasecmp(ext, ".svg") == 0) return "image/svg+xml";
    if (strcasecmp(ext, ".ico") == 0) return "image/x-icon";
    if (strcasecmp(ext, ".pdf") == 0) return "application/pdf";
    if (strcasecmp(ext, ".woff") == 0) return "font/woff";
    if (strcasecmp(ext, ".woff2") == 0) return "font/woff2";
    if (strcasecmp(ext, ".ttf") == 0) return "font/ttf";
    if (strcasecmp(ext, ".mp4") == 0) return "video/mp4";
    return "application/octet-stream";
}

static int http_is_static_path(const char *p) {
    if (strncmp(p, "/css/", 5) == 0) return 1;
    if (strncmp(p, "/js/", 4) == 0) return 1;
    if (strncmp(p, "/assets/", 8) == 0) return 1;
    if (strncmp(p, "/uploads/", 9) == 0) return 1;
    if (strncmp(p, "/media/", 7) == 0) return 1;
    if (strchr(p + 1, '/') == NULL) return 1;
    return 0;
}

/* Rejects NUL/control bytes, backslashes, empty segments, and dot segments in
 * an already URL-decoded static path so encoded traversal cannot escape root. */
static int http_static_path_safe(const char *path, size_t len) {
    if (path == NULL || len == 0 || path[0] != '/') return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c == 0 || c == '\\' || c < 0x20 || c == 0x7f) return 0;
    }
    size_t i = 1;
    while (i < len) {
        size_t j = i;
        while (j < len && path[j] != '/') j++;
        size_t seglen = j - i;
        if (seglen == 0) return 0;
        if (seglen == 1 && path[i] == '.') return 0;
        if (seglen == 2 && path[i] == '.' && path[i + 1] == '.') return 0;
        if (j == len) break;
        i = j + 1;
    }
    return 1;
}

int8_t stone_http_serve_static(void *ctx_raw, void *root_raw, void *path_raw) {
    const char *raw_path = str_data(path_raw);
    size_t raw_len = (size_t)str_len(path_raw);
    void *decoded = url_decode_impl(raw_path, raw_len, 0);
    const char *path = str_data(decoded);
    size_t plen = (size_t)str_len(decoded);
    if (memchr(path, '\0', plen) != NULL) return 0;
    if (!http_is_static_path(path)) return 0;
    StoneHttpCtxData *ctx = (StoneHttpCtxData *)ctx_raw;
    if (ctx == NULL || ctx->response == NULL) return 0;
    StoneHttpResData *res = (StoneHttpResData *)ctx->response;
    if (!http_static_path_safe(path, plen)) {
        res->status = 404;
        res->content_type = stone_str_new("text/plain; charset=utf-8", 25);
        res->body = stone_str_new("Not Found", 9);
        return 1;
    }
    const char *root = str_data(root_raw);
    size_t rlen = (size_t)str_len(root_raw);
    while (rlen > 0 && root[rlen - 1] == '/') rlen--;
    if (rlen > SIZE_MAX - plen - 1) return 1;
    char *full = (char *)malloc(rlen + plen + 1);
    if (full == NULL) return 1;
    if (rlen > 0) memcpy(full, root, rlen);
    memcpy(full + rlen, path, plen);
    full[rlen + plen] = '\0';
    int fd = open(full, O_RDONLY);
    if (fd < 0) {
        free(full);
        return 0;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        free(full);
        return 0;
    }
    size_t size = (size_t)st.st_size;
    char *buf = (char *)malloc(size > 0 ? size : 1);
    if (buf == NULL) {
        close(fd);
        free(full);
        res->status = 500;
        res->content_type = stone_str_new("text/plain; charset=utf-8", 25);
        res->body = stone_str_new("Internal Server Error", 21);
        return 1;
    }
    size_t got = 0;
    while (got < size) {
        ssize_t n = read(fd, buf + got, size - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    res->status = 200;
    res->content_type = stone_str_new(http_mime_for(path), (int64_t)strlen(http_mime_for(path)));
    res->body = stone_str_new(buf, (int64_t)got);
    free(buf);
    free(full);
    return 1;
}

static int http_parse_request(HttpWorker *w, HttpConn *c) {
    HttpServer *s = w->server;
    char *end = find_header_end(c->rbuf, c->rlen);
    if (end == NULL) return 0;
    size_t hlen = (size_t)(end - c->rbuf) + 4;
    HttpRequestFraming framing;
    if (http_scan_framing(c->rbuf, hlen, 1, &framing) != 0) {
        conn_close(w, c);
        return -1;
    }
    char *decoded_body = NULL;
    const char *body_ptr = NULL;
    size_t req_body_len = 0;
    size_t raw_body_len = 0;
    if (framing.chunked) {
        int cr = http_parse_chunked_body(c->rbuf, c->rlen, hlen,
                                         &raw_body_len, &decoded_body, &req_body_len);
        if (cr < 0) {
            conn_close(w, c);
            return -1;
        }
        if (cr == 0) return 0;
        body_ptr = decoded_body != NULL ? decoded_body : "";
    } else {
        req_body_len = (size_t)framing.content_length;
        if (c->rlen < hlen + req_body_len) return 0;
        raw_body_len = req_body_len;
        body_ptr = c->rbuf + hlen;
    }
    size_t consumed_len = hlen + raw_body_len;
    char *line_end = NULL;
    for (size_t i = 0; i + 1 < hlen; i++) {
        if (c->rbuf[i] == '\r' && c->rbuf[i + 1] == '\n') {
            line_end = c->rbuf + i;
            break;
        }
    }
    if (line_end == NULL) {
        free(decoded_body);
        conn_close(w, c);
        return -1;
    }
    char *sp1 = memchr(c->rbuf, ' ', (size_t)(line_end - c->rbuf));
    if (sp1 == NULL) {
        free(decoded_body);
        conn_close(w, c);
        return -1;
    }
    char *sp2 = memchr(sp1 + 1, ' ', (size_t)(line_end - (sp1 + 1)));
    if (sp2 == NULL) {
        free(decoded_body);
        conn_close(w, c);
        return -1;
    }
    size_t mlen = (size_t)(sp1 - c->rbuf);
    size_t plen = (size_t)(sp2 - (sp1 + 1));
    char method[16];
    if (mlen == 0 || mlen >= sizeof(method) || plen == 0 || plen >= 4096) {
        free(decoded_body);
        conn_close(w, c);
        return -1;
    }
    memcpy(method, c->rbuf, mlen);
    method[mlen] = '\0';
    for (size_t mi = 0; mi < mlen; mi++) {
        if (method[mi] >= 'a' && method[mi] <= 'z') method[mi] = (char)(method[mi] - 'a' + 'A');
    }
    char path[4096];
    const char *query = "";
    size_t query_len = 0;
    size_t path_len = plen;
    char *qmark = memchr(sp1 + 1, '?', plen);
    if (qmark != NULL) {
        path_len = (size_t)(qmark - (sp1 + 1));
        query = qmark + 1;
        query_len = plen - path_len - 1;
    }
    memcpy(path, sp1 + 1, path_len);
    path[path_len] = '\0';
    int http10 = (strncasecmp(sp2 + 1, "HTTP/1.0", 8) == 0);
    int keep_alive = http10 ? (framing.connection_set ? framing.keep_alive : 0)
                            : (framing.connection_set ? framing.keep_alive : 1);
    if (s->ctx_handler != NULL) {
        const char *hdr_start = line_end + 2;
        size_t hdr_len = end > hdr_start ? (size_t)(end - hdr_start) : 0;
        size_t raw_copy = hdr_len < 8192 ? hdr_len : 8191;
        int fast = http_fast_cache_serve(w, c, s, method, mlen, path, path_len,
                                         query, query_len, hdr_start, raw_copy,
                                         keep_alive, consumed_len);
        if (fast < 0) {
            free(decoded_body);
            conn_close(w, c);
            return -1;
        }
        if (fast == 1) {
            free(decoded_body);
            return 2;
        }
        if (fast == 2) {
            free(decoded_body);
            return 4;
        }
        HttpAsyncJob *job = (HttpAsyncJob *)GC_MALLOC(sizeof(HttpAsyncJob));
        if (job == NULL) {
            free(decoded_body);
            conn_close(w, c);
            return -1;
        }
        memset(job, 0, sizeof(*job));
        job->fn = s->ctx_handler;
        memcpy(job->method, method, mlen);
        job->method[mlen] = '\0';
        job->method_v.len = (int64_t)mlen;
        job->method_v.data = job->method;
        memcpy(job->path, path, path_len);
        job->path[path_len] = '\0';
        job->path_v.len = (int64_t)path_len;
        job->path_v.data = job->path;
        if (query_len > 0) memcpy(job->query, query, query_len);
        job->query[query_len] = '\0';
        job->query_v.len = (int64_t)query_len;
        job->query_v.data = job->query;
        const char *locale_val = http_cookie_locale(c->rbuf, hlen);
        job->locale_buf[0] = locale_val[0];
        job->locale_buf[1] = locale_val[1];
        job->locale_buf[2] = '\0';
        job->locale_v.len = 2;
        job->locale_v.data = job->locale_buf;
        size_t cookie_len = http_header_copy(c->rbuf, hlen, "cookie", job->cookie_buf, sizeof(job->cookie_buf));
        job->cookies_v.len = (int64_t)cookie_len;
        job->cookies_v.data = job->cookie_buf;
        size_t ctype_len = http_header_copy(c->rbuf, hlen, "content-type", job->ctype_buf, sizeof(job->ctype_buf));
        job->ctype_v.len = (int64_t)ctype_len;
        job->ctype_v.data = job->ctype_buf;
        size_t referer_len = http_header_copy(c->rbuf, hlen, "referer", job->referer_buf, sizeof(job->referer_buf));
        job->referer_v.len = (int64_t)referer_len;
        job->referer_v.data = job->referer_buf;
        size_t ua_len = http_header_copy(c->rbuf, hlen, "user-agent", job->ua_buf, sizeof(job->ua_buf));
        job->user_agent_v.len = (int64_t)ua_len;
        job->user_agent_v.data = job->ua_buf;
        memcpy(job->peer_ip, c->peer_ip, sizeof(job->peer_ip));
        job->remote_addr_v.len = (int64_t)strlen(job->peer_ip);
        job->remote_addr_v.data = job->peer_ip;
        size_t raw_cap = hdr_len < sizeof(job->raw_headers_buf) ? hdr_len : sizeof(job->raw_headers_buf) - 1;
        if (raw_cap > 0) memcpy(job->raw_headers_buf, hdr_start, raw_cap);
        job->raw_headers_buf[raw_cap] = '\0';
        job->raw_headers_v.len = (int64_t)raw_cap;
        job->raw_headers_v.data = job->raw_headers_buf;
        job->body_str = req_body_len > 0 ? stone_str_new(body_ptr, (int64_t)req_body_len) : s->empty_str;
        free(decoded_body);
        decoded_body = NULL;
        job->req.method = &job->method_v;
        job->req.path = &job->path_v;
        job->req.query = &job->query_v;
        job->req.body = job->body_str;
        job->req.locale = &job->locale_v;
        job->req.cookies = &job->cookies_v;
        job->req.content_type = &job->ctype_v;
        job->req.referer = &job->referer_v;
        job->req.user_agent = &job->user_agent_v;
        job->req.remote_addr = &job->remote_addr_v;
        job->req.raw_headers = &job->raw_headers_v;
        job->res.status = 200;
        job->res.content_type = s->default_content_type;
        job->res.body = s->empty_str;
        job->res.headers = s->empty_str;
        job->ctx.request = &job->req;
        job->ctx.response = &job->res;
        job->ctx.conn = c;
        job->keep_alive = keep_alive;
        job->consumed = consumed_len;
        job->shared = w->shared;
        job->conn = c;
        c->async_job = job;
        c->async_pending = 1;
        GC_add_roots(&c->async_job, &c->async_job + 1);
        pthread_mutex_lock(&w->shared->mu);
        w->shared->inflight++;
        pthread_mutex_unlock(&w->shared->mu);
        void *proc = stone_proc_new((void *)http_async_thunk, job);
        if (proc == NULL) {
            pthread_mutex_lock(&w->shared->mu);
            if (w->shared->inflight > 0) w->shared->inflight--;
            pthread_mutex_unlock(&w->shared->mu);
            conn_clear_async(c);
            conn_close(w, c);
            return -1;
        }
        job->pid = stone_process_spawn_arena_cleanup_raw(proc, http_async_cleanup, job);
        return 4;
    }
    free(decoded_body);
    conn_close(w, c);
    return -1;
}

/* ── Cleartext HTTP/2 (h2c prior knowledge) via libnghttp2 ───────────── */
typedef struct H2Request {
    int32_t stream_id;
    char method[16];
    char path[4096];
    char query[4096];
    char headers[8192];
    size_t headers_len;
    char *body;
    size_t body_len;
    size_t body_cap;
    int handled;
    struct H2Request *next;
} H2Request;

typedef struct H2Response {
    char *body;
    size_t len;
    size_t off;
} H2Response;

typedef struct HttpH2Pending {
    HttpAsyncJob *job;
    struct HttpH2Pending *next;
} HttpH2Pending;

typedef struct H2Conn {
    nghttp2_session *session;
    HttpServer *server;
    HttpWorker *worker;
    HttpConn *conn;
    H2Request *requests;
    HttpH2Pending *pending;
    int pending_count;
} H2Conn;

static H2Request *h2_find_request(H2Conn *h2, int32_t stream_id) {
    H2Request *r = h2->requests;
    while (r != NULL) {
        if (r->stream_id == stream_id) return r;
        r = r->next;
    }
    return NULL;
}

static int h2_append_header(H2Request *r, const char *name, size_t nlen,
                            const char *value, size_t vlen) {
    if (r->headers_len + nlen + vlen + 4 >= sizeof(r->headers)) return 0;
    memcpy(r->headers + r->headers_len, name, nlen);
    r->headers_len += nlen;
    r->headers[r->headers_len++] = ':';
    r->headers[r->headers_len++] = ' ';
    if (vlen > 0) memcpy(r->headers + r->headers_len, value, vlen);
    r->headers_len += vlen;
    r->headers[r->headers_len++] = '\r';
    r->headers[r->headers_len++] = '\n';
    r->headers[r->headers_len] = '\0';
    return 1;
}

static int h2_on_begin_headers(nghttp2_session *session, const nghttp2_frame *frame,
                               void *user_data) {
    (void)session;
    H2Conn *h2 = (H2Conn *)user_data;
    if (frame->hd.type != NGHTTP2_HEADERS || frame->headers.cat != NGHTTP2_HCAT_REQUEST) return 0;
    H2Request *r = (H2Request *)calloc(1, sizeof(H2Request));
    if (r == NULL) return NGHTTP2_ERR_CALLBACK_FAILURE;
    r->stream_id = frame->hd.stream_id;
    strcpy(r->method, "GET");
    r->next = h2->requests;
    h2->requests = r;
    return 0;
}

static int h2_on_header(nghttp2_session *session, const nghttp2_frame *frame,
                        const uint8_t *name, size_t namelen,
                        const uint8_t *value, size_t valuelen,
                        uint8_t flags, void *user_data) {
    (void)session;
    (void)flags;
    H2Conn *h2 = (H2Conn *)user_data;
    H2Request *r = h2_find_request(h2, frame->hd.stream_id);
    if (r == NULL) return 0;
    if (namelen == 7 && memcmp(name, ":method", 7) == 0) {
        size_t n = valuelen < sizeof(r->method) - 1 ? valuelen : sizeof(r->method) - 1;
        memcpy(r->method, value, n);
        r->method[n] = '\0';
        return 0;
    }
    if (namelen == 5 && memcmp(name, ":path", 5) == 0) {
        const char *p = (const char *)value;
        size_t plen = valuelen;
        size_t q = plen;
        for (size_t i = 0; i < plen; i++) {
            if (p[i] == '?') { q = i; break; }
        }
        size_t pn = q < sizeof(r->path) - 1 ? q : sizeof(r->path) - 1;
        memcpy(r->path, p, pn);
        r->path[pn] = '\0';
        if (q < plen) {
            size_t qn = plen - q - 1;
            if (qn > sizeof(r->query) - 1) qn = sizeof(r->query) - 1;
            memcpy(r->query, p + q + 1, qn);
            r->query[qn] = '\0';
        }
        return 0;
    }
    if (namelen == 10 && memcmp(name, ":authority", 10) == 0) {
        h2_append_header(r, "Host", 4, (const char *)value, valuelen);
        return 0;
    }
    if (namelen > 0 && name[0] == ':') return 0;
    h2_append_header(r, (const char *)name, namelen, (const char *)value, valuelen);
    return 0;
}

static int h2_on_data_chunk(nghttp2_session *session, uint8_t flags, int32_t stream_id,
                            const uint8_t *data, size_t len, void *user_data) {
    (void)session;
    (void)flags;
    H2Conn *h2 = (H2Conn *)user_data;
    H2Request *r = h2_find_request(h2, stream_id);
    if (r == NULL) return 0;
    if (r->body_len + len > HTTP_MAX_BODY) return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
    if (r->body_len + len > r->body_cap) {
        size_t ncap = r->body_cap ? r->body_cap * 2 : 1024;
        while (ncap < r->body_len + len) ncap *= 2;
        char *nb = (char *)realloc(r->body, ncap);
        if (nb == NULL) return NGHTTP2_ERR_CALLBACK_FAILURE;
        r->body = nb;
        r->body_cap = ncap;
    }
    memcpy(r->body + r->body_len, data, len);
    r->body_len += len;
    return 0;
}

static ssize_t h2_data_read(nghttp2_session *session, int32_t stream_id, uint8_t *buf,
                            size_t length, uint32_t *data_flags,
                            nghttp2_data_source *source, void *user_data) {
    (void)session;
    (void)stream_id;
    (void)user_data;
    H2Response *resp = (H2Response *)source->ptr;
    size_t rem = resp->len > resp->off ? resp->len - resp->off : 0;
    size_t take = rem < length ? rem : length;
    if (take > 0) memcpy(buf, resp->body + resp->off, take);
    resp->off += take;
    if (resp->off >= resp->len) *data_flags |= NGHTTP2_DATA_FLAG_EOF;
    return (ssize_t)take;
}

static int h2_flush(HttpWorker *w, HttpConn *c) {
    H2Conn *h2 = (H2Conn *)c->h2;
    for (;;) {
        const uint8_t *data = NULL;
        ssize_t n = nghttp2_session_mem_send(h2->session, &data);
        if (n < 0) return -1;
        if (n == 0) break;
        if (http_fd_write_all(c->fd, data, (size_t)n, NULL) != 0) return -1;
    }
    (void)w;
    return 0;
}

static int h2_send_response(H2Conn *h2, int32_t stream_id, int64_t status_in,
                            void *ctv, void *bdv, void *ehv) {
    int status = (int)status_in;
    if (status <= 0) status = 200;
    const char *ct = ctv != NULL ? str_data(ctv) : "text/plain";
    const char *bd = bdv != NULL ? str_data(bdv) : "";
    size_t bdlen = bdv != NULL ? (size_t)str_len(bdv) : 0;
    const char *eh = ehv != NULL ? str_data(ehv) : "";
    size_t ehlen = ehv != NULL ? (size_t)str_len(ehv) : 0;
    nghttp2_nv *nva = (nghttp2_nv *)calloc(3 + (ehlen / 4) + 4, sizeof(nghttp2_nv));
    if (nva == NULL) return NGHTTP2_ERR_CALLBACK_FAILURE;
    char status_buf[16];
    snprintf(status_buf, sizeof(status_buf), "%d", status);
    size_t nvlen = 0;
    nva[nvlen].name = (uint8_t *)":status";
    nva[nvlen].namelen = 7;
    nva[nvlen].value = (uint8_t *)status_buf;
    nva[nvlen].valuelen = strlen(status_buf);
    nva[nvlen].flags = NGHTTP2_NV_FLAG_NONE;
    nvlen++;
    if (bdlen > 0 || status != 204) {
        char lenbuf[32];
        snprintf(lenbuf, sizeof(lenbuf), "%zu", bdlen);
        nva[nvlen].name = (uint8_t *)"content-type";
        nva[nvlen].namelen = 12;
        nva[nvlen].value = (uint8_t *)ct;
        nva[nvlen].valuelen = strlen(ct);
        nva[nvlen].flags = NGHTTP2_NV_FLAG_NONE;
        nvlen++;
        nva[nvlen].name = (uint8_t *)"content-length";
        nva[nvlen].namelen = 14;
        nva[nvlen].value = (uint8_t *)strdup(lenbuf);
        nva[nvlen].valuelen = strlen(lenbuf);
        nva[nvlen].flags = NGHTTP2_NV_FLAG_NONE;
        nvlen++;
    } else {
        nva[nvlen].name = (uint8_t *)"content-type";
        nva[nvlen].namelen = 12;
        nva[nvlen].value = (uint8_t *)ct;
        nva[nvlen].valuelen = strlen(ct);
        nva[nvlen].flags = NGHTTP2_NV_FLAG_NONE;
        nvlen++;
    }
    size_t pos = 0;
    while (pos < ehlen) {
        size_t hend = pos;
        while (hend + 1 < ehlen && !(eh[hend] == '\r' && eh[hend + 1] == '\n')) hend++;
        size_t len = hend - pos;
        size_t colon = 0;
        while (colon < len && eh[pos + colon] != ':') colon++;
        if (colon > 0 && colon < len) {
            size_t vstart = pos + colon + 1;
            size_t vlen = len - colon - 1;
            while (vlen > 0 && (eh[vstart] == ' ' || eh[vstart] == '\t')) {
                vstart++;
                vlen--;
            }
            if (vlen > 0 && vlen < 2048) {
                char hname[128];
                size_t hn = colon < sizeof(hname) - 1 ? colon : sizeof(hname) - 1;
                memcpy(hname, eh + pos, hn);
                hname[hn] = '\0';
                char hval[2048];
                memcpy(hval, eh + vstart, vlen);
                hval[vlen] = '\0';
                if (strncasecmp(hname, "connection", 10) != 0 &&
                    strncasecmp(hname, "transfer-encoding", 17) != 0 &&
                    strncasecmp(hname, "content-length", 14) != 0) {
                    nva[nvlen].name = (uint8_t *)strdup(hname);
                    nva[nvlen].namelen = hn;
                    nva[nvlen].value = (uint8_t *)strdup(hval);
                    nva[nvlen].valuelen = vlen;
                    nva[nvlen].flags = NGHTTP2_NV_FLAG_NONE;
                    nvlen++;
                }
            }
        }
        pos = hend + 2;
    }
    H2Response *resp = (H2Response *)calloc(1, sizeof(H2Response));
    if (resp == NULL) {
        free(nva);
        return NGHTTP2_ERR_CALLBACK_FAILURE;
    }
    resp->len = bdlen;
    resp->off = 0;
    if (bdlen > 0) {
        resp->body = (char *)malloc(bdlen);
        if (resp->body != NULL) memcpy(resp->body, bd, bdlen);
    }
    nghttp2_data_provider prd;
    prd.source.ptr = resp;
    prd.read_callback = h2_data_read;
    int rc = nghttp2_submit_response(h2->session, stream_id, nva, nvlen,
                                     bdlen > 0 ? &prd : NULL);
    for (size_t i = 0; i < nvlen; i++) {
        if (nva[i].flags == NGHTTP2_NV_FLAG_NONE &&
            nva[i].value != (uint8_t *)ct &&
            nva[i].value != (uint8_t *)status_buf &&
            nva[i].name != (uint8_t *)":status" &&
            nva[i].name != (uint8_t *)"content-type" &&
            nva[i].name != (uint8_t *)"content-length") {
            free(nva[i].name);
            free(nva[i].value);
        } else if (strcmp((const char *)nva[i].name, "content-length") == 0) {
            free(nva[i].value);
        }
    }
    free(nva);
    if (rc != 0) {
        free(resp->body);
        free(resp);
        return rc;
    }
    nghttp2_session_set_stream_user_data(h2->session, stream_id, resp);
    return 0;
}

static int h2_handle_request(HttpWorker *w, H2Conn *h2, H2Request *req) {
    HttpServer *s = h2->server;
    HttpConn *c = h2->conn;
    if (req->handled) return 0;
    req->handled = 1;
    if (s->page_cache_prefix != NULL) {
        size_t fr_hlen = req->headers_len < 8192 ? req->headers_len : 8191;
        void *body = NULL;
        void *ct = NULL;
        void *gz = NULL;
        void *hd = NULL;
        int gz_available = 0;
        size_t mlen = strlen(req->method);
        size_t plen = strlen(req->path);
        size_t qlen = strlen(req->query);
        if (http_fast_cache_lookup(s, req->method, mlen, req->path, plen,
                                   req->query, qlen, req->headers, fr_hlen,
                                   &body, &ct, &gz, &hd, &gz_available)) {
            StoneStrView ct_view;
            StoneStrView eh_view;
            void *ct_ptr = NULL;
            void *compressed = NULL;
            char *owned_eh = NULL;
            http_fast_cache_headers(ct, gz, &ct_view, &eh_view, &ct_ptr, &compressed, hd, gz_available, &owned_eh);
            void *send_body = compressed != NULL ? compressed : body;
            int rc = h2_send_response(h2, req->stream_id, 200, ct_ptr, send_body, &eh_view);
            free(owned_eh);
            if (rc != 0) return rc;
            return 0;
        }
    }
    HttpAsyncJob *job = (HttpAsyncJob *)GC_MALLOC(sizeof(HttpAsyncJob));
    if (job == NULL) return NGHTTP2_ERR_CALLBACK_FAILURE;
    memset(job, 0, sizeof(*job));
    job->fn = s->ctx_handler;
    job->protocol = 1;
    job->stream_id = req->stream_id;
    job->h2_conn = h2;
    job->shared = w->shared;
    job->conn = c;
    size_t mlen = strlen(req->method);
    if (mlen >= sizeof(job->method)) mlen = sizeof(job->method) - 1;
    memcpy(job->method, req->method, mlen);
    job->method[mlen] = '\0';
    job->method_v.len = (int64_t)mlen;
    job->method_v.data = job->method;
    size_t plen = strlen(req->path);
    if (plen >= sizeof(job->path)) plen = sizeof(job->path) - 1;
    memcpy(job->path, req->path, plen);
    job->path[plen] = '\0';
    job->path_v.len = (int64_t)plen;
    job->path_v.data = job->path;
    size_t qlen = strlen(req->query);
    if (qlen >= sizeof(job->query)) qlen = sizeof(job->query) - 1;
    memcpy(job->query, req->query, qlen);
    job->query[qlen] = '\0';
    job->query_v.len = (int64_t)qlen;
    job->query_v.data = job->query;
    size_t rlen = req->headers_len;
    if (rlen >= sizeof(job->raw_headers_buf)) rlen = sizeof(job->raw_headers_buf) - 1;
    if (rlen > 0) memcpy(job->raw_headers_buf, req->headers, rlen);
    job->raw_headers_buf[rlen] = '\0';
    job->raw_headers_v.len = (int64_t)rlen;
    job->raw_headers_v.data = job->raw_headers_buf;
    const char *locale_val = http_cookie_locale(req->headers, req->headers_len);
    job->locale_buf[0] = locale_val[0];
    job->locale_buf[1] = locale_val[1];
    job->locale_buf[2] = '\0';
    job->locale_v.len = 2;
    job->locale_v.data = job->locale_buf;
    size_t cookie_len = http_header_copy(req->headers, req->headers_len, "cookie", job->cookie_buf, sizeof(job->cookie_buf));
    job->cookies_v.len = (int64_t)cookie_len;
    job->cookies_v.data = job->cookie_buf;
    size_t ctype_len = http_header_copy(req->headers, req->headers_len, "content-type", job->ctype_buf, sizeof(job->ctype_buf));
    job->ctype_v.len = (int64_t)ctype_len;
    job->ctype_v.data = job->ctype_buf;
    size_t referer_len = http_header_copy(req->headers, req->headers_len, "referer", job->referer_buf, sizeof(job->referer_buf));
    job->referer_v.len = (int64_t)referer_len;
    job->referer_v.data = job->referer_buf;
    size_t ua_len = http_header_copy(req->headers, req->headers_len, "user-agent", job->ua_buf, sizeof(job->ua_buf));
    job->user_agent_v.len = (int64_t)ua_len;
    job->user_agent_v.data = job->ua_buf;
    memcpy(job->peer_ip, c->peer_ip, sizeof(job->peer_ip));
    job->remote_addr_v.len = (int64_t)strlen(job->peer_ip);
    job->remote_addr_v.data = job->peer_ip;
    job->body_str = req->body_len > 0 ? stone_str_new(req->body, (int64_t)req->body_len) : s->empty_str;
    job->req.method = &job->method_v;
    job->req.path = &job->path_v;
    job->req.query = &job->query_v;
    job->req.body = job->body_str;
    job->req.locale = &job->locale_v;
    job->req.cookies = &job->cookies_v;
    job->req.content_type = &job->ctype_v;
    job->req.referer = &job->referer_v;
    job->req.user_agent = &job->user_agent_v;
    job->req.remote_addr = &job->remote_addr_v;
    job->req.raw_headers = &job->raw_headers_v;
    job->res.status = 200;
    job->res.content_type = s->default_content_type;
    job->res.body = s->empty_str;
    job->res.headers = s->empty_str;
    job->ctx.request = &job->req;
    job->ctx.response = &job->res;
    job->ctx.conn = NULL;
    HttpH2Pending *pending = (HttpH2Pending *)GC_MALLOC(sizeof(HttpH2Pending));
    if (pending == NULL) return NGHTTP2_ERR_CALLBACK_FAILURE;
    pending->job = job;
    pending->next = h2->pending;
    h2->pending = pending;
    h2->pending_count++;
    c->h2_pending_count++;
    pthread_mutex_lock(&w->shared->mu);
    w->shared->inflight++;
    pthread_mutex_unlock(&w->shared->mu);
    void *proc = stone_proc_new((void *)http_async_thunk, job);
    if (proc == NULL) {
        http_async_cleanup(job, 1);
        return 0;
    }
    job->pid = stone_process_spawn_arena_cleanup_raw(proc, http_async_cleanup, job);
    return 0;
}

static void h2_remove_pending(H2Conn *h2, HttpAsyncJob *job, HttpConn *c) {
    HttpH2Pending **pp = &h2->pending;
    while (*pp != NULL) {
        if ((*pp)->job == job) {
            *pp = (*pp)->next;
            if (h2->pending_count > 0) h2->pending_count--;
            if (c != NULL && c->h2_pending_count > 0) c->h2_pending_count--;
            return;
        }
        pp = &(*pp)->next;
    }
}

static void h2_async_complete(HttpWorker *w, HttpAsyncJob *job) {
    H2Conn *h2 = (H2Conn *)job->h2_conn;
    if (h2 == NULL || h2->conn == NULL) return;
    HttpConn *c = h2->conn;
    if (c->closing) {
        h2_remove_pending(h2, job, c);
        if (h2->pending_count == 0 && c->closing) conn_close_final(w, c);
        return;
    }
    HttpServer *s = h2->server;
    if (job->failed) {
        job->res.status = 500;
        job->res.content_type = s->default_content_type;
        job->res.body = stone_str_new("Internal Server Error", 21);
        job->res.headers = s->empty_str;
    }
    int rc = h2_send_response(h2, job->stream_id, job->res.status,
                              job->res.content_type, job->res.body, job->res.headers);
    h2_remove_pending(h2, job, c);
    if (rc == 0) {
        if (h2_flush(w, c) != 0) {
            conn_close(w, c);
            return;
        }
    }
    if (c->closing && h2->pending_count == 0) conn_close_final(w, c);
}

static int h2_on_frame_recv(nghttp2_session *session, const nghttp2_frame *frame,
                            void *user_data) {
    (void)session;
    H2Conn *h2 = (H2Conn *)user_data;
    if ((frame->hd.type == NGHTTP2_HEADERS || frame->hd.type == NGHTTP2_DATA) &&
        (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) != 0) {
        H2Request *r = h2_find_request(h2, frame->hd.stream_id);
        if (r != NULL) {
            int rc = h2_handle_request(h2->worker, h2, r);
            if (rc != 0) return rc;
        }
    }
    return 0;
}

static int h2_on_stream_close(nghttp2_session *session, int32_t stream_id,
                              uint32_t error_code, void *user_data) {
    (void)error_code;
    H2Response *resp = (H2Response *)nghttp2_session_get_stream_user_data(session, stream_id);
    if (resp != NULL) {
        free(resp->body);
        free(resp);
    }
    H2Conn *h2 = (H2Conn *)user_data;
    if (h2 != NULL) {
        H2Request **pp = &h2->requests;
        while (*pp != NULL) {
            if ((*pp)->stream_id == stream_id) {
                H2Request *r = *pp;
                *pp = r->next;
                free(r->body);
                free(r);
                break;
            }
            pp = &(*pp)->next;
        }
    }
    return 0;
}

static void http_h2_cleanup(HttpConn *c) {
    if (c == NULL || c->h2 == NULL) return;
    H2Conn *h2 = (H2Conn *)c->h2;
    GC_remove_roots(&h2->pending, &h2->pending + 1);
    if (h2->session != NULL) nghttp2_session_del(h2->session);
    H2Request *r = h2->requests;
    while (r != NULL) {
        H2Request *next = r->next;
        free(r->body);
        free(r);
        r = next;
    }
    free(h2);
    c->h2 = NULL;
}

static int h2_init(HttpWorker *w, HttpConn *c) {
    (void)w;
    H2Conn *h2 = (H2Conn *)calloc(1, sizeof(H2Conn));
    if (h2 == NULL) return 0;
    nghttp2_session_callbacks *cbs = NULL;
    if (nghttp2_session_callbacks_new(&cbs) != 0) {
        free(h2);
        return 0;
    }
    nghttp2_session_callbacks_set_on_begin_headers_callback(cbs, h2_on_begin_headers);
    nghttp2_session_callbacks_set_on_header_callback(cbs, h2_on_header);
    nghttp2_session_callbacks_set_on_frame_recv_callback(cbs, h2_on_frame_recv);
    nghttp2_session_callbacks_set_on_data_chunk_recv_callback(cbs, h2_on_data_chunk);
    nghttp2_session_callbacks_set_on_stream_close_callback(cbs, h2_on_stream_close);
    h2->server = w->server;
    h2->worker = w;
    h2->conn = c;
    if (nghttp2_session_server_new(&h2->session, cbs, h2) != 0) {
        nghttp2_session_callbacks_del(cbs);
        free(h2);
        return 0;
    }
    nghttp2_session_callbacks_del(cbs);
    c->h2 = h2;
    GC_add_roots(&h2->pending, &h2->pending + 1);
    nghttp2_settings_entry iv[1] = { { NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS, 100 } };
    if (nghttp2_submit_settings(h2->session, NGHTTP2_FLAG_NONE, iv, 1) != 0) {
        http_h2_cleanup(c);
        return 0;
    }
    return 1;
}

static int http2_preface_check(HttpConn *c) {
    static const char preface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    const size_t plen = 24;
    if (c->rlen >= plen) {
        return memcmp(c->rbuf, preface, plen) == 0 ? 1 : 0;
    }
    if (memcmp(c->rbuf, preface, c->rlen) == 0) return -1; /* need more bytes */
    return 0;
}

static int http_h2_feed(HttpWorker *w, HttpConn *c) {
    H2Conn *h2 = (H2Conn *)c->h2;
    if (h2 == NULL) return -1;
    if (h2->server == NULL) h2->server = w->server;
    ssize_t n = nghttp2_session_mem_recv(h2->session, (const uint8_t *)c->rbuf, c->rlen);
    if (n < 0) return -1;
    c->rlen = 0;
    if (h2_flush(w, c) != 0) return -1;
    return 0;
}

static int http_finish_response(HttpWorker *w, HttpConn *c, _Atomic int64_t *completed,
                                 int64_t max_requests, atomic_int *stop) {
    int64_t done = atomic_fetch_add(completed, 1) + 1;
    if (max_requests > 0 && done >= max_requests) {
        atomic_store(stop, 1);
        conn_close(w, c);
        return 0;
    }
    if (!c->keep_alive) {
        conn_close(w, c);
        return 0;
    }
    if (c->owned_resp != NULL) {
        free(c->owned_resp);
        c->owned_resp = NULL;
    }
    if (c->owned_body != NULL) {
        free(c->owned_body);
        c->owned_body = NULL;
        c->owned_body_len = 0;
    }
    c->resp = NULL;
    c->resp_len = 0;
    c->resp_off = 0;
    c->resp_body = NULL;
    c->resp_body_len = 0;
    c->resp_body_off = 0;
    if (c->want_write) {
        c->want_write = 0;
        struct epoll_event ev;
        memset(&ev, 0, sizeof(ev));
        ev.events = EPOLLIN;
        ev.data.ptr = c;
        epoll_ctl(w->epfd, EPOLL_CTL_MOD, c->fd, &ev);
    }
    return 1;
}

static int http_handle_conn(HttpWorker *w, HttpConn *c, _Atomic int64_t *completed, int64_t max_requests, atomic_int *stop) {
    if (c->async_pending) return 1;
    if (c->http2) {
        if (c->rlen > 0 && http_h2_feed(w, c) != 0) {
            conn_close(w, c);
            return 0;
        }
        return 1;
    }
    if (w->server->http2_enabled && c->rlen > 0 && c->resp == NULL) {
        int chk = http2_preface_check(c);
        if (chk == 1) {
            c->http2 = 1;
            if (!h2_init(w, c) || http_h2_feed(w, c) != 0) {
                conn_close(w, c);
                return 0;
            }
            return 1;
        }
        if (chk == -1) return 1;
    }
    for (;;) {
        if (c->resp != NULL) {
            int sent = http_try_send(w, c);
            if (sent < 0) {
                conn_close(w, c);
                return 0;
            }
            if (sent == 0) return 1;
            if (!http_finish_response(w, c, completed, max_requests, stop)) return 0;
            if (c->rlen == 0) return 1;
            continue;
        }
        if (c->rlen > 0) {
            int rc = http_parse_request(w, c);
            if (rc < 0) return 0;
            if (rc == 3) return 0;
            if (rc == 4) return 1;
            if (rc == 2) {
                if (!http_finish_response(w, c, completed, max_requests, stop)) return 0;
                if (c->rlen == 0) return 1;
                continue;
            }
            if (rc > 0) continue;
        }
        if (c->want_write) {
            c->want_write = 0;
            struct epoll_event ev;
            memset(&ev, 0, sizeof(ev));
            ev.events = EPOLLIN;
            ev.data.ptr = c;
            epoll_ctl(w->epfd, EPOLL_CTL_MOD, c->fd, &ev);
        }
        return 1;
    }
}

static void http_clear_stream_state(HttpConn *c) {
    if (c == NULL) return;
    c->streaming_mode = 0;
    c->stream_proc = NULL;
    free(c->stream_content_type);
    free(c->stream_headers);
    free(c->stream_ws_accept);
    c->stream_content_type = NULL;
    c->stream_headers = NULL;
    c->stream_ws_accept = NULL;
}

static void http_async_complete(HttpWorker *w, HttpAsyncJob *job, _Atomic int64_t *completed,
                                int64_t max_requests, atomic_int *stop) {
    if (job->protocol == 1) {
        h2_async_complete(w, job);
        if (job->owned_body != NULL) {
            free(job->owned_body);
            job->owned_body = NULL;
        }
        stone_owned_free_list(job->detached_owned);
        job->detached_owned = NULL;
        stone_arena_free_detached(job->detached_arena);
        job->detached_arena = NULL;
        return;
    }
    HttpConn *c = job->conn;
    if (c == NULL || c->async_job != job || !c->async_pending) {
        if (job->owned_body != NULL) {
            free(job->owned_body);
            job->owned_body = NULL;
        }
        stone_owned_free_list(job->detached_owned);
        job->detached_owned = NULL;
        stone_arena_free_detached(job->detached_arena);
        job->detached_arena = NULL;
        return;
    }
    HttpServer *s = w->server;
    if (job->failed) {
        http_clear_stream_state(c);
        job->res.status = 500;
        job->res.content_type = s->default_content_type;
        job->res.body = stone_str_new("Internal Server Error", 21);
        job->res.headers = s->empty_str;
    }
    if (c->streaming_mode != 0) {
        void *detached = job->detached_arena;
        void *detached_owned = job->detached_owned;
        job->detached_arena = NULL;
        job->detached_owned = NULL;
        if (!http_spawn_stream(c, detached, detached_owned)) {
            conn_clear_async(c);
            conn_close(w, c);
            return;
        }
        conn_clear_async(c);
        conn_detach(w, c);
        return;
    }
    int status = (int)job->res.status;
    if (status <= 0) status = 200;
    void *ct = job->res.content_type != NULL ? job->res.content_type : s->default_content_type;
    void *bd = job->res.body != NULL ? job->res.body : s->empty_str;
    void *eh = job->res.headers != NULL ? job->res.headers : s->empty_str;
    http_prepare_response(c, status, ct, bd, eh, job->path);
    if (job->owned_body != NULL) {
        if (c->resp_body == job->owned_body) {
            c->owned_body = job->owned_body;
            c->owned_body_len = job->owned_body_len;
        } else {
            free(job->owned_body);
        }
        job->owned_body = NULL;
        job->owned_body_len = 0;
    }
    int sent = http_try_send(w, c);
    stone_owned_free_list(job->detached_owned);
    job->detached_owned = NULL;
    stone_arena_free_detached(job->detached_arena);
    job->detached_arena = NULL;
    if (sent < 0) {
        conn_clear_async(c);
        conn_close(w, c);
        return;
    }
    size_t consumed = job->consumed;
    size_t remain = c->rlen > consumed ? c->rlen - consumed : 0;
    if (remain > 0) memmove(c->rbuf, c->rbuf + consumed, remain);
    c->rlen = remain;
    c->keep_alive = job->keep_alive;
    conn_clear_async(c);
    if (sent == 1) {
        if (!http_finish_response(w, c, completed, max_requests, stop)) return;
        if (c->rlen > 0) {
            (void)http_handle_conn(w, c, completed, max_requests, stop);
        }
    }
}

static void http_async_process_ready(HttpWorker *w, _Atomic int64_t *completed,
                                     int64_t max_requests, atomic_int *stop) {
    HttpWorkerShared *sh = w->shared;
    if (sh == NULL) return;
    uint64_t v;
    while (read(sh->wake_fd, &v, sizeof(v)) > 0) {}
    for (;;) {
        pthread_mutex_lock(&sh->mu);
        HttpAsyncJob *job = sh->head;
        if (job != NULL) {
            sh->head = job->next_ready;
            if (sh->head == NULL) sh->tail = NULL;
            job->next_ready = NULL;
        }
        pthread_mutex_unlock(&sh->mu);
        if (job == NULL) break;
        http_async_complete(w, job, completed, max_requests, stop);
    }
}

static void http_worker_shutdown(HttpWorker *w, HttpWorkerShared *shared) {
    pthread_mutex_lock(&shared->mu);
    shared->closed = 1;
    pthread_mutex_unlock(&shared->mu);
    for (HttpConn *c = w->conns; c != NULL; c = c->next) {
        if (c->async_job != NULL && c->async_job->pid > 0) {
            stone_process_kill_pid(c->async_job->pid);
        }
        if (c->h2 != NULL) {
            H2Conn *h2 = (H2Conn *)c->h2;
            HttpH2Pending *p = h2->pending;
            while (p != NULL) {
                if (p->job != NULL && p->job->pid > 0) stone_process_kill_pid(p->job->pid);
                p = p->next;
            }
        }
    }
    pthread_mutex_lock(&shared->mu);
    while (shared->inflight > 0) {
        pthread_cond_wait(&shared->cond, &shared->mu);
    }
    shared->head = NULL;
    shared->tail = NULL;
    pthread_mutex_unlock(&shared->mu);
    while (w->conns != NULL) {
        HttpConn *c = w->conns;
        conn_close_final(w, c);
    }
}

typedef struct HttpRunShared {
    _Atomic int64_t completed;
    atomic_int stop;
    int64_t max_requests;
} HttpRunShared;

static void http_worker_run(HttpWorker *w, HttpRunShared *shared) {
    HttpServer *s = w->server;
    struct epoll_event events[128];
    HttpWorkerShared worker_shared;
    memset(&worker_shared, 0, sizeof(worker_shared));
    pthread_mutex_init(&worker_shared.mu, NULL);
    pthread_cond_init(&worker_shared.cond, NULL);
    worker_shared.wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (worker_shared.wake_fd < 0) {
        std_panicf("Std::Http.run: eventfd failed: %s", strerror(errno));
    }
    w->shared = &worker_shared;
    if ((w->epfd = epoll_create1(EPOLL_CLOEXEC)) < 0) {
        std_panicf("Std::Http.run: epoll_create1 failed: %s", strerror(errno));
    }
    struct epoll_event wev;
    memset(&wev, 0, sizeof(wev));
    wev.events = EPOLLIN;
    wev.data.ptr = &w->wake_token;
    if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, worker_shared.wake_fd, &wev) != 0) {
        std_panicf("Std::Http.run: epoll wake_ctl failed: %s", strerror(errno));
    }
    struct epoll_event lev;
    memset(&lev, 0, sizeof(lev));
    lev.events = EPOLLIN;
#ifdef EPOLLEXCLUSIVE
    lev.events |= EPOLLEXCLUSIVE;
#endif
    lev.data.ptr = s;
    if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, s->listen_fd, &lev) != 0) {
#ifdef EPOLLEXCLUSIVE
        lev.events = EPOLLIN;
        lev.data.ptr = s;
        if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, s->listen_fd, &lev) != 0) {
            std_panicf("Std::Http.run: epoll_ctl failed: %s", strerror(errno));
        }
#else
        std_panicf("Std::Http.run: epoll_ctl failed: %s", strerror(errno));
#endif
    }
    int timeout = shared->max_requests > 0 ? 50 : -1;
    while (!atomic_load(&shared->stop)) {
        int n = epoll_wait(w->epfd, events, 128, timeout);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        int wake_seen = 0;
        for (int i = 0; i < n; i++) {
            if (events[i].data.ptr == &w->wake_token) {
                wake_seen = 1;
                continue;
            }
            if (events[i].data.ptr == s) {
                for (;;) {
                    struct sockaddr_storage peer_addr;
                    socklen_t peer_len = sizeof(peer_addr);
                    int cfd = accept4(s->listen_fd, (struct sockaddr *)&peer_addr, &peer_len, SOCK_NONBLOCK | SOCK_CLOEXEC);
                    if (cfd < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        if (errno == EINTR) continue;
                        break;
                    }
                    int one = 1;
                    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                    HttpConn *c = (HttpConn *)calloc(1, sizeof(HttpConn));
                    if (c == NULL) {
                        close(cfd);
                        continue;
                    }
                    c->rbuf = (char *)malloc(HTTP_RBUF_SIZE);
                    if (c->rbuf == NULL) {
                        free(c);
                        close(cfd);
                        continue;
                    }
                    c->rcap = HTTP_RBUF_SIZE;
                    c->fd = cfd;
                    c->peer_ip[0] = '\0';
                    if (peer_addr.ss_family == AF_INET) {
                        inet_ntop(AF_INET, &((struct sockaddr_in *)&peer_addr)->sin_addr, c->peer_ip, sizeof(c->peer_ip));
                    } else if (peer_addr.ss_family == AF_INET6) {
                        inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&peer_addr)->sin6_addr, c->peer_ip, sizeof(c->peer_ip));
                    }
                    c->next = w->conns;
                    w->conns = c;
                    struct epoll_event ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.events = EPOLLIN;
                    ev.data.ptr = c;
                    if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, cfd, &ev) != 0) {
                        conn_close(w, c);
                    }
                }
                continue;
            }
            HttpConn *c = (HttpConn *)events[i].data.ptr;
            if (c->async_pending || c->closing) continue;
            if ((events[i].events & (EPOLLERR | EPOLLHUP)) != 0) {
                conn_close(w, c);
                continue;
            }
            int alive = 1;
            if ((events[i].events & EPOLLIN) != 0 && c->resp == NULL) {
                if (c->rlen >= c->rcap) {
                    if (c->rcap >= HTTP_MAX_BODY + HTTP_RBUF_SIZE) {
                        conn_close(w, c);
                        alive = 0;
                    } else {
                        size_t ncap = c->rcap * 2;
                        if (ncap > HTTP_MAX_BODY + HTTP_RBUF_SIZE) ncap = HTTP_MAX_BODY + HTTP_RBUF_SIZE;
                        char *nb = (char *)realloc(c->rbuf, ncap);
                        if (nb == NULL) {
                            conn_close(w, c);
                            alive = 0;
                        } else {
                            c->rbuf = nb;
                            c->rcap = ncap;
                        }
                    }
                }
                if (alive) {
                    ssize_t got = recv(c->fd, c->rbuf + c->rlen, c->rcap - c->rlen, 0);
                    if (got > 0) {
                        c->rlen += (size_t)got;
                    } else if (got == 0) {
                        conn_close(w, c);
                        alive = 0;
                    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        conn_close(w, c);
                        alive = 0;
                    }
                }
            }
            if (!alive) continue;
            if (http_handle_conn(w, c, &shared->completed, shared->max_requests, &shared->stop) == 0) {
                if (atomic_load(&shared->stop)) break;
                continue;
            }
            if (atomic_load(&shared->stop)) break;
        }
        if (wake_seen) {
            http_async_process_ready(w, &shared->completed, shared->max_requests, &shared->stop);
        }
    }
    http_worker_shutdown(w, &worker_shared);
    close(worker_shared.wake_fd);
    pthread_cond_destroy(&worker_shared.cond);
    pthread_mutex_destroy(&worker_shared.mu);
    if (w->epfd >= 0) close(w->epfd);
}

typedef struct HttpWorkerArg {
    HttpWorker worker;
    HttpRunShared *shared;
} HttpWorkerArg;

static void *http_worker_thread(void *arg) {
    HttpWorkerArg *a = (HttpWorkerArg *)arg;
    http_worker_run(&a->worker, a->shared);
    return NULL;
}

void stone_http_run(int64_t server, int64_t max_requests) {
    HttpServer *s = http_server(server);
    long nworkers = sysconf(_SC_NPROCESSORS_ONLN);
    if (nworkers < 1) nworkers = 1;
    if (nworkers > 8) nworkers = 8;
    const char *env = getenv("STONE_HTTP_WORKERS");
    if (env != NULL && atoi(env) > 0) nworkers = atoi(env);
    if (nworkers > 64) nworkers = 64;
    HttpRunShared shared;
    atomic_init(&shared.completed, 0);
    atomic_init(&shared.stop, 0);
    shared.max_requests = max_requests;
    if (nworkers == 1) {
        HttpWorker w;
        memset(&w, 0, sizeof(w));
        w.server = s;
        http_worker_run(&w, &shared);
        return;
    }
    HttpWorkerArg *args = (HttpWorkerArg *)calloc((size_t)nworkers, sizeof(HttpWorkerArg));
    pthread_t *threads = (pthread_t *)calloc((size_t)nworkers, sizeof(pthread_t));
    if (args == NULL || threads == NULL) abort();
    int started = 0;
    for (long i = 0; i < nworkers; i++) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].worker.server = s;
        args[i].worker.epfd = -1;
        args[i].shared = &shared;
        if (GC_pthread_create(&threads[i], NULL, http_worker_thread, &args[i]) != 0) {
            break;
        }
        started++;
    }
    if (started == 0) {
        HttpWorker w;
        memset(&w, 0, sizeof(w));
        w.server = s;
        http_worker_run(&w, &shared);
    } else {
        for (int i = 0; i < started; i++) pthread_join(threads[i], NULL);
    }
    free(args);
    free(threads);
}

void stone_http_close(int64_t server) {
    HttpServer *s = (HttpServer *)(intptr_t)server;
    if (s == NULL || s->magic != HTTP_MAGIC) return;
    if (s->listen_fd >= 0) close(s->listen_fd);
    free(s->page_cache_prefix);
    s->page_cache_prefix = NULL;
    GC_remove_roots(&s->empty_str, &s->default_content_type + 1);
    s->magic = 0;
    free(s);
}

/* ================================================================== */
/* Image variants (ImageMagick pipeline for wrestling admin uploads)  */
/* ================================================================== */

static void img_shell_quote(const char *s, char *out, size_t cap) {
    size_t o = 0;
    if (o + 1 < cap) out[o++] = '\'';
    for (const char *p = s; *p && o + 5 < cap; p++) {
        if (*p == '\'') {
            out[o++] = '\''; out[o++] = '\\'; out[o++] = '\''; out[o++] = '\''; out[o++] = '\'';
        } else {
            out[o++] = *p;
        }
    }
    if (o + 1 < cap) out[o++] = '\'';
    out[o] = '\0';
}

static int img_json_number(const char *json, const char *key, double *out) {
    if (json == NULL) return 0;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (p == NULL) return 0;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (*p != ':') return 0;
    p++;
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p) return 0;
    *out = v;
    return 1;
}

typedef struct ImgCrop {
    double x, y, w, h;
    int has_max;
    int max_width;
} ImgCrop;

static int img_parse_crop(const char *json, ImgCrop *c) {
    memset(c, 0, sizeof(*c));
    c->x = 0.0; c->y = 0.0; c->w = 1.0; c->h = 1.0;
    if (json == NULL || *json == '\0') return 1;
    double v = 0;
    if (!img_json_number(json, "x", &v)) return 0;
    c->x = v;
    if (!img_json_number(json, "y", &v)) return 0;
    c->y = v;
    if (!img_json_number(json, "width", &v)) return 0;
    c->w = v;
    if (!img_json_number(json, "height", &v)) return 0;
    c->h = v;
    if (c->x < 0) c->x = 0;
    if (c->x > 1) c->x = 1;
    if (c->y < 0) c->y = 0;
    if (c->y > 1) c->y = 1;
    if (c->w < 0) c->w = 0;
    if (c->w > 1.0 - c->x) c->w = 1.0 - c->x;
    if (c->h < 0) c->h = 0;
    if (c->h > 1.0 - c->y) c->h = 1.0 - c->y;
    if (c->w < 0.01 || c->h < 0.01) return 2;
    if (img_json_number(json, "max_width", &v)) {
        int mw = (int)llround(v);
        if (mw < 1) mw = 1;
        if (mw > 3840) mw = 3840;
        c->has_max = 1;
        c->max_width = mw;
    }
    return 1;
}

static int img_clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static size_t img_append(char *buf, size_t *len, size_t cap, const char *s) {
    size_t n = strlen(s);
    if (*len + n + 1 > cap) n = cap - *len > 1 ? cap - *len - 1 : 0;
    if (n > 0) memcpy(buf + *len, s, n);
    *len += n;
    buf[*len] = '\0';
    return *len;
}

static void img_error_json(char *out, size_t cap, const char *msg) {
    char esc[512];
    size_t o = 0;
    for (const char *p = msg; *p && o + 2 < sizeof(esc); p++) {
        if (*p == '"' || *p == '\\') esc[o++] = '\\';
        esc[o++] = *p;
    }
    esc[o] = '\0';
    snprintf(out, cap, "{\"ok\":false,\"error\":\"%s\"}", esc);
}

void *stone_image_generate(void *src_path_v, void *out_dir_v, void *stem_v, void *ext_v,
                          void *desktop_json_v, void *mobile_json_v) {
    static const int widths_all[] = {80, 160, 260, 320, 640, 960, 1280, 1600, 1920, 2560, 3840};
    const char *src = str_data(src_path_v);
    const char *out_dir = str_data(out_dir_v);
    const char *stem = str_data(stem_v);
    const char *ext = str_data(ext_v);
    const char *dj = desktop_json_v ? str_data(desktop_json_v) : "";
    const char *mj = mobile_json_v ? str_data(mobile_json_v) : "";
    char result[32768];
    result[0] = '\0';
    ImgCrop dc, mc;
    int dc_rc = img_parse_crop(dj, &dc);
    int mc_rc = img_parse_crop(mj, &mc);
    if (dc_rc == 0 || mc_rc == 0) {
        img_error_json(result, sizeof(result), "Некорректные параметры кадрирования");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    if (dc_rc == 2 || mc_rc == 2) {
        img_error_json(result, sizeof(result), "Область кадрирования слишком мала");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    if (!stone_fs_exists((void *)stone_str_new(src, (int64_t)strlen(src)))) {
        img_error_json(result, sizeof(result), "Оригинал изображения не найден");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    char qsrc[4096], qout[4096];
    img_shell_quote(src, qsrc, sizeof(qsrc));
    img_shell_quote(out_dir, qout, sizeof(qout));
    char cmd[8192];
    snprintf(cmd, sizeof(cmd),
             "MAGICK_WIDTH_LIMIT=30000 MAGICK_HEIGHT_LIMIT=30000 MAGICK_MEMORY_LIMIT=1GiB "
             "MAGICK_MAP_LIMIT=2GiB MAGICK_DISK_LIMIT=4GiB MAGICK_TIME_LIMIT=60 "
             "magick %s -auto-orient -format '%%w %%h' info:", qsrc);
    void *capv = stone_fs_capture((void *)stone_str_new(cmd, (int64_t)strlen(cmd)));
    const char *captured = str_data(capv);
    int iw = 0, ih = 0;
    if (sscanf(captured, "%d %d", &iw, &ih) != 2 || iw <= 0 || ih <= 0) {
        img_error_json(result, sizeof(result), "Unable to read image dimensions");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    if ((int64_t)iw * (int64_t)ih > 100000000LL) {
        img_error_json(result, sizeof(result), "Слишком большое разрешение изображения");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    ImgCrop crops[2] = { dc, mc };
    const char *devices[2] = { "desktop", "mobile" };
    int rect_x[2], rect_y[2], rect_w[2], rect_h[2], maxw[2], nwidths[2];
    int wlist[2][16];
    for (int d = 0; d < 2; d++) {
        int w = img_clampi((int)llround(iw * crops[d].w), 1, iw);
        int h = img_clampi((int)llround(ih * crops[d].h), 1, ih);
        int x = img_clampi((int)llround(iw * crops[d].x), 0, iw - w);
        int y = img_clampi((int)llround(ih * crops[d].y), 0, ih - h);
        int lim = crops[d].has_max ? crops[d].max_width : 3840;
        int mx = w < lim ? w : lim;
        if (mx > 3840) mx = 3840;
        rect_x[d] = x; rect_y[d] = y; rect_w[d] = w; rect_h[d] = h; maxw[d] = mx;
        int nw = 0;
        for (size_t k = 0; k < sizeof(widths_all) / sizeof(widths_all[0]); k++) {
            if (widths_all[k] < mx) wlist[d][nw++] = widths_all[k];
        }
        int found = 0;
        for (int k = 0; k < nw; k++) if (wlist[d][k] == mx) found = 1;
        if (!found) wlist[d][nw++] = mx;
        for (int a = 0; a < nw; a++) for (int b = a + 1; b < nw; b++) {
            if (wlist[d][b] < wlist[d][a]) { int t = wlist[d][a]; wlist[d][a] = wlist[d][b]; wlist[d][b] = t; }
        }
        nwidths[d] = nw;
    }
    char variant_stem[512];
    snprintf(variant_stem, sizeof(variant_stem), "%s.responsive-%s-m%d-d%d", stem, ext, maxw[1], maxw[0]);
    for (int d = 0; d < 2; d++) {
        size_t cl = 0;
        cmd[0] = '\0';
        img_append(cmd, &cl, sizeof(cmd),
                   "MAGICK_WIDTH_LIMIT=30000 MAGICK_HEIGHT_LIMIT=30000 MAGICK_MEMORY_LIMIT=1GiB "
                   "MAGICK_MAP_LIMIT=2GiB MAGICK_DISK_LIMIT=4GiB MAGICK_TIME_LIMIT=60 magick ");
        img_append(cmd, &cl, sizeof(cmd), qsrc);
        char part[512];
        snprintf(part, sizeof(part), " -auto-orient -crop %dx%d+%d+%d +repage -colorspace sRGB -strip",
                 rect_w[d], rect_h[d], rect_x[d], rect_y[d]);
        img_append(cmd, &cl, sizeof(cmd), part);
        for (int k = 0; k < nwidths[d]; k++) {
            char outfile[4096], qoutf[4096];
            snprintf(outfile, sizeof(outfile), "%s/%s-%s-%dw.webp", out_dir, variant_stem, devices[d], wlist[d][k]);
            img_shell_quote(outfile, qoutf, sizeof(qoutf));
            char rsz[64];
            snprintf(rsz, sizeof(rsz), "'%dx>'", wlist[d][k]);
            img_append(cmd, &cl, sizeof(cmd), " '(' +clone -resize ");
            img_append(cmd, &cl, sizeof(cmd), rsz);
            img_append(cmd, &cl, sizeof(cmd), " -quality 80 -define 'webp:method=6' -write ");
            img_append(cmd, &cl, sizeof(cmd), qoutf);
            img_append(cmd, &cl, sizeof(cmd), " +delete ')'");
        }
        img_append(cmd, &cl, sizeof(cmd), " null:");
        if (!stone_fs_run((void *)stone_str_new(cmd, (int64_t)strlen(cmd)))) {
            img_error_json(result, sizeof(result), "Не удалось обработать изображение");
            return stone_str_new(result, (int64_t)strlen(result));
        }
    }
    char vjson[16384];
    size_t vl = 0;
    vjson[0] = '\0';
    img_append(vjson, &vl, sizeof(vjson), "{");
    int first = 1;
    for (int d = 0; d < 2; d++) {
        for (int k = 0; k < nwidths[d]; k++) {
            if (!first) img_append(vjson, &vl, sizeof(vjson), ",");
            first = 0;
            char kv[1024];
            snprintf(kv, sizeof(kv), "\"%s_%dw\":\"/uploads/blobs/%s-%s-%dw.webp\"",
                     devices[d], wlist[d][k], variant_stem, devices[d], wlist[d][k]);
            img_append(vjson, &vl, sizeof(vjson), kv);
        }
    }
    int fallback = 0;
    for (int k = 0; k < nwidths[0]; k++) if (wlist[0][k] <= 1280) fallback = wlist[0][k];
    if (fallback > 0) {
        char kv[1024];
        if (!first) img_append(vjson, &vl, sizeof(vjson), ",");
        first = 0;
        snprintf(kv, sizeof(kv), "\"compressed\":\"/uploads/blobs/%s-desktop-%dw.webp\"", variant_stem, fallback);
        img_append(vjson, &vl, sizeof(vjson), kv);
    }
    int thumb = 0;
    for (int k = 0; k < nwidths[0]; k++) if (wlist[0][k] <= 320) thumb = wlist[0][k];
    if (thumb > 0) {
        char kv[1024];
        if (!first) img_append(vjson, &vl, sizeof(vjson), ",");
        snprintf(kv, sizeof(kv), "\"thumb\":\"/uploads/blobs/%s-desktop-%dw.webp\"", variant_stem, thumb);
        img_append(vjson, &vl, sizeof(vjson), kv);
    }
    img_append(vjson, &vl, sizeof(vjson), "}");
    char cjson[4096];
    size_t cl2 = 0;
    cjson[0] = '\0';
    char tmp[1024];
    img_append(cjson, &cl2, sizeof(cjson), "{\"desktop\":{\"x\":");
    snprintf(tmp, sizeof(tmp), "%.6f,\"y\":%.6f,\"width\":%.6f,\"height\":%.6f", dc.x, dc.y, dc.w, dc.h);
    img_append(cjson, &cl2, sizeof(cjson), tmp);
    if (dc.has_max) {
        snprintf(tmp, sizeof(tmp), ",\"max_width\":%d", dc.max_width);
        img_append(cjson, &cl2, sizeof(cjson), tmp);
    }
    img_append(cjson, &cl2, sizeof(cjson), "},\"mobile\":{\"x\":");
    snprintf(tmp, sizeof(tmp), "%.6f,\"y\":%.6f,\"width\":%.6f,\"height\":%.6f", mc.x, mc.y, mc.w, mc.h);
    img_append(cjson, &cl2, sizeof(cjson), tmp);
    if (mc.has_max) {
        snprintf(tmp, sizeof(tmp), ",\"max_width\":%d", mc.max_width);
        img_append(cjson, &cl2, sizeof(cjson), tmp);
    }
    snprintf(tmp, sizeof(tmp), "},\"source_width\":%d,\"source_height\":%d}", iw, ih);
    img_append(cjson, &cl2, sizeof(cjson), tmp);
    snprintf(result, sizeof(result), "{\"ok\":true,\"variants\":%s,\"crops\":%s}", vjson, cjson);
    (void)qout;
    return stone_str_new(result, (int64_t)strlen(result));
}


/* Generic image processing for Mountain::Uploader (crop/resize/quality). */
static int img_range(const char *json, const char *key, const char **os, const char **oe) {
    if (json == NULL) return 0;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (p == NULL) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '{') return 0;
    const char *start = p;
    int depth = 0, in_str = 0, esc = 0;
    for (; *p; p++) {
        char c = *p;
        if (in_str) {
            if (esc) esc = 0;
            else if (c == '\\') esc = 1;
            else if (c == '"') in_str = 0;
        } else if (c == '"') in_str = 1;
        else if (c == '{') depth++;
        else if (c == '}') {
            depth--;
            if (depth == 0) {
                *os = start;
                *oe = p + 1;
                return 1;
            }
        }
    }
    return 0;
}

static int img_range_num(const char *s, const char *e, const char *key, double *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (p == NULL || p >= e) return 0;
    p += strlen(pat);
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= e || *p != ':') return 0;
    p++;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p || end > e) return 0;
    *out = v;
    return 1;
}

static int img_range_str(const char *s, const char *e, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (p == NULL || p >= e) return 0;
    p += strlen(pat);
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= e || *p != ':') return 0;
    p++;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= e || *p != '"') return 0;
    p++;
    size_t o = 0;
    while (p < e && *p != '"') {
        if (*p == '\\' && p + 1 < e) p++;
        if (o + 1 < cap) out[o++] = *p;
        p++;
    }
    out[o] = '\0';
    return o > 0;
}

static int img_range_bool(const char *s, const char *e, const char *key, int fallback) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (p == NULL || p >= e) return fallback;
    p += strlen(pat);
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= e || *p != ':') return fallback;
    p++;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p + 4 <= e && strncmp(p, "true", 4) == 0) return 1;
    if (p + 5 <= e && strncmp(p, "false", 5) == 0) return 0;
    return (*p == '1') ? 1 : 0;
}

void *stone_image_process(void *src_path_v, void *dst_path_v, void *options_v) {
    const char *src = str_data(src_path_v);
    const char *dst = str_data(dst_path_v);
    const char *opts = options_v ? str_data(options_v) : "";
    char result[8192];
    result[0] = '\0';
    if (src == NULL || src[0] == '\0' || dst == NULL || dst[0] == '\0') {
        img_error_json(result, sizeof(result), "Пути исходного и целевого файла обязательны");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    void *src_handle = stone_str_new(src, (int64_t)strlen(src));
    if (!stone_fs_exists(src_handle)) {
        img_error_json(result, sizeof(result), "Исходный файл не найден");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    char qsrc[4096], qdst[4096];
    img_shell_quote(src, qsrc, sizeof(qsrc));
    img_shell_quote(dst, qdst, sizeof(qdst));
    int auto_orient = img_range_bool(opts, opts + strlen(opts), "auto_orient", 1);
    int strip = img_range_bool(opts, opts + strlen(opts), "strip", 1);
    double qv = 85.0;
    if (img_json_number(opts, "quality", &qv)) {
        if (qv < 1) qv = 1;
        if (qv > 100) qv = 100;
    }
    char format[32];
    format[0] = '\0';
    img_range_str(opts, opts + strlen(opts), "format", format, sizeof(format));
    size_t fl = strlen(format);
    for (size_t k = 0; k < fl; k++) {
        if (format[k] >= 'A' && format[k] <= 'Z') format[k] = (char)(format[k] + 32);
    }
    if (strcmp(format, "jpeg") == 0) strcpy(format, "jpg");

    int has_crop = 0;
    int crop_x = 0, crop_y = 0, crop_w = 0, crop_h = 0;
    const char *cs = NULL, *ce = NULL;
    if (img_range(opts, "crop", &cs, &ce)) {
        double x = 0, y = 0, w = 0, h = 0;
        if (!img_range_num(cs, ce, "x", &x) || !img_range_num(cs, ce, "y", &y) ||
            !img_range_num(cs, ce, "width", &w) || !img_range_num(cs, ce, "height", &h)) {
            img_error_json(result, sizeof(result), "Некорректные параметры кадрирования");
            return stone_str_new(result, (int64_t)strlen(result));
        }
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x > 1) x = 1;
        if (y > 1) y = 1;
        if (w <= 0 || h <= 0 || x + w > 1.0001 || y + h > 1.0001) {
            img_error_json(result, sizeof(result), "Область кадрирования выходит за границы изображения");
            return stone_str_new(result, (int64_t)strlen(result));
        }
        has_crop = 1;
        char cmd[8192];
        snprintf(cmd, sizeof(cmd),
                 "MAGICK_WIDTH_LIMIT=30000 MAGICK_HEIGHT_LIMIT=30000 MAGICK_MEMORY_LIMIT=1GiB "
                 "MAGICK_MAP_LIMIT=2GiB MAGICK_DISK_LIMIT=4GiB MAGICK_TIME_LIMIT=60 magick %s %s -format '%%w %%h' info:",
                 qsrc, auto_orient ? "-auto-orient" : "");
        void *capv = stone_fs_capture((void *)stone_str_new(cmd, (int64_t)strlen(cmd)));
        int iw = 0, ih = 0;
        if (sscanf(str_data(capv), "%d %d", &iw, &ih) != 2 || iw <= 0 || ih <= 0) {
            img_error_json(result, sizeof(result), "Unable to read image dimensions");
            return stone_str_new(result, (int64_t)strlen(result));
        }
        crop_w = img_clampi((int)llround(iw * w), 1, iw);
        crop_h = img_clampi((int)llround(ih * h), 1, ih);
        crop_x = img_clampi((int)llround(iw * x), 0, iw - crop_w);
        crop_y = img_clampi((int)llround(ih * y), 0, ih - crop_h);
    }

    int has_resize = 0;
    int rw = 0, rh = 0, allow_upscale = 0;
    char mode[32];
    strcpy(mode, "inside");
    const char *rs = NULL, *re = NULL;
    if (img_range(opts, "resize", &rs, &re)) {
        double wv = 0, hv = 0;
        int has_w = img_range_num(rs, re, "width", &wv);
        int has_h = img_range_num(rs, re, "height", &hv);
        if (!has_w && !has_h) {
            img_error_json(result, sizeof(result), "Параметры resize требуют width или height");
            return stone_str_new(result, (int64_t)strlen(result));
        }
        rw = has_w ? (int)llround(wv) : 0;
        rh = has_h ? (int)llround(hv) : 0;
        if (rw < 0) rw = 0;
        if (rh < 0) rh = 0;
        if (rw == 0 && rh == 0) {
            img_error_json(result, sizeof(result), "Параметры resize должны быть больше нуля");
            return stone_str_new(result, (int64_t)strlen(result));
        }
        img_range_str(rs, re, "mode", mode, sizeof(mode));
        allow_upscale = img_range_bool(rs, re, "allow_upscale", 0);
        has_resize = 1;
    }

    char cmd[16384];
    size_t cl = 0;
    cmd[0] = '\0';
    img_append(cmd, &cl, sizeof(cmd),
               "MAGICK_WIDTH_LIMIT=30000 MAGICK_HEIGHT_LIMIT=30000 MAGICK_MEMORY_LIMIT=1GiB "
               "MAGICK_MAP_LIMIT=2GiB MAGICK_DISK_LIMIT=4GiB MAGICK_TIME_LIMIT=60 magick ");
    img_append(cmd, &cl, sizeof(cmd), qsrc);
    img_append(cmd, &cl, sizeof(cmd), " ");
    if (auto_orient) img_append(cmd, &cl, sizeof(cmd), "-auto-orient ");
    if (has_crop) {
        char part[256];
        snprintf(part, sizeof(part), "-crop %dx%d+%d+%d +repage ", crop_w, crop_h, crop_x, crop_y);
        img_append(cmd, &cl, sizeof(cmd), part);
    }
    if (has_resize) {
        char geom[128];
        if (rw > 0 && rh > 0) snprintf(geom, sizeof(geom), "%dx%d", rw, rh);
        else if (rw > 0) snprintf(geom, sizeof(geom), "%dx", rw);
        else snprintf(geom, sizeof(geom), "x%d", rh);
        if (strcmp(mode, "fill") == 0) {
            strncat(geom, "!", sizeof(geom) - strlen(geom) - 1);
        } else if (strcmp(mode, "cover") == 0) {
            strncat(geom, "^", sizeof(geom) - strlen(geom) - 1);
        } else if (strcmp(mode, "inside") == 0 && !allow_upscale) {
            strncat(geom, ">", sizeof(geom) - strlen(geom) - 1);
        }
        char qgeom[256];
        img_shell_quote(geom, qgeom, sizeof(qgeom));
        img_append(cmd, &cl, sizeof(cmd), "-resize ");
        img_append(cmd, &cl, sizeof(cmd), qgeom);
        img_append(cmd, &cl, sizeof(cmd), " ");
        if (strcmp(mode, "cover") == 0 && rw > 0 && rh > 0) {
            char part[256];
            snprintf(part, sizeof(part), "-gravity center -extent %dx%d ", rw, rh);
            img_append(cmd, &cl, sizeof(cmd), part);
        }
    }
    if (strip) img_append(cmd, &cl, sizeof(cmd), "-strip ");
    {
        char part[128];
        snprintf(part, sizeof(part), "-quality %d ", (int)llround(qv));
        img_append(cmd, &cl, sizeof(cmd), part);
    }
    if (strcmp(format, "webp") == 0) img_append(cmd, &cl, sizeof(cmd), "-define webp:method=6 ");
    img_append(cmd, &cl, sizeof(cmd), qdst);
    if (!stone_fs_run((void *)stone_str_new(cmd, (int64_t)strlen(cmd)))) {
        img_error_json(result, sizeof(result), "Не удалось обработать изображение");
        return stone_str_new(result, (int64_t)strlen(result));
    }
    int ow = 0, oh = 0;
    {
        char qcmd[8192];
        snprintf(qcmd, sizeof(qcmd),
                 "magick %s -format '%%w %%h' info:",
                 qdst);
        void *ocap = stone_fs_capture((void *)stone_str_new(qcmd, (int64_t)strlen(qcmd)));
        sscanf(str_data(ocap), "%d %d", &ow, &oh);
    }
    char esc_dst[4096];
    size_t eo = 0;
    for (const char *p = dst; *p && eo + 2 < sizeof(esc_dst); p++) {
        if (*p == '"' || *p == '\\') esc_dst[eo++] = '\\';
        esc_dst[eo++] = *p;
    }
    esc_dst[eo] = '\0';
    snprintf(result, sizeof(result),
             "{\"ok\":true,\"path\":\"%s\",\"width\":%d,\"height\":%d,\"quality\":%d,\"format\":\"%s\"}",
             esc_dst, ow, oh, (int)llround(qv), format);
    return stone_str_new(result, (int64_t)strlen(result));
}

/* ================================================================== */
/* Spec test framework runtime                                         */
/* ================================================================== */

#define SPEC_FAIL_PREFIX "__STONE_SPEC_FAILURE__:"
#define SPEC_PENDING_PREFIX "__STONE_SPEC_PENDING__:"

typedef struct SpecGroup {
    char *name;
    int parent;
    void **before_all;
    int before_all_count;
    int before_all_cap;
    void **after_all;
    int after_all_count;
    int after_all_cap;
    void **before_each;
    int before_each_count;
    int before_each_cap;
    void **after_each;
    int after_each_count;
    int after_each_cap;
} SpecGroup;

typedef struct SpecExample {
    char *name;
    int group;
    void *proc;
} SpecExample;

typedef struct SpecIssue {
    char *name;
    char *message;
} SpecIssue;

static SpecGroup *g_spec_groups = NULL;
static int g_spec_group_count = 0;
static int g_spec_group_cap = 0;
static SpecExample *g_spec_examples = NULL;
static int g_spec_example_count = 0;
static int g_spec_example_cap = 0;
static SpecIssue *g_spec_failures = NULL;
static int g_spec_failure_count = 0;
static int g_spec_failure_cap = 0;
static SpecIssue *g_spec_errors = NULL;
static int g_spec_error_count = 0;
static int g_spec_error_cap = 0;
static int g_spec_current_group = -1;
static int g_spec_had_activity = 0;
static int g_spec_finished = 0;

static void *spec_gc_array(void *p, size_t bytes) {
    if (p == NULL) return GC_MALLOC(bytes);
    return GC_REALLOC(p, bytes);
}

static char *spec_dup_bytes(const char *s, size_t len) {
    char *out = (char *)malloc(len + 1);
    if (out == NULL) abort();
    if (len > 0 && s != NULL) memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

static char *spec_dup_stone(void *s) {
    const char *d = str_data(s);
    int64_t n = str_len(s);
    return spec_dup_bytes(d, n > 0 ? (size_t)n : 0);
}

static int spec_env_enabled(const char *name) {
    const char *v = getenv(name);
    return v != NULL && v[0] != '\0' && strcmp(v, "0") != 0;
}

static int spec_add_group(const char *name, int parent) {
    if (g_spec_group_count == g_spec_group_cap) {
        g_spec_group_cap = g_spec_group_cap ? g_spec_group_cap * 2 : 8;
        g_spec_groups = (SpecGroup *)spec_gc_array(g_spec_groups,
            sizeof(SpecGroup) * (size_t)g_spec_group_cap);
    }
    int id = g_spec_group_count++;
    memset(&g_spec_groups[id], 0, sizeof(SpecGroup));
    g_spec_groups[id].name = spec_dup_bytes(name, strlen(name));
    g_spec_groups[id].parent = parent;
    return id;
}

static void spec_ensure_root(void) {
    if (g_spec_group_count == 0) {
        (void)spec_add_group("", -1);
        g_spec_current_group = 0;
    }
}

static void spec_push_hook(void ***arr, int *count, int *cap, void *proc) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = (void **)spec_gc_array(*arr, sizeof(void *) * (size_t)*cap);
    }
    (*arr)[(*count)++] = proc;
}

void stone_spec_begin_group(void *name) {
    g_spec_had_activity = 1;
    spec_ensure_root();
    char *n = spec_dup_stone(name);
    int parent = g_spec_current_group;
    int id = spec_add_group(n, parent);
    free(n);
    g_spec_current_group = id;
}

void stone_spec_end_group(void) {
    spec_ensure_root();
    if (g_spec_current_group > 0) {
        g_spec_current_group = g_spec_groups[g_spec_current_group].parent;
    }
}

void stone_spec_add_example(void *name, void *proc) {
    g_spec_had_activity = 1;
    spec_ensure_root();
    if (g_spec_example_count == g_spec_example_cap) {
        g_spec_example_cap = g_spec_example_cap ? g_spec_example_cap * 2 : 16;
        g_spec_examples = (SpecExample *)spec_gc_array(g_spec_examples,
            sizeof(SpecExample) * (size_t)g_spec_example_cap);
    }
    SpecExample *ex = &g_spec_examples[g_spec_example_count++];
    ex->name = spec_dup_stone(name);
    ex->group = g_spec_current_group;
    ex->proc = proc;
}

static void spec_add_hook_for_current(int which, void *proc) {
    g_spec_had_activity = 1;
    spec_ensure_root();
    SpecGroup *g = &g_spec_groups[g_spec_current_group];
    if (which == 0) spec_push_hook(&g->before_all, &g->before_all_count, &g->before_all_cap, proc);
    else if (which == 1) spec_push_hook(&g->after_all, &g->after_all_count, &g->after_all_cap, proc);
    else if (which == 2) spec_push_hook(&g->before_each, &g->before_each_count, &g->before_each_cap, proc);
    else spec_push_hook(&g->after_each, &g->after_each_count, &g->after_each_cap, proc);
}

void stone_spec_before_each(void *proc) { spec_add_hook_for_current(2, proc); }
void stone_spec_after_each(void *proc) { spec_add_hook_for_current(3, proc); }
void stone_spec_before_all(void *proc) { spec_add_hook_for_current(0, proc); }
void stone_spec_after_all(void *proc) { spec_add_hook_for_current(1, proc); }

static void stone_spec_raise_marked(const char *prefix, const char *msg, int64_t msg_len) {
    size_t plen = strlen(prefix);
    char *buf = (char *)malloc(plen + (size_t)msg_len + 1);
    if (buf == NULL) abort();
    memcpy(buf, prefix, plen);
    if (msg_len > 0) memcpy(buf + plen, msg, (size_t)msg_len);
    buf[plen + (size_t)msg_len] = '\0';
    stone_exc_raise(stone_str_new(buf, (int64_t)(plen + (size_t)msg_len)));
    free(buf);
}

void stone_spec_fail(void *message) {
    g_spec_had_activity = 1;
    stone_spec_raise_marked(SPEC_FAIL_PREFIX, str_data(message), str_len(message));
}

void stone_spec_pending(void *message) {
    g_spec_had_activity = 1;
    stone_spec_raise_marked(SPEC_PENDING_PREFIX, str_data(message), str_len(message));
}

static void spec_record_issue(SpecIssue **arr, int *count, int *cap, const char *name, const char *message) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = (SpecIssue *)realloc(*arr, sizeof(SpecIssue) * (size_t)*cap);
        if (*arr == NULL) abort();
    }
    (*arr)[*count].name = spec_dup_bytes(name, strlen(name));
    (*arr)[*count].message = spec_dup_bytes(message, strlen(message));
    (*count)++;
}

static void spec_append(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t sl = strlen(s);
    if (*len + sl + 1 > *cap) {
        size_t ncap = *cap ? *cap : 64;
        while (ncap < *len + sl + 1) ncap *= 2;
        char *nb = (char *)realloc(*buf, ncap);
        if (nb == NULL) abort();
        *buf = nb;
        *cap = ncap;
    }
    if (sl > 0) memcpy(*buf + *len, s, sl);
    *len += sl;
    (*buf)[*len] = '\0';
}

static char *spec_full_name(int group, const char *suffix) {
    int chain[128];
    int depth = 0;
    for (int g = group; g >= 0 && depth < 128; g = g_spec_groups[g].parent) {
        if (g_spec_groups[g].name != NULL && g_spec_groups[g].name[0] != '\0') chain[depth++] = g;
    }
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (int i = depth - 1; i >= 0; i--) {
        if (len > 0) spec_append(&buf, &len, &cap, " ");
        spec_append(&buf, &len, &cap, g_spec_groups[chain[i]].name);
    }
    if (suffix != NULL && suffix[0] != '\0') {
        if (len > 0) spec_append(&buf, &len, &cap, " ");
        spec_append(&buf, &len, &cap, suffix);
    }
    if (buf == NULL) buf = spec_dup_bytes("", 0);
    return buf;
}

/* kind: 0 = ok, 1 = spec failure, 2 = pending, 3 = error */
static int spec_invoke_guarded(void *proc, int *kind, char **message) {
    *kind = 0;
    *message = NULL;
    if (proc == NULL) return 0;
    void *env = stone_try_begin();
    if (setjmp(*(jmp_buf *)env) == 0) {
        stone_proc_call_void(proc);
        stone_try_end(env);
        return 0;
    }
    void *exc = stone_exc_take();
    stone_exc_pop();
    const char *d = str_data(exc);
    int64_t n = str_len(exc);
    size_t plen = strlen(SPEC_FAIL_PREFIX);
    if ((int64_t)plen <= n && memcmp(d, SPEC_FAIL_PREFIX, plen) == 0) {
        *kind = 1;
        *message = spec_dup_bytes(d + plen, (size_t)(n - (int64_t)plen));
    } else if ((int64_t)(plen = strlen(SPEC_PENDING_PREFIX)) <= n &&
               memcmp(d, SPEC_PENDING_PREFIX, plen) == 0) {
        *kind = 2;
        *message = spec_dup_bytes(d + plen, (size_t)(n - (int64_t)plen));
    } else {
        *kind = 3;
        *message = spec_dup_bytes(d, n > 0 ? (size_t)n : 0);
    }
    return 1;
}

static int spec_example_matches(SpecExample *ex, const char *filter, char **out_name) {
    char *name = spec_full_name(ex->group, ex->name);
    if (filter != NULL && filter[0] != '\0' && strstr(name, filter) == NULL) {
        free(name);
        return 0;
    }
    if (out_name != NULL) *out_name = name;
    else free(name);
    return 1;
}

static int spec_group_has_active_examples(int gid, const char *filter) {
    for (int i = 0; i < g_spec_example_count; i++) {
        if (!spec_example_matches(&g_spec_examples[i], filter, NULL)) continue;
        for (int g = g_spec_examples[i].group; g >= 0; g = g_spec_groups[g].parent) {
            if (g == gid) return 1;
        }
    }
    return 0;
}

static void spec_print_char(char ch, int verbose, const char *name) {
    fputc(ch, stdout);
    fflush(stdout);
    if (verbose) printf(" %s\n", name);
}

int stone_spec_finish(void) {
    if (g_spec_finished) return 0;
    g_spec_finished = 1;
    if (!g_spec_had_activity) return 0;
    spec_ensure_root();
    const char *filter_env = getenv("STONE_SPEC_FILTER");
    const char *filter = (filter_env != NULL && filter_env[0] != '\0') ? filter_env : NULL;
    int verbose = spec_env_enabled("STONE_SPEC_VERBOSE");
    int fail_fast = spec_env_enabled("STONE_SPEC_FAIL_FAST");

    struct timespec start_ts, end_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts);
    int before_ran_count = g_spec_group_count;
    unsigned char *before_ran = (unsigned char *)calloc((size_t)(before_ran_count > 0 ? before_ran_count : 1), 1);
    int stop = 0;

    for (int g = 0; g < g_spec_group_count && !stop; g++) {
        if (!spec_group_has_active_examples(g, filter)) continue;
        before_ran[g] = 1;
        SpecGroup *grp = &g_spec_groups[g];
        for (int h = 0; h < grp->before_all_count && !stop; h++) {
            int kind = 0;
            char *msg = NULL;
            spec_invoke_guarded(grp->before_all[h], &kind, &msg);
            if (kind != 0) {
                char *name = spec_full_name(g, "before_all");
                const char *text = msg != NULL && msg[0] != '\0' ? msg : "before_all hook failed";
                if (kind == 1) spec_record_issue(&g_spec_failures, &g_spec_failure_count, &g_spec_failure_cap, name, text);
                else spec_record_issue(&g_spec_errors, &g_spec_error_count, &g_spec_error_cap, name, text);
                free(name);
                free(msg);
                if (fail_fast) stop = 1;
            }
        }
    }

    int ran = 0;
    int passed = 0;
    int failed = 0;
    int errored = 0;
    int pending_count = 0;

    for (int i = 0; i < g_spec_example_count && !stop; i++) {
        SpecExample *ex = &g_spec_examples[i];
        char *name = NULL;
        if (!spec_example_matches(ex, filter, &name)) continue;
        ran++;
        int kind = 0;
        char *msg = NULL;

        int chain[128];
        int depth = 0;
        for (int g = ex->group; g >= 0 && depth < 128; g = g_spec_groups[g].parent) {
            chain[depth++] = g;
        }
        for (int c = depth - 1; c >= 0 && kind == 0; c--) {
            SpecGroup *grp = &g_spec_groups[chain[c]];
            for (int h = 0; h < grp->before_each_count && kind == 0; h++) {
                spec_invoke_guarded(grp->before_each[h], &kind, &msg);
            }
        }

        if (kind == 0) {
            spec_invoke_guarded(ex->proc, &kind, &msg);
        }

        for (int c = 0; c < depth; c++) {
            SpecGroup *grp = &g_spec_groups[chain[c]];
            for (int h = grp->after_each_count - 1; h >= 0; h--) {
                int hkind = 0;
                char *hmsg = NULL;
                spec_invoke_guarded(grp->after_each[h], &hkind, &hmsg);
                if (hkind != 0) {
                    if (kind == 0) {
                        kind = hkind;
                        msg = hmsg;
                    } else {
                        free(hmsg);
                    }
                }
            }
        }

        if (kind == 0) {
            passed++;
            spec_print_char('.', verbose, name);
        } else if (kind == 2) {
            pending_count++;
            spec_print_char('*', verbose, name);
            free(msg);
        } else if (kind == 1) {
            failed++;
            const char *text = msg != NULL && msg[0] != '\0' ? msg : "expectation failed";
            spec_record_issue(&g_spec_failures, &g_spec_failure_count, &g_spec_failure_cap, name, text);
            spec_print_char('F', verbose, name);
            free(msg);
            if (fail_fast) stop = 1;
        } else {
            errored++;
            const char *text = msg != NULL && msg[0] != '\0' ? msg : "unhandled exception";
            spec_record_issue(&g_spec_errors, &g_spec_error_count, &g_spec_error_cap, name, text);
            spec_print_char('E', verbose, name);
            free(msg);
            if (fail_fast) stop = 1;
        }
        free(name);
    }
    if (ran > 0) fputc('\n', stdout);

    for (int g = g_spec_group_count - 1; g >= 0; g--) {
        if (!before_ran[g]) continue;
        SpecGroup *grp = &g_spec_groups[g];
        for (int h = 0; h < grp->after_all_count; h++) {
            int kind = 0;
            char *msg = NULL;
            spec_invoke_guarded(grp->after_all[h], &kind, &msg);
            if (kind != 0) {
                char *name = spec_full_name(g, "after_all");
                const char *text = msg != NULL && msg[0] != '\0' ? msg : "after_all hook failed";
                if (kind == 1) spec_record_issue(&g_spec_failures, &g_spec_failure_count, &g_spec_failure_cap, name, text);
                else spec_record_issue(&g_spec_errors, &g_spec_error_count, &g_spec_error_cap, name, text);
                free(name);
                free(msg);
            }
        }
    }
    free(before_ran);
    (void)passed;
    (void)failed;
    (void)errored;

    if (g_spec_failure_count > 0) {
        printf("\nFailures:\n\n");
        for (int i = 0; i < g_spec_failure_count; i++) {
            printf("  %d) %s\n     %s\n\n", i + 1, g_spec_failures[i].name, g_spec_failures[i].message);
        }
    }
    if (g_spec_error_count > 0) {
        printf("\nErrors:\n\n");
        for (int i = 0; i < g_spec_error_count; i++) {
            printf("  %d) %s\n     %s\n\n", i + 1, g_spec_errors[i].name, g_spec_errors[i].message);
        }
    }

    clock_gettime(CLOCK_MONOTONIC, &end_ts);
    double elapsed = (double)(end_ts.tv_sec - start_ts.tv_sec) * 1000.0 +
                     (double)(end_ts.tv_nsec - start_ts.tv_nsec) / 1000000.0;
    printf("\nFinished in %.2f milliseconds\n", elapsed);
    printf("%d example%s, %d failure%s",
           ran, ran == 1 ? "" : "s",
           g_spec_failure_count, g_spec_failure_count == 1 ? "" : "s");
    if (g_spec_error_count > 0) {
        printf(", %d error%s", g_spec_error_count, g_spec_error_count == 1 ? "" : "s");
    }
    if (pending_count > 0) {
        printf(", %d pending", pending_count);
    }
    printf("\n");
    fflush(stdout);
    return (g_spec_failure_count + g_spec_error_count) > 0 ? 1 : 0;
}


/* ================================================================== */
/* Distributed nodes (TCP string/term remote send)                    */
/* ================================================================== */

#define NODE_MAX_FRAME (64 * 1024 * 1024)

typedef struct StoneNodeLink {
    char *name;
    char *host;
    int64_t port;
    int fd;
    struct StoneNodeLink *next;
} StoneNodeLink;

static pthread_mutex_t g_stone_node_lock = PTHREAD_MUTEX_INITIALIZER;
static StoneNodeLink *g_stone_node_links = NULL;
static char *g_stone_node_local_name = NULL;
static int g_stone_node_listen_fd = -1;

static int node_read_exact(int fd, void *buf, size_t len) {
    unsigned char *p = (unsigned char *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n > 0) {
            got += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return 0;
    }
    return 1;
}

static int node_write_exact(int fd, const void *buf, size_t len) {
    const unsigned char *p = (const unsigned char *)buf;
    size_t sent = 0;
    while (sent < len) {
#ifdef MSG_NOSIGNAL
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
#else
        ssize_t n = send(fd, p + sent, len - sent, 0);
#endif
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return 0;
    }
    return 1;
}

static int node_write_frame(int fd, int kind, const char *target, size_t tlen,
                            const char *payload, size_t plen) {
    if (tlen > 65535 || plen > NODE_MAX_FRAME) return 0;
    uint32_t body_len = (uint32_t)(1 + 2 + tlen + plen);
    unsigned char *frame = (unsigned char *)malloc(4 + (size_t)body_len);
    if (frame == NULL) return 0;
    uint32_t be = htonl(body_len);
    memcpy(frame, &be, 4);
    frame[4] = (unsigned char)kind;
    uint16_t tbe = htons((uint16_t)tlen);
    memcpy(frame + 5, &tbe, 2);
    if (tlen > 0) memcpy(frame + 7, target, tlen);
    if (plen > 0) memcpy(frame + 7 + tlen, payload, plen);
    int ok = node_write_exact(fd, frame, 4 + (size_t)body_len);
    free(frame);
    return ok;
}

static void *node_conn_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    for (;;) {
        unsigned char lenbuf[4];
        if (!node_read_exact(fd, lenbuf, 4)) break;
        uint32_t be = 0;
        memcpy(&be, lenbuf, 4);
        uint32_t body_len = ntohl(be);
        if (body_len < 3 || body_len > NODE_MAX_FRAME) break;
        unsigned char *body = (unsigned char *)malloc(body_len);
        if (body == NULL) break;
        if (!node_read_exact(fd, body, body_len)) {
            free(body);
            break;
        }
        int kind = body[0];
        uint16_t tbe = 0;
        memcpy(&tbe, body + 1, 2);
        size_t tlen = (size_t)ntohs(tbe);
        if (3 + tlen > (size_t)body_len) {
            free(body);
            break;
        }
        const char *target = (const char *)(body + 3);
        const char *payload = (const char *)(body + 3 + tlen);
        size_t plen = (size_t)body_len - 3 - tlen;
        void *target_str = stone_str_new(target, (int64_t)tlen);
        if (kind == 1) {
            void *msg = stone_str_new(payload, (int64_t)plen);
            (void)stone_process_send_named_raw(target_str, msg);
        } else if (kind == 2) {
            void *bytes = stone_str_new(payload, (int64_t)plen);
            int64_t term = stone_term_deserialize(bytes);
            if (term != 0) (void)stone_process_send_named_term_raw(target_str, term);
        }
        free(body);
    }
    close(fd);
    return NULL;
}

static void *node_accept_thread(void *arg) {
    int listen_fd = (int)(intptr_t)arg;
    for (;;) {
        int fd = accept(listen_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        pthread_t th;
        if (GC_pthread_create(&th, NULL, node_conn_thread, (void *)(intptr_t)fd) == 0) {
            GC_pthread_detach(th);
        } else {
            close(fd);
        }
    }
    return NULL;
}

static int node_listen_socket(const char *host, int64_t port, int64_t *port_out) {
    if (port < 0 || port > 65535) return -1;
    char portbuf[16];
    snprintf(portbuf, sizeof(portbuf), "%" PRId64, port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo *ai = NULL;
    if (getaddrinfo(host[0] ? host : NULL, portbuf, &hints, &ai) != 0) return -1;
    int fd = -1;
    for (struct addrinfo *p = ai; p != NULL; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype | SOCK_CLOEXEC, p->ai_protocol);
        if (fd < 0) continue;
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        if (bind(fd, p->ai_addr, p->ai_addrlen) == 0 && listen(fd, 128) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(ai);
    if (fd < 0) return -1;
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    if (getsockname(fd, (struct sockaddr *)&ss, &sl) == 0) {
        if (ss.ss_family == AF_INET) *port_out = (int64_t)ntohs(((struct sockaddr_in *)&ss)->sin_port);
        else if (ss.ss_family == AF_INET6) *port_out = (int64_t)ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
    }
    return fd;
}

static int node_connect_socket(const char *host, int64_t port) {
    if (port <= 0 || port > 65535) return -1;
    char portbuf[16];
    snprintf(portbuf, sizeof(portbuf), "%" PRId64, port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *ai = NULL;
    int rc = getaddrinfo(host, portbuf, &hints, &ai);
    if (rc != 0) return -1;
    int fd = -1;
    for (struct addrinfo *p = ai; p != NULL; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype | SOCK_CLOEXEC, p->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(ai);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

typedef struct NodeConnectJob {
    void *name;
    void *host;
    int64_t port;
} NodeConnectJob;

static int64_t node_connect_block(void *arg) {
    NodeConnectJob *job = (NodeConnectJob *)arg;
    const char *name = str_data(job->name);
    const char *host = str_data(job->host);
    int fd = node_connect_socket(host, job->port);
    if (fd < 0) {
        const char *err = "Std::Node.connect: connection failed";
        return (int64_t)(intptr_t)res_err_c(err);
    }
    pthread_mutex_lock(&g_stone_node_lock);
    StoneNodeLink *link = g_stone_node_links;
    while (link != NULL) {
        if (strcmp(link->name, name) == 0) {
            if (link->fd >= 0) close(link->fd);
            link->fd = fd;
            free(link->host);
            link->host = strdup(host);
            link->port = job->port;
            pthread_mutex_unlock(&g_stone_node_lock);
            return (int64_t)(intptr_t)res_ok_int(fd);
        }
        link = link->next;
    }
    link = (StoneNodeLink *)calloc(1, sizeof(StoneNodeLink));
    if (link == NULL) {
        close(fd);
        pthread_mutex_unlock(&g_stone_node_lock);
        return (int64_t)(intptr_t)res_err_c("Std::Node.connect: out of memory");
    }
    link->name = strdup(name);
    link->host = strdup(host);
    link->port = job->port;
    link->fd = fd;
    link->next = g_stone_node_links;
    g_stone_node_links = link;
    pthread_mutex_unlock(&g_stone_node_lock);
    return (int64_t)(intptr_t)res_ok_int(fd);
}

void *stone_node_connect(void *name, void *host, int64_t port) {
    NodeConnectJob job;
    job.name = name;
    job.host = host;
    job.port = port;
    return (void *)(intptr_t)stone_process_blocking_call(node_connect_block, &job);
}

void *stone_node_start(void *name, void *host, int64_t port) {
    const char *n = str_data(name);
    if (n[0] == '\0') return res_err_c("Std::Node.start: node name is required");
    pthread_mutex_lock(&g_stone_node_lock);
    if (g_stone_node_listen_fd >= 0) {
        pthread_mutex_unlock(&g_stone_node_lock);
        return res_err_c("Std::Node.start: node already running");
    }
    int64_t bound_port = port;
    int fd = node_listen_socket(str_data(host), port, &bound_port);
    if (fd < 0) {
        pthread_mutex_unlock(&g_stone_node_lock);
        return res_err_c(strerror(errno));
    }
    pthread_t th;
    if (GC_pthread_create(&th, NULL, node_accept_thread, (void *)(intptr_t)fd) != 0) {
        close(fd);
        pthread_mutex_unlock(&g_stone_node_lock);
        return res_err_c("Std::Node.start: cannot start thread");
    }
    GC_pthread_detach(th);
    free(g_stone_node_local_name);
    g_stone_node_local_name = strdup(n);
    g_stone_node_listen_fd = fd;
    pthread_mutex_unlock(&g_stone_node_lock);
    return res_ok_int(bound_port);
}

void *stone_node_local_name(void) {
    pthread_mutex_lock(&g_stone_node_lock);
    const char *name = g_stone_node_local_name != NULL ? g_stone_node_local_name : "";
    void *out = stone_str_new(name, (int64_t)strlen(name));
    pthread_mutex_unlock(&g_stone_node_lock);
    return out;
}

int8_t stone_node_stop(void) {
    pthread_mutex_lock(&g_stone_node_lock);
    int ok = 0;
    if (g_stone_node_listen_fd >= 0) {
        shutdown(g_stone_node_listen_fd, SHUT_RDWR);
        close(g_stone_node_listen_fd);
        g_stone_node_listen_fd = -1;
        ok = 1;
    }
    free(g_stone_node_local_name);
    g_stone_node_local_name = NULL;
    StoneNodeLink *link = g_stone_node_links;
    while (link != NULL) {
        if (link->fd >= 0) close(link->fd);
        link->fd = -1;
        link = link->next;
    }
    pthread_mutex_unlock(&g_stone_node_lock);
    return ok ? 1 : 0;
}

int8_t stone_node_disconnect(void *name) {
    const char *n = str_data(name);
    pthread_mutex_lock(&g_stone_node_lock);
    StoneNodeLink *link = g_stone_node_links;
    int ok = 0;
    while (link != NULL) {
        if (strcmp(link->name, n) == 0) {
            if (link->fd >= 0) {
                close(link->fd);
                link->fd = -1;
                ok = 1;
            }
            break;
        }
        link = link->next;
    }
    pthread_mutex_unlock(&g_stone_node_lock);
    return ok ? 1 : 0;
}

typedef struct NodeSendJob {
    void *name;
    void *process;
    void *payload_owner;
    int kind;
    const char *payload;
    size_t plen;
    int8_t ok;
} NodeSendJob;

static int8_t node_send_impl(NodeSendJob *job) {
    const char *name = str_data(job->name);
    const char *proc = str_data(job->process);
    size_t plen = (size_t)str_len(job->process);
    pthread_mutex_lock(&g_stone_node_lock);
    StoneNodeLink *link = g_stone_node_links;
    while (link != NULL) {
        if (strcmp(link->name, name) == 0) break;
        link = link->next;
    }
    if (link == NULL || link->fd < 0) {
        pthread_mutex_unlock(&g_stone_node_lock);
        return 0;
    }
    int ok = node_write_frame(link->fd, job->kind, proc, plen, job->payload, job->plen);
    if (!ok) {
        close(link->fd);
        link->fd = -1;
    }
    pthread_mutex_unlock(&g_stone_node_lock);
    return ok ? 1 : 0;
}

static int64_t node_send_block(void *arg) {
    NodeSendJob *job = (NodeSendJob *)arg;
    return node_send_impl(job) ? 1 : 0;
}

int8_t stone_node_send(void *name, void *process, void *message) {
    NodeSendJob job;
    job.name = name;
    job.process = process;
    job.payload_owner = message;
    job.kind = 1;
    job.payload = str_data(message);
    job.plen = (size_t)str_len(message);
    job.ok = 0;
    return (int8_t)stone_process_blocking_call(node_send_block, &job);
}

int8_t stone_node_send_term(void *name, void *process, int64_t term) {
    if (term == 0) return 0;
    void *payload = stone_term_serialize(term);
    int64_t plen = str_len(payload);
    if (plen <= 0) return 0;
    NodeSendJob job;
    job.name = name;
    job.process = process;
    job.payload_owner = payload;
    job.kind = 2;
    job.payload = str_data(payload);
    job.plen = (size_t)plen;
    job.ok = 0;
    return (int8_t)stone_process_blocking_call(node_send_block, &job);
}
