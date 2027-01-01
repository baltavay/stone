#include "stonec.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char g_fatal_msg[2048];

void *xcalloc(size_t n, size_t size) {
    void *p = calloc(n, size);
    if (p == NULL && n != 0 && size != 0) {
        fprintf(stderr, "stonec: out of memory\n");
        exit(1);
    }
    return p;
}

void *xrealloc(void *p, size_t size) {
    void *q = realloc(p, size);
    if (q == NULL && size != 0) {
        fprintf(stderr, "stonec: out of memory\n");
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

typedef struct DiagSource {
    int start_line;
    int line_count;
    char *path;
    char **lines;
} DiagSource;

static DiagSource *g_diag_sources = NULL;
static int g_diag_source_count = 0;
static int g_diag_source_cap = 0;
static int g_diag_next_line = 1;
static bool g_diag_json = false;

void diagnostic_set_json(bool enabled) {
    g_diag_json = enabled;
}

int diagnostic_register_source(const char *path, const char *source) {
    if (g_diag_source_count == g_diag_source_cap) {
        g_diag_source_cap = g_diag_source_cap ? g_diag_source_cap * 2 : 8;
        g_diag_sources = xrealloc(g_diag_sources, sizeof(DiagSource) * (size_t)g_diag_source_cap);
    }
    int count = 1;
    for (const char *p = source; *p; p++) if (*p == '\n') count++;
    char **lines = xcalloc((size_t)count, sizeof(char *));
    const char *start = source;
    int idx = 0;
    for (const char *p = source;; p++) {
        if (*p == '\n' || *p == '\0') {
            size_t len = (size_t)(p - start);
            if (len > 0 && start[len - 1] == '\r') len--;
            lines[idx++] = xstrndup(start, len);
            if (*p == '\0') break;
            start = p + 1;
        }
    }
    int start_line = g_diag_next_line;
    DiagSource *ds = &g_diag_sources[g_diag_source_count++];
    ds->start_line = start_line;
    ds->line_count = count;
    ds->path = xstrdup(path ? path : "<input>");
    ds->lines = lines;
    g_diag_next_line = start_line + count + 1;
    return start_line;
}

static DiagSource *diag_find_source(int global_line, int *local_line) {
    for (int i = 0; i < g_diag_source_count; i++) {
        DiagSource *ds = &g_diag_sources[i];
        if (global_line >= ds->start_line && global_line < ds->start_line + ds->line_count) {
            *local_line = global_line - ds->start_line + 1;
            return ds;
        }
    }
    *local_line = global_line;
    return NULL;
}

static void diag_json_string(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
            case '"': fputs("\\\"", f); break;
            case '\\': fputs("\\\\", f); break;
            case '\n': fputs("\\n", f); break;
            case '\r': fputs("\\r", f); break;
            case '\t': fputs("\\t", f); break;
            default:
                if (*p < 0x20) fprintf(f, "\\u%04x", *p);
                else fputc(*p, f);
        }
    }
    fputc('"', f);
}

_Noreturn static void diag_finish(int line, int col, int len, const char *message) {
    int local_line = line;
    DiagSource *ds = diag_find_source(line, &local_line);
    const char *path = ds ? ds->path : NULL;
    const char *source_line = NULL;
    if (ds && local_line >= 1 && local_line <= ds->line_count) source_line = ds->lines[local_line - 1];
    if (col <= 0) col = 1;
    if (len <= 0) len = 1;
    if (source_line != NULL && col == 1 && len == 1) {
        const char *q = message;
        while ((q = strchr(q, '\'')) != NULL) {
            const char *e = strchr(q + 1, '\'');
            if (!e) break;
            size_t n = (size_t)(e - (q + 1));
            if (n > 0 && n < 256) {
                char token[256];
                memcpy(token, q + 1, n);
                token[n] = '\0';
                const char *at = strstr(source_line, token);
                if (at != NULL) {
                    col = (int)(at - source_line) + 1;
                    len = (int)n;
                    break;
                }
            }
            q = e + 1;
        }
    }

    if (g_diag_json) {
        fputs("{\"severity\":\"error\",\"message\":", stderr);
        diag_json_string(stderr, message);
        fputs(",\"file\":", stderr);
        diag_json_string(stderr, path ? path : "");
        fprintf(stderr, ",\"line\":%d,\"column\":%d,\"length\":%d,\"lineText\":", local_line, col, len);
        diag_json_string(stderr, source_line ? source_line : "");
        fputs("}\n", stderr);
        exit(1);
    }

    fprintf(stderr, "error: %s\n", message);
    if (ds != NULL) {
        fprintf(stderr, " --> %s:%d:%d\n", path, local_line, col);
        char num[32];
        snprintf(num, sizeof(num), "%d", local_line);
        int width = (int)strlen(num);
        fprintf(stderr, "%*s |\n", width, "");
        fprintf(stderr, "%*d | %s\n", width, local_line, source_line ? source_line : "");
        fprintf(stderr, "%*s | ", width, "");
        if (col > 1) fprintf(stderr, "%*s", col - 1, "");
        int caret = len > 0 ? len : 1;
        for (int i = 0; i < caret; i++) fputc('^', stderr);
        fputc('\n', stderr);
    }
    exit(1);
}

