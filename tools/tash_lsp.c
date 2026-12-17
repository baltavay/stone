#define _GNU_SOURCE

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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
#include <unistd.h>

static void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n, sz);
    if (!p) { fputs("tash-lsp: out of memory\n", stderr); exit(1); }
    return p;
}

static char *xstrdup(const char *s) {
    char *p = strdup(s ? s : "");
    if (!p) { fputs("tash-lsp: out of memory\n", stderr); exit(1); }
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
        if (!b->data) { fputs("tash-lsp: out of memory\n", stderr); exit(1); }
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
    char *text;
} Doc;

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
            if (!g_docs) { fputs("tash-lsp: out of memory\n", stderr); exit(1); }
        }
        d = &g_docs[g_doc_count++];
        memset(d, 0, sizeof(*d));
        d->uri = xstrdup(uri);
        d->path = uri_to_path(uri);
    }
    if (have_text) {
        free(d->text);
        d->text = xstrdup(text);
    }
    return d;
}

static void doc_remove(const char *uri) {
    for (int i = 0; i < g_doc_count; i++) {
        if (strcmp(g_docs[i].uri, uri) == 0) {
            free(g_docs[i].uri);
            free(g_docs[i].path);
            free(g_docs[i].text);
            g_docs[i] = g_docs[--g_doc_count];
            return;
        }
    }
}

static char *find_compiler(void) {
    const char *env = getenv("TASH_LSP_TASHC");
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
            strcat(cand, "/tashc");
            if (access(cand, X_OK) == 0) return cand;
            free(cand);
        }
    }
    return xstrdup("tashc");
}

static int run_compiler_check(const char *path, char *errbuf, size_t errcap) {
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
        char *argv[] = { compiler, "--check", "--json-diagnostics", (char *)path, NULL };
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

static void publish_diagnostics(Doc *doc) {
    char err[8192];
    int seq = (int)getpid();
    char *path = doc->path;
    char *slash = strrchr(path, '/');
    char *dir = slash ? strndup(path, (size_t)(slash - path)) : xstrdup(".");
    char *tmp = NULL;
    if (slash) tmp = NULL;
    char tmpbuf[PATH_MAX];
    snprintf(tmpbuf, sizeof(tmpbuf), "%s/.tash_lsp_%ld_%d.tash", dir, (long)getpid(), seq);
    tmp = tmpbuf;
    FILE *f = fopen(tmp, "wb");
    if (f && doc->text) {
        fwrite(doc->text, 1, strlen(doc->text), f);
        fclose(f);
    } else if (f) {
        fclose(f);
    }
    int rc = run_compiler_check(tmp, err, sizeof(err));
    unlink(tmp);
    free(dir);

    Buf b;
    memset(&b, 0, sizeof(b));
    buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
    buf_json_string(&b, doc->uri);
    buf_puts(&b, ",\"diagnostics\":[");
    if (rc != 0) {
        char *msg = json_get_string(err, "message");
        if (!msg) {
            msg = xstrdup(err[0] ? err : "compiler failed");
            size_t n = strlen(msg);
            while (n > 0 && isspace((unsigned char)msg[n - 1])) msg[--n] = '\0';
        }
        long line = json_get_number(err, "line", 0);
        long col = json_get_number(err, "column", 1);
        long len = json_get_number(err, "length", 1);
        if (line < 1) line = 1;
        if (col < 1) col = 1;
        if (len < 1) len = 1;
        buf_puts(&b, "{\"range\":{\"start\":{\"line\":");
        buf_printf(&b, "%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}},",
                   line - 1, col - 1, line - 1, col - 1 + len);
        buf_puts(&b, "\"severity\":1,\"source\":\"tashc\",\"message\":");
        buf_json_string(&b, msg);
        buf_puts(&b, "}");
        free(msg);
    }
    buf_puts(&b, "]}}");
    send_message(&b);
    free(b.data);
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
    size_t n = b - a;
    if (n >= outcap) n = outcap - 1;
    memcpy(out, line_start + a, n);
    out[n] = '\0';
    return line_start + a;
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
        { "puts", "puts value: print a value followed by newline" },
        { "Int", "Int/Int64: signed 64-bit integer" },
        { "Int32", "Int32: signed 32-bit integer" },
        { "Float", "Float/Float64: IEEE double" },
        { "Bool", "Bool: true or false" },
        { "String", "String: immutable UTF-8 GC string" },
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

static void handle_definition(const char *msg, const char *id_raw) {
    char *uri = json_get_string(msg, "uri");
    long line = json_get_number(msg, "line", 0);
    long col = json_get_number(msg, "character", 0);
    Doc *d = uri ? doc_find(uri) : NULL;
    if (!d) { send_response_raw(id_raw, "null"); free(uri); return; }
    char word[128];
    word_at(d->text, line, col, word, sizeof(word));
    if (!word[0]) { send_response_raw(id_raw, "null"); free(uri); return; }
    const char *p = d->text;
    long ln = 0;
    bool found = false;
    long found_line = 0, found_col = 0;
    while (*p) {
        const char *line_start = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
        char *tmp = strndup(line_start, len);
        char *s = tmp;
        while (*s == ' ' || *s == '\t') s++;
        char *match = NULL;
        if (strncmp(s, "module ", 7) == 0) {
            char *name = s + 7;
            char *q = name;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == ':')) q++;
            *q = '\0';
            char *last = strrchr(name, ':');
            const char *shortn = last ? last + 1 : name;
            if (strcmp(shortn, word) == 0) match = name;
        } else if (strncmp(s, "def ", 4) == 0) {
            char *name = s + 4;
            if (strncmp(name, "self.", 5) == 0) name += 5;
            char *q = name;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == '?')) q++;
            *q = '\0';
            if (strcmp(name, word) == 0) match = name;
        } else if (strncmp(s, "alias ", 6) == 0) {
            char *name = s + 6;
            char *q = name;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == ':')) q++;
            *q = '\0';
            char *last = strrchr(name, ':');
            const char *shortn = last ? last + 1 : name;
            if (strcmp(shortn, word) == 0) match = name;
        }
        if (match) {
            char *needle = strstr(tmp, match);
            found_col = needle ? (long)(needle - tmp) : (long)(s - tmp);
            found_line = ln;
            found = true;
            free(tmp);
            break;
        }
        free(tmp);
        if (!nl) break;
        p = nl + 1;
        ln++;
    }
    if (!found) {
        send_response_raw(id_raw, "null");
    } else {
        Buf b;
        memset(&b, 0, sizeof(b));
        buf_puts(&b, "{\"uri\":");
        buf_json_string(&b, d->uri);
        buf_puts(&b, ",\"range\":{\"start\":{\"line\":");
        buf_printf(&b, "%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}}}",
                   found_line, found_col, found_line, found_col + (long)strlen(word));
        send_response_raw(id_raw, b.data);
        free(b.data);
    }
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
    while (*p) {
        const char *line_start = p;
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
        char *tmp = strndup(line_start, len);
        char *s = tmp;
        while (*s == ' ' || *s == '\t') s++;
        int kind = 0;
        char *name = NULL;
        if (strncmp(s, "module ", 7) == 0) { kind = 2; name = s + 7; }
        else if (strncmp(s, "def self.", 9) == 0) { kind = 6; name = s + 9; }
        else if (strncmp(s, "def ", 4) == 0) { kind = 6; name = s + 4; }
        else if (strncmp(s, "alias ", 6) == 0) { kind = 13; name = s + 6; }
        if (kind && name) {
            char *q = name;
            while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == '?' || *q == ':' || *q == '.')) q++;
            char save = *q;
            *q = '\0';
            long col = (long)(name - tmp);
            if (!first) buf_puts(&b, ",");
            first = false;
            buf_puts(&b, "{\"name\":");
            buf_json_string(&b, name);
            buf_puts(&b, ",\"kind\":");
            buf_printf(&b, "%d,\"range\":{\"start\":{\"line\":%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}},\"selectionRange\":{\"start\":{\"line\":%ld,\"character\":%ld},\"end\":{\"line\":%ld,\"character\":%ld}}}",
                       kind, ln, col, ln, col + (long)strlen(name), ln, col, ln, col + (long)strlen(name));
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
        "break", "continue", "next", "redo", "try", "forall", "where", "includes",
        "Result", "Option", "Ok", "Err", "Some", "None", "panic", "puts",
        "Int", "Int32", "Float", "Bool", "String", "Void",
        NULL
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
    size_t got = fread(body, 1, (size_t)content_length, stdin);
    body[got] = '\0';
    return body;
}

