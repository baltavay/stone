#define _GNU_SOURCE

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "stone_format.h"

static void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n, sz);
    if (!p) { fputs("stone-lsp: out of memory\n", stderr); exit(1); }
    return p;
}

static char *xstrdup(const char *s) {
    char *p = strdup(s ? s : "");
    if (!p) { fputs("stone-lsp: out of memory\n", stderr); exit(1); }
    return p;
}

static char *xasprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *p = NULL;
    if (vasprintf(&p, fmt, ap) < 0) p = NULL;
    va_end(ap);
    if (!p) { fputs("stone-lsp: out of memory\n", stderr); exit(1); }
    return p;
}

typedef struct Buf {
    char *data;
    size_t len;
    size_t cap;
} Buf;

static void buf_reserve(Buf *b, size_t extra) {
    while (b->len + extra + 1 > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 256;
        b->data = realloc(b->data, b->cap);
        if (!b->data) { fputs("stone-lsp: out of memory\n", stderr); exit(1); }
    }
}

static void buf_append(Buf *b, const char *s, size_t n) {
    buf_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void buf_puts(Buf *b, const char *s) { buf_append(b, s, strlen(s)); }

static void buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    buf_reserve(b, (size_t)n);
    vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
}

static void buf_json_string(Buf *b, const char *s) {
    buf_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
            case '"': buf_puts(b, "\\\""); break;
            case '\\': buf_puts(b, "\\\\"); break;
            case '\n': buf_puts(b, "\\n"); break;
            case '\r': buf_puts(b, "\\r"); break;
            case '\t': buf_puts(b, "\\t"); break;
            default:
                if (*p < 0x20) buf_printf(b, "\\u%04x", *p);
                else buf_append(b, (const char *)p, 1);
        }
    }
    buf_puts(b, "\"");
}

static void send_message(const Buf *b) {
    printf("Content-Length: %zu\r\n\r\n", b->len);
    if (b->len) fwrite(b->data, 1, b->len, stdout);
    fflush(stdout);
}

static void send_response_raw(const char *id_raw, const char *result_json) {
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"id\":");
    buf_puts(&b, id_raw ? id_raw : "null");
    buf_puts(&b, ",\"result\":");
    buf_puts(&b, result_json ? result_json : "null");
    buf_puts(&b, "}");
    send_message(&b);
    free(b.data);
}

static const char *find_key(const char *json, const char *key) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    while (p) {
        const char *q = p + strlen(pat);
        while (*q && isspace((unsigned char)*q)) q++;
        if (*q == ':') return q + 1;
        p = strstr(p + 1, pat);
    }
    return NULL;
}

static char *json_decode_string_at(const char *p, bool *ok) {
    if (ok) *ok = false;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '"') return NULL;
    p++;
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "");
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            switch (*p) {
                case '"': buf_puts(&b, "\""); p++; break;
                case '\\': buf_puts(&b, "\\"); p++; break;
                case '/': buf_puts(&b, "/"); p++; break;
                case 'b': buf_puts(&b, "\b"); p++; break;
                case 'f': buf_puts(&b, "\f"); p++; break;
                case 'n': buf_puts(&b, "\n"); p++; break;
                case 'r': buf_puts(&b, "\r"); p++; break;
                case 't': buf_puts(&b, "\t"); p++; break;
                case 'u': {
                    unsigned code = 0;
                    for (int i = 0; i < 4 && isxdigit((unsigned char)p[1]); i++) {
                        p++;
                        char h = *p;
                        code = code * 16 + (unsigned)(isdigit((unsigned char)h) ? h - '0' : (tolower((unsigned char)h) - 'a' + 10));
                    }
                    if (*p) p++;
                    if (code < 0x80) buf_append(&b, (char *)&code, 1);
                    else if (code < 0x800) {
                        char tmp[2] = { (char)(0xC0 | (code >> 6)), (char)(0x80 | (code & 0x3F)) };
                        buf_append(&b, tmp, 2);
                    } else {
                        char tmp[3] = { (char)(0xE0 | (code >> 12)), (char)(0x80 | ((code >> 6) & 0x3F)), (char)(0x80 | (code & 0x3F)) };
                        buf_append(&b, tmp, 3);
                    }
                    break;
                }
                default: if (*p) p++; break;
            }
        } else {
            buf_append(&b, p, 1);
            p++;
        }
    }
    if (*p == '"' && ok) *ok = true;
    return b.data;
}

static char *json_get_string_from(const char *p) {
    bool ok = false;
    char *s = json_decode_string_at(p, &ok);
    if (!ok) { free(s); return NULL; }
    return s;
}

static char *json_get_string(const char *json, const char *key) {
    const char *p = find_key(json, key);
    if (!p) return NULL;
    return json_get_string_from(p);
}

static long json_get_number(const char *json, const char *key, long dflt) {
    const char *p = find_key(json, key);
    if (!p) return dflt;
    while (*p && isspace((unsigned char)*p)) p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    return end == p ? dflt : v;
}

static bool json_get_bool(const char *json, const char *key, bool dflt) {
    const char *p = find_key(json, key);
    if (!p) return dflt;
    while (*p && isspace((unsigned char)*p)) p++;
    if (strncmp(p, "true", 4) == 0) return true;
    if (strncmp(p, "false", 5) == 0) return false;
    return dflt;
}

static char *json_get_raw_value(const char *json, const char *key) {
    const char *p = find_key(json, key);
    if (!p) return NULL;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '"') {
        const char *q = p + 1;
        while (*q) {
            if (*q == '\\') q += 2;
            else if (*q == '"') { q++; break; }
            else q++;
        }
        return strndup(p, (size_t)(q - p));
    }
    const char *q = p;
    while (*q && *q != ',' && *q != '}' && !isspace((unsigned char)*q)) q++;
    return strndup(p, (size_t)(q - p));
}

static char *uri_to_path(const char *uri) {
    const char *p = uri;
    if (strncmp(p, "file://", 7) == 0) p += 7;
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "");
    while (*p) {
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            int hi = isdigit((unsigned char)p[1]) ? p[1] - '0' : (tolower((unsigned char)p[1]) - 'a' + 10);
            int lo = isdigit((unsigned char)p[2]) ? p[2] - '0' : (tolower((unsigned char)p[2]) - 'a' + 10);
            char c = (char)((hi << 4) | lo);
            buf_append(&b, &c, 1);
            p += 3;
        } else {
            buf_append(&b, p, 1);
            p++;
        }
    }
    return b.data;
}

typedef struct Doc {
    char *uri;
    char *path;
    char *real_path;
    char *entry;
    bool entry_resolved;
    char *text;
    unsigned long long hash;
    unsigned long long last_compiled_hash;
} Doc;

static unsigned long long hash_text(const char *s) {
    unsigned long long h = 1469598103934665603ULL;
    if (!s) return h;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (unsigned long long)*p;
        h *= 1099511628211ULL;
    }
    return h;
}

static Doc *g_docs = NULL;
static int g_doc_count = 0;
static int g_doc_cap = 0;

static Doc *doc_find(const char *uri) {
    for (int i = 0; i < g_doc_count; i++) {
        if (strcmp(g_docs[i].uri, uri) == 0) return &g_docs[i];
    }
    return NULL;
}

static Doc *doc_upsert(const char *uri, const char *text, bool have_text) {
    Doc *d = doc_find(uri);
    if (!d) {
        if (g_doc_count == g_doc_cap) {
            g_doc_cap = g_doc_cap ? g_doc_cap * 2 : 8;
            g_docs = realloc(g_docs, sizeof(Doc) * (size_t)g_doc_cap);
            if (!g_docs) { fputs("stone-lsp: out of memory\n", stderr); exit(1); }
        }
        d = &g_docs[g_doc_count++];
        memset(d, 0, sizeof(*d));
        d->uri = xstrdup(uri);
        d->path = uri_to_path(uri);
    }
    if (have_text) {
        free(d->text);
        d->text = xstrdup(text ? text : "");
        d->hash = hash_text(d->text);
        d->last_compiled_hash = 0;
    }
    return d;
}

static void doc_remove(const char *uri) {
    for (int i = 0; i < g_doc_count; i++) {
        if (strcmp(g_docs[i].uri, uri) == 0) {
            free(g_docs[i].uri);
            free(g_docs[i].path);
            free(g_docs[i].real_path);
            free(g_docs[i].entry);
            free(g_docs[i].text);
            g_docs[i] = g_docs[--g_doc_count];
            return;
        }
    }
}

static char *find_compiler(void) {
    const char *env = getenv("STONE_LSP_STONEC");
    if (env && env[0]) return xstrdup(env);
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = '\0';
            char *cand = strdup(exe);
            size_t len = strlen(cand);
            cand = realloc(cand, len + 8);
            strcpy(cand, exe);
            strcat(cand, "/stonec");
            if (access(cand, X_OK) == 0) return cand;
            free(cand);
        }
    }
    return xstrdup("stonec");
}

static char *path_real_dup(const char *path) {
    char buf[PATH_MAX];
    if (path && realpath(path, buf)) return xstrdup(buf);
    return xstrdup(path ? path : "");
}