_Noreturn void fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_fatal_msg, sizeof(g_fatal_msg), fmt, ap);
    va_end(ap);
    if (g_diag_json) {
        fputs("{\"severity\":\"error\",\"message\":", stderr);
        diag_json_string(stderr, g_fatal_msg);
        fputs(",\"file\":\"\",\"line\":0,\"column\":1,\"length\":1,\"lineText\":\"\"}\n", stderr);
        exit(1);
    }
    fprintf(stderr, "error: %s\n", g_fatal_msg);
    exit(1);
}

_Noreturn void fatal_at_line(int line, int col, int len, const char *fmt, ...) {
    char buf[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    diag_finish(line, col, len, buf);
}

_Noreturn void fatal_line(int line, const char *fmt, ...) {
    char buf[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    diag_finish(line, 1, 1, buf);
}

static void util_module_add_string(char ***arr, int *count, int *cap, char *s) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = xrealloc(*arr, sizeof(char *) * (size_t)*cap);
    }
    (*arr)[(*count)++] = s;
}

static void util_module_add_field(ModuleDecl *m, FieldDecl f) {
    if (m->field_count == m->field_cap) {
        m->field_cap = m->field_cap ? m->field_cap * 2 : 4;
        m->fields = xrealloc(m->fields, sizeof(FieldDecl) * (size_t)m->field_cap);
    }
    m->fields[m->field_count++] = f;
}

static void util_module_add_method(DefDecl ***arr, int *count, int *cap, DefDecl *d) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = xrealloc(*arr, sizeof(DefDecl *) * (size_t)*cap);
    }
    (*arr)[(*count)++] = d;
}