int main(void) {
    bool shutdown_seen = false;
    char *msg;
    while ((msg = read_message()) != NULL) {
        char *method = json_get_string(msg, "method");
        char *id_raw = json_get_raw_value(msg, "id");
        if (method == NULL) { free(msg); continue; }
        if (strcmp(method, "initialize") == 0) {
            const char *caps =
                "{\"capabilities\":{"
                "\"textDocumentSync\":{\"openClose\":true,\"change\":1},"
                "\"hoverProvider\":true,\"definitionProvider\":true,"
                "\"documentSymbolProvider\":true,"
                "\"completionProvider\":{\"triggerCharacters\":[\".\",\":\"]}"
                "},\"serverInfo\":{\"name\":\"tash-lsp\",\"version\":\"0.1.0-dev\"}}";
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
                publish_diagnostics(d);
            }
            free(uri);
            free(text);
        } else if (strcmp(method, "textDocument/didSave") == 0) {
            char *uri = json_get_string(msg, "uri");
            Doc *d = uri ? doc_find(uri) : NULL;
            if (d) publish_diagnostics(d);
            free(uri);
        } else if (strcmp(method, "textDocument/didClose") == 0) {
            char *uri = json_get_string(msg, "uri");
            if (uri) doc_remove(uri);
            free(uri);
        } else if (strcmp(method, "textDocument/hover") == 0) {
            handle_hover(msg, id_raw);
        } else if (strcmp(method, "textDocument/definition") == 0) {
            handle_definition(msg, id_raw);
        } else if (strcmp(method, "textDocument/documentSymbol") == 0) {
            handle_document_symbols(msg, id_raw);
        } else if (strcmp(method, "textDocument/completion") == 0) {
            handle_completion(msg, id_raw);
        } else if (id_raw) {
            /* Unknown request: respond null so clients do not hang. */
            send_response_raw(id_raw, "null");
        }
        free(method);
        free(id_raw);
        free(msg);
    }
    return 0;
}