static bool path_is_file(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool path_is_dir(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool path_under_dir(const char *path, const char *dir) {
    if (!path || !dir || !*dir) return false;
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

static char *path_dirname_dup(const char *path) {
    const char *slash = strrchr(path ? path : "", '/');
    if (!slash) return xstrdup(".");
    if (slash == path) return xstrdup("/");
    return strndup(path, (size_t)(slash - path));
}

static char *path_join(const char *a, const char *b) {
    if (!a || !*a) return xstrdup(b ? b : "");
    if (!b || !*b) return xstrdup(a);
    size_t la = strlen(a), lb = strlen(b);
    bool slash = a[la - 1] == '/';
    char *out = xcalloc(la + lb + 2, 1);
    memcpy(out, a, la);
    if (!slash) out[la++] = '/';
    memcpy(out + la, b, lb + 1);
    return out;
}

static char *path_to_uri(const char *path) {
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "file://");
    for (const unsigned char *p = (const unsigned char *)(path ? path : ""); *p; p++) {
        if (isalnum(*p) || *p == '/' || *p == '-' || *p == '.' || *p == '_' || *p == '~') {
            buf_append(&b, (const char *)p, 1);
        } else {
            buf_printf(&b, "%%%02X", (unsigned)*p);
        }
    }
    return b.data;
}

static bool path_requires_target(const char *entry, const char *target, int depth);

static bool dir_requires_target(const char *dir, const char *target, int depth) {
    if (depth > 16) return false;
    DIR *dp = opendir(dir);
    if (!dp) return false;
    bool found = false;
    struct dirent *ent;
    while (!found && (ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char *full = path_join(dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (strcmp(ent->d_name, "build") != 0 &&
                    strcmp(ent->d_name, "node_modules") != 0) {
                    char *rd = path_real_dup(full);
                    found = dir_requires_target(rd, target, depth + 1);
                    free(rd);
                }
            } else if (S_ISREG(st.st_mode)) {
                size_t fl = strlen(full);
                if (fl >= 6 && strcmp(full + fl - 6, ".stone") == 0) {
                    char *rf = path_real_dup(full);
                    found = path_requires_target(rf, target, depth + 1);
                    free(rf);
                }
            }
        }
        free(full);
    }
    closedir(dp);
    return found;
}

static bool path_requires_target(const char *entry, const char *target, int depth) {
    if (depth > 16) return false;
    if (strcmp(entry, target) == 0) return true;
    FILE *f = fopen(entry, "rb");
    if (!f) return false;
    char line[2048];
    bool found = false;
    char *dir = path_dirname_dup(entry);
    while (!found && fgets(line, sizeof(line), f)) {
        char *r = strstr(line, "require");
        if (!r) continue;
        char *q = strchr(r, '"');
        if (!q) continue;
        char *q2 = strchr(q + 1, '"');
        if (!q2) continue;
        char *req = strndup(q + 1, (size_t)(q2 - q - 1));
        if (strncmp(req, "./", 2) == 0 || strncmp(req, "../", 3) == 0 || req[0] == '/') {
            char *full = req[0] == '/' ? xstrdup(req) : path_join(dir, req);
            char *try1 = xstrdup(full);
            if (!path_is_file(try1)) {
                char *ext = xasprintf("%s.stone", full);
                free(try1);
                try1 = ext;
            }
            if (path_is_file(try1)) {
                char *rp = path_real_dup(try1);
                if (path_requires_target(rp, target, depth + 1)) found = true;
                free(rp);
            } else if (path_is_dir(full)) {
                char *rd = path_real_dup(full);
                if (dir_requires_target(rd, target, depth + 1)) found = true;
                free(rd);
            }
            free(try1);
            free(full);
        }
        free(req);
    }
    fclose(f);
    free(dir);
    return found;
}

static char *find_project_entrypoint(const char *doc_path) {
    char *dir = path_dirname_dup(doc_path);
    for (;;) {
        static const char *cands[] = { "src/app.stone", "src/application.stone", "src/main.stone", "app.stone", "main.stone", NULL };
        for (int i = 0; cands[i]; i++) {
            char *cand = path_join(dir, cands[i]);
            if (path_is_file(cand)) {
                char *real_cand = path_real_dup(cand);
                if (path_requires_target(real_cand, doc_path, 0)) {
                    free(real_cand);
                    free(dir);
                    return cand;
                }
                free(real_cand);
            }
            free(cand);
        }
        const char *base = strrchr(dir, '/');
        base = base ? base + 1 : dir;
        if (strcmp(base, "src") != 0 && strcmp(base, "/") != 0 && base[0]) {
            char *name = xasprintf("src/%s.stone", base);
            char *cand = path_join(dir, name);
            free(name);
            if (path_is_file(cand)) {
                char *real_cand = path_real_dup(cand);
                if (path_requires_target(real_cand, doc_path, 0)) {
                    free(real_cand);
                    free(dir);
                    return cand;
                }
                free(real_cand);
            }
            free(cand);
        }
        char *parent = path_dirname_dup(dir);
        if (strcmp(parent, dir) == 0) {
            free(parent);
            free(dir);
            return NULL;
        }
        free(dir);
        dir = parent;
    }
}

static const char *doc_real_path(Doc *doc) {
    if (!doc->real_path) doc->real_path = path_real_dup(doc->path);
    return doc->real_path;
}

static const char *doc_entry(Doc *doc, bool *standalone) {
    if (!doc->entry_resolved) {
        const char *real = doc_real_path(doc);
        doc->entry = find_project_entrypoint(real);
        doc->entry_resolved = true;
    }
    *standalone = doc->entry == NULL;
    return doc->entry;
}

static int run_compiler_check(const char *path, const char *doc_path, const char *override_file,
                              bool library_mode, char *errbuf, size_t errcap) {
    char *compiler = find_compiler();
    int pipefd[2];
    if (pipe(pipefd) != 0) { free(compiler); return 127; }
    pid_t pid = fork();
    if (pid < 0) { free(compiler); return 127; }
    if (pid == 0) {
        dup2(pipefd[1], STDERR_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDOUT_FILENO); close(devnull); }
        close(pipefd[0]);
        close(pipefd[1]);
        char *argv[10];
        int k = 0;
        argv[k++] = compiler;
        argv[k++] = "--check";
        if (library_mode) argv[k++] = "--library";
        argv[k++] = "--json-diagnostics";
        if (doc_path && override_file) {
            argv[k++] = "--override";
            argv[k++] = (char *)doc_path;
            argv[k++] = (char *)override_file;
        }
        argv[k++] = (char *)path;
        argv[k] = NULL;
        execvp(compiler, argv);
        _exit(127);
    }
    close(pipefd[1]);
    size_t got = 0;
    if (errcap > 0) errbuf[0] = '\0';
    while (got + 1 < errcap) {
        ssize_t n = read(pipefd[0], errbuf + got, errcap - 1 - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    errbuf[got] = '\0';
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    free(compiler);
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : 1;
}

static void append_diag_json(Buf *b, bool *first, const char *msg, long line, long col, long len) {
    if (!*first) buf_puts(b, ",");
    *first = false;
    if (line < 1) line = 1;
    if (col < 1) col = 1;
    if (len < 1) len = 1;
    buf_puts(b, "{\"range\":{\"start\":{\"line\":");
    buf_printf(b, "%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}},",
               line - 1, col - 1, line - 1, col - 1 + len);
    buf_puts(b, "\"severity\":1,\"source\":\"stonec\",\"message\":");
    buf_json_string(b, msg);
    buf_puts(b, "}");
}

static void send_diagnostics(Doc *doc, const char *err, int rc, bool include_compiler) {
    const char *doc_real = doc_real_path(doc);
    bool standalone = false;
    const char *entry = doc_entry(doc, &standalone);
    const char *target = standalone ? doc_real : entry;
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
    buf_json_string(&b, doc->uri);
    buf_puts(&b, ",\"diagnostics\":[");
    bool first = true;
    bool any = false;
    if (include_compiler && err) {
        const char *linep = err;
        while (*linep) {
            const char *nl = strchr(linep, '\n');
            size_t n = nl ? (size_t)(nl - linep) : strlen(linep);
            char *line = strndup(linep, n);
            if (strchr(line, '{')) {
                char *file = json_get_string(line, "file");
                bool match = file && strcmp(file, doc_real) == 0;
                if (!file && strcmp(target, doc_real) == 0) match = true;
                if (match) {
                    char *msg = json_get_string(line, "message");
                    if (msg) {
                        append_diag_json(&b, &first, msg,
                                         json_get_number(line, "line", 1),
                                         json_get_number(line, "column", 1),
                                         json_get_number(line, "length", 1));
                        any = true;
                        free(msg);
                    }
                }
                free(file);
            }
            free(line);
            if (!nl) break;
            linep = nl + 1;
        }
        if (rc != 0 && !any && strcmp(target, doc_real) == 0) {
            char *msg = xstrdup(err[0] ? err : "compiler failed");
            size_t n = strlen(msg);
            while (n > 0 && isspace((unsigned char)msg[n - 1])) msg[--n] = '\0';
            append_diag_json(&b, &first, msg, 1, 1, 1);
            free(msg);
        }
    }
    int lint_count = 0;
    StoneLintDiag *lint = doc->text ? stone_lint_source(doc->text, &lint_count) : NULL;
    for (int i = 0; i < lint_count; i++) {
        if (!first) buf_puts(&b, ",");
        first = false;
        buf_puts(&b, "{\"range\":{\"start\":{\"line\":");
        buf_printf(&b, "%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},",
                   lint[i].line, lint[i].col, lint[i].line, lint[i].col + lint[i].len);
        buf_printf(&b, "\"severity\":%d,\"source\":\"stone-lint\",\"code\":", lint[i].severity);
        buf_json_string(&b, lint[i].code);
        buf_puts(&b, ",\"message\":");
        buf_json_string(&b, lint[i].message);
        buf_puts(&b, "}");
    }
    stone_lint_free(lint, lint_count);
    buf_puts(&b, "]}}");
    send_message(&b);
    free(b.data);
}

static void publish_lint_diagnostics(Doc *doc) {
    send_diagnostics(doc, NULL, 0, false);
}

static void publish_diagnostics(Doc *doc) {
    static int tmp_seq = 0;
    char err[16384];
    const char *doc_real = doc_real_path(doc);
    bool standalone = false;
    const char *entry = doc_entry(doc, &standalone);
    const char *target = standalone ? doc_real : entry;
    char tmpbuf[PATH_MAX];
    snprintf(tmpbuf, sizeof(tmpbuf), "/tmp/stone_lsp_%ld_%d.stone", (long)getpid(), ++tmp_seq);
    FILE *f = fopen(tmpbuf, "wb");
    if (f) {
        if (doc->text) fwrite(doc->text, 1, strlen(doc->text), f);
        fclose(f);
    }
    int rc = run_compiler_check(target, doc_real, tmpbuf, standalone, err, sizeof(err));
    unlink(tmpbuf);
    send_diagnostics(doc, err, rc, true);
    doc->last_compiled_hash = doc->hash;
}

typedef struct PendingCompiler {
    pid_t pid;
    int fd;
    Buf out;
    char *uri;
    char *doc_real;
    char *target;
    char *tmp_path;
    bool standalone;
    unsigned long long hash;
} PendingCompiler;

static PendingCompiler g_pending;
static char *g_debounce_uri = NULL;
static unsigned long long g_debounce_hash = 0;
static long long g_debounce_deadline = 0;
static bool g_debounce_active = false;

static long long monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static void pending_clear_fields(void) {
    free(g_pending.out.data);
    free(g_pending.uri);
    free(g_pending.doc_real);
    free(g_pending.target);
    free(g_pending.tmp_path);
    memset(&g_pending, 0, sizeof(g_pending));
}

static void pending_cancel(void) {
    if (g_pending.pid <= 0) return;
    if (g_pending.fd >= 0) close(g_pending.fd);
    kill(g_pending.pid, SIGTERM);
    int status = 0;
    while (waitpid(g_pending.pid, &status, 0) < 0 && errno == EINTR) { }
    if (g_pending.tmp_path) unlink(g_pending.tmp_path);
    pending_clear_fields();
}

static void pending_start(Doc *doc) {
    if (!doc || !doc->text) return;
    pending_cancel();
    char *doc_real = xstrdup(doc_real_path(doc));
    bool standalone = false;
    const char *entry = doc_entry(doc, &standalone);
    char *target = xstrdup(standalone ? doc_real : entry);
    static int tmp_seq = 0;
    char tmpbuf[PATH_MAX];
    snprintf(tmpbuf, sizeof(tmpbuf), "/tmp/stone_lsp_%ld_%d_%lld.stone",
             (long)getpid(), ++tmp_seq, monotonic_ms());
    FILE *f = fopen(tmpbuf, "wb");
    if (!f) {
        free(doc_real);
        free(target);
        return;
    }
    fwrite(doc->text, 1, strlen(doc->text), f);
    fclose(f);
    char *compiler = find_compiler();
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        free(compiler);
        free(doc_real);
        free(target);
        unlink(tmpbuf);
        return;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        free(compiler);
        free(doc_real);
        free(target);
        unlink(tmpbuf);
        return;
    }
    if (pid == 0) {
        dup2(pipefd[1], STDERR_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            close(devnull);
        }
        close(pipefd[0]);
        close(pipefd[1]);
        char *argv[10];
        int k = 0;
        argv[k++] = compiler;
        argv[k++] = "--check";
        if (standalone) argv[k++] = "--library";
        argv[k++] = "--json-diagnostics";
        argv[k++] = "--override";
        argv[k++] = doc_real;
        argv[k++] = tmpbuf;
        argv[k++] = target;
        argv[k] = NULL;
        execvp(compiler, argv);
        _exit(127);
    }
    close(pipefd[1]);
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
    memset(&g_pending, 0, sizeof(g_pending));
    g_pending.pid = pid;
    g_pending.fd = pipefd[0];
    g_pending.uri = xstrdup(doc->uri);
    g_pending.doc_real = doc_real;
    g_pending.target = target;
    g_pending.tmp_path = xstrdup(tmpbuf);
    g_pending.standalone = standalone;
    g_pending.hash = doc->hash;
    free(compiler);
}

static void pending_finish(void) {
    if (g_pending.pid <= 0) return;
    if (g_pending.fd >= 0) close(g_pending.fd);
    g_pending.fd = -1;
    int status = 0;
    while (waitpid(g_pending.pid, &status, 0) < 0 && errno == EINTR) { }
    if (g_pending.tmp_path) unlink(g_pending.tmp_path);
    Doc *doc = g_pending.uri ? doc_find(g_pending.uri) : NULL;
    if (doc && doc->hash == g_pending.hash) {
        int rc = (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : 1;
        send_diagnostics(doc, g_pending.out.data ? g_pending.out.data : "", rc, true);
        doc->last_compiled_hash = g_pending.hash;
    }
    pending_clear_fields();
}

static void pending_drain(void) {
    if (g_pending.pid <= 0) return;
    bool eof = false;
    for (;;) {
        char buf[4096];
        ssize_t n = read(g_pending.fd, buf, sizeof(buf));
        if (n > 0) {
            buf_append(&g_pending.out, buf, (size_t)n);
        } else if (n == 0) {
            eof = true;
            break;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else {
            eof = true;
            break;
        }
    }
    if (eof) pending_finish();
}

static void debounce_clear(void) {
    free(g_debounce_uri);
    g_debounce_uri = NULL;
    g_debounce_active = false;
}

static void debounce_schedule(Doc *doc) {
    debounce_clear();
    g_debounce_uri = xstrdup(doc->uri);
    g_debounce_hash = doc->hash;
    g_debounce_deadline = monotonic_ms() + 300;
    g_debounce_active = true;
}

static void debounce_fire(void) {
    if (!g_debounce_active) return;
    char *uri = g_debounce_uri;
    g_debounce_uri = NULL;
    g_debounce_active = false;
    Doc *doc = uri ? doc_find(uri) : NULL;
    if (doc && doc->hash == g_debounce_hash && doc->hash != doc->last_compiled_hash) {
        pending_start(doc);
    }
    free(uri);
}

static const char *word_at(const char *text, long line, long col, char *out, size_t outcap) {
    const char *p = text;
    long cur = 0;
    while (*p && cur < line) {
        if (*p == '\n') cur++;
        p++;
    }
    if (cur < line) { out[0] = '\0'; return text; }
    const char *line_start = p;
    const char *line_end = strchr(p, '\n');
    size_t line_len = line_end ? (size_t)(line_end - line_start) : strlen(line_start);
    long c = col;
    if (c < 0) c = 0;
    if ((size_t)c > line_len) c = (long)line_len;
    size_t a = (size_t)c, b = (size_t)c;
    while (a > 0) {
        unsigned char ch = (unsigned char)line_start[a - 1];
        if (isalnum(ch) || ch == '_' || ch == '?' || ch == '!' || ch == ':') a--;
        else break;
    }
    while (b < line_len) {
        unsigned char ch = (unsigned char)line_start[b];
        if (isalnum(ch) || ch == '_' || ch == '?' || ch == '!' || ch == ':') b++;
        else break;
    }
    if (a > 0 && line_start[a - 1] == '@') a--;
    size_t n = b - a;
    if (n >= outcap) n = outcap - 1;
    memcpy(out, line_start + a, n);
    out[n] = '\0';
    return line_start + a;
}

static bool is_simple_ident_char(unsigned char ch) {
    return isalnum(ch) || ch == '_' || ch == '?' || ch == '!';
}

typedef struct {
    char word[160];
    char chain[512];
    char prefix_chain[512];
    char receiver[512];
    bool has_receiver;
    bool is_field;
} CursorSymbol;

static const char *line_start_for(const char *text, long line, size_t *line_len_out) {
    const char *p = text;
    long cur = 0;
    while (*p && cur < line) {
        if (*p == '\n') cur++;
        p++;
    }
    if (cur < line) {
        if (line_len_out) *line_len_out = 0;
        return NULL;
    }
    const char *nl = strchr(p, '\n');
    if (line_len_out) *line_len_out = nl ? (size_t)(nl - p) : strlen(p);
    return p;
}

static bool cursor_symbol_at(const char *text, long line, long col, CursorSymbol *out) {
    memset(out, 0, sizeof(*out));
    size_t len = 0;
    const char *ls = line_start_for(text, line, &len);
    if (!ls) return false;
    long c = col;
    if (c < 0) c = 0;
    if ((size_t)c > len) c = len;
    size_t a = 0, b = 0;
    if ((size_t)c < len && ls[c] == '@' && (size_t)c + 1 < len &&
        is_simple_ident_char((unsigned char)ls[c + 1])) {
        a = (size_t)c;
        b = a + 1;
        while (b < len && is_simple_ident_char((unsigned char)ls[b])) b++;
    } else {
        size_t start = 0;
        if ((size_t)c < len && is_simple_ident_char((unsigned char)ls[c])) {
            start = (size_t)c;
        } else if (c > 0 && is_simple_ident_char((unsigned char)ls[c - 1])) {
            start = (size_t)c - 1;
        } else {
            return false;
        }
        a = start;
        b = start;
        while (a > 0 && is_simple_ident_char((unsigned char)ls[a - 1])) a--;
        while (b < len && is_simple_ident_char((unsigned char)ls[b])) b++;
        if (a > 0 && ls[a - 1] == '@') a--;
    }
    if (a >= b) return false;
    size_t wn = b - a;
    if (wn >= sizeof(out->word)) wn = sizeof(out->word) - 1;
    memcpy(out->word, ls + a, wn);
    out->word[wn] = '\0';
    out->is_field = out->word[0] == '@';

    size_t chain_start = a, chain_end = b, prefix_end = b;
    if (!out->is_field) {
        while (chain_start >= 2 && ls[chain_start - 1] == ':' && ls[chain_start - 2] == ':') {
            size_t pe = chain_start - 2;
            size_t ps = pe;
            while (ps > 0 && is_simple_ident_char((unsigned char)ls[ps - 1])) ps--;
            if (ps == pe) break;
            chain_start = ps;
        }
        for (;;) {
            if (chain_end + 1 >= len || ls[chain_end] != ':' || ls[chain_end + 1] != ':') break;
            size_t ns = chain_end + 2;
            if (ns >= len || !is_simple_ident_char((unsigned char)ls[ns])) break;
            size_t ne = ns;
            while (ne < len && is_simple_ident_char((unsigned char)ls[ne])) ne++;
            chain_end = ne;
        }
        size_t cn = chain_end - chain_start;
        if (cn >= sizeof(out->chain)) cn = sizeof(out->chain) - 1;
        memcpy(out->chain, ls + chain_start, cn);
        out->chain[cn] = '\0';
        size_t pn = prefix_end - chain_start;
        if (pn >= sizeof(out->prefix_chain)) pn = sizeof(out->prefix_chain) - 1;
        memcpy(out->prefix_chain, ls + chain_start, pn);
        out->prefix_chain[pn] = '\0';

        if (a > 0 && ls[a - 1] == '.') {
            size_t re = a - 1;
            while (re > 0 && (ls[re - 1] == ' ' || ls[re - 1] == '\t')) re--;
            size_t rs = re;
            while (rs > 0 &&
                   (is_simple_ident_char((unsigned char)ls[rs - 1]) ||
                    ls[rs - 1] == ':' || ls[rs - 1] == '@')) {
                rs--;
            }
            if (rs < re) {
                size_t rn = re - rs;
                if (rn >= sizeof(out->receiver)) rn = sizeof(out->receiver) - 1;
                memcpy(out->receiver, ls + rs, rn);
                out->receiver[rn] = '\0';
                out->has_receiver = true;
            }
        }
    } else {
        snprintf(out->chain, sizeof(out->chain), "%s", out->word);
        snprintf(out->prefix_chain, sizeof(out->prefix_chain), "%s", out->word);
    }
    return true;
}

static bool is_module_reference_name(const char *s) {
    if (!s || !*s) return false;
    if (!(isupper((unsigned char)s[0]) || s[0] == '_')) return false;
    for (const char *p = s; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_' || *p == ':')) return false;
    }
    return true;
}

static void extract_type_name(const char *p, char *out, size_t cap) {
    out[0] = '\0';
    while (*p && isspace((unsigned char)*p)) p++;
    size_t n = 0;
    while (*p && (isalnum((unsigned char)*p) || *p == '_' || *p == ':')) {
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
}

static bool receiver_type_in_line(const char *text, const char *receiver, char *out, size_t cap) {
    size_t rlen = strlen(receiver);
    if (rlen == 0) return false;
    const char *p = text;
    while (*p) {
        if (is_simple_ident_char((unsigned char)*p) || *p == '@') {
            const char *start = p;
            if (*p == '@') p++;
            if (!(isalpha((unsigned char)*p) || *p == '_')) {
                p = start + 1;
                continue;
            }
            while (*p && is_simple_ident_char((unsigned char)*p)) p++;
            size_t toklen = (size_t)(p - start);
            if (toklen == rlen && strncmp(start, receiver, rlen) == 0) {
                const char *q = p;
                while (*q == ' ' || *q == '\t') q++;
                if (*q == ':' && q[1] != ':') {
                    const char *before = start;
                    bool boundary = before == text ||
                                    (!is_simple_ident_char((unsigned char)before[-1]) &&
                                     before[-1] != '@' && before[-1] != ':');
                    bool had_space = q > p;
                    if (boundary && had_space) {
                        char typebuf[256];
                        extract_type_name(q + 1, typebuf, sizeof(typebuf));
                        if (typebuf[0] && (isupper((unsigned char)typebuf[0]) || strchr(typebuf, ':'))) {
                            snprintf(out, cap, "%s", typebuf);
                            return true;
                        }
                    }
                }
                q = p;
                while (*q == ' ' || *q == '\t') q++;
                if (*q == '=' && q[1] != '=') {
                    const char *before = start;
                    bool boundary = before == text ||
                                    (!is_simple_ident_char((unsigned char)before[-1]) &&
                                     before[-1] != '@' && before[-1] != ':');
                    if (boundary) {
                        q++;
                        while (*q == ' ' || *q == '\t') q++;
                        char typebuf[256];
                        extract_type_name(q, typebuf, sizeof(typebuf));
                        if (typebuf[0] && isupper((unsigned char)typebuf[0])) {
                            const char *after = q;
                            while (*after && (isalnum((unsigned char)*after) || *after == '_' || *after == ':')) after++;
                            while (*after == ' ' || *after == '\t') after++;
                            bool construction = strncmp(after, ".new", 4) == 0 ||
                                                *after == '(' || *after == '\0' || *after == '\r';
                            if (construction) {
                                snprintf(out, cap, "%s", typebuf);
                                return true;
                            }
                        }
                    }
                }
            }
            continue;
        }
        p++;
    }
    return false;
}

static void infer_receiver_type(const char *text, long before_line, const char *receiver,
                                char *out, size_t cap) {
    out[0] = '\0';
    if (!text || !receiver || !*receiver) return;
    const char *p = text;
    long ln = 0;
    while (*p && ln < before_line) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char *line = strndup(p, len);
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s && *s != '#') {
            char found[256];
            if (receiver_type_in_line(s, receiver, found, sizeof(found))) {
                snprintf(out, cap, "%s", found);
            }
        }
        free(line);
        if (!nl) break;
        p = nl + 1;
        ln++;
    }
}

static const char *hover_doc(const char *word) {
    struct { const char *w; const char *doc; } table[] = {
        { "module", "module: define a reference type, namespace, or stateless mixin" },
        { "def", "def: define a function, method, or type method (def self.name)" },
        { "include", "include: mix in a stateless module's instance methods" },
        { "extend", "extend: copy a module's type methods" },
        { "self", "self: receiver inside instance methods; `def self.name` declares a type method" },
        { "if", "if/elsif/else: conditional statement or expression (expression needs else)" },
        { "unless", "unless: negated conditional statement or expression" },
        { "while", "while: pre-test conditional loop" },
        { "until", "until: pre-test loop while condition is false" },
        { "loop", "loop do ... end: infinite loop; exit with break" },
        { "for", "for x in a..b: numeric inclusive/exclusive range loop" },
        { "case", "case: value/type switch, also usable as an expression" },
        { "begin", "begin ... end while/until: post-test loop" },
        { "try", "try expr: propagate Err/None early from a Result/Option-returning function" },
        { "Result", "Result(T, E): Ok(T) or Err(E) value" },
        { "Option", "Option(T): Some(T) or None" },
        { "Ok", "Ok(value): construct Result success" },
        { "Err", "Err(error): construct Result error" },
        { "Some", "Some(value): construct Option present value" },
        { "None", "None: construct Option empty value" },
        { "panic", "panic(message): print panic and exit 1" },
        { "yield", "yield args: invoke the block passed to the current function/method" },
        { "puts", "puts value: print a value followed by newline" },
        { "Int", "Int/Int64: signed 64-bit integer" },
        { "Int32", "Int32: signed 32-bit integer" },
        { "Float", "Float/Float64: IEEE double" },
        { "Bool", "Bool: true or false" },
        { "String", "String: immutable UTF-8 GC string" },
        { "Void", "Void: no return value" },
        { "Array", "Array(T): growable typed list" },
        { "Hash", "Hash(K, V): typed hash map" },
        { "Slice", "Slice(T): view into an array" },
        { "Proc", "Proc(Args..., Ret): first-class callable closure" },
        { "module_def", "module Name: define a namespace, mixin, or value type" },
        { "abstract", "abstract def: trait method contract in a module" },
        { "before_action", "before_action :method, only: %i[show edit]: run a controller guard before matching actions" },
        { "after_action", "after_action :method, only: %i[create update]: run a controller hook after matching actions" },
        { "around_action", "around_action :method, only: %i[show]: wrap matching controller actions" },
        { "skip_before_action", "skip_before_action :method, only: %i[...]: skip a controller before filter" },
        { "skip_after_action", "skip_after_action :method, only: %i[...]: skip a controller after filter" },
        { "allow_unauthenticated_access", "allow_unauthenticated_access only: %i[new create]: skip require_authentication for actions" },
        { "task", "task \"name\", \"description\" do ... end: declare a rake-style task" },
        { "validates", "validates :field, presence: true: declare model validation rules" },
        { "scope", "scope :name, ...: declare a chainable model query scope" },
        { "belongs_to", "belongs_to :name, class_name:, foreign_key: ...: declare a model association" },
        { "has_many", "has_many :name, class_name:, foreign_key: ...: declare a model association" },
        { "has_one", "has_one :name, class_name:, foreign_key: ...: declare a model association" },
        { "include", "include Mixin: compose a module's instance methods" },
        { "extend", "extend Mixin: compose a module's type methods" },
        { "where", "forall T where T includes M: generic constraint clause" },
        { "forall", "forall T: generic type parameters" },
        { "includes", "includes M: trait/module constraint" },
        { "alias", "alias Name = A | B: tagged union type alias" },
        { "require", "require \"path\": load a stone file or directory" },
        { "when", "when pattern: branch of case expression/statement" },
        { "ensure", "ensure: cleanup body that always runs" },
        { "rescue", "rescue => e: catch runtime errors" },
        { "raise", "raise message: raise a runtime error" },
        { "break", "break: exit the enclosing loop" },
        { "continue", "continue/next: skip to the next loop iteration" },
        { "redo", "redo: repeat the current loop iteration" },
        { "private", "private: restrict visibility to the module" },
        { "protected", "protected: restrict visibility to the module hierarchy" },
        { "public", "public: expose a method" },
        { NULL, NULL }
    };
    for (int i = 0; table[i].w; i++) {
        if (strcmp(word, table[i].w) == 0) return table[i].doc;
    }
    return NULL;
}

static void handle_hover(const char *msg, const char *id_raw) {
    char *uri = json_get_string(msg, "uri");
    long line = json_get_number(msg, "line", 0);
    long col = json_get_number(msg, "character", 0);
    Doc *d = uri ? doc_find(uri) : NULL;
    if (!d) { send_response_raw(id_raw, "null"); free(uri); return; }
    char word[128];
    word_at(d->text, line, col, word, sizeof(word));
    const char *doc = hover_doc(word);
    if (!doc) { send_response_raw(id_raw, "null"); free(uri); return; }
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "{\"contents\":{\"kind\":\"markdown\",\"value\":");
    buf_json_string(&b, doc);
    buf_puts(&b, "}}");
    send_response_raw(id_raw, b.data);
    free(b.data);
    free(uri);
}

static char *read_text_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "");
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) buf_append(&b, chunk, n);
    fclose(f);
    return b.data;
}