void program_add_module(Program *p, ModuleDecl *m) {
    ModuleDecl *existing = program_find_module(p, m->name);
    if (existing != NULL) {
        if (existing->type_param_count == 0 && m->type_param_count > 0) {
            existing->type_params = m->type_params;
            existing->type_param_defaults = m->type_param_defaults;
            existing->type_param_constraints = m->type_param_constraints;
            existing->type_param_count = m->type_param_count;
        }
        for (int i = 0; i < m->include_count; i++) {
            bool dup = false;
            for (int j = 0; j < existing->include_count; j++) {
                if (strcmp(existing->includes[j], m->includes[i]) == 0) { dup = true; break; }
            }
            if (!dup) util_module_add_string(&existing->includes, &existing->include_count,
                                             &existing->include_cap, xstrdup(m->includes[i]));
        }
        for (int i = 0; i < m->extend_count; i++) {
            bool dup = false;
            for (int j = 0; j < existing->extend_count; j++) {
                if (strcmp(existing->extends[j], m->extends[i]) == 0) { dup = true; break; }
            }
            if (!dup) util_module_add_string(&existing->extends, &existing->extend_count,
                                             &existing->extend_cap, xstrdup(m->extends[i]));
        }
        for (int i = 0; i < m->field_count; i++) {
            for (int j = 0; j < existing->field_count; j++) {
                if (strcmp(existing->fields[j].name, m->fields[i].name) == 0) {
                    fatal_line(m->fields[i].line, "duplicate field '%s' in module '%s'",
                               m->fields[i].name, m->name);
                }
            }
            util_module_add_field(existing, m->fields[i]);
        }
        for (int i = 0; i < m->method_count; i++) {
            util_module_add_method(&existing->methods, &existing->method_count,
                                   &existing->method_cap, m->methods[i]);
        }
        for (int i = 0; i < m->type_method_count; i++) {
            util_module_add_method(&existing->type_methods, &existing->type_method_count,
                                   &existing->type_method_cap, m->type_methods[i]);
        }
        if (existing->orm_table == NULL && m->orm_table != NULL) {
            existing->orm_table = xstrdup(m->orm_table);
        }
        if (existing->orm_primary_key == NULL && m->orm_primary_key != NULL) {
            existing->orm_primary_key = xstrdup(m->orm_primary_key);
        }
        if (existing->orm_sti_column == NULL && m->orm_sti_column != NULL) {
            existing->orm_sti_column = xstrdup(m->orm_sti_column);
        }
        if (existing->orm_sti_type == NULL && m->orm_sti_type != NULL) {
            existing->orm_sti_type = xstrdup(m->orm_sti_type);
        }
        if (m->orm_abstract) existing->orm_abstract = true;
        if (existing->migration_version == NULL && m->migration_version != NULL) {
            existing->migration_version = m->migration_version;
        }
        for (int i = 0; i < m->orm_association_count; i++) {
            if (existing->orm_association_count == existing->orm_association_cap) {
                existing->orm_association_cap = existing->orm_association_cap
                    ? existing->orm_association_cap * 2 : 4;
                existing->orm_associations = xrealloc(existing->orm_associations,
                    sizeof(OrmAssociation) * (size_t)existing->orm_association_cap);
            }
            existing->orm_associations[existing->orm_association_count++] = m->orm_associations[i];
        }
        for (int i = 0; i < m->orm_column_alias_count; i++) {
            if (existing->orm_column_alias_count == existing->orm_column_alias_cap) {
                existing->orm_column_alias_cap = existing->orm_column_alias_cap
                    ? existing->orm_column_alias_cap * 2 : 4;
                existing->orm_column_aliases = xrealloc(existing->orm_column_aliases,
                    sizeof(OrmColumnAlias) * (size_t)existing->orm_column_alias_cap);
            }
            existing->orm_column_aliases[existing->orm_column_alias_count++] = m->orm_column_aliases[i];
        }
        for (int i = 0; i < m->orm_attachment_count; i++) {
            if (existing->orm_attachment_count == existing->orm_attachment_cap) {
                existing->orm_attachment_cap = existing->orm_attachment_cap
                    ? existing->orm_attachment_cap * 2 : 4;
                existing->orm_attachments = xrealloc(existing->orm_attachments,
                    sizeof(OrmAttachment) * (size_t)existing->orm_attachment_cap);
            }
            existing->orm_attachments[existing->orm_attachment_count++] = m->orm_attachments[i];
        }
        for (int i = 0; i < m->orm_virtual_field_count; i++) {
            if (existing->orm_virtual_field_count == existing->orm_virtual_field_cap) {
                existing->orm_virtual_field_cap = existing->orm_virtual_field_cap
                    ? existing->orm_virtual_field_cap * 2 : 4;
                existing->orm_virtual_fields = xrealloc(existing->orm_virtual_fields,
                    sizeof(char *) * (size_t)existing->orm_virtual_field_cap);
            }
            existing->orm_virtual_fields[existing->orm_virtual_field_count++] = m->orm_virtual_fields[i];
        }
        for (int i = 0; i < m->orm_scope_count; i++) {
            if (existing->orm_scope_count == existing->orm_scope_cap) {
                existing->orm_scope_cap = existing->orm_scope_cap
                    ? existing->orm_scope_cap * 2 : 4;
                existing->orm_scopes = xrealloc(existing->orm_scopes,
                    sizeof(OrmScope) * (size_t)existing->orm_scope_cap);
            }
            existing->orm_scopes[existing->orm_scope_count++] = m->orm_scopes[i];
        }
        for (int i = 0; i < m->task_count; i++) {
            if (existing->task_count == existing->task_cap) {
                existing->task_cap = existing->task_cap ? existing->task_cap * 2 : 4;
                existing->tasks = xrealloc(existing->tasks,
                    sizeof(TaskDecl) * (size_t)existing->task_cap);
            }
            existing->tasks[existing->task_count++] = m->tasks[i];
        }
        return;
    }
    if (p->module_count == p->module_cap) {
        p->module_cap = p->module_cap ? p->module_cap * 2 : 8;
        p->modules = xrealloc(p->modules, sizeof(ModuleDecl *) * (size_t)p->module_cap);
    }
    m->type_id = p->module_count + 1;
    p->modules[p->module_count++] = m;
}

void program_add_function(Program *p, DefDecl *f) {
    if (p->function_count == p->function_cap) {
        p->function_cap = p->function_cap ? p->function_cap * 2 : 8;
        p->functions = xrealloc(p->functions, sizeof(DefDecl *) * (size_t)p->function_cap);
    }
    p->functions[p->function_count++] = f;
}

void program_add_extend(Program *p, const char *name) {
    for (int i = 0; i < p->extend_count; i++) {
        if (strcmp(p->extends[i], name) == 0) return;
    }
    if (p->extend_count == p->extend_cap) {
        p->extend_cap = p->extend_cap ? p->extend_cap * 2 : 4;
        p->extends = xrealloc(p->extends, sizeof(char *) * (size_t)p->extend_cap);
    }
    p->extends[p->extend_count++] = xstrdup(name);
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
