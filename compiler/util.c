#include "tashc.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char g_fatal_msg[2048];

void *xcalloc(size_t n, size_t size) {
    void *p = calloc(n, size);
    if (p == NULL && n != 0 && size != 0) {
        fprintf(stderr, "tashc: out of memory\n");
        exit(1);
    }
    return p;
}

void *xrealloc(void *p, size_t size) {
    void *q = realloc(p, size);
    if (q == NULL && size != 0) {
        fprintf(stderr, "tashc: out of memory\n");
        exit(1);
    }
    return q;
}

char *xstrdup(const char *s) {
    if (s == NULL) return NULL;
    size_t n = strlen(s);
    char *p = xcalloc(n + 1, 1);
    memcpy(p, s, n);
    return p;
}

char *xstrndup(const char *s, size_t n) {
    char *p = xcalloc(n + 1, 1);
    memcpy(p, s, n);
    return p;
}

char *xasprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    char *buf = xcalloc((size_t)n + 1, 1);
    vsnprintf(buf, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return buf;
}

void sb_init(StrBuf *sb) {
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static void sb_reserve(StrBuf *sb, size_t extra) {
    size_t need = sb->len + extra + 1;
    if (need <= sb->cap) return;
    size_t cap = sb->cap ? sb->cap : 32;
    while (cap < need) cap *= 2;
    sb->data = xrealloc(sb->data, cap);
    sb->cap = cap;
}

void sb_putc(StrBuf *sb, char c) {
    sb_reserve(sb, 1);
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

void sb_putn(StrBuf *sb, const char *s, size_t n) {
    if (n == 0) {
        sb_reserve(sb, 1);
        sb->data[sb->len] = '\0';
        return;
    }
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

void sb_puts(StrBuf *sb, const char *s) {
    sb_putn(sb, s, strlen(s));
}

char *sb_take(StrBuf *sb) {
    sb_reserve(sb, 1);
    sb->data[sb->len] = '\0';
    char *p = sb->data;
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    return p;
}

_Noreturn void fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_fatal_msg, sizeof(g_fatal_msg), fmt, ap);
    va_end(ap);
    fprintf(stderr, "tashc: error: %s\n", g_fatal_msg);
    exit(1);
}

_Noreturn void fatal_line(int line, const char *fmt, ...) {
    char buf[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fprintf(stderr, "tashc: error:%d: %s\n", line, buf);
    exit(1);
}

void program_add_module(Program *p, ModuleDecl *m) {
    if (program_find_module(p, m->name)) {
        fatal_line(m->line, "duplicate module '%s'", m->name);
    }
    if (p->module_count == p->module_cap) {
        p->module_cap = p->module_cap ? p->module_cap * 2 : 8;
        p->modules = xrealloc(p->modules, sizeof(ModuleDecl *) * (size_t)p->module_cap);
    }
    p->modules[p->module_count++] = m;
}

void program_add_function(Program *p, DefDecl *f) {
    if (program_find_function(p, f->name)) {
        fatal_line(f->line, "duplicate function '%s'", f->name);
    }
    if (p->function_count == p->function_cap) {
        p->function_cap = p->function_cap ? p->function_cap * 2 : 8;
        p->functions = xrealloc(p->functions, sizeof(DefDecl *) * (size_t)p->function_cap);
    }
    p->functions[p->function_count++] = f;
}

void program_add_alias(Program *p, AliasDecl *a) {
    if (program_find_alias(p, a->name)) {
        fatal_line(a->line, "duplicate alias '%s'", a->name);
    }
    if (p->alias_count == p->alias_cap) {
        p->alias_cap = p->alias_cap ? p->alias_cap * 2 : 8;
        p->aliases = xrealloc(p->aliases, sizeof(AliasDecl *) * (size_t)p->alias_cap);
    }
    p->aliases[p->alias_count++] = a;
}

ModuleDecl *program_find_module(const Program *p, const char *name) {
    for (int i = 0; i < p->module_count; i++) {
        if (strcmp(p->modules[i]->name, name) == 0) return p->modules[i];
    }
    return NULL;
}

DefDecl *program_find_function(const Program *p, const char *name) {
    for (int i = 0; i < p->function_count; i++) {
        if (strcmp(p->functions[i]->name, name) == 0) return p->functions[i];
    }
    return NULL;
}

AliasDecl *program_find_alias(const Program *p, const char *name) {
    for (int i = 0; i < p->alias_count; i++) {
        if (strcmp(p->aliases[i]->name, name) == 0) return p->aliases[i];
    }
    return NULL;
}