static bool decl_name_matches(const char *full, const char *word) {
    if (strcmp(full, word) == 0) return true;
    size_t lf = strlen(full), lw = strlen(word);
    if (lw > 0 && lw + 2 <= lf &&
        strcmp(full + lf - lw, word) == 0 &&
        full[lf - lw - 2] == ':' && full[lf - lw - 1] == ':') {
        return true;
    }
    if (strchr(word, ':') == NULL) {
        const char *shortn = full;
        const char *last = full;
        while ((last = strstr(last, "::")) != NULL) {
            shortn = last + 2;
            last += 2;
        }
        return strcmp(shortn, word) == 0;
    }
    return false;
}

typedef struct {
    int indent;
    char name[256];
} LspModuleFrame;

static bool is_kw_lsp(const char *s, size_t n, const char *kw) {
    return strlen(kw) == n && strncmp(s, kw, n) == 0;
}

static bool find_decl_in_text(const char *text, const char *word, long *out_line, long *out_col) {
    if (!text) return false;
    LspModuleFrame stack[32];
    int depth = 0;
    const char *p = text;
    long ln = 0;
    bool have_local = false;
    long local_line = 0, local_col = 0;
    while (*p) {
        const char *line_start = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
        char *tmp = strndup(line_start, len);
        char *s = tmp;
        int indent = 0;
        while (*s == ' ' || *s == '\t') {
            indent += (*s == '\t') ? 4 : 1;
            s++;
        }
        if (*s == '\0' || *s == '\r' || *s == '#') {
            free(tmp);
            if (!nl) break;
            p = nl + 1;
            ln++;
            continue;
        }
        while (depth > 0 && stack[depth - 1].indent >= indent) depth--;

        char full_name[512];
        char *name = NULL;
        long name_col = 0;
        bool is_module = false;
        bool is_local_decl = false;

        if (strncmp(s, "module ", 7) == 0) {
            char *q = s + 7;
            while (*q == ' ' || *q == '\t') q++;
            char *start_name = q;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == ':')) q++;
            char save = *q;
            *q = '\0';
            if (depth > 0 && indent > stack[depth - 1].indent) {
                snprintf(full_name, sizeof(full_name), "%.200s::%.200s", stack[depth - 1].name, start_name);
            } else {
                snprintf(full_name, sizeof(full_name), "%.500s", start_name);
            }
            if (depth < 32) {
                stack[depth].indent = indent;
                snprintf(stack[depth].name, sizeof(stack[depth].name), "%.255s", full_name);
                depth++;
            }
            name = full_name;
            name_col = (long)(start_name - tmp);
            is_module = true;
            *q = save;
        } else if (strncmp(s, "alias ", 6) == 0) {
            char *q = s + 6;
            while (*q == ' ' || *q == '\t') q++;
            name = q;
            name_col = (long)(q - tmp);
        } else if (*s == '@') {
            char *q = s + 1;
            if (isalpha((unsigned char)*q) || *q == '_') {
                name = s;
                name_col = (long)(s - tmp);
            }
        } else {
            char *q = s;
            /* Skip visibility/abstract prefixes before def. */
            for (;;) {
                char *w = q;
                while (*q && (isalpha((unsigned char)*q) || *q == '_')) q++;
                size_t n = (size_t)(q - w);
                if (is_kw_lsp(w, n, "private") || is_kw_lsp(w, n, "public") ||
                    is_kw_lsp(w, n, "protected") || is_kw_lsp(w, n, "abstract")) {
                    while (*q == ' ' || *q == '\t') q++;
                    continue;
                }
                q = w;
                break;
            }
            if (strncmp(q, "def", 3) == 0 && (q[3] == ' ' || q[3] == '\t')) {
                q += 3;
                while (*q == ' ' || *q == '\t') q++;
                if (strncmp(q, "self.", 5) == 0) q += 5;
                name = q;
                name_col = (long)(q - tmp);
            } else if (*s && (isalpha((unsigned char)*s) || *s == '_')) {
                q = s;
                while (*q && (isalnum((unsigned char)*q) || *q == '_')) q++;
                char *r = q;
                while (*r == ' ' || *r == '\t') r++;
                if ((*r == '=' && r[1] != '=') || (*r == ':' && r[1] != ':')) {
                    name = s;
                    name_col = (long)(s - tmp);
                    is_local_decl = true;
                }
            }
        }

        if (name) {
            char *q = name;
            if (*q == '@') q++;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == '?' ||
                          *q == '!' || *q == ':')) q++;
            char save = *q;
            *q = '\0';
            bool ok = decl_name_matches(name, word);
            if (ok && is_local_decl) {
                if (!have_local) {
                    have_local = true;
                    local_line = ln;
                    local_col = name_col;
                }
            } else if (ok) {
                *out_line = ln;
                *out_col = name_col;
                *q = save;
                free(tmp);
                return true;
            }
            *q = save;
        }
        (void)is_module;
        free(tmp);
        if (!nl) break;
        p = nl + 1;
        ln++;
    }
    if (have_local) {
        *out_line = local_line;
        *out_col = local_col;
        return true;
    }
    return false;
}

static bool find_method_in_module_in_text(const char *text, const char *module_ref,
                                          const char *method, long *out_line, long *out_col) {
    if (!text || !module_ref || !*module_ref || !method || !*method) return false;
    LspModuleFrame stack[32];
    int depth = 0;
    const char *p = text;
    long ln = 0;
    while (*p) {
        const char *line_start = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
        char *tmp = strndup(line_start, len);
        char *s = tmp;
        int indent = 0;
        while (*s == ' ' || *s == '\t') {
            indent += (*s == '\t') ? 4 : 1;
            s++;
        }
        if (*s == '\0' || *s == '\r' || *s == '#') {
            free(tmp);
            if (!nl) break;
            p = nl + 1;
            ln++;
            continue;
        }
        while (depth > 0 && stack[depth - 1].indent >= indent) depth--;

        if (strncmp(s, "module ", 7) == 0) {
            char *q = s + 7;
            while (*q == ' ' || *q == '\t') q++;
            char *start_name = q;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == ':')) q++;
            char save = *q;
            *q = '\0';
            char full_name[512];
            if (depth > 0 && indent > stack[depth - 1].indent) {
                snprintf(full_name, sizeof(full_name), "%.200s::%.200s",
                         stack[depth - 1].name, start_name);
            } else {
                snprintf(full_name, sizeof(full_name), "%.500s", start_name);
            }
            if (depth < 32) {
                stack[depth].indent = indent;
                snprintf(stack[depth].name, sizeof(stack[depth].name), "%.255s", full_name);
                depth++;
            }
            *q = save;
            free(tmp);
            if (!nl) break;
            p = nl + 1;
            ln++;
            continue;
        }

        char *q = s;
        for (;;) {
            char *w = q;
            while (*q && (isalpha((unsigned char)*q) || *q == '_')) q++;
            size_t n = (size_t)(q - w);
            if (is_kw_lsp(w, n, "private") || is_kw_lsp(w, n, "public") ||
                is_kw_lsp(w, n, "protected") || is_kw_lsp(w, n, "abstract")) {
                while (*q == ' ' || *q == '\t') q++;
                continue;
            }
            q = w;
            break;
        }
        if (depth > 0 && strncmp(q, "def", 3) == 0 && (q[3] == ' ' || q[3] == '\t') &&
            decl_name_matches(stack[depth - 1].name, module_ref)) {
            q += 3;
            while (*q == ' ' || *q == '\t') q++;
            if (strncmp(q, "self.", 5) == 0) q += 5;
            char *name = q;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == '?' || *q == '!')) q++;
            char save = *q;
            *q = '\0';
            if (strcmp(name, method) == 0) {
                *out_line = ln;
                *out_col = (long)(name - tmp);
                *q = save;
                free(tmp);
                return true;
            }
            *q = save;
        }
        free(tmp);
        if (!nl) break;
        p = nl + 1;
        ln++;
    }
    return false;
}

static bool path_is_open_doc(const char *path) {
    char *real = path_real_dup(path);
    bool open = false;
    for (int i = 0; i < g_doc_count; i++) {
        char *dr = path_real_dup(g_docs[i].path);
        if (strcmp(dr, real) == 0) open = true;
        free(dr);
        if (open) break;
    }
    free(real);
    return open;
}

static bool ends_with_str(const char *s, const char *suffix) {
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

static bool find_field_in_text(const char *text, const char *field_word,
                               long *out_line, long *out_col) {
    if (!text || !field_word || field_word[0] != '@') return false;
    const char *name = field_word + 1;
    size_t nlen = strlen(name);
    if (nlen == 0) return false;
    const char *p = text;
    long ln = 0;
    while (*p) {
        const char *line_start = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
        char *tmp = strndup(line_start, len);
        char *s = tmp;
        while (*s == ' ' || *s == '\t') s++;
        if (*s && *s != '#' && *s != '\r') {
            if (strncmp(s, name, nlen) == 0 && !is_simple_ident_char((unsigned char)s[nlen])) {
                char *q = s + nlen;
                while (*q == ' ' || *q == '\t') q++;
                if (*q == ':' && q[1] != ':') {
                    *out_line = ln;
                    *out_col = (long)(s - tmp);
                    free(tmp);
                    return true;
                }
            }
            for (char *a = s; *a; a++) {
                if (*a != '@') continue;
                if (strncmp(a + 1, name, nlen) != 0 ||
                    is_simple_ident_char((unsigned char)a[1 + nlen])) continue;
                char *q = a + 1 + nlen;
                while (*q == ' ' || *q == '\t') q++;
                if (*q == ':' && q[1] != ':') {
                    *out_line = ln;
                    *out_col = (long)(a - tmp);
                    free(tmp);
                    return true;
                }
            }
        }
        free(tmp);
        if (!nl) break;
        p = nl + 1;
        ln++;
    }
    return false;
}

typedef struct {
    char **paths;
    int count;
    int cap;
} PathList;

static void pathlist_add(PathList *list, const char *path) {
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 32;
        list->paths = realloc(list->paths, sizeof(char *) * (size_t)list->cap);
        if (!list->paths) { fputs("stone-lsp: out of memory\n", stderr); exit(1); }
    }
    list->paths[list->count++] = xstrdup(path);
}

static int path_cmp(const void *a, const void *b) {
    const char * const *pa = (const char * const *)a;
    const char * const *pb = (const char * const *)b;
    return strcmp(*pa, *pb);
}

static void collect_stone_files(const char *dir, PathList *list) {
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        const char *name = ent->d_name;
        if (name[0] == '.') continue;
        if (strcmp(name, "build") == 0 || strcmp(name, "node_modules") == 0 ||
            strcmp(name, "public") == 0 || strcmp(name, "db") == 0 || strcmp(name, "uploads") == 0) {
            continue;
        }
        char *full = path_join(dir, name);
        struct stat st;
        if (stat(full, &st) != 0) {
            free(full);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            collect_stone_files(full, list);
        } else if (S_ISREG(st.st_mode) && ends_with_str(full, ".stone")) {
            pathlist_add(list, full);
        }
        free(full);
    }
    closedir(dp);
}

static void pathlist_free(PathList *list) {
    for (int i = 0; i < list->count; i++) free(list->paths[i]);
    free(list->paths);
    list->paths = NULL;
    list->count = 0;
    list->cap = 0;
}

static bool find_in_candidates(Doc *current, PathList *files, const char *target,
                               const char *module_ref, char **out_uri,
                               long *out_line, long *out_col) {
    bool module_scoped = module_ref && *module_ref;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < g_doc_count; i++) {
            Doc *cand = &g_docs[i];
            if (pass == 0) {
                if (i != (int)(current - g_docs)) continue;
            } else {
                if (i == (int)(current - g_docs)) continue;
            }
            if (!cand->text) continue;
            bool ok;
            if (module_scoped) {
                ok = find_method_in_module_in_text(cand->text, module_ref, target, out_line, out_col);
            } else if (target[0] == '@') {
                ok = find_field_in_text(cand->text, target, out_line, out_col);
            } else {
                ok = find_decl_in_text(cand->text, target, out_line, out_col);
            }
            if (ok) {
                *out_uri = xstrdup(cand->uri);
                return true;
            }
        }
    }
    if (!files) return false;
    for (int i = 0; i < files->count; i++) {
        const char *path = files->paths[i];
        if (path_is_open_doc(path)) continue;
        char *text = read_text_file(path);
        if (!text) continue;
        bool ok;
        if (module_scoped) {
            ok = find_method_in_module_in_text(text, module_ref, target, out_line, out_col);
        } else if (target[0] == '@') {
            ok = find_field_in_text(text, target, out_line, out_col);
        } else {
            ok = find_decl_in_text(text, target, out_line, out_col);
        }
        if (ok) {
            *out_uri = path_to_uri(path);
            free(text);
            return true;
        }
        free(text);
    }
    return false;
}

static char *find_source_root(const char *doc_path) {
    char *start = path_dirname_dup(doc_path);
    char *dir = xstrdup(start);
    for (;;) {
        const char *base = strrchr(dir, '/');
        base = base ? base + 1 : dir;
        if (strcmp(base, "src") == 0) {
            free(start);
            return dir;
        }
        char *src = path_join(dir, "src");
        if (path_is_dir(src)) {
            free(dir);
            free(start);
            return src;
        }
        free(src);
        char *parent = path_dirname_dup(dir);
        if (strcmp(parent, dir) == 0) {
            free(parent);
            free(dir);
            return start;
        }
        free(dir);
        dir = parent;
    }
}

static char *find_std_root(void) {
    const char *env = getenv("STONE_ROOT");
    if (env && *env) {
        char *s = path_join(env, "std");
        if (path_is_dir(s)) return s;
        free(s);
    }
    char *compiler = find_compiler();
    char *slash = strrchr(compiler, '/');
    if (!slash) { free(compiler); return NULL; }
    *slash = '\0';
    char *base = strrchr(compiler, '/');
    base = base ? base + 1 : compiler;
    if (strcmp(base, "build") == 0) {
        char *parent = path_dirname_dup(compiler);
        char *s = path_join(parent, "std");
        free(parent);
        free(compiler);
        if (path_is_dir(s)) return s;
        free(s);
        return NULL;
    }
    char *s = path_join(compiler, "std");
    free(compiler);
    if (path_is_dir(s)) return s;
    free(s);
    return NULL;
}

static void send_location(const char *id_raw, const char *uri, long line, long col, long len) {
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "{\"uri\":");
    buf_json_string(&b, uri);
    buf_puts(&b, ",\"range\":{\"start\":{\"line\":");
    buf_printf(&b, "%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}}}",
               line, col, line, col + len);
    send_response_raw(id_raw, b.data);
    free(b.data);
}

static char *require_target_at(const Doc *d, long line, long col) {
    const char *p = d->text;
    long cur = 0;
    while (*p && cur < line) {
        if (*p == '\n') cur++;
        p++;
    }
    if (cur < line) return NULL;
    const char *nl = strchr(p, '\n');
    char *linetext = nl ? strndup(p, (size_t)(nl - p)) : xstrdup(p);
    const char *r = strstr(linetext, "require");
    char *result = NULL;
    if (r) {
        const char *q = strchr(r, '"');
        if (q) {
            const char *q2 = strchr(q + 1, '"');
            if (q2) {
                long start = (long)(q + 1 - linetext);
                long end = (long)(q2 - linetext);
                if (col >= start && col <= end) {
                    char *req = strndup(q + 1, (size_t)(q2 - q - 1));
                    if (strncmp(req, "./", 2) == 0 || strncmp(req, "../", 3) == 0 || req[0] == '/') {
                        char *base = req[0] == '/' ? xstrdup("/") : path_dirname_dup(d->path);
                        char *full = req[0] == '/' ? xstrdup(req) : path_join(base, req);
                        if (!path_is_file(full)) {
                            char *with_ext = xasprintf("%s.stone", full);
                            free(full);
                            full = with_ext;
                        }
                        if (path_is_file(full)) result = path_real_dup(full);
                        free(full);
                        free(base);
                    } else if (strcmp(req, "std") == 0 || strncmp(req, "std/", 4) == 0) {
                        char *root = find_std_root();
                        if (root) {
                            char *cand = strcmp(req, "std") == 0
                                ? path_join(root, "std.stone")
                                : path_join(root, req + 4);
                            if (!path_is_file(cand)) {
                                char *with_ext = xasprintf("%s.stone", cand);
                                free(cand);
                                cand = with_ext;
                            }
                            if (path_is_file(cand)) result = cand;
                            else free(cand);
                            free(root);
                        }
                    }
                    free(req);
                }
            }
        }
    }
    free(linetext);
    return result;
}

static void handle_definition(const char *msg, const char *id_raw) {
    char *uri = json_get_string(msg, "uri");
    long line = json_get_number(msg, "line", 0);
    long col = json_get_number(msg, "character", 0);
    Doc *d = uri ? doc_find(uri) : NULL;
    if (!d) { send_response_raw(id_raw, "null"); free(uri); return; }

    char *req_target = require_target_at(d, line, col);
    if (req_target) {
        char *target_uri = path_to_uri(req_target);
        send_location(id_raw, target_uri, 0, 0, 0);
        free(target_uri);
        free(req_target);
        free(uri);
        return;
    }

    CursorSymbol sym;
    if (!cursor_symbol_at(d->text, line, col, &sym) || !sym.word[0]) {
        send_response_raw(id_raw, "null");
        free(uri);
        return;
    }

    char receiver_module[512];
    receiver_module[0] = '\0';
    if (sym.has_receiver && sym.receiver[0]) {
        if (is_module_reference_name(sym.receiver)) {
            snprintf(receiver_module, sizeof(receiver_module), "%s", sym.receiver);
        } else {
            char inferred[256];
            infer_receiver_type(d->text, line, sym.receiver, inferred, sizeof(inferred));
            if (inferred[0]) snprintf(receiver_module, sizeof(receiver_module), "%s", inferred);
        }
    }

    PathList files;
    memset(&files, 0, sizeof(files));
    char *src_root = find_source_root(d->path);
    if (src_root) collect_stone_files(src_root, &files);
    free(src_root);
    char *std_root = find_std_root();
    if (std_root) collect_stone_files(std_root, &files);
    free(std_root);
    if (files.count > 1) qsort(files.paths, (size_t)files.count, sizeof(char *), path_cmp);

    char *found_uri = NULL;
    long found_line = 0, found_col = 0;
    long found_len = (long)strlen(sym.word);
    bool found = false;
    bool is_new = strcmp(sym.word, "new") == 0;

    if (receiver_module[0] && !sym.is_field) {
        const char *method = is_new ? "initialize" : sym.word;
        found = find_in_candidates(d, &files, method, receiver_module,
                                   &found_uri, &found_line, &found_col);
        if (found) found_len = (long)strlen(method);
    }

    if (!found && sym.is_field) {
        found = find_in_candidates(d, &files, sym.word, NULL,
                                   &found_uri, &found_line, &found_col);
    }

    if (!found && !sym.is_field && !is_new) {
        if (strchr(sym.prefix_chain, ':') != NULL) {
            found = find_in_candidates(d, &files, sym.prefix_chain, NULL,
                                       &found_uri, &found_line, &found_col);
        }
        if (!found && strcmp(sym.chain, sym.prefix_chain) != 0 &&
            strchr(sym.chain, ':') != NULL) {
            found = find_in_candidates(d, &files, sym.chain, NULL,
                                       &found_uri, &found_line, &found_col);
        }
        if (!found) {
            found = find_in_candidates(d, &files, sym.word, NULL,
                                       &found_uri, &found_line, &found_col);
        }
    }

    if (found) {
        send_location(id_raw, found_uri, found_line, found_col, found_len);
        free(found_uri);
    } else {
        send_response_raw(id_raw, "null");
    }
    pathlist_free(&files);
    free(uri);
}

static bool line_declares_symbol(const char *ls, size_t len, const char *token, bool field) {
    char *tmp = strndup(ls, len);
    char *s = tmp;
    while (*s == ' ' || *s == '\t') s++;
    bool result = false;
    if (field) {
        const char *name = token[0] == '@' ? token + 1 : token;
        size_t nlen = strlen(name);
        for (char *a = s; *a; a++) {
            if (*a != '@') continue;
            if (strncmp(a + 1, name, nlen) != 0 ||
                is_simple_ident_char((unsigned char)a[1 + nlen])) continue;
            char *q = a + 1 + nlen;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == ':' && q[1] != ':') {
                result = true;
                break;
            }
        }
        free(tmp);
        return result;
    }
    for (;;) {
        char *w = s;
        while (*s && (isalpha((unsigned char)*s) || *s == '_')) s++;
        size_t n = (size_t)(s - w);
        if (is_kw_lsp(w, n, "private") || is_kw_lsp(w, n, "public") ||
            is_kw_lsp(w, n, "protected") || is_kw_lsp(w, n, "abstract")) {
            while (*s == ' ' || *s == '\t') s++;
            continue;
        }
        s = w;
        break;
    }
    if (strncmp(s, "module ", 7) == 0) {
        result = strstr(s, token) != NULL;
    } else if (strncmp(s, "alias ", 6) == 0) {
        char *q = s + 6;
        while (*q == ' ' || *q == '\t') q++;
        char *start = q;
        while (*q && is_simple_ident_char((unsigned char)*q)) q++;
        size_t n = (size_t)(q - start);
        result = n == strlen(token) && strncmp(start, token, n) == 0;
    } else if (strncmp(s, "def", 3) == 0 && (s[3] == ' ' || s[3] == '\t')) {
        s += 3;
        while (*s == ' ' || *s == '\t') s++;
        if (strncmp(s, "self.", 5) == 0) s += 5;
        char *start = s;
        while (*s && is_simple_ident_char((unsigned char)*s)) s++;
        size_t n = (size_t)(s - start);
        result = n == strlen(token) && strncmp(start, token, n) == 0;
    } else {
        char *start = s;
        while (*s && is_simple_ident_char((unsigned char)*s)) s++;
        size_t n = (size_t)(s - start);
        if (n == strlen(token) && strncmp(start, token, n) == 0) {
            while (*s == ' ' || *s == '\t') s++;
            if ((*s == ':' && s[1] != ':') || (*s == '=' && s[1] != '=')) result = true;
        }
    }
    free(tmp);
    return result;
}

static void refs_add_location(Buf *out, int *count, const char *uri,
                              long line, long col, long len) {
    if (*count > 0) buf_puts(out, ",");
    buf_puts(out, "{\"uri\":");
    buf_json_string(out, uri);
    buf_puts(out, ",\"range\":{\"start\":{\"line\":");
    buf_printf(out, "%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}}}",
               line, col, line, col + len);
    (*count)++;
}

static void scan_field_decls_references(Buf *out, int *count, const char *uri,
                                        const char *text, const char *field_word) {
    const char *name = field_word[0] == '@' ? field_word + 1 : field_word;
    size_t nlen = strlen(name);
    if (nlen == 0) return;
    const char *p = text;
    long ln = 0;
    while (*p) {
        const char *line_start = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
        char *tmp = strndup(line_start, len);
        char *s = tmp;
        while (*s == ' ' || *s == '\t') s++;
        if (*s && *s != '#' && *s != '\r' &&
            strncmp(s, name, nlen) == 0 && !is_simple_ident_char((unsigned char)s[nlen])) {
            char *q = s + nlen;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == ':' && q[1] != ':') {
                refs_add_location(out, count, uri, ln, (long)(s - tmp), (long)nlen);
            }
        }
        free(tmp);
        if (!nl) break;
        p = nl + 1;
        ln++;
    }
}

static void scan_references_text(Buf *out, int *count, const char *uri,
                                 const char *text, const char *word, bool include_decl) {
    if (!text || !word || !*word) return;
    bool field = word[0] == '@';
    const char *p = text;
    const char *ls = text;
    long line = 0, col = 0;
    while (*p) {
        if (*p == '#') {
            while (*p && *p != '\n') {
                p++;
                col++;
            }
            continue;
        }
        if (*p == '"') {
            p++;
            col++;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) {
                    p += 2;
                    col += 2;
                } else if (*p == '\n') {
                    p++;
                    line++;
                    col = 0;
                    ls = p;
                } else {
                    p++;
                    col++;
                }
            }
            if (*p == '"') {
                p++;
                col++;
            }
            continue;
        }
        if (field && *p == '@' && is_simple_ident_char((unsigned char)p[1])) {
            const char *start = p;
            p++;
            while (*p && is_simple_ident_char((unsigned char)*p)) p++;
            size_t n = (size_t)(p - start);
            if (n == strlen(word) && strncmp(start, word, n) == 0) {
                const char *le = strchr(start, '\n');
                size_t ll = le ? (size_t)(le - ls) : strlen(ls);
                bool decl = line_declares_symbol(ls, ll, word, true);
                if (include_decl || !decl) {
                    refs_add_location(out, count, uri, line, col, (long)n);
                }
            }
            col += (long)n;
            continue;
        }
        if (!field && (isalpha((unsigned char)*p) || *p == '_')) {
            const char *start = p;
            p++;
            while (*p && is_simple_ident_char((unsigned char)*p)) p++;
            size_t n = (size_t)(p - start);
            if (n == strlen(word) && strncmp(start, word, n) == 0) {
                const char *le = strchr(start, '\n');
                size_t ll = le ? (size_t)(le - ls) : strlen(ls);
                bool decl = line_declares_symbol(ls, ll, word, false);
                if (include_decl || !decl) {
                    refs_add_location(out, count, uri, line, col, (long)n);
                }
            }
            col += (long)n;
            continue;
        }
        if (*p == '\n') {
            p++;
            line++;
            col = 0;
            ls = p;
            continue;
        }
        p++;
        col++;
    }
    if (field && include_decl) {
        scan_field_decls_references(out, count, uri, text, word);
    }
}

static void handle_references(const char *msg, const char *id_raw) {
    char *uri = json_get_string(msg, "uri");
    long line = json_get_number(msg, "line", 0);
    long col = json_get_number(msg, "character", 0);
    Doc *d = uri ? doc_find(uri) : NULL;
    if (!d || !d->text) {
        send_response_raw(id_raw, "[]");
        free(uri);
        return;
    }
    CursorSymbol sym;
    if (!cursor_symbol_at(d->text, line, col, &sym) || !sym.word[0]) {
        send_response_raw(id_raw, "[]");
        free(uri);
        return;
    }
    bool include_decl = json_get_bool(msg, "includeDeclaration", false);
    const char *word = sym.word;
    Buf out;
    memset(&out, 0, sizeof(out));
    buf_puts(&out, "[");
    int count = 0;

    for (int i = 0; i < g_doc_count; i++) {
        if (g_docs[i].text) {
            scan_references_text(&out, &count, g_docs[i].uri, g_docs[i].text,
                                 word, include_decl);
        }
    }

    PathList files;
    memset(&files, 0, sizeof(files));
    char *src_root = find_source_root(d->path);
    char *std_root = find_std_root();
    bool in_std = std_root && path_under_dir(d->path, std_root);
    if (in_std) {
        collect_stone_files(std_root, &files);
    } else if (src_root) {
        collect_stone_files(src_root, &files);
    }
    free(src_root);
    free(std_root);
    if (files.count > 1) qsort(files.paths, (size_t)files.count, sizeof(char *), path_cmp);
    for (int i = 0; i < files.count; i++) {
        const char *path = files.paths[i];
        if (path_is_open_doc(path)) continue;
        char *text = read_text_file(path);
        if (!text) continue;
        char *furi = path_to_uri(path);
        scan_references_text(&out, &count, furi, text, word, include_decl);
        free(furi);
        free(text);
    }
    pathlist_free(&files);
    buf_puts(&out, "]");
    send_response_raw(id_raw, out.data);
    free(out.data);
    free(uri);
}

static void handle_formatting(const char *msg, const char *id_raw) {
    char *uri = json_get_string(msg, "uri");
    Doc *d = uri ? doc_find(uri) : NULL;
    if (!d || !d->text) {
        send_response_raw(id_raw, "[]");
        free(uri);
        return;
    }
    char *formatted = stone_format_source(d->text);
    if (strcmp(formatted, d->text) == 0) {
        send_response_raw(id_raw, "[]");
        free(formatted);
        free(uri);
        return;
    }
    long end_line = 0, end_col = 0;
    for (const char *p = d->text; *p; p++) {
        if (*p == '\n') { end_line++; end_col = 0; }
        else end_col++;
    }
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "[{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":");
    buf_printf(&b, "%ld,\"character\":%ld}},\"newText\":", end_line, end_col);
    buf_json_string(&b, formatted);
    buf_puts(&b, "}]");
    send_response_raw(id_raw, b.data);
    free(b.data);
    free(formatted);
    free(uri);
}

static void handle_document_symbols(const char *msg, const char *id_raw) {
    char *uri = json_get_string(msg, "uri");
    Doc *d = uri ? doc_find(uri) : NULL;
    if (!d) { send_response_raw(id_raw, "[]"); free(uri); return; }
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "[");
    const char *p = d->text;
    long ln = 0;
    bool first = true;
    LspModuleFrame stack[32];
    int depth = 0;
    while (*p) {
        const char *line_start = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
        char *tmp = strndup(line_start, len);
        char *s = tmp;
        int indent = 0;
        while (*s == ' ' || *s == '\t') {
            indent += (*s == '\t') ? 4 : 1;
            s++;
        }
        while (depth > 0 && stack[depth - 1].indent >= indent) depth--;
        int kind = 0;
        char *name = NULL;
        char qualified[512];
        if (strncmp(s, "module ", 7) == 0) {
            kind = 2;
            char *q = s + 7;
            while (*q == ' ' || *q == '\t') q++;
            name = q;
            char *r = q;
            while (*r && (isalnum((unsigned char)*r) || *r == '_' || *r == ':')) r++;
            char save = *r;
            *r = '\0';
            if (depth > 0 && indent > stack[depth - 1].indent) {
                snprintf(qualified, sizeof(qualified), "%.200s::%.200s", stack[depth - 1].name, name);
            } else {
                snprintf(qualified, sizeof(qualified), "%.500s", name);
            }
            if (depth < 32) {
                stack[depth].indent = indent;
                snprintf(stack[depth].name, sizeof(stack[depth].name), "%.255s", qualified);
                depth++;
            }
            *r = save;
        } else {
            char *q = s;
            for (;;) {
                char *w = q;
                while (*q && (isalpha((unsigned char)*q) || *q == '_')) q++;
                size_t n = (size_t)(q - w);
                if (is_kw_lsp(w, n, "private") || is_kw_lsp(w, n, "public") ||
                    is_kw_lsp(w, n, "protected") || is_kw_lsp(w, n, "abstract")) {
                    while (*q == ' ' || *q == '\t') q++;
                    continue;
                }
                q = w;
                break;
            }
            if (strncmp(q, "def ", 4) == 0) {
                kind = 6;
                name = q + 4;
                if (strncmp(name, "self.", 5) == 0) name += 5;
            } else if (strncmp(q, "alias ", 6) == 0) {
                kind = 13;
                name = q + 6;
            }
        }
        if (kind && name) {
            char *display = name;
            if (kind == 2) display = qualified;
            char *q = (kind == 2) ? display : name;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == '?' || *q == ':' || *q == '.')) q++;
            char save = *q;
            *q = '\0';
            long col = (long)(name - tmp);
            if (!first) buf_puts(&b, ",");
            first = false;
            buf_puts(&b, "{\"name\":");
            buf_json_string(&b, display);
            buf_puts(&b, ",\"kind\":");
            buf_printf(&b, "%d,\"range\":{\"start\":{\"line\":%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}},\"selectionRange\":{\"start\":{\"line\":%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}}}",
                       kind, ln, col, ln, col + (long)strlen(display), ln, col, ln, col + (long)strlen(display));
            *q = save;
        }
        free(tmp);
        if (!nl) break;
        p = nl + 1;
        ln++;
    }
    buf_puts(&b, "]");
    send_response_raw(id_raw, b.data);
    free(b.data);
    free(uri);
}

static void handle_completion(const char *msg, const char *id_raw) {
    (void)msg;
    static const char *items[] = {
        "module", "def", "self", "include", "extend", "alias", "if", "elsif", "unless",
        "else", "while", "until", "loop", "for", "in", "begin", "case", "when", "return",
        "break", "continue", "next", "redo", "try", "forall", "where", "includes", "yield",
        "abstract", "private", "protected", "public", "ensure", "rescue", "raise", "do",
        "Result", "Option", "Ok", "Err", "Some", "None", "panic", "puts",
        "Int", "Int32", "Int64", "Float", "Float64", "Bool", "String", "Void",
        "Array", "Slice", "Hash", "Proc",
        "before_action", "after_action", "around_action", "prepend_before_action",
        "append_before_action", "skip_before_action", "skip_after_action",
        "allow_unauthenticated_access", "validates", "scope", "belongs_to",
        "has_many", "has_one", "task",
        NULL
    };
    static const char *ops[] = {
        "||=", "&&=", "**=", "**", "<=>", "===", "<<=", ">>=", "<<", ">>",
        "&=", "|=", "^=", "&", "|", "^", "~", NULL
    };
    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "[");
    for (int i = 0; items[i]; i++) {
        if (i > 0) buf_puts(&b, ",");
        buf_puts(&b, "{\"label\":");
        buf_json_string(&b, items[i]);
        buf_puts(&b, ",\"kind\":14}");
    }
    for (int i = 0; ops[i]; i++) {
        buf_puts(&b, ",{\"label\":");
        buf_json_string(&b, ops[i]);
        buf_puts(&b, ",\"kind\":24}");
    }
    buf_puts(&b, "]");
    send_response_raw(id_raw, b.data);
    free(b.data);
}

static char *read_message(void) {
    char line[512];
    long content_length = -1;
    while (fgets(line, sizeof(line), stdin)) {
        if (strcmp(line, "\r\n") == 0 || strcmp(line, "\n") == 0) break;
        if (strncasecmp(line, "Content-Length:", 15) == 0) {
            content_length = strtol(line + 15, NULL, 10);
        }
    }
    if (content_length < 0) return NULL;
    char *body = xcalloc((size_t)content_length + 1, 1);
    size_t want = (size_t)content_length, got = 0;
    while (got < want) {
        size_t n = fread(body + got, 1, want - got, stdin);
        if (n == 0) {
            if (ferror(stdin) && errno == EINTR) {
                clearerr(stdin);
                continue;
            }
            free(body);
            return NULL;
        }
        got += n;
    }
    body[got] = '\0';
    return body;
}

static void lsp_cleanup(void) {
    pending_cancel();
    debounce_clear();
    for (int i = 0; i < g_doc_count; i++) {
        free(g_docs[i].uri);
        free(g_docs[i].path);
        free(g_docs[i].real_path);
        free(g_docs[i].entry);
        free(g_docs[i].text);
    }
    free(g_docs);
    g_docs = NULL;
    g_doc_count = 0;
    g_doc_cap = 0;
}

int main(void) {
    setvbuf(stdin, NULL, _IONBF, 0);
    bool shutdown_seen = false;
    for (;;) {
        int timeout = -1;
        if (g_debounce_active && g_pending.pid <= 0) {
            long long remaining = g_debounce_deadline - monotonic_ms();
            if (remaining <= 0) {
                debounce_fire();
                continue;
            }
            timeout = (int)remaining;
        }
        struct pollfd fds[2];
        fds[0].fd = STDIN_FILENO;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        int nfds = 1;
        if (g_pending.pid > 0) {
            fds[1].fd = g_pending.fd;
            fds[1].events = POLLIN;
            fds[1].revents = 0;
            nfds = 2;
        }
        int pr = poll(fds, (nfds_t)nfds, timeout);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            debounce_fire();
            continue;
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            char *msg = read_message();
            if (!msg) break;
            char *method = json_get_string(msg, "method");
            char *id_raw = json_get_raw_value(msg, "id");
            if (method == NULL) {
                free(msg);
                continue;
            }
            if (strcmp(method, "initialize") == 0) {
                const char *caps =
                    "{\"capabilities\":{"
                    "\"textDocumentSync\":{\"openClose\":true,\"change\":1},"
                    "\"hoverProvider\":true,\"definitionProvider\":true,"
                    "\"referencesProvider\":true,"
                    "\"documentFormattingProvider\":true,"
                    "\"documentSymbolProvider\":true,"
                    "\"completionProvider\":{\"triggerCharacters\":[\".\",\":\"]}"
                    "},\"serverInfo\":{\"name\":\"stone-lsp\",\"version\":\"0.1.0-dev\"}}";
                send_response_raw(id_raw, caps);
            } else if (strcmp(method, "initialized") == 0) {
                /* no-op */
            } else if (strcmp(method, "shutdown") == 0) {
                shutdown_seen = true;
                send_response_raw(id_raw, "null");
            } else if (strcmp(method, "exit") == 0) {
                free(method);
                free(id_raw);
                free(msg);
                lsp_cleanup();
                return shutdown_seen ? 0 : 0;
            } else if (strcmp(method, "textDocument/didOpen") == 0) {
                char *uri = json_get_string(msg, "uri");
                char *text = json_get_string(msg, "text");
                if (uri && text) {
                    Doc *d = doc_upsert(uri, text, true);
                    publish_diagnostics(d);
                }
                free(uri);
                free(text);
            } else if (strcmp(method, "textDocument/didChange") == 0) {
                char *uri = json_get_string(msg, "uri");
                const char *changes = strstr(msg, "\"contentChanges\"");
                char *text = NULL;
                if (changes) text = json_get_string(changes, "text");
                if (uri && text) {
                    Doc *d = doc_upsert(uri, text, true);
                    pending_cancel();
                    publish_lint_diagnostics(d);
                    debounce_schedule(d);
                }
                free(uri);
                free(text);
            } else if (strcmp(method, "textDocument/didSave") == 0) {
                char *uri = json_get_string(msg, "uri");
                Doc *d = uri ? doc_find(uri) : NULL;
                if (d) {
                    debounce_clear();
                    if (!(g_pending.pid > 0 && strcmp(g_pending.uri, d->uri) == 0 &&
                          g_pending.hash == d->hash)) {
                        if (d->hash != d->last_compiled_hash) pending_start(d);
                    }
                }
                free(uri);
            } else if (strcmp(method, "textDocument/didClose") == 0) {
                char *uri = json_get_string(msg, "uri");
                if (uri) {
                    if (g_debounce_uri && strcmp(g_debounce_uri, uri) == 0) debounce_clear();
                    if (g_pending.pid > 0 && g_pending.uri &&
                        strcmp(g_pending.uri, uri) == 0) pending_cancel();
                    doc_remove(uri);
                }
                free(uri);
            } else if (strcmp(method, "textDocument/hover") == 0) {
                handle_hover(msg, id_raw);
            } else if (strcmp(method, "textDocument/definition") == 0) {
                handle_definition(msg, id_raw);
            } else if (strcmp(method, "textDocument/references") == 0) {
                handle_references(msg, id_raw);
            } else if (strcmp(method, "textDocument/formatting") == 0) {
                handle_formatting(msg, id_raw);
            } else if (strcmp(method, "textDocument/documentSymbol") == 0) {
                handle_document_symbols(msg, id_raw);
            } else if (strcmp(method, "textDocument/completion") == 0) {
                handle_completion(msg, id_raw);
            } else if (id_raw) {
                send_response_raw(id_raw, "null");
            }
            free(method);
            free(id_raw);
            free(msg);
            continue;
        }
        if (nfds > 1 && fds[1].revents) {
            pending_drain();
        }
    }
    lsp_cleanup();
    return 0;
}
