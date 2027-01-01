#include "stonec.h"
#include "tinygen.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================== */
/* Types and substitutions                                            */
/* ================================================================== */

typedef enum TypeKind {
    TY_VOID,
    TY_INT64,
    TY_INT32,
    TY_FLOAT64,
    TY_BOOL,
    TY_STRING,
    TY_SYMBOL,
    TY_MODULE,
    TY_UNION,
    TY_RESULT,
    TY_OPTION,
    TY_ARRAY,
    TY_HASH,
    TY_SLICE,
    TY_PROC,
    TY_TRAIT
} TypeKind;

typedef struct Type {
    TypeKind kind;
    const char *name;
    struct Type *args;
    int arg_count;
} Type;

typedef struct SubstEntry {
    char *var;
    Type type;
} SubstEntry;

typedef struct Subst {
    SubstEntry *items;
    int count;
    int cap;
} Subst;

static Type ty_void(void) { Type t = { TY_VOID, "Void", NULL, 0 }; return t; }
static Type ty_int64(void) { Type t = { TY_INT64, "Int64", NULL, 0 }; return t; }
static Type ty_int32(void) { Type t = { TY_INT32, "Int32", NULL, 0 }; return t; }
static Type ty_float64(void) { Type t = { TY_FLOAT64, "Float64", NULL, 0 }; return t; }
static Type ty_bool(void) { Type t = { TY_BOOL, "Bool", NULL, 0 }; return t; }
static Type ty_string(void) { Type t = { TY_STRING, "String", NULL, 0 }; return t; }
static Type ty_symbol(void) { Type t = { TY_SYMBOL, "Symbol", NULL, 0 }; return t; }
static Type ty_module(const char *name) { Type t = { TY_MODULE, name, NULL, 0 }; return t; }
static Type ty_trait(const char *name) { Type t = { TY_TRAIT, name, NULL, 0 }; return t; }
static Type ty_union(const char *name) { Type t = { TY_UNION, name, NULL, 0 }; return t; }
static Type ty_result(Type ok, Type err) {
    Type t;
    memset(&t, 0, sizeof(t));
    t.kind = TY_RESULT;
    t.name = "Result";
    t.arg_count = 2;
    t.args = xcalloc(2, sizeof(Type));
    t.args[0] = ok;
    t.args[1] = err;
    return t;
}
static Type ty_option(Type inner) {
    Type t;
    memset(&t, 0, sizeof(t));
    t.kind = TY_OPTION;
    t.name = "Option";
    t.arg_count = 1;
    t.args = xcalloc(1, sizeof(Type));
    t.args[0] = inner;
    return t;
}
static Type ty_array(Type elem) {
    Type t;
    memset(&t, 0, sizeof(t));
    t.kind = TY_ARRAY;
    t.name = "Array";
    t.arg_count = 1;
    t.args = xcalloc(1, sizeof(Type));
    t.args[0] = elem;
    return t;
}
static Type ty_slice(Type elem) {
    Type t;
    memset(&t, 0, sizeof(t));
    t.kind = TY_SLICE;
    t.name = "Slice";
    t.arg_count = 1;
    t.args = xcalloc(1, sizeof(Type));
    t.args[0] = elem;
    return t;
}
static Type ty_proc(Type *args, int count) {
    Type t;
    memset(&t, 0, sizeof(t));
    t.kind = TY_PROC;
    t.name = "Proc";
    t.arg_count = count;
    t.args = xcalloc((size_t)(count > 0 ? count : 1), sizeof(Type));
    for (int i = 0; i < count; i++) t.args[i] = args[i];
    return t;
}
static Type ty_hash(Type key, Type val) {
    Type t;
    memset(&t, 0, sizeof(t));
    t.kind = TY_HASH;
    t.name = "Hash";
    t.arg_count = 2;
    t.args = xcalloc(2, sizeof(Type));
    t.args[0] = key;
    t.args[1] = val;
    return t;
}

static bool type_eq(Type a, Type b) {
    if (a.kind != b.kind) return false;
    if (a.kind == TY_VOID) return true;
    if (a.kind == TY_RESULT || a.kind == TY_OPTION || a.kind == TY_ARRAY ||
        a.kind == TY_HASH || a.kind == TY_SLICE || a.kind == TY_PROC) {
        if (a.arg_count != b.arg_count) return false;
        for (int i = 0; i < a.arg_count; i++) {
            if (!type_eq(a.args[i], b.args[i])) return false;
        }
        return true;
    }
    return strcmp(a.name, b.name) == 0;
}

static void type_render(Type t, StrBuf *sb) {
    switch (t.kind) {
        case TY_VOID: sb_puts(sb, "Void"); break;
        case TY_INT64: sb_puts(sb, "Int64"); break;
        case TY_INT32: sb_puts(sb, "Int32"); break;
        case TY_FLOAT64: sb_puts(sb, "Float64"); break;
        case TY_BOOL: sb_puts(sb, "Bool"); break;
        case TY_STRING: sb_puts(sb, "String"); break;
        case TY_SYMBOL: sb_puts(sb, "Symbol"); break;
        case TY_MODULE: sb_puts(sb, t.name); break;
        case TY_TRAIT: sb_puts(sb, t.name); break;
        case TY_UNION: sb_puts(sb, t.name); break;
        case TY_RESULT:
            sb_puts(sb, "Result(");
            type_render(t.args[0], sb);
            sb_putc(sb, ',');
            type_render(t.args[1], sb);
            sb_putc(sb, ')');
            break;
        case TY_OPTION:
            sb_puts(sb, "Option(");
            type_render(t.args[0], sb);
            sb_putc(sb, ')');
            break;
        case TY_ARRAY:
            sb_puts(sb, "Array(");
            type_render(t.args[0], sb);
            sb_putc(sb, ')');
            break;
        case TY_SLICE:
            sb_puts(sb, "Slice(");
            type_render(t.args[0], sb);
            sb_putc(sb, ')');
            break;
        case TY_HASH:
            sb_puts(sb, "Hash(");
            type_render(t.args[0], sb);
            sb_putc(sb, ',');
            type_render(t.args[1], sb);
            sb_putc(sb, ')');
            break;
        case TY_PROC:
            sb_puts(sb, "Proc(");
            for (int i = 0; i < t.arg_count; i++) {
                if (i > 0) sb_putc(sb, ',');
                type_render(t.args[i], sb);
            }
            sb_putc(sb, ')');
            break;
    }
}

static const char *type_str(Type t) {
    static char bufs[16][512];
    static int idx = 0;
    StrBuf sb;
    sb_init(&sb);
    type_render(t, &sb);
    char *s = sb_take(&sb);
    char *out = bufs[idx++ % 16];
    snprintf(out, 512, "%s", s);
    free(s);
    return out;
}

static Type subst_lookup(const Subst *s, const char *var, bool *found) {
    *found = false;
    Type z = { TY_VOID, "Void", NULL, 0 };
    if (s == NULL) return z;
    for (int i = 0; i < s->count; i++) {
        if (strcmp(s->items[i].var, var) == 0) {
            *found = true;
            return s->items[i].type;
        }
    }
    return z;
}

static void subst_set(Subst *s, const char *var, Type t) {
    for (int i = 0; i < s->count; i++) {
        if (strcmp(s->items[i].var, var) == 0) {
            s->items[i].type = t;
            return;
        }
    }
    if (s->count == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 4;
        s->items = xrealloc(s->items, sizeof(SubstEntry) * (size_t)s->cap);
    }
    s->items[s->count].var = xstrdup(var);
    s->items[s->count].type = t;
    s->count++;
}

static Subst subst_copy(const Subst *src) {
    Subst dst;
    memset(&dst, 0, sizeof(dst));
    if (src != NULL) {
        for (int i = 0; i < src->count; i++) subst_set(&dst, src->items[i].var, src->items[i].type);
    }
    return dst;
}

/* ================================================================== */
/* Compiler state                                                     */
/* ================================================================== */

typedef enum FuncKind {
    FK_FUNCTION,
    FK_METHOD,
    FK_INIT,
    FK_TYPE_METHOD,
    FK_SCRIPT,
    FK_PROC
} FuncKind;

typedef struct BlockCapture {
    char *name;
    Type type;
} BlockCapture;

typedef struct BlockSpec {
    char **params;
    int param_count;
    StmtList *body;
    BlockCapture *captures;
    int capture_count;
    Type *yield_types;
    bool types_set;
    ModuleDecl *caller_module;
    bool caller_has_self;
    int self_slot;
    char *caller_scope;
    int line;
} BlockSpec;

typedef struct FuncSpec {
    char *key;
    tyg_sym sym;
    tyg_sig *sig;
    DefDecl *decl;
    ModuleDecl *module;
    FuncKind kind;
    Subst subst;
    Type ret_type;
    Type *param_types;
    int param_count;
    bool is_main;
    bool has_env;
    bool is_http_handler;
    bool has_http_env;
    tyg_sym http_env_sym;
    BlockSpec *block;
    int state; /* 1 queued, 2 emitting, 3 done */
} FuncSpec;

typedef struct RuntimeFn {
    const char *name;
    tyg_sym sym;
    tyg_sig *sig;
} RuntimeFn;

typedef struct StrLitEntry {
    char *text;
    size_t len;
    uint64_t hash;
    tyg_sym lit;
} StrLitEntry;

typedef struct Compiler {
    Program *prog;
    const char *scope; /* current module namespace for relative name lookup */
    tyg_module *m;
    const tyg_type *scalar[9];
    const tyg_type *void_type;
    FuncSpec **specs;
    int spec_count;
    int spec_cap;
    RuntimeFn *runtimes;
    int runtime_count;
    int runtime_cap;
    int anon_counter;
    bool preemptive_processes;
    bool has_script_entry;
    StrLitEntry *strlits;
    size_t strlit_count;
    size_t strlit_cap;
} Compiler;

static void strlit_grow(Compiler *c) {
    size_t ncap = c->strlit_cap ? c->strlit_cap * 2 : 4096;
    StrLitEntry *nt = (StrLitEntry *)xcalloc(ncap, sizeof(StrLitEntry));
    for (size_t i = 0; i < c->strlit_cap; i++) {
        StrLitEntry *e = &c->strlits[i];
        if (e->text == NULL) continue;
        size_t idx = (size_t)(e->hash & (ncap - 1));
        while (nt[idx].text != NULL) idx = (idx + 1) & (ncap - 1);
        nt[idx] = *e;
    }
    free(c->strlits);
    c->strlits = nt;
    c->strlit_cap = ncap;
}

static int scalar_for_type(Type t) {
    switch (t.kind) {
        case TY_VOID: return TYG_VOID;
        case TY_INT64: return TYG_I64;
        case TY_INT32: return TYG_I32;
        case TY_FLOAT64: return TYG_F64;
        case TY_BOOL: return TYG_I8;
        case TY_STRING:
        case TY_SYMBOL:
        case TY_MODULE:
        case TY_TRAIT:
        case TY_UNION:
        case TY_RESULT:
        case TY_OPTION:
        case TY_ARRAY:
        case TY_HASH:
        case TY_SLICE:
        case TY_PROC:
            return TYG_PTR;
    }
    return TYG_VOID;
}

static const tyg_type *tyg_scalar_type(Compiler *c, Type t) {
    if (t.kind == TY_VOID) return c->void_type;
    return c->scalar[scalar_for_type(t)];
}

static void tinygen_die(Compiler *c, const char *what) {
    const char *err = tyg_error(c->m);
    fatal("tinygen %s: %s", what, err ? err : "failed");
}

/* ================================================================== */
/* Type resolution                                                    */
/* ================================================================== */

static bool module_includes(Compiler *c, ModuleDecl *m, const char *mixin, int depth);

static ModuleDecl *find_module_scoped(const Program *prog, const char *scope, const char *name) {
    if (scope != NULL && scope[0] != '\0') {
        char *cur = xstrdup(scope);
        for (;;) {
            char *cand = xasprintf("%s::%s", cur, name);
            ModuleDecl *m = program_find_module(prog, cand);
            free(cand);
            if (m != NULL) {
                free(cur);
                return m;
            }
            char *last = strrchr(cur, ':');
            if (last == NULL) break;
            if (last > cur && last[-1] == ':') last[-1] = '\0';
            else *last = '\0';
        }
        free(cur);
    }
    return program_find_module(prog, name);
}

static AliasDecl *find_alias_scoped(const Program *prog, const char *scope, const char *name) {
    if (scope != NULL && scope[0] != '\0') {
        char *cur = xstrdup(scope);
        for (;;) {
            char *cand = xasprintf("%s::%s", cur, name);
            AliasDecl *a = program_find_alias(prog, cand);
            free(cand);
            if (a != NULL) {
                free(cur);
                return a;
            }
            char *last = strrchr(cur, ':');
            if (last == NULL) break;
            if (last > cur && last[-1] == ':') last[-1] = '\0';
            else *last = '\0';
        }
        free(cur);
    }
    return program_find_alias(prog, name);
}

static Type resolve_type(Compiler *c, const char *name, const Subst *subst, int line);
static Type resolve_type_depth(Compiler *c, const char *name, const Subst *subst, int line, int depth);

static Type resolve_alias(Compiler *c, AliasDecl *a, int depth, int line) {
    if (depth > 32) fatal_line(line, "alias cycle involving '%s'", a->name);
    const char *saved_scope = c->scope;
    c->scope = NULL; /* aliases are declared at top level in v0 */
    if (a->type_count == 1) {
        Type t = resolve_type_depth(c, a->types[0], NULL, line, depth + 1);
        c->scope = saved_scope;
        return t;
    }
    for (int i = 0; i < a->type_count; i++) {
        Type mt = resolve_type_depth(c, a->types[i], NULL, line, depth + 1);
        if (mt.kind != TY_MODULE) {
            fatal_line(line, "union member '%s' in alias '%s' must be a module", a->types[i], a->name);
        }
    }
    c->scope = saved_scope;
    return ty_union(a->name);
}

static int split_type_args(const char *inside, char ***out_args) {
    char **args = NULL;
    int count = 0, cap = 0;
    const char *start = inside;
    int depth = 0;
    size_t n = strlen(inside);
    for (size_t i = 0; i <= n; i++) {
        char ch = i < n ? inside[i] : '\0';
        if (ch == '(') depth++;
        else if (ch == ')') depth--;
        if ((ch == ',' && depth == 0) || ch == '\0') {
            if (i > (size_t)(start - inside)) {
                if (count == cap) {
                    cap = cap ? cap * 2 : 2;
                    args = xrealloc(args, sizeof(char *) * (size_t)cap);
                }
                {
                    char *part = xstrndup(start, (size_t)(inside + i - start));
                    char *p = part;
                    while (*p == ' ' || *p == '\t') p++;
                    size_t plen = strlen(p);
                    while (plen > 0 && (p[plen - 1] == ' ' || p[plen - 1] == '\t')) plen--;
                    args[count++] = xstrndup(p, plen);
                    free(part);
                }
            }
            start = inside + i + 1;
        }
    }
    *out_args = args;
    return count;
}

static ModuleDecl *instantiate_generic_module(Compiler *c, ModuleDecl *tmpl,
                                              char **type_args, int type_arg_count, int line);
static void resolve_module(Compiler *c, ModuleDecl *m);
static MethodEntry *resolved_find(MethodEntry *entries, int count, const char *name);
static void cg_module_add_method(DefDecl ***arr, int *count, int *cap, DefDecl *d);
static void cg_module_add_field(ModuleDecl *m, FieldDecl f);
static void cg_module_add_field(ModuleDecl *m, FieldDecl f);

static bool module_is_trait(const ModuleDecl *m) {
    for (int i = 0; i < m->method_count; i++) {
        if (m->methods[i]->is_abstract) return true;
    }
    return false;
}

static Type resolve_type_depth(Compiler *c, const char *name, const Subst *subst, int line, int depth) {
    bool found = false;
    Type st = subst_lookup(subst, name, &found);
    if (found) return st;
    if (name[0] == ':' && name[1] == ':') {
        const char *abs = name + 2;
        if (strcmp(abs, "Int") == 0 || strcmp(abs, "Int64") == 0) return ty_int64();
        if (strcmp(abs, "Int32") == 0) return ty_int32();
        if (strcmp(abs, "Float") == 0 || strcmp(abs, "Float64") == 0) return ty_float64();
        if (strcmp(abs, "Bool") == 0) return ty_bool();
        if (strcmp(abs, "String") == 0) return ty_string();
        if (strcmp(abs, "Symbol") == 0) return ty_symbol();
        AliasDecl *aa = program_find_alias(c->prog, abs);
        if (aa != NULL) return resolve_alias(c, aa, depth, line);
        ModuleDecl *am = program_find_module(c->prog, abs);
        if (am != NULL) return module_is_trait(am) ? ty_trait(am->name) : ty_module(am->name);
        fatal_line(line, "unknown type '::%s'", abs);
    }
    size_t nlen = strlen(name);
    if (nlen > 7 && strncmp(name, "Result(", 7) == 0 && name[nlen - 1] == ')') {
        char *inner = xstrndup(name + 7, nlen - 8);
        char **args = NULL;
        int count = split_type_args(inner, &args);
        free(inner);
        if (count != 2) fatal_line(line, "Result expects 2 type arguments, got %d", count);
        Type ok = resolve_type_depth(c, args[0], subst, line, depth + 1);
        Type err = resolve_type_depth(c, args[1], subst, line, depth + 1);
        return ty_result(ok, err);
    }
    if (nlen > 7 && strncmp(name, "Option(", 7) == 0 && name[nlen - 1] == ')') {
        char *inner = xstrndup(name + 7, nlen - 8);
        char **args = NULL;
        int count = split_type_args(inner, &args);
        free(inner);
        if (count != 1) fatal_line(line, "Option expects 1 type argument, got %d", count);
        Type inner_t = resolve_type_depth(c, args[0], subst, line, depth + 1);
        return ty_option(inner_t);
    }
    if (nlen > 6 && strncmp(name, "Array(", 6) == 0 && name[nlen - 1] == ')') {
        char *inner = xstrndup(name + 6, nlen - 7);
        char **args = NULL;
        int count = split_type_args(inner, &args);
        free(inner);
        if (count != 1) fatal_line(line, "Array expects 1 type argument, got %d", count);
        return ty_array(resolve_type_depth(c, args[0], subst, line, depth + 1));
    }
    if (nlen > 6 && strncmp(name, "Slice(", 6) == 0 && name[nlen - 1] == ')') {
        char *inner = xstrndup(name + 6, nlen - 7);
        char **args = NULL;
        int count = split_type_args(inner, &args);
        free(inner);
        if (count != 1) fatal_line(line, "Slice expects 1 type argument, got %d", count);
        return ty_slice(resolve_type_depth(c, args[0], subst, line, depth + 1));
    }
    if (nlen > 5 && strncmp(name, "Hash(", 5) == 0 && name[nlen - 1] == ')') {
        char *inner = xstrndup(name + 5, nlen - 6);
        char **args = NULL;
        int count = split_type_args(inner, &args);
        free(inner);
        if (count != 2) fatal_line(line, "Hash expects 2 type arguments, got %d", count);
        Type k = resolve_type_depth(c, args[0], subst, line, depth + 1);
        Type v = resolve_type_depth(c, args[1], subst, line, depth + 1);
        return ty_hash(k, v);
    }
    if (nlen > 5 && strncmp(name, "Proc(", 5) == 0 && name[nlen - 1] == ')') {
        char *inner = xstrndup(name + 5, nlen - 6);
        char **args = NULL;
        int count = split_type_args(inner, &args);
        free(inner);
        if (count < 1) fatal_line(line, "Proc expects at least a return type argument");
        Type *types = xcalloc((size_t)count, sizeof(Type));
        for (int i = 0; i < count; i++) {
            types[i] = resolve_type_depth(c, args[i], subst, line, depth + 1);
            if (i < count - 1 && types[i].kind == TY_VOID) {
                fatal_line(line, "Proc parameter cannot have type Void");
            }
        }
        Type p = ty_proc(types, count);
        free(types);
        return p;
    }
    if (strcmp(name, "Int") == 0 || strcmp(name, "Int64") == 0) return ty_int64();
    if (strcmp(name, "Int32") == 0) return ty_int32();
    if (strcmp(name, "Float") == 0 || strcmp(name, "Float64") == 0) return ty_float64();
    if (strcmp(name, "Bool") == 0) return ty_bool();
    if (strcmp(name, "String") == 0) return ty_string();
    if (strcmp(name, "Symbol") == 0) return ty_symbol();
    if (strcmp(name, "Void") == 0 || strcmp(name, "Unit") == 0) return ty_void();
    AliasDecl *a = find_alias_scoped(c->prog, c->scope, name);
    if (a != NULL) return resolve_alias(c, a, depth, line);
    if (nlen > 0 && name[nlen - 1] == ')') {
        const char *open = strchr(name, '(');
        if (open != NULL) {
            char *base = xstrndup(name, (size_t)(open - name));
            ModuleDecl *tmpl = find_module_scoped(c->prog, c->scope, base);
            free(base);
            if (tmpl != NULL && tmpl->type_param_count > 0) {
                char *inner = xstrndup(open + 1, nlen - (size_t)(open - name) - 2);
                char **raw = NULL;
                int count = split_type_args(inner, &raw);
                free(inner);
                if (count != tmpl->type_param_count) {
                    fatal_line(line, "module '%s' expects %d type argument(s), got %d",
                               tmpl->name, tmpl->type_param_count, count);
                }
                char **canonical = xcalloc((size_t)count, sizeof(char *));
                for (int i = 0; i < count; i++) {
                    Type at = resolve_type_depth(c, raw[i], subst, line, depth + 1);
                    if (at.kind == TY_MODULE || at.kind == TY_TRAIT) {
                        canonical[i] = (at.name[0] == ':') ? xstrdup(at.name) : xasprintf("::%s", at.name);
                    } else {
                        canonical[i] = xstrdup(type_str(at));
                    }
                }
                ModuleDecl *inst = instantiate_generic_module(c, tmpl, canonical, count, line);
                return module_is_trait(inst) ? ty_trait(inst->name) : ty_module(inst->name);
            }
        }
    }
    ModuleDecl *m = find_module_scoped(c->prog, c->scope, name);
    if (m != NULL) return module_is_trait(m) ? ty_trait(m->name) : ty_module(m->name);
    fatal_line(line, "unknown type '%s'", name);
}

static Type resolve_type(Compiler *c, const char *name, const Subst *subst, int line) {
    return resolve_type_depth(c, name, subst, line, 0);
}

static char *companion_view_module_name(const char *scope) {
    if (scope == NULL || scope[0] == '\0') return NULL;
    const char *base = scope;
    for (const char *p = scope; *p != '\0'; p++) {
        if (p[0] == ':' && p[1] == ':') {
            base = p + 2;
            p++;
        }
    }
    size_t blen = strlen(base);
    const char *suffix = "Controller";
    size_t slen = strlen(suffix);
    if (blen <= slen || strcmp(base + blen - slen, suffix) != 0) return NULL;
    StrBuf sb;
    sb_init(&sb);
    size_t prefix_len = (size_t)(base - scope);
    for (size_t i = 0; i < prefix_len; i++) sb_putc(&sb, scope[i]);
    for (size_t i = 0; i < blen - slen; i++) sb_putc(&sb, base[i]);
    sb_puts(&sb, "View");
    return sb_take(&sb);
}

static char *action_view_module_name(const char *scope, const char *action) {
    if (scope == NULL || scope[0] == '\0' || action == NULL || action[0] == '\0') return NULL;
    const char *base = scope;
    for (const char *p = scope; *p != '\0'; p++) {
        if (p[0] == ':' && p[1] == ':') {
            base = p + 2;
            p++;
        }
    }
    size_t blen = strlen(base);
    const char *suffix = "Controller";
    size_t slen = strlen(suffix);
    if (blen <= slen || strcmp(base + blen - slen, suffix) != 0) return NULL;
    StrBuf sb;
    sb_init(&sb);
    size_t prefix_len = (size_t)(base - scope);
    for (size_t i = 0; i < prefix_len; i++) sb_putc(&sb, scope[i]);
    for (size_t i = 0; i < blen - slen; i++) sb_putc(&sb, base[i]);
    bool cap = true;
    for (const char *p = action; *p != '\0'; p++) {
        if (*p == '_' || *p == '-' || *p == ' ') {
            cap = true;
            continue;
        }
        char ch = *p;
        if (cap && ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        sb_putc(&sb, ch);
        cap = false;
    }
    sb_puts(&sb, "View");
    return sb_take(&sb);
}

static ModuleDecl *instantiate_omitted_generic(Compiler *c, ModuleDecl *tmpl,
                                               const char *scope, int line) {
    int count = tmpl->type_param_count;
    char **canonical = xcalloc((size_t)count, sizeof(char *));
    char *companion_name = companion_view_module_name(scope);
    ModuleDecl *companion = companion_name != NULL ? program_find_module(c->prog, companion_name) : NULL;
    if (companion != NULL && companion->type_param_count == 0) {
        resolve_module(c, companion);
        const char *constraint = (tmpl->type_param_constraints != NULL) ? tmpl->type_param_constraints[0] : NULL;
        if (constraint != NULL && !module_includes(c, companion, constraint, 0)) companion = NULL;
    } else {
        companion = NULL;
    }
    const char *saved_scope = c->scope;
    c->scope = tmpl->name;
    for (int i = 0; i < count; i++) {
        if (i == 0 && companion != NULL && companion->type_param_count == 0) {
            canonical[i] = xstrdup(companion->name);
            continue;
        }
        char *def = (tmpl->type_param_defaults != NULL) ? tmpl->type_param_defaults[i] : NULL;
        if (def == NULL) {
            c->scope = saved_scope;
            free(companion_name);
            free(canonical);
            fatal_line(line, "module '%s' expects %d type argument(s), got 0",
                       tmpl->name, count);
        }
        Type dt = resolve_type_depth(c, def, NULL, line, 0);
        canonical[i] = xstrdup(type_str(dt));
    }
    c->scope = saved_scope;
    free(companion_name);
    ModuleDecl *inst = instantiate_generic_module(c, tmpl, canonical, count, line);
    free(canonical);
    return inst;
}

static ModuleDecl *find_module_spec(Compiler *c, const char *scope, const char *name, int line) {
    size_t n = strlen(name);
    if (n > 0 && name[n - 1] == ')') {
        const char *open = strchr(name, '(');
        if (open != NULL) {
            char *base = xstrndup(name, (size_t)(open - name));
            ModuleDecl *tmpl = find_module_scoped(c->prog, scope, base);
            free(base);
            if (tmpl != NULL && tmpl->type_param_count > 0) {
                char *inner = xstrndup(open + 1, n - (size_t)(open - name) - 2);
                char **raw = NULL;
                int count = split_type_args(inner, &raw);
                free(inner);
                if (count != tmpl->type_param_count) {
                    fatal_line(line, "module '%s' expects %d type argument(s), got %d",
                               tmpl->name, tmpl->type_param_count, count);
                }
                char **canonical = xcalloc((size_t)count, sizeof(char *));
                const char *saved_scope = c->scope;
                c->scope = scope;
                for (int i = 0; i < count; i++) {
                    Type at = resolve_type_depth(c, raw[i], NULL, line, 0);
                    if (at.kind == TY_MODULE || at.kind == TY_TRAIT) {
                        canonical[i] = (at.name[0] == ':') ? xstrdup(at.name) : xasprintf("::%s", at.name);
                    } else {
                        canonical[i] = xstrdup(type_str(at));
                    }
                }
                c->scope = saved_scope;
                return instantiate_generic_module(c, tmpl, canonical, count, line);
            }
        }
    }
    ModuleDecl *omitted = find_module_scoped(c->prog, scope, name);
    if (omitted != NULL && omitted->type_param_count > 0) {
        return instantiate_omitted_generic(c, omitted, scope, line);
    }
    return omitted;
}

static bool module_includes(Compiler *c, ModuleDecl *m, const char *mixin, int depth) {
    if (depth > 64) fatal("include cycle involving '%s'", m->name);
    if (strcmp(m->name, mixin) == 0) return true;
    for (int i = 0; i < m->include_count; i++) {
        ModuleDecl *inc = find_module_spec(c, m->name, m->includes[i], m->line);
        if (!inc) continue;
        if (strcmp(inc->name, mixin) == 0) return true;
        if (module_includes(c, inc, mixin, depth + 1)) return true;
    }
    return false;
}

static int union_tag(Compiler *c, AliasDecl *a, const char *module_name, int line) {
    for (int i = 0; i < a->type_count; i++) {
        Type t = resolve_type(c, a->types[i], NULL, line);
        if (t.kind == TY_MODULE && strcmp(t.name, module_name) == 0) return i;
    }
    fatal_line(line, "type '%s' is not a member of union '%s'", module_name, a->name);
}

/* ================================================================== */
/* Module resolution                                                  */
/* ================================================================== */

static void ivar_walk_expr(ModuleDecl *m, Expr *e, bool allow_fields);

static void ivar_walk_stmt_list(ModuleDecl *m, StmtList *list, bool allow_fields) {
    for (int i = 0; i < list->count; i++) {
        Stmt *s = list->items[i];
        switch (s->kind) {
            case ST_EXPR:
                ivar_walk_expr(m, s->u.expr_stmt.expr, allow_fields);
                break;
            case ST_ASSIGN:
                ivar_walk_expr(m, s->u.assign.target, allow_fields);
                ivar_walk_expr(m, s->u.assign.value, allow_fields);
                break;
            case ST_RETURN:
                if (s->u.ret.has_value) ivar_walk_expr(m, s->u.ret.value, allow_fields);
                break;
            case ST_IF:
                for (int b = 0; b < s->u.if_stmt.branch_count; b++) {
                    ivar_walk_expr(m, s->u.if_stmt.branches[b].cond, allow_fields);
                    ivar_walk_stmt_list(m, &s->u.if_stmt.branches[b].body, allow_fields);
                }
                if (s->u.if_stmt.has_else) ivar_walk_stmt_list(m, &s->u.if_stmt.else_body, allow_fields);
                break;
            case ST_WHILE:
                ivar_walk_expr(m, s->u.while_stmt.cond, allow_fields);
                ivar_walk_stmt_list(m, &s->u.while_stmt.body, allow_fields);
                break;
            case ST_DO_WHILE:
                ivar_walk_expr(m, s->u.do_while_stmt.cond, allow_fields);
                ivar_walk_stmt_list(m, &s->u.do_while_stmt.body, allow_fields);
                break;
            case ST_LOOP:
                ivar_walk_stmt_list(m, &s->u.loop_stmt.body, allow_fields);
                break;
            case ST_FOR_RANGE:
                ivar_walk_expr(m, s->u.for_stmt.start, allow_fields);
                ivar_walk_expr(m, s->u.for_stmt.end, allow_fields);
                ivar_walk_stmt_list(m, &s->u.for_stmt.body, allow_fields);
                break;
            case ST_ITER:
                ivar_walk_expr(m, s->u.iter_stmt.recv, allow_fields);
                for (int a = 0; a < s->u.iter_stmt.argc; a++) {
                    ivar_walk_expr(m, s->u.iter_stmt.args[a], allow_fields);
                }
                ivar_walk_stmt_list(m, &s->u.iter_stmt.body, allow_fields);
                break;
            case ST_CASE:
                ivar_walk_expr(m, s->u.case_stmt.subject, allow_fields);
                for (int w = 0; w < s->u.case_stmt.when_count; w++) {
                    for (int pat = 0; pat < s->u.case_stmt.whens[w].pattern_count; pat++) {
                        ivar_walk_expr(m, s->u.case_stmt.whens[w].patterns[pat].expr, allow_fields);
                    }
                    ivar_walk_stmt_list(m, &s->u.case_stmt.whens[w].body, allow_fields);
                }
                if (s->u.case_stmt.has_else) ivar_walk_stmt_list(m, &s->u.case_stmt.else_body, allow_fields);
                break;
            case ST_BREAK:
            case ST_CONTINUE:
            case ST_REDO:
                break;
            case ST_TRY:
                ivar_walk_stmt_list(m, &s->u.try_stmt.body, allow_fields);
                ivar_walk_stmt_list(m, &s->u.try_stmt.rescue_body, allow_fields);
                ivar_walk_stmt_list(m, &s->u.try_stmt.ensure_body, allow_fields);
                break;
        }
    }
}

static void ivar_walk_expr(ModuleDecl *m, Expr *e, bool allow_fields) {
    if (!e) return;
    switch (e->kind) {
        case EX_FIELD: {
            if (!allow_fields) fatal_line(e->line, "'@%s' is not allowed here", e->u.field.name);
            bool found = false;
            for (int i = 0; i < m->field_count; i++) {
                if (strcmp(m->fields[i].name, e->u.field.name) == 0) { found = true; break; }
            }
            if (!found) fatal_line(e->line, "module '%s' has no field '@%s'", m->name, e->u.field.name);
            break;
        }
        case EX_STRING:
            for (int i = 0; i < e->u.str_lit.count; i++) {
                if (e->u.str_lit.parts[i].is_expr) ivar_walk_expr(m, e->u.str_lit.parts[i].expr, allow_fields);
            }
            break;
        case EX_SYMBOL:
            break;
        case EX_UNARY:
            ivar_walk_expr(m, e->u.unary.expr, allow_fields);
            break;
        case EX_BINARY:
            ivar_walk_expr(m, e->u.binary.left, allow_fields);
            ivar_walk_expr(m, e->u.binary.right, allow_fields);
            break;
        case EX_ASSIGN:
            ivar_walk_expr(m, e->u.assign_expr.target, allow_fields);
            ivar_walk_expr(m, e->u.assign_expr.value, allow_fields);
            break;
        case EX_CALL:
            for (int i = 0; i < e->u.call.argc; i++) ivar_walk_expr(m, e->u.call.args[i], allow_fields);
            break;
        case EX_MEMBER:
            ivar_walk_expr(m, e->u.member.obj, allow_fields);
            for (int i = 0; i < e->u.member.argc; i++) ivar_walk_expr(m, e->u.member.args[i], allow_fields);
            break;
        case EX_TERNARY:
            ivar_walk_expr(m, e->u.ternary.cond, allow_fields);
            ivar_walk_expr(m, e->u.ternary.then_expr, allow_fields);
            ivar_walk_expr(m, e->u.ternary.else_expr, allow_fields);
            break;
        case EX_IF:
            for (int b = 0; b < e->u.if_expr.branch_count; b++) {
                ivar_walk_expr(m, e->u.if_expr.branches[b].cond, allow_fields);
                ivar_walk_stmt_list(m, &e->u.if_expr.branches[b].body, allow_fields);
            }
            if (e->u.if_expr.has_else) ivar_walk_stmt_list(m, &e->u.if_expr.else_body, allow_fields);
            break;
        case EX_CASE:
            ivar_walk_expr(m, e->u.case_expr.subject, allow_fields);
            for (int w = 0; w < e->u.case_expr.when_count; w++) {
                for (int pat = 0; pat < e->u.case_expr.whens[w].pattern_count; pat++) {
                    ivar_walk_expr(m, e->u.case_expr.whens[w].patterns[pat].expr, allow_fields);
                }
                ivar_walk_stmt_list(m, &e->u.case_expr.whens[w].body, allow_fields);
            }
            if (e->u.case_expr.has_else) ivar_walk_stmt_list(m, &e->u.case_expr.else_body, allow_fields);
            break;
        case EX_TRY:
            ivar_walk_expr(m, e->u.try_expr.expr, allow_fields);
            break;
        case EX_BLOCK_CALL:
            ivar_walk_expr(m, e->u.block_call.recv, allow_fields);
            for (int a = 0; a < e->u.block_call.argc; a++) {
                ivar_walk_expr(m, e->u.block_call.args[a], allow_fields);
            }
            ivar_walk_stmt_list(m, &e->u.block_call.body, allow_fields);
            break;
        case EX_ARRAY_LIT:
            for (int a = 0; a < e->u.array_lit.count; a++) {
                ivar_walk_expr(m, e->u.array_lit.items[a], allow_fields);
            }
            break;
        case EX_HASH_LIT:
            for (int a = 0; a < e->u.hash_lit.count; a++) {
                ivar_walk_expr(m, e->u.hash_lit.keys[a], allow_fields);
                ivar_walk_expr(m, e->u.hash_lit.values[a], allow_fields);
            }
            break;
        case EX_INDEX:
            ivar_walk_expr(m, e->u.index_expr.obj, allow_fields);
            ivar_walk_expr(m, e->u.index_expr.index, allow_fields);
            if (e->u.index_expr.slice_end) ivar_walk_expr(m, e->u.index_expr.slice_end, allow_fields);
            break;
        case EX_NAMED_ARG:
            ivar_walk_expr(m, e->u.named_arg.value, allow_fields);
            break;
        case EX_YIELD:
            for (int a = 0; a < e->u.yield_expr.argc; a++) {
                ivar_walk_expr(m, e->u.yield_expr.args[a], allow_fields);
            }
            break;
        case EX_IDENT:
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_SELF:
            break;
    }
}

static MethodEntry *resolved_find(MethodEntry *entries, int count, const char *name) {
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) == 0) return &entries[i];
    }
    return NULL;
}

static void resolved_add(ModuleDecl *m, MethodEntry **entries, int *count, int *cap, MethodEntry e) {
    (void)m;
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *entries = xrealloc(*entries, sizeof(MethodEntry) * (size_t)*cap);
    }
    (*entries)[(*count)++] = e;
}

static Type resolve_decl_type(Compiler *c, ModuleDecl *owner, const char *type_name,
                              const Subst *subst, int line) {
    const char *saved_scope = c->scope;
    c->scope = owner != NULL ? owner->name : NULL;
    Type t = type_name != NULL ? resolve_type(c, type_name, subst, line) : ty_void();
    c->scope = saved_scope;
    return t;
}

static Type resolve_owner_type(Compiler *c, ModuleDecl *owner, const char *type_name, int line) {
    return resolve_decl_type(c, owner, type_name, NULL, line);
}

static bool defs_match_signature(Compiler *c, ModuleDecl *expected_owner, DefDecl *expected,
                                 ModuleDecl *actual_owner, DefDecl *actual) {
    if (expected == actual) return true;
    if (expected->is_type_method != actual->is_type_method) return false;
    if (expected->forall_count != 0 || actual->forall_count != 0) return false;
    if (expected->param_count != actual->param_count) return false;
    for (int i = 0; i < expected->param_count; i++) {
        Param *pa = &expected->params[i];
        Param *pb = &actual->params[i];
        if (strcmp(pa->name, pb->name) != 0) return false;
        if (pa->keyword != pb->keyword || pa->optional != pb->optional || pa->ivar != pb->ivar) return false;
        Type at = resolve_owner_type(c, expected_owner, pa->type_name, expected->line);
        Type bt = resolve_owner_type(c, actual_owner, pb->type_name, actual->line);
        if (!type_eq(at, bt)) return false;
    }
    Type ar = resolve_owner_type(c, expected_owner, expected->return_type, expected->line);
    Type br = resolve_owner_type(c, actual_owner, actual->return_type, actual->line);
    return type_eq(ar, br);
}

/* Overload signature equality: parameter types, arity, keyword names and
 * generic arity define identity. Positional parameter names and return types
 * are not part of the signature. Optional-ness is intentionally ignored so
 * a defaulted signature cannot duplicate a required one. */
static Type resolve_owner_type_maybe_null(Compiler *c, ModuleDecl *owner, const char *type_name,
                                          int line) {
    if (owner != NULL) return resolve_owner_type(c, owner, type_name, line);
    const char *saved = c->scope;
    c->scope = NULL;
    Type t = type_name != NULL ? resolve_type(c, type_name, NULL, line) : ty_void();
    c->scope = saved;
    return t;
}

static bool defs_same_overload_signature(Compiler *c, ModuleDecl *owner_a, DefDecl *a,
                                         ModuleDecl *owner_b, DefDecl *b) {
    if (a == b) return true;
    if (a->is_type_method != b->is_type_method) return false;
    if (a->forall_count != b->forall_count) return false;
    if (a->param_count != b->param_count) return false;
    bool generic = a->forall_count > 0 ||
                   (owner_a != NULL && owner_a->type_param_count > 0) ||
                   (owner_b != NULL && owner_b->type_param_count > 0);
    for (int i = 0; i < a->param_count; i++) {
        Param *pa = &a->params[i];
        Param *pb = &b->params[i];
        if (pa->keyword != pb->keyword) return false;
        if (pa->keyword && strcmp(pa->name, pb->name) != 0) return false;
        if (generic) {
            if (strcmp(pa->type_name ? pa->type_name : "Void",
                       pb->type_name ? pb->type_name : "Void") != 0) return false;
            continue;
        }
        Type at = resolve_owner_type_maybe_null(c, owner_a, pa->type_name, a->line);
        Type bt = resolve_owner_type_maybe_null(c, owner_b, pb->type_name, b->line);
        if (!type_eq(at, bt)) return false;
    }
    return true;
}

static MethodEntry *resolved_find_overload(Compiler *c, MethodEntry *entries, int count,
                                           ModuleDecl *owner, DefDecl *decl) {
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, decl->name) != 0) continue;
        ModuleDecl *entry_owner = entries[i].owner != NULL ? entries[i].owner : owner;
        if (defs_same_overload_signature(c, owner, decl, entry_owner, entries[i].decl)) {
            return &entries[i];
        }
    }
    return NULL;
}

static bool module_has_own_overload(Compiler *c, ModuleDecl *m, ModuleDecl *owner, DefDecl *decl) {
    for (int i = 0; i < m->method_count; i++) {
        if (strcmp(m->methods[i]->name, decl->name) != 0) continue;
        if (defs_same_overload_signature(c, owner, decl, m, m->methods[i])) return true;
    }
    return false;
}

static void validate_module_traits(Compiler *c, ModuleDecl *m) {
    if (module_is_trait(m)) return;
    int total = c->prog->module_count;
    for (int i = 0; i < total; i++) {
        ModuleDecl *t = c->prog->modules[i];
        if (!module_is_trait(t)) continue;
        if (t->type_param_count > 0 && (t->type_args == NULL || t->type_arg_count == 0)) continue;
        if (!module_includes(c, m, t->name, 0)) continue;
        resolve_module(c, t);
        for (int j = 0; j < t->resolved_method_count; j++) {
            MethodEntry *te = &t->resolved_methods[j];
            if (te->decl->is_type_method || te->decl->visibility != 0) continue;
            MethodEntry *impl = NULL;
            for (int k = 0; k < m->resolved_method_count; k++) {
                MethodEntry *cand = &m->resolved_methods[k];
                if (strcmp(cand->name, te->name) != 0) continue;
                ModuleDecl *cand_owner = cand->owner != NULL ? cand->owner : m;
                ModuleDecl *trait_owner = te->owner != NULL ? te->owner : t;
                if (defs_match_signature(c, trait_owner, te->decl, cand_owner, cand->decl)) {
                    impl = cand;
                    break;
                }
            }
            if (impl == NULL) {
                for (int k = 0; k < m->resolved_method_count; k++) {
                    MethodEntry *cand = &m->resolved_methods[k];
                    if (strcmp(cand->name, te->name) == 0 && !cand->decl->is_abstract) {
                        impl = cand;
                        break;
                    }
                }
            }
            if (te->decl->is_abstract) {
                if (!impl || impl->decl->is_abstract) {
                    fatal_line(m->line, "trait method '%s#%s' must be implemented by '%s'",
                               t->name, te->name, m->name);
                }
            } else if (!impl || impl->decl->is_abstract) {
                fatal_line(m->line, "trait method '%s#%s' is missing in '%s'", t->name, te->name, m->name);
            }
            if (impl->decl->visibility != 0) {
                fatal_line(impl->decl->line, "method '%s#%s' implementing trait '%s' must be public",
                           m->name, te->name, t->name);
            }
            if (!defs_match_signature(c, te->owner != NULL ? te->owner : t, te->decl,
                                      m, impl->decl)) {
                fatal_line(impl->decl->line,
                           "method '%s#%s' does not match trait method '%s#%s' signature",
                           m->name, te->name, t->name, te->name);
            }
        }
    }
}

static void collect_module_body_stmts(Compiler *c, ModuleDecl *m, ModuleDecl **visited, int *vcount, StmtList *out) {
    for (int i = 0; i < *vcount; i++) {
        if (visited[i] == m) return;
    }
    visited[*vcount] = m;
    (*vcount)++;
    for (int i = 0; i < m->include_count; i++) {
        ModuleDecl *inc = find_module_spec(c, m->name, m->includes[i], m->line);
        if (inc != NULL && inc != m) collect_module_body_stmts(c, inc, visited, vcount, out);
    }
    for (int i = 0; i < m->body_stmts.count; i++) {
        stmt_list_push(out, m->body_stmts.items[i]);
    }
}

/* ------------------------------------------------------------------ */
/* ActiveRecord-style model generation (Mountain::Record)             */
/* ------------------------------------------------------------------ */

static void orm_sb_putf(StrBuf *sb, const char *fmt, ...) {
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
    sb_putn(sb, buf, (size_t)n);
    free(buf);
}

static void orm_sb_quote(StrBuf *sb, const char *s) {
    sb_putc(sb, '"');
    for (const char *p = s ? s : ""; *p; p++) {
        if (*p == '\\' || *p == '"') sb_putc(sb, '\\');
        sb_putc(sb, *p);
    }
    sb_putc(sb, '"');
}

static int orm_type_kind(const char *type_name) {
    if (type_name == NULL) return -1;
    const char *p = type_name;
    while (*p == ' ' || *p == '\t') p++;
    if (strcmp(p, "String") == 0) return 0;
    if (strcmp(p, "Int") == 0 || strcmp(p, "Int64") == 0 || strcmp(p, "Int32") == 0) return 1;
    if (strcmp(p, "Bool") == 0) return 2;
    if (strcmp(p, "Float") == 0 || strcmp(p, "Float64") == 0) return 3;
    return -1;
}

static bool orm_internal_field(const char *name) {
    static const char *const internal[] = {
        "validation_rules", "validation_errors", "validations_configured",
        "mountain_module_dsl_ran",
        "model_cb_list", "model_around_list", "model_skip_list",
        "model_cb_ready", "model_cb_halted", "model_cb_success", "model_cb_int_result",
        NULL
    };
    for (int i = 0; internal[i] != NULL; i++) {
        if (strcmp(name, internal[i]) == 0) return true;
    }
    return false;
}

static char *orm_default_table_name(const char *module_name) {
    const char *base = module_name;
    for (const char *p = module_name; *p; p++) {
        if (p[0] == ':' && p[1] == ':') {
            base = p + 2;
            p++;
        }
    }
    StrBuf snake;
    sb_init(&snake);
    for (const char *p = base; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (isupper(ch) && snake.len > 0) {
            unsigned char prev = (unsigned char)p[-1];
            unsigned char next = (unsigned char)p[1];
            if (islower(prev) || isdigit(prev) || (isupper(prev) && islower(next))) {
                sb_putc(&snake, '_');
            }
        }
        sb_putc(&snake, (char)tolower(ch));
    }
    char *s = sb_take(&snake);
    if (s == NULL) s = xstrdup("records");
    size_t len = strlen(s);
    bool es = false;
    if (len >= 2 && ((s[len - 2] == 'c' && s[len - 1] == 'h') ||
                     (s[len - 2] == 's' && s[len - 1] == 'h'))) {
        es = true;
    } else if (len > 0 && (s[len - 1] == 's' || s[len - 1] == 'x' || s[len - 1] == 'z')) {
        es = true;
    }
    if (len >= 2 && s[len - 1] == 'y') {
        char prev = s[len - 2];
        if (prev != 'a' && prev != 'e' && prev != 'i' && prev != 'o' && prev != 'u') {
            char *out = xasprintf("%.*sies", (int)(len - 1), s);
            free(s);
            return out;
        }
    }
    char *out = es ? xasprintf("%ses", s) : xasprintf("%ss", s);
    free(s);
    return out;
}

typedef struct OrmFieldInfo {
    const char *name;
    const char *column_name;
    const char *type_name;
    int kind;
    bool is_column;
    bool writable;
    bool sti_column;
} OrmFieldInfo;

static int orm_field_index(OrmFieldInfo *fields, int count, const char *name) {
    for (int i = 0; i < count; i++) {
        if (strcmp(fields[i].name, name) == 0) return i;
    }
    return -1;
}

static const char *orm_model_column_name(ModuleDecl *m, const char *field) {
    for (int i = 0; i < m->orm_column_alias_count; i++) {
        if (strcmp(m->orm_column_aliases[i].field_name, field) == 0) {
            return m->orm_column_aliases[i].column_name;
        }
    }
    return field;
}

static bool orm_model_field_virtual(ModuleDecl *m, const char *field) {
    for (int i = 0; i < m->orm_virtual_field_count; i++) {
        if (strcmp(m->orm_virtual_fields[i], field) == 0) return true;
    }
    return false;
}

static char *orm_association_target(Compiler *c, ModuleDecl *m, OrmAssociation *a);
static char *orm_association_foreign_key(ModuleDecl *m, OrmAssociation *a);

static OrmFieldInfo *orm_find_field_or_column(OrmFieldInfo *fields, int count, const char *name) {
    for (int i = 0; i < count; i++) {
        if (strcmp(fields[i].name, name) == 0 ||
            strcmp(fields[i].column_name, name) == 0) return &fields[i];
    }
    return NULL;
}

static OrmAssociation *orm_find_association(ModuleDecl *m, const char *name) {
    for (int i = 0; i < m->orm_association_count; i++) {
        if (strcmp(m->orm_associations[i].name, name) == 0) {
            return &m->orm_associations[i];
        }
    }
    return NULL;
}

static char *orm_module_table_name(ModuleDecl *m) {
    if (m->orm_table != NULL && m->orm_table[0] != '\0') {
        return xstrdup(m->orm_table);
    }
    return orm_default_table_name(m->name);
}

static ModuleDecl *orm_find_sti_base(Compiler *c, ModuleDecl *m, int depth) {
    if (m == NULL || depth > 32) return NULL;
    for (int i = 0; i < m->include_count; i++) {
        ModuleDecl *inc = find_module_spec(c, m->name, m->includes[i], m->line);
        if (inc == NULL) continue;
        if (inc->orm_sti_column != NULL && inc->orm_sti_column[0] != '\0') {
            return inc;
        }
        ModuleDecl *base = orm_find_sti_base(c, inc, depth + 1);
        if (base != NULL) return base;
    }
    return NULL;
}

static const char *orm_record_type_name(Compiler *c, ModuleDecl *m) {
    ModuleDecl *base = orm_find_sti_base(c, m, 0);
    return base != NULL ? base->name : m->name;
}

static char *orm_model_table_name(Compiler *c, ModuleDecl *m) {
    ModuleDecl *base = orm_find_sti_base(c, m, 0);
    if (base != NULL) return orm_module_table_name(base);
    return orm_module_table_name(m);
}

static char *orm_ident_sql(const char *name) {
    StrBuf sb;
    sb_init(&sb);
    sb_putc(&sb, '"');
    for (const char *p = name ? name : ""; *p; p++) {
        if (*p == '"') sb_putc(&sb, '"');
        sb_putc(&sb, *p);
    }
    sb_putc(&sb, '"');
    char *out = sb_take(&sb);
    return out ? out : xstrdup("\"\"");
}

static void orm_emit_quote_ident_call(StrBuf *sb, const char *col) {
    sb_puts(sb, "Mountain::ORM.quote_ident(");
    orm_sb_quote(sb, col);
    sb_putc(sb, ')');
}

static void orm_emit_field_sql_expr(StrBuf *sb, OrmFieldInfo *f) {
    if (f == NULL) {
        sb_puts(sb, "Mountain::ORM.sql_int(0)");
        return;
    }
    switch (f->kind) {
        case 0:
            sb_puts(sb, "Mountain::ORM.sql_value(@");
            sb_puts(sb, f->name);
            sb_putc(sb, ')');
            break;
        case 1:
            sb_puts(sb, "Mountain::ORM.sql_int(@");
            sb_puts(sb, f->name);
            sb_putc(sb, ')');
            break;
        case 2:
            sb_puts(sb, "Mountain::ORM.bool_to_str(@");
            sb_puts(sb, f->name);
            sb_putc(sb, ')');
            break;
        case 3:
            sb_puts(sb, "Mountain::ORM.float_to_str(@");
            sb_puts(sb, f->name);
            sb_putc(sb, ')');
            break;
        default:
            sb_puts(sb, "Mountain::ORM.sql_value(@");
            sb_puts(sb, f->name);
            sb_putc(sb, ')');
            break;
    }
}

static char *orm_assoc_fk_field(ModuleDecl *m, OrmAssociation *a) {
    if (a->foreign_key != NULL && a->foreign_key[0] != '\0') return xstrdup(a->foreign_key);
    if (a->as != NULL && a->as[0] != '\0') return xasprintf("%s_id", a->as);
    return orm_association_foreign_key(m, a);
}

static bool orm_module_includes_record_raw(Compiler *c, ModuleDecl *m, int depth) {
    if (depth > 32) return false;
    for (int i = 0; i < m->include_count; i++) {
        if (strcmp(m->includes[i], "Mountain::Record") == 0) return true;
        ModuleDecl *inc = program_find_module(c->prog, m->includes[i]);
        if (inc != NULL && inc != m && orm_module_includes_record_raw(c, inc, depth + 1)) {
            return true;
        }
    }
    return false;
}

static ModuleDecl *orm_find_target_module(Compiler *c, ModuleDecl *owner, OrmAssociation *a) {
    char *target_name = orm_association_target(c, owner, a);
    ModuleDecl *tm = program_find_module(c->prog, target_name);
    free(target_name);
    return tm;
}

#
static void orm_emit_cell_expr_vars(StrBuf *sb, int kind, const char *res, const char *row, int col) {
    switch (kind) {
        case 0: orm_sb_putf(sb, "Mountain::DB.get(%s, %s, %d)", res, row, col); break;
        case 1: orm_sb_putf(sb, "Mountain::DB.geti(%s, %s, %d)", res, row, col); break;
        case 2: orm_sb_putf(sb, "Mountain::DB.geti(%s, %s, %d) > 0", res, row, col); break;
        default: orm_sb_putf(sb, "Mountain::ORM.cell_float(%s, %s, %d)", res, row, col); break;
    }
}

static void orm_emit_cell_expr(StrBuf *sb, int kind, int col) {
    orm_emit_cell_expr_vars(sb, kind, "res", "row", col);
}

static void orm_emit_value_expr(StrBuf *sb, int kind, const char *field) {
    switch (kind) {
        case 0: orm_sb_putf(sb, "@%s", field); break;
        case 1: orm_sb_putf(sb, "Mountain::ORM.int_to_str(@%s)", field); break;
        case 2: orm_sb_putf(sb, "Mountain::ORM.bool_to_str(@%s)", field); break;
        default: orm_sb_putf(sb, "Mountain::ORM.float_to_str(@%s)", field); break;
    }
}

static void orm_emit_assign_expr(StrBuf *sb, int kind, const char *field) {
    switch (kind) {
        case 0: orm_sb_putf(sb, "attrs[\"%s\"]", field); break;
        case 1: orm_sb_putf(sb, "attrs[\"%s\"].to_i", field); break;
        case 2: orm_sb_putf(sb, "Mountain::ORM.str_to_bool(attrs[\"%s\"])", field); break;
        default: orm_sb_putf(sb, "Mountain::ORM.str_to_float(attrs[\"%s\"])", field); break;
    }
}

static const char *orm_last_segment(const char *name) {
    const char *base = name;
    for (const char *p = name; *p; p++) {
        if (p[0] == ':' && p[1] == ':') {
            base = p + 2;
            p++;
        }
    }
    return base;
}

static char *orm_snake_case(const char *name) {
    const char *base = orm_last_segment(name);
    StrBuf sb;
    sb_init(&sb);
    for (const char *p = base; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (isupper(ch) && sb.len > 0) {
            unsigned char prev = (unsigned char)p[-1];
            unsigned char next = (unsigned char)p[1];
            if (islower(prev) || isdigit(prev) || (isupper(prev) && islower(next))) {
                sb_putc(&sb, '_');
            }
        }
        sb_putc(&sb, (char)tolower(ch));
    }
    char *out = sb_take(&sb);
    return out ? out : xstrdup("");
}

static char *orm_singularize(const char *name) {
    size_t len = strlen(name);
    if (len > 3 && strcmp(name + len - 3, "ies") == 0) {
        return xasprintf("%.*sy", (int)(len - 3), name);
    }
    if (len > 1 && name[len - 1] == 's' && name[len - 2] != 's') {
        return xstrndup(name, len - 1);
    }
    return xstrdup(name);
}

static char *orm_camelize(const char *name) {
    StrBuf sb;
    sb_init(&sb);
    bool cap = true;
    for (const char *p = name; *p; p++) {
        char ch = *p;
        if (ch == '_' || ch == '-' || ch == ' ') {
            cap = true;
            continue;
        }
        if (cap && ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        sb_putc(&sb, ch);
        cap = false;
    }
    char *out = sb_take(&sb);
    return out ? out : xstrdup("");
}

static char *orm_association_target(Compiler *c, ModuleDecl *m, OrmAssociation *a) {
    if (a->class_name != NULL && a->class_name[0] != '\0') return xstrdup(a->class_name);
    char *sing = orm_singularize(a->name);
    char *camel = orm_camelize(sing);
    free(sing);
    const char *last_ns = NULL;
    for (const char *p = m->name; *p; p++) {
        if (p[0] == ':' && p[1] == ':') {
            last_ns = p + 2;
            p++;
        }
    }
    if (last_ns != NULL && last_ns > m->name) {
        size_t prefix_len = (size_t)(last_ns - m->name);
        char *candidate = xasprintf("%.*s%s", (int)prefix_len, m->name, camel);
        if (program_find_module(c->prog, candidate) != NULL) {
            free(camel);
            return candidate;
        }
        free(candidate);
    }
    return camel;
}

static char *orm_association_foreign_key(ModuleDecl *m, OrmAssociation *a) {
    if (a->foreign_key != NULL && a->foreign_key[0] != '\0') return xstrdup(a->foreign_key);
    if (strcmp(a->kind, "belongs_to") == 0) return xasprintf("%s_id", a->name);
    char *owner = orm_snake_case(m->name);
    char *owner_sing = orm_singularize(owner);
    char *fk = xasprintf("%s_id", owner_sing);
    free(owner);
    free(owner_sing);
    return fk;
}


static const char *orm_module_pk_column(ModuleDecl *m, const char *requested) {
    const char *want = (requested != NULL && requested[0] != '\0')
                       ? requested
                       : ((m->orm_primary_key != NULL && m->orm_primary_key[0] != '\0')
                          ? m->orm_primary_key : "id");
    for (int i = 0; i < m->field_count; i++) {
        FieldDecl *f = &m->fields[i];
        if (orm_internal_field(f->name)) continue;
        if (strcmp(f->name, want) == 0 ||
            strcmp(orm_model_column_name(m, f->name), want) == 0) {
            return orm_model_column_name(m, f->name);
        }
    }
    return want;
}

static char *orm_sql_string_literal(const char *text) {
    StrBuf sb;
    sb_init(&sb);
    sb_putc(&sb, '\'');
    for (const char *p = text ? text : ""; *p; p++) {
        if (*p == '\'') sb_putc(&sb, '\'');
        sb_putc(&sb, *p);
    }
    sb_putc(&sb, '\'');
    char *out = sb_take(&sb);
    return out ? out : xstrdup("''");
}

static void orm_emit_assoc_condition(StrBuf *expr, Compiler *c, ModuleDecl *m,
    OrmFieldInfo *fields, int field_count, OrmFieldInfo *owner_pk,
    OrmAssociation *a, const char *fk_col) {
    const char *type_col = "";
    char *type_col_alloc = NULL;
    const char *effective_fk = fk_col;
    char *effective_fk_alloc = NULL;
    if (a->kind[0] != '\0' && strcmp(a->kind, "belongs_to") == 0 && a->polymorphic) {
        type_col_alloc = (a->foreign_type && a->foreign_type[0])
            ? xstrdup(a->foreign_type) : xasprintf("%s_type", a->name);
        type_col = type_col_alloc;
    } else if (a->as != NULL && a->as[0] != '\0') {
        effective_fk_alloc = (a->foreign_key && a->foreign_key[0])
            ? xstrdup(a->foreign_key) : xasprintf("%s_id", a->as);
        effective_fk = effective_fk_alloc;
        type_col_alloc = (a->foreign_type && a->foreign_type[0])
            ? xstrdup(a->foreign_type) : xasprintf("%s_type", a->as);
        type_col = type_col_alloc;
    }
    OrmFieldInfo *key_field = owner_pk;
    if (a->primary_key != NULL && a->primary_key[0] != '\0') {
        OrmFieldInfo *found = orm_find_field_or_column(fields, field_count, a->primary_key);
        if (found == NULL) {
            fatal_line(a->line, "association '%s' primary_key '%s' is not a model field",
                       a->name, a->primary_key);
        }
        key_field = found;
    }
    orm_emit_quote_ident_call(expr, effective_fk);
    sb_puts(expr, " + \" = \" + ");
    orm_emit_field_sql_expr(expr, key_field);
    if (type_col[0] != '\0') {
        sb_puts(expr, " + \" and \" + ");
        orm_emit_quote_ident_call(expr, type_col);
        sb_puts(expr, " + \" = \" + Mountain::ORM.sql_value(");
        orm_sb_quote(expr, orm_record_type_name(c, m));
        sb_putc(expr, ')');
    }
    if (a->scope != NULL && a->scope[0] != '\0') {
        char *scope_sql = xasprintf(" and (%s)", a->scope);
        sb_puts(expr, " + ");
        orm_sb_quote(expr, scope_sql);
        free(scope_sql);
    }
    free(type_col_alloc);
    free(effective_fk_alloc);
}

static bool orm_emit_through_condition(StrBuf *expr, Compiler *c, ModuleDecl *m,
    OrmFieldInfo *fields, int field_count, OrmFieldInfo *owner_pk,
    OrmAssociation *a, ModuleDecl *target_mod) {
    if (target_mod == NULL) {
        fatal_line(a->line, "through association '%s' target module not found", a->name);
        return false;
    }
    OrmAssociation *ta = orm_find_association(m, a->through);
    if (ta == NULL) {
        fatal_line(a->line, "through association '%s' references unknown '%s' on '%s'",
                   a->name, a->through, m->name);
        return false;
    }
    ModuleDecl *tm = orm_find_target_module(c, m, ta);
    if (tm == NULL) {
        fatal_line(a->line, "through association '%s' target module for '%s' not found",
                   a->name, a->through);
        return false;
    }
    char *source_name = (a->source != NULL && a->source[0] != '\0')
        ? xstrdup(a->source) : orm_singularize(a->name);
    OrmAssociation *sa = orm_find_association(tm, source_name);
    if (sa == NULL) {
        fatal_line(a->line, "through association '%s' source '%s' not found on '%s'",
                   a->name, source_name, tm->name);
        free(source_name);
        return false;
    }
    free(source_name);

    char *through_table = orm_model_table_name(c, tm);
    const char *through_pk_col = orm_module_pk_column(tm, ta->kind[0] && strcmp(ta->kind, "belongs_to") == 0 ? ta->primary_key : NULL);

    char *link_prefix = NULL;
    char *link_suffix = NULL;
    StrBuf owner_expr;
    sb_init(&owner_expr);
    if (strcmp(ta->kind, "belongs_to") == 0) {
        char *owner_fk = orm_assoc_fk_field(m, ta);
        OrmFieldInfo *of = orm_find_field_or_column(fields, field_count, owner_fk);
        if (of == NULL) {
            fatal_line(ta->line, "through association '%s' foreign_key '%s' is not a model field",
                       ta->name, owner_fk);
            of = owner_pk;
        }
        StrBuf lp;
        sb_init(&lp);
        char *qpk = orm_ident_sql(through_pk_col);
        sb_puts(&lp, qpk);
        sb_puts(&lp, " = ");
        free(qpk);
        link_prefix = sb_take(&lp);
        orm_emit_field_sql_expr(&owner_expr, of);
        free(owner_fk);
    } else {
        char *through_fk = orm_assoc_fk_field(m, ta);
        OrmFieldInfo *of = owner_pk;
        if (ta->primary_key != NULL && ta->primary_key[0] != '\0') {
            OrmFieldInfo *found = orm_find_field_or_column(fields, field_count, ta->primary_key);
            if (found != NULL) of = found;
        }
        StrBuf lp;
        sb_init(&lp);
        char *qfk = orm_ident_sql(through_fk);
        sb_puts(&lp, qfk);
        sb_puts(&lp, " = ");
        free(qfk);
        link_prefix = sb_take(&lp);
        orm_emit_field_sql_expr(&owner_expr, of);
        free(through_fk);
    }
    StrBuf ls;
    sb_init(&ls);
    if (ta->scope != NULL && ta->scope[0] != '\0') {
        sb_puts(&ls, " and (");
        sb_puts(&ls, ta->scope);
        sb_putc(&ls, ')');
    }
    if (ta->as != NULL && ta->as[0] != '\0') {
        char *type_col = (ta->foreign_type && ta->foreign_type[0])
            ? xstrdup(ta->foreign_type) : xasprintf("%s_type", ta->as);
        char *qlit = orm_sql_string_literal(orm_record_type_name(c, m));
        char *qcol = orm_ident_sql(type_col);
        sb_puts(&ls, " and ");
        sb_puts(&ls, qcol);
        sb_puts(&ls, " = ");
        sb_puts(&ls, qlit);
        free(type_col); free(qlit); free(qcol);
    }
    link_suffix = sb_take(&ls);

    /* outer target condition */
    char *select_col = NULL;
    char *outer_col = NULL;
    if (strcmp(sa->kind, "belongs_to") == 0) {
        char *src_fk = orm_assoc_fk_field(tm, sa);
        select_col = xstrdup(src_fk);
        free(src_fk);
        outer_col = xstrdup(orm_module_pk_column(target_mod, sa->primary_key));
    } else {
        select_col = xstrdup(through_pk_col);
        char *src_fk = orm_assoc_fk_field(tm, sa);
        outer_col = src_fk;
    }
    StrBuf prefix;
    sb_init(&prefix);
    char *qouter = orm_ident_sql(outer_col);
    char *qsel = orm_ident_sql(select_col);
    char *qtable = orm_ident_sql(through_table);
    sb_puts(&prefix, qouter);
    sb_puts(&prefix, " in (select ");
    sb_puts(&prefix, qsel);
    sb_puts(&prefix, " from ");
    sb_puts(&prefix, qtable);
    sb_puts(&prefix, " where ");
    sb_puts(&prefix, link_prefix);
    char *prefix_str = sb_take(&prefix);
    StrBuf suffix;
    sb_init(&suffix);
    if (link_suffix != NULL && link_suffix[0] != '\0') {
        sb_puts(&suffix, link_suffix);
    }
    if (sa->as != NULL && sa->as[0] != '\0') {
        char *type_col = (sa->foreign_type && sa->foreign_type[0])
            ? xstrdup(sa->foreign_type) : xasprintf("%s_type", sa->as);
        const char *type_value = (a->source_type && a->source_type[0]) ? a->source_type : tm->name;
        char *qcol = orm_ident_sql(type_col);
        char *qlit = orm_sql_string_literal(type_value);
        sb_puts(&suffix, " and ");
        sb_puts(&suffix, qcol);
        sb_puts(&suffix, " = ");
        sb_puts(&suffix, qlit);
        free(type_col); free(qcol); free(qlit);
    }
    sb_putc(&suffix, ')');
    char *suffix_str = sb_take(&suffix);

    orm_sb_quote(expr, prefix_str ? prefix_str : "");
    sb_puts(expr, " + ");
    char *oe = sb_take(&owner_expr);
    sb_puts(expr, oe ? oe : "Mountain::ORM.sql_int(0)");
    free(oe);
    sb_puts(expr, " + ");
    orm_sb_quote(expr, suffix_str ? suffix_str : "");
    free(prefix_str);
    free(suffix_str);
    free(link_prefix);
    free(link_suffix);
    free(select_col);
    free(outer_col);
    free(through_table);
    return true;
}

static void orm_emit_polymorphic_belongs_to(StrBuf *sb, Compiler *c, ModuleDecl *m,
    OrmAssociation *a, OrmFieldInfo *fields, int field_count) {
    char *fk = orm_assoc_fk_field(m, a);
    char *type_col = (a->foreign_type && a->foreign_type[0])
        ? xstrdup(a->foreign_type) : xasprintf("%s_type", a->name);
    OrmFieldInfo *fkf = orm_find_field_or_column(fields, field_count, fk);
    if (fkf == NULL) {
        fatal_line(a->line, "polymorphic belongs_to '%s' foreign_key '%s' is not a model field",
                   a->name, fk);
    }
    OrmFieldInfo *tf = orm_find_field_or_column(fields, field_count, type_col);
    if (tf == NULL) {
        fatal_line(a->line, "polymorphic belongs_to '%s' foreign_type '%s' is not a model field",
                   a->name, type_col);
    }
    orm_sb_putf(sb, "  def %s : Mountain::PolymorphicRecord\n", a->name);
    sb_puts(sb, "    attrs : Hash(String, String) = {}\n");
    bool first = true;
    for (int pi = 0; pi < c->prog->module_count; pi++) {
        ModuleDecl *pm = c->prog->modules[pi];
        if (pm->type_param_count > 0) continue;
        if (pm->field_count == 0) continue;
        if (!orm_module_includes_record_raw(c, pm, 0)) continue;
        if (strcmp(pm->name, m->name) == 0) continue;
        orm_sb_putf(sb, "    %s @%s == ", first ? "if" : "elsif", tf->name);
        orm_sb_quote(sb, pm->name);
        orm_sb_putf(sb, "\n      attrs = %s.find(@%s).attributes()\n", pm->name, fkf->name);
        first = false;
    }
    sb_puts(sb, "    end\n");
    orm_sb_putf(sb, "    Mountain::PolymorphicRecord.new(@%s, @%s, attrs)\n  end\n", tf->name, fkf->name);
    free(fk);
    free(type_col);
}

static bool orm_assoc_has_dependent(OrmAssociation *a) {
    return a->dependent != NULL && a->dependent[0] != '\0';
}

static bool orm_assoc_has_counter(OrmAssociation *a) {
    return a->counter_cache != NULL && a->counter_cache[0] != '\0';
}

static void orm_emit_field_string_expr(StrBuf *sb, OrmFieldInfo *f) {
    if (f == NULL) {
        sb_puts(sb, "\"\"");
        return;
    }
    if (f->kind == 1) {
        sb_puts(sb, "Mountain::ORM.int_to_str(@");
        sb_puts(sb, f->name);
        sb_puts(sb, ")");
    } else if (f->kind == 2) {
        sb_puts(sb, "Mountain::ORM.bool_to_str(@");
        sb_puts(sb, f->name);
        sb_puts(sb, ")");
    } else if (f->kind == 3) {
        sb_puts(sb, "Mountain::ORM.float_to_str(@");
        sb_puts(sb, f->name);
        sb_puts(sb, ")");
    } else {
        sb_puts(sb, "@");
        sb_puts(sb, f->name);
    }
}

static void orm_emit_nested_helper(StrBuf *sb, Compiler *c, ModuleDecl *m,
    OrmAssociation *assoc, OrmFieldInfo *fields, int field_count, int pk_index) {
    (void)field_count;
    if (strcmp(assoc->kind, "has_many") != 0) {
        fatal_line(assoc->line, "accepts_nested_attributes_for '%s' requires has_many on '%s'",
                   assoc->name, m->name);
    }
    if (assoc->through != NULL && assoc->through[0] != '\0') {
        fatal_line(assoc->line, "accepts_nested_attributes_for '%s' does not support through associations",
                   assoc->name);
    }
    if (assoc->scope != NULL && assoc->scope[0] != '\0') {
        fatal_line(assoc->line, "accepts_nested_attributes_for '%s' does not support scope",
                   assoc->name);
    }
    char *target = orm_association_target(c, m, assoc);
    bool polymorphic = assoc->as != NULL && assoc->as[0] != '\0';
    char *fk_col = polymorphic
        ? ((assoc->foreign_key != NULL && assoc->foreign_key[0] != '\0')
            ? xstrdup(assoc->foreign_key) : xasprintf("%s_id", assoc->as))
        : orm_assoc_fk_field(m, assoc);
    char *type_col = polymorphic
        ? ((assoc->foreign_type != NULL && assoc->foreign_type[0] != '\0')
            ? xstrdup(assoc->foreign_type) : xasprintf("%s_type", assoc->as))
        : xstrdup("");
    const char *owner_type = orm_record_type_name(c, m);
    bool reject_blank = assoc->nested_reject_if == NULL ||
                        strcmp(assoc->nested_reject_if, "all_blank") == 0;

    orm_sb_putf(sb, "  def __orm_save_nested_%s(group : Mountain::ParameterGroup) : Bool\n", assoc->name);
    sb_puts(sb, "    ok = true\n");
    sb_puts(sb, "    group.groups(");
    char *key = xasprintf("%s_attributes", assoc->name);
    orm_sb_quote(sb, key);
    sb_puts(sb, ").each do |row|\n");
    sb_puts(sb, "      id = row.int(\"id\", 0)\n");
    sb_puts(sb, "      if row.destroy_param?\n");
    if (assoc->nested_allow_destroy) {
        sb_puts(sb, "        if id > 0\n");
        sb_puts(sb, "          child = ");
        sb_puts(sb, target);
        sb_puts(sb, ".find(id)\n");
        sb_puts(sb, "          owned = child.persisted?\n");
        sb_puts(sb, "          owned = owned && child.attributes[");
        orm_sb_quote(sb, fk_col);
        sb_puts(sb, "] == ");
        orm_emit_field_string_expr(sb, &fields[pk_index]);
        sb_puts(sb, "\n");
        if (polymorphic) {
            sb_puts(sb, "          owned = owned && child.attributes[");
            orm_sb_quote(sb, type_col);
            sb_puts(sb, "] == ");
            orm_sb_quote(sb, owner_type);
            sb_puts(sb, "\n");
        }
        sb_puts(sb, "          if owned\n");
        sb_puts(sb, "            if child.destroy == false\n");
        sb_puts(sb, "              ok = false\n");
        sb_puts(sb, "            end\n");
        sb_puts(sb, "          end\n");
        sb_puts(sb, "        end\n");
    }
    sb_puts(sb, "        next\n");
    sb_puts(sb, "      end\n");
    sb_puts(sb, "      child = ");
    sb_puts(sb, target);
    sb_puts(sb, ".new\n");
    sb_puts(sb, "      owned = true\n");
    sb_puts(sb, "      if id > 0\n");
    sb_puts(sb, "        child = ");
    sb_puts(sb, target);
    sb_puts(sb, ".find(id)\n");
    sb_puts(sb, "        owned = child.persisted?\n");
    sb_puts(sb, "        owned = owned && child.attributes[");
    orm_sb_quote(sb, fk_col);
    sb_puts(sb, "] == ");
    orm_emit_field_string_expr(sb, &fields[pk_index]);
    sb_puts(sb, "\n");
    if (polymorphic) {
        sb_puts(sb, "        owned = owned && child.attributes[");
        orm_sb_quote(sb, type_col);
        sb_puts(sb, "] == ");
        orm_sb_quote(sb, owner_type);
        sb_puts(sb, "\n");
    }
    sb_puts(sb, "      end\n");
    sb_puts(sb, "      if owned == false\n");
    sb_puts(sb, "        next\n");
    sb_puts(sb, "      end\n");
    sb_puts(sb, "      if id <= 0\n");
    if (reject_blank) {
        sb_puts(sb, "        if row.content? == false\n");
        sb_puts(sb, "          next\n");
        sb_puts(sb, "        end\n");
    }
    sb_puts(sb, "        child.assign_attributes({");
    orm_sb_quote(sb, fk_col);
    sb_puts(sb, " => ");
    orm_emit_field_string_expr(sb, &fields[pk_index]);
    if (polymorphic) {
        sb_puts(sb, ", ");
        orm_sb_quote(sb, type_col);
        sb_puts(sb, " => ");
        orm_sb_quote(sb, owner_type);
    }
    sb_puts(sb, "})\n");
    sb_puts(sb, "      end\n");
    sb_puts(sb, "      if child.save(row) == false\n");
    sb_puts(sb, "        ok = false\n");
    sb_puts(sb, "      end\n");
    sb_puts(sb, "    end\n");
    sb_puts(sb, "    ok\n");
    sb_puts(sb, "  end\n");
    free(key);
    free(target);
    free(fk_col);
    free(type_col);
}

static void orm_emit_nested_attributes_methods(StrBuf *sb, Compiler *c,
    ModuleDecl *m, OrmFieldInfo *fields, int field_count, int pk_index,
    ModuleDecl *sti_base) {
    const char *accepted[256];
    int accepted_count = 0;
    for (int i = 0; i < m->orm_association_count; i++) {
        OrmAssociation *assoc = &m->orm_associations[i];
        if (!assoc->accepts_nested) continue;
        if (accepted_count >= 256) {
            fatal_line(assoc->line, "too many accepts_nested_attributes_for declarations on '%s'",
                       m->name);
        }
        orm_emit_nested_helper(sb, c, m, assoc, fields, field_count, pk_index);
        accepted[accepted_count++] = assoc->name;
    }
    if (sti_base != NULL) {
        for (int i = 0; i < sti_base->orm_association_count; i++) {
            OrmAssociation *assoc = &sti_base->orm_associations[i];
            if (!assoc->accepts_nested) continue;
            bool duplicate = false;
            for (int j = 0; j < accepted_count; j++) {
                if (strcmp(accepted[j], assoc->name) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) continue;
            if (accepted_count >= 256) {
                fatal_line(assoc->line, "too many accepts_nested_attributes_for declarations on '%s'",
                           m->name);
            }
            accepted[accepted_count++] = assoc->name;
        }
    }
    if (accepted_count == 0) return;
    sb_puts(sb, "  def __orm_save_nested_attributes(group : Mountain::ParameterGroup) : Bool\n");
    sb_puts(sb, "    ok = true\n");
    for (int i = 0; i < accepted_count; i++) {
        orm_sb_putf(sb, "    if __orm_save_nested_%s(group) == false\n", accepted[i]);
        sb_puts(sb, "      ok = false\n");
        sb_puts(sb, "    end\n");
    }
    sb_puts(sb, "    ok\n");
    sb_puts(sb, "  end\n");
}

static bool orm_assoc_has_touch(OrmAssociation *a) {
    return a->touch != NULL && a->touch[0] != '\0';
}

static void orm_add_relation_scope_method(Compiler *c, ModuleDecl *m, OrmScope *sc) {
    const char *saved_scope = c->scope;
    c->scope = m->name;
    char *rel_type_name = xasprintf("Mountain::Relation(%s)", m->name);
    Type rt = resolve_type(c, rel_type_name, NULL, sc->line);
    free(rel_type_name);
    c->scope = saved_scope;
    if (rt.kind != TY_MODULE) return;
    ModuleDecl *rel = program_find_module(c->prog, rt.name);
    if (rel == NULL) return;
    for (int i = 0; i < rel->method_count; i++) {
        if (strcmp(rel->methods[i]->name, sc->name) == 0) return;
    }
    StrBuf src;
    sb_init(&src);
    sb_puts(&src, "module __OrmScopeRelation\n  def ");
    sb_puts(&src, sc->name);
    sb_puts(&src, " : Mountain::Relation(");
    sb_puts(&src, m->name);
    sb_puts(&src, ")\n    self.where(");
    orm_sb_quote(&src, sc->conditions ? sc->conditions : "");
    sb_puts(&src, ").order(");
    orm_sb_quote(&src, sc->order ? sc->order : "");
    orm_sb_putf(&src, ").limit(%d).offset(%d)\n  end\nend\n", sc->limit, sc->offset);
    char *src_s = sb_take(&src);
    ParsedUnit *unit = parse_source(src_s, "<orm-scope>");
    free(src_s);
    if (unit == NULL || unit->module_count < 1) return;
    ModuleDecl *tm = unit->modules[0];
    if (tm->method_count < 1) return;
    DefDecl *d = tm->methods[0];
    if (rel->method_count == rel->method_cap) {
        rel->method_cap = rel->method_cap ? rel->method_cap * 2 : 8;
        rel->methods = xrealloc(rel->methods, sizeof(DefDecl *) * (size_t)rel->method_cap);
    }
    rel->methods[rel->method_count++] = d;
    rel->resolved_methods = xrealloc(rel->resolved_methods,
        sizeof(MethodEntry) * (size_t)(rel->resolved_method_count + 1));
    rel->resolved_methods[rel->resolved_method_count++] = (MethodEntry){ d->name, d, rel };
}

static bool orm_has_method(ModuleDecl *m, const char *name, bool type_method) {
    if (type_method) {
        for (int i = 0; i < m->type_method_count; i++) {
            if (strcmp(m->type_methods[i]->name, name) == 0) return true;
        }
    } else {
        for (int i = 0; i < m->method_count; i++) {
            if (strcmp(m->methods[i]->name, name) == 0) return true;
        }
    }
    return false;
}

static bool orm_has_generated_signature(Compiler *c, ModuleDecl *m, DefDecl *d, bool type_method) {
    DefDecl **arr = type_method ? m->type_methods : m->methods;
    int count = type_method ? m->type_method_count : m->method_count;
    for (int i = 0; i < count; i++) {
        if (strcmp(arr[i]->name, d->name) != 0) continue;
        if (defs_same_overload_signature(c, m, arr[i], m, d)) return true;
    }
    return false;
}

static SchemaTable *orm_find_schema_table(Program *prog, const char *name) {
    if (prog == NULL || name == NULL) return NULL;
    for (int i = 0; i < prog->schema_table_count; i++) {
        if (strcmp(prog->schema_tables[i].name, name) == 0) {
            return &prog->schema_tables[i];
        }
    }
    return NULL;
}

static Expr *orm_field_default_expr(const char *type_name, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->line = line;
    if (strcmp(type_name, "Int") == 0) {
        e->kind = EX_INT;
        e->u.int_lit.value = 0;
    } else if (strcmp(type_name, "Bool") == 0) {
        e->kind = EX_BOOL;
        e->u.bool_lit.value = false;
    } else if (strcmp(type_name, "Float") == 0) {
        e->kind = EX_FLOAT;
        e->u.float_lit.value = 0.0;
    } else {
        e->kind = EX_STRING;
        e->u.str_lit.count = 1;
        e->u.str_lit.parts = xcalloc(1, sizeof(StrLitPart));
        e->u.str_lit.parts[0].is_expr = false;
        e->u.str_lit.parts[0].text = xstrdup("");
    }
    return e;
}

/* Rails-style schema-driven attributes: models without explicit field
 * declarations take their typed columns from db/schema.stone. */
static void inject_schema_fields(Compiler *c, ModuleDecl *m) {
    if (m == NULL || m->type_param_count > 0) return;
    if (orm_find_sti_base(c, m, 0) != NULL) return;
    if (m->field_count > 0) return;
    if (!module_includes(c, m, "Mountain::Record", 0)) return;
    char *table = orm_model_table_name(c, m);
    SchemaTable *st = orm_find_schema_table(c->prog, table);
    free(table);
    if (st == NULL) return;
    for (int i = 0; i < st->column_count; i++) {
        SchemaColumn *col = &st->columns[i];
        bool exists = false;
        for (int j = 0; j < m->field_count; j++) {
            if (strcmp(m->fields[j].name, col->name) == 0) { exists = true; break; }
        }
        if (exists) continue;
        FieldDecl f;
        f.name = xstrdup(col->name);
        f.type_name = xstrdup(col->type_name ? col->type_name : "String");
        f.default_expr = orm_field_default_expr(f.type_name, col->line);
        f.line = col->line;
        cg_module_add_field(m, f);
    }
}

static void inject_orm_model(Compiler *c, ModuleDecl *m, int own_field_count) {
    if (m->type_param_count > 0) return;
    if (strcmp(m->name, "Mountain::Record") == 0) return;
    if (!module_includes(c, m, "Mountain::Record", 0)) return;
    ModuleDecl *sti_base = orm_find_sti_base(c, m, 0);
    bool is_sti_sub = sti_base != NULL;
    if (m->orm_sti_type != NULL && m->orm_sti_type[0] != '\0' && !is_sti_sub) {
        fatal_line(m->line, "module '%s' declares sti_type without including a base with sti_column",
                   m->name);
    }
    if (is_sti_sub && m->orm_abstract) {
        fatal_line(m->line, "STI model '%s' cannot be abstract", m->name);
    }
    if (own_field_count == 0 && !is_sti_sub) return;

    const char *sti_column = is_sti_sub ? sti_base->orm_sti_column : NULL;
    const char *sti_type = is_sti_sub
        ? ((m->orm_sti_type != NULL && m->orm_sti_type[0] != '\0')
            ? m->orm_sti_type : m->name)
        : NULL;
    int sti_field_index = -1;

    bool has_secure_password = module_includes(c, m, "Mountain::HasSecurePassword", 0);
    OrmFieldInfo *fields = NULL;
    int field_count = 0;
    int field_cap = 0;

    /* Writable fields: own fields plus non-internal mixin fields (e.g.
     * generated password/password_digest from has_secure_password). */
    for (int i = 0; i < m->field_count; i++) {
        FieldDecl *f = &m->fields[i];
        if (orm_internal_field(f->name)) continue;
        int kind = orm_type_kind(f->type_name);
        if (kind < 0) {
            if (i < own_field_count) {
                fatal_line(f->line, "Mountain::Record model '%s' field '%s' has unsupported ORM type '%s'",
                           m->name, f->name, f->type_name ? f->type_name : "");
            }
            continue;
        }
        if (orm_field_index(fields, field_count, f->name) >= 0) continue;
        if (field_count == field_cap) {
            field_cap = field_cap ? field_cap * 2 : 8;
            fields = xrealloc(fields, sizeof(OrmFieldInfo) * (size_t)field_cap);
        }
        bool field_virtual = orm_model_field_virtual(m, f->name) ||
            (sti_base != NULL && orm_model_field_virtual(sti_base, f->name));
        bool is_column = !field_virtual &&
            (i < own_field_count || is_sti_sub ||
             (has_secure_password && strcmp(f->name, "password_digest") == 0));
        const char *column_name = orm_model_column_name(m, f->name);
        if (sti_base != NULL && strcmp(column_name, f->name) == 0) {
            const char *base_column = orm_model_column_name(sti_base, f->name);
            if (base_column != NULL) column_name = base_column;
        }
        bool sti_field = is_sti_sub && sti_column != NULL &&
            (strcmp(f->name, sti_column) == 0 || strcmp(column_name, sti_column) == 0);
        if (sti_field) sti_field_index = field_count;
        fields[field_count++] = (OrmFieldInfo){
            f->name, column_name, f->type_name, kind,
            is_column, true, sti_field
        };
    }
    if (has_secure_password && orm_field_index(fields, field_count, "password_digest") < 0) {
        int pi = -1;
        for (int i = 0; i < m->field_count; i++) {
            if (strcmp(m->fields[i].name, "password_digest") == 0) { pi = i; break; }
        }
        if (pi >= 0) {
            int kind = orm_type_kind(m->fields[pi].type_name);
            if (kind < 0) {
                fatal_line(m->fields[pi].line, "Mountain::Record model '%s' password_digest must be a String",
                           m->name);
            }
            if (field_count == field_cap) {
                field_cap = field_cap ? field_cap * 2 : 8;
                fields = xrealloc(fields, sizeof(OrmFieldInfo) * (size_t)field_cap);
            }
            fields[field_count++] = (OrmFieldInfo){
                m->fields[pi].name, orm_model_column_name(m, m->fields[pi].name), m->fields[pi].type_name, kind, true, true, false
            };
        }
    }

    if (is_sti_sub && sti_field_index < 0) {
        fatal_line(m->line, "STI model '%s' must have field for sti_column '%s'",
                   m->name, sti_column ? sti_column : "");
    }
    if (!is_sti_sub && m->orm_abstract && (m->orm_sti_column == NULL || m->orm_sti_column[0] == '\0')) {
        fatal_line(m->line, "abstract ORM model '%s' must declare sti_column", m->name);
    }
    int column_count = 0;
    for (int i = 0; i < field_count; i++) {
        if (fields[i].is_column) column_count++;
    }
    const char *pk_requested = (m->orm_primary_key != NULL && m->orm_primary_key[0] != '\0')
                     ? m->orm_primary_key
                     : ((is_sti_sub && sti_base->orm_primary_key != NULL &&
                         sti_base->orm_primary_key[0] != '\0')
                         ? sti_base->orm_primary_key : "id");
    int pk_index = -1;
    for (int i = 0; i < field_count; i++) {
        if (fields[i].is_column &&
            (strcmp(fields[i].name, pk_requested) == 0 ||
             strcmp(fields[i].column_name, pk_requested) == 0)) {
            pk_index = i;
            break;
        }
    }
    if (column_count == 0 || pk_index < 0) {
        fatal_line(m->line, "Mountain::Record model '%s' must declare an integer primary key field '%s'",
                   m->name, pk_requested);
    }
    if (fields[pk_index].kind != 1) {
        fatal_line(m->line, "Mountain::Record model '%s' primary key '%s' must be an Int",
                   m->name, pk_requested);
    }
    const char *pk = fields[pk_index].column_name;
    const char *pk_field = fields[pk_index].name;

    char *default_table = orm_model_table_name(c, m);
    const char *table = default_table;
    SchemaTable *schema_table = orm_find_schema_table(c->prog, table);
    if (schema_table != NULL) {
        for (int i = 0; i < field_count; i++) {
            if (!fields[i].is_column) continue;
            for (int j = 0; j < schema_table->column_count; j++) {
                SchemaColumn *sc = &schema_table->columns[j];
                if (sc->generated &&
                    (strcmp(fields[i].name, sc->name) == 0 ||
                     strcmp(fields[i].column_name, sc->name) == 0)) {
                    fields[i].writable = false;
                    break;
                }
            }
        }
    }

    StrBuf sb;
    sb_init(&sb);
    orm_sb_putf(&sb, "module %s\n", m->name);

    orm_sb_putf(&sb, "  def self.table_name : String\n    ");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, "\n  end\n");
    orm_sb_putf(&sb, "  def self.primary_key : String\n    ");
    orm_sb_quote(&sb, pk);
    orm_sb_putf(&sb, "\n  end\n");

    orm_sb_putf(&sb, "  def self.__orm_scope_conditions : String\n");
    if (is_sti_sub) {
        orm_sb_putf(&sb, "    Mountain::ORM.quote_ident(");
        orm_sb_quote(&sb, sti_column);
        orm_sb_putf(&sb, ") + \" = \" + Mountain::ORM.sql_value(");
        orm_sb_quote(&sb, sti_type);
        orm_sb_putf(&sb, ")\n");
    } else {
        orm_sb_putf(&sb, "    \"\"\n");
    }
    orm_sb_putf(&sb, "  end\n");

    orm_sb_putf(&sb, "  def __orm_record_type_name : String\n    ");
    orm_sb_quote(&sb, orm_record_type_name(c, m));
    orm_sb_putf(&sb, "\n  end\n");

    orm_sb_putf(&sb, "  def __orm_attachment_names : Array(String)\n    [");
    bool first_attachment = true;
    for (int i = 0; i < m->orm_attachment_count; i++) {
        if (!first_attachment) sb_puts(&sb, ", ");
        orm_sb_quote(&sb, m->orm_attachments[i].name);
        first_attachment = false;
    }
    ModuleDecl *attachment_base = is_sti_sub ? sti_base : NULL;
    if (attachment_base != NULL) {
        for (int i = 0; i < attachment_base->orm_attachment_count; i++) {
            bool duplicate = false;
            for (int j = 0; j < m->orm_attachment_count; j++) {
                if (strcmp(m->orm_attachments[j].name, attachment_base->orm_attachments[i].name) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) continue;
            if (!first_attachment) sb_puts(&sb, ", ");
            orm_sb_quote(&sb, attachment_base->orm_attachments[i].name);
            first_attachment = false;
        }
    }
    orm_sb_putf(&sb, "]\n  end\n");

    for (int i = 0; i < m->orm_attachment_count; i++) {
        OrmAttachment *att = &m->orm_attachments[i];
        const char *variant = att->variant ? att->variant : "";
        orm_sb_putf(&sb, "  def %s : String\n    __orm_attachment_url(", att->name);
        orm_sb_quote(&sb, att->name);
        sb_puts(&sb, ", ");
        orm_sb_quote(&sb, variant);
        sb_puts(&sb, ")\n  end\n");
        orm_sb_putf(&sb, "  def %s(variant : String) : String\n    __orm_attachment_url(", att->name);
        orm_sb_quote(&sb, att->name);
        sb_puts(&sb, ", variant)\n  end\n");
    }
    if (attachment_base != NULL) {
        for (int i = 0; i < attachment_base->orm_attachment_count; i++) {
            OrmAttachment *att = &attachment_base->orm_attachments[i];
            bool duplicate = false;
            for (int j = 0; j < m->orm_attachment_count; j++) {
                if (strcmp(m->orm_attachments[j].name, att->name) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) continue;
            const char *variant = att->variant ? att->variant : "";
            orm_sb_putf(&sb, "  def %s : String\n    __orm_attachment_url(", att->name);
            orm_sb_quote(&sb, att->name);
            sb_puts(&sb, ", ");
            orm_sb_quote(&sb, variant);
            sb_puts(&sb, ")\n  end\n");
            orm_sb_putf(&sb, "  def %s(variant : String) : String\n    __orm_attachment_url(", att->name);
            orm_sb_quote(&sb, att->name);
            sb_puts(&sb, ", variant)\n  end\n");
        }
    }

    bool has_zero_initialize = false;
    for (int mi = 0; mi < m->method_count; mi++) {
        DefDecl *md = m->methods[mi];
        if (strcmp(md->name, "initialize") == 0 && md->param_count == 0) {
            has_zero_initialize = true;
            break;
        }
    }
    if (is_sti_sub) {
        orm_sb_putf(&sb, "  def __orm_ensure_sti_type\n    @%s = ", fields[sti_field_index].name);
        orm_sb_quote(&sb, sti_type);
        orm_sb_putf(&sb, "\n  end\n");
        if (!has_zero_initialize) {
            orm_sb_putf(&sb, "  def initialize\n    @%s = ", fields[sti_field_index].name);
            orm_sb_quote(&sb, sti_type);
            orm_sb_putf(&sb, "\n  end\n");
        }
    } else if (m->orm_abstract && !has_zero_initialize) {
        char *msg = xasprintf("Mountain::Record: cannot instantiate abstract model '%s'", m->name);
        orm_sb_putf(&sb, "  def initialize\n    panic(");
        orm_sb_quote(&sb, msg);
        orm_sb_putf(&sb, ")\n  end\n");
        free(msg);
    }

    orm_sb_putf(&sb, "  def self.__orm_column_list : String\n    ");
    StrBuf col_list;
    sb_init(&col_list);
    bool first_col = true;
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column) continue;
        if (!first_col) sb_putc(&col_list, ',');
        sb_puts(&col_list, fields[i].column_name);
        first_col = false;
    }
    char *col_list_str = sb_take(&col_list);
    orm_sb_quote(&sb, col_list_str ? col_list_str : "");
    free(col_list_str);
    orm_sb_putf(&sb, "\n  end\n");

    /* __orm_from_row */
    orm_sb_putf(&sb, "  def self.__orm_from_row(res : Int, row : Int) : %s\n", m->name);
    orm_sb_putf(&sb, "    m = %s.new()\n", m->name);
    int col_index = 0;
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column) continue;
        orm_sb_putf(&sb, "    m.%s = ", fields[i].name);
        orm_emit_cell_expr(&sb, fields[i].kind, col_index);
        sb_putc(&sb, '\n');
        col_index++;
    }
    orm_sb_putf(&sb, "    m\n  end\n");

    orm_sb_putf(&sb, "  def __orm_pk_value : Int\n    @%s\n  end\n", pk_field);
    orm_sb_putf(&sb, "  def __orm_set_pk(value : Int)\n    @%s = value\n  end\n", pk_field);

    orm_sb_putf(&sb, "  def __orm_column_names : Array(String)\n    [");
    first_col = true;
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column) continue;
        if (!first_col) sb_puts(&sb, ", ");
        orm_sb_quote(&sb, fields[i].column_name);
        first_col = false;
    }
    orm_sb_putf(&sb, "]\n  end\n");

    orm_sb_putf(&sb, "  def __orm_write_column_names : Array(String)\n    [");
    first_col = true;
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column || !fields[i].writable) continue;
        if (!first_col) sb_puts(&sb, ", ");
        orm_sb_quote(&sb, fields[i].column_name);
        first_col = false;
    }
    orm_sb_putf(&sb, "]\n  end\n");

    orm_sb_putf(&sb, "  def __orm_column_attributes : Hash(String, String)\n    out : Hash(String, String) = {}\n");
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column) continue;
        orm_sb_putf(&sb, "    out[\"%s\"] = ", fields[i].column_name);
        orm_emit_value_expr(&sb, fields[i].kind, fields[i].name);
        sb_putc(&sb, '\n');
    }
    orm_sb_putf(&sb, "    out\n  end\n");

    orm_sb_putf(&sb, "  def __orm_write_column_attributes : Hash(String, String)\n    out : Hash(String, String) = {}\n");
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column || !fields[i].writable) continue;
        orm_sb_putf(&sb, "    out[\"%s\"] = ", fields[i].column_name);
        orm_emit_value_expr(&sb, fields[i].kind, fields[i].name);
        sb_putc(&sb, '\n');
    }
    orm_sb_putf(&sb, "    out\n  end\n");

    orm_sb_putf(&sb, "  def __orm_assign_attributes(attrs : Hash(String, String))\n");
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].writable || fields[i].sti_column) continue;
        if (strcmp(fields[i].name, fields[i].column_name) == 0) {
            orm_sb_putf(&sb, "    if attrs.has?(\"%s\")\n      @%s = ", fields[i].name, fields[i].name);
            orm_emit_assign_expr(&sb, fields[i].kind, fields[i].name);
            orm_sb_putf(&sb, "\n    end\n");
        } else {
            orm_sb_putf(&sb, "    if attrs.has?(\"%s\")\n      @%s = ", fields[i].name, fields[i].name);
            orm_emit_assign_expr(&sb, fields[i].kind, fields[i].name);
            orm_sb_putf(&sb, "\n    elsif attrs.has?(\"%s\")\n      @%s = ", fields[i].column_name, fields[i].name);
            orm_emit_assign_expr(&sb, fields[i].kind, fields[i].column_name);
            orm_sb_putf(&sb, "\n    end\n");
        }
    }
    orm_sb_putf(&sb, "  end\n");

    orm_sb_putf(&sb, "  def __orm_validation_value(name : String) : String\n");
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].writable) continue;
        orm_sb_putf(&sb, "    if name == \"%s\"\n      return ", fields[i].name);
        orm_emit_value_expr(&sb, fields[i].kind, fields[i].name);
        orm_sb_putf(&sb, "\n    end\n");
    }
    orm_sb_putf(&sb, "    \"\"\n  end\n");
    orm_sb_putf(&sb, "  def read_validation_attribute(name : String) : String\n    __orm_validation_value(name)\n  end\n");

    bool has_created = false;
    bool has_updated = false;
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column) continue;
        if (strcmp(fields[i].name, "created_at") == 0) has_created = true;
        if (strcmp(fields[i].name, "updated_at") == 0) has_updated = true;
    }
    orm_sb_putf(&sb, "  def __orm_prepare_timestamps(creating : Bool)\n");
    if (has_created || has_updated) {
        orm_sb_putf(&sb, "    now = Mountain::ORM.now_string()\n");
        if (has_created) {
            orm_sb_putf(&sb, "    if creating && @created_at == \"\"\n      @created_at = now\n    end\n");
        }
        if (has_updated) {
            orm_sb_putf(&sb, "    @updated_at = now\n");
        }
    }
    orm_sb_putf(&sb, "  end\n");

    orm_sb_putf(&sb, "  def __orm_insert_attributes : Int\n    new_id = Mountain::ORM.insert_record(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", __orm_write_column_names(), __orm_write_column_attributes(), ");
    orm_sb_quote(&sb, pk);
    orm_sb_putf(&sb, ")\n    if new_id > 0\n      @%s = new_id\n    end\n    new_id\n  end\n", pk_field);

    orm_sb_putf(&sb, "  def __orm_update_attributes : Bool\n    Mountain::ORM.update_record(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", __orm_write_column_names(), __orm_write_column_attributes(), ");
    orm_sb_quote(&sb, pk);
    orm_sb_putf(&sb, ", @%s, %s.__orm_scope_conditions())\n  end\n", pk_field, m->name);

    orm_sb_putf(&sb, "  def __orm_delete_record : Bool\n    Mountain::ORM.delete_record(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", ");
    orm_sb_quote(&sb, pk);
    orm_sb_putf(&sb, ", @%s, %s.__orm_scope_conditions())\n  end\n", pk_field, m->name);

    orm_sb_putf(&sb, "  def __orm_reload_attributes : Bool\n    return false if @%s <= 0\n", pk_field);
    orm_sb_putf(&sb, "    cond = Mountain::ORM.and_conditions(%s.__orm_scope_conditions(), Mountain::ORM.quote_ident(", m->name);
    orm_sb_quote(&sb, pk);
    orm_sb_putf(&sb, ") + \" = \" + Mountain::ORM.sql_int(@%s))\n", pk_field);
    orm_sb_putf(&sb, "    r = Mountain::ORM.select(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", %s.__orm_column_list(), cond, \"%s asc\", 1, 0)\n", m->name, pk);
    orm_sb_putf(&sb, "    if Mountain::DB.rows(r) <= 0\n      return false\n    end\n");
    col_index = 0;
    for (int i = 0; i < field_count; i++) {
        if (!fields[i].is_column) continue;
        orm_sb_putf(&sb, "    @%s = ", fields[i].name);
        orm_emit_cell_expr_vars(&sb, fields[i].kind, "r", "0", col_index);
        sb_putc(&sb, '\n');
        col_index++;
    }
    orm_sb_putf(&sb, "    true\n  end\n");

    /* Class-level query API */
    orm_sb_putf(&sb, "  def self.find(id : Int) : %s\n", m->name);
    orm_sb_putf(&sb, "    return %s.new() if id <= 0\n", m->name);
    orm_sb_putf(&sb, "    cond = Mountain::ORM.and_conditions(%s.__orm_scope_conditions(), Mountain::ORM.quote_ident(", m->name);
    orm_sb_quote(&sb, pk);
    orm_sb_putf(&sb, ") + \" = \" + Mountain::ORM.sql_int(id))\n");
    orm_sb_putf(&sb, "    r = Mountain::ORM.select(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", %s.__orm_column_list(), cond, \"%s asc\", 1, 0)\n", m->name, pk);
    orm_sb_putf(&sb, "    if Mountain::DB.rows(r) <= 0\n      return %s.new()\n    end\n", m->name);
    orm_sb_putf(&sb, "    %s.__orm_from_row(r, 0)\n  end\n", m->name);

    orm_sb_putf(&sb, "  def self.find_by(attrs : Hash(String, String), order : String = \"%s asc\") : %s\n", pk, m->name);
    orm_sb_putf(&sb, "    cond = Mountain::ORM.and_conditions(%s.__orm_scope_conditions(), Mountain::ORM.conditions_sql(attrs))\n", m->name);
    orm_sb_putf(&sb, "    r = Mountain::ORM.select(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", %s.__orm_column_list(), cond, order, 1, 0)\n", m->name);
    orm_sb_putf(&sb, "    if Mountain::DB.rows(r) <= 0\n      return %s.new()\n    end\n", m->name);
    orm_sb_putf(&sb, "    %s.__orm_from_row(r, 0)\n  end\n", m->name);

    orm_sb_putf(&sb, "  def self.find_or_initialize_by(attrs : Hash(String, String)) : %s\n", m->name);
    orm_sb_putf(&sb, "    existing = %s.find_by(attrs)\n    return existing if existing.persisted?\n    %s.build(attrs)\n  end\n", m->name, m->name);

    orm_sb_putf(&sb, "  def self.find_or_create_by(attrs : Hash(String, String)) : %s\n", m->name);
    orm_sb_putf(&sb, "    m = %s.find_or_initialize_by(attrs)\n    m.save() if m.new_record?\n    m\n  end\n", m->name);

    orm_sb_putf(&sb, "  def self.where(conditions : String = \"\") : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(conditions)\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where(attrs : Hash(String, String)) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(Mountain::ORM.conditions_sql(attrs))\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where(conditions : String, value : String) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(Mountain::ORM.bind_positional(conditions, [value]))\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where(conditions : String, value : Int) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(Mountain::ORM.bind_positional(conditions, [Mountain::ORM.int_to_str(value)]))\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where(conditions : String, value : Bool) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(Mountain::ORM.bind_positional(conditions, [Mountain::ORM.bool_to_str(value)]))\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where(conditions : String, value : Float) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(Mountain::ORM.bind_positional(conditions, [Mountain::ORM.float_to_str(value)]))\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where(conditions : String, values : Array(String)) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(Mountain::ORM.bind_positional(conditions, values))\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where(conditions : String, bindings : Hash(String, String)) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(Mountain::ORM.bind_named(conditions, bindings))\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where_not(conditions : String) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(\"\").where_not(conditions)\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where_not(attrs : Hash(String, String)) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(\"\").where_not(attrs)\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where_in(column : String, values : Array(String)) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(\"\").where_in(column, values)\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where_in(column : String, values : Array(Int)) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(\"\").where_in(column, values)\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where_null(column : String) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(\"\").where_null(column)\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.where_not_null(column : String) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    Mountain::Relation(%s).new(\"\").where_not_null(column)\n  end\n", m->name);
    orm_sb_putf(&sb, "  def self.page(value : Int = 1) : Mountain::Relation(%s)\n    %s.all().page(value)\n  end\n", m->name, m->name);

    orm_sb_putf(&sb, "  def self.where_attributes(attrs : Hash(String, String), order : String = \"\", limit : Int = 0, offset : Int = 0) : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    %s.where(attrs).order(order).limit(limit).offset(offset)\n  end\n", m->name);

    orm_sb_putf(&sb, "  def self.all(order : String = \"\") : Mountain::Relation(%s)\n", m->name);
    orm_sb_putf(&sb, "    %s.where(\"\").order(order)\n  end\n", m->name);

    orm_sb_putf(&sb, "  def self.first(order : String = \"\") : %s\n", m->name);
    orm_sb_putf(&sb, "    return %s.where(\"\").order(order).limit(1).first()\n  end\n", m->name, m->name);

    orm_sb_putf(&sb, "  def self.last(order : String = \"\") : %s\n", m->name);
    orm_sb_putf(&sb, "    return %s.where(\"\").order(order).last()\n  end\n", m->name, m->name);
    orm_sb_putf(&sb, "  def self.count(conditions : String = \"\") : Int\n    Mountain::ORM.count_records(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", Mountain::ORM.and_conditions(%s.__orm_scope_conditions(), conditions))\n  end\n", m->name);

    orm_sb_putf(&sb, "  def self.exists?(id : Int) : Bool\n    return false if id <= 0\n    Mountain::ORM.count_records(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", Mountain::ORM.and_conditions(%s.__orm_scope_conditions(), Mountain::ORM.quote_ident(", m->name);
    orm_sb_quote(&sb, pk);
    orm_sb_putf(&sb, ") + \" = \" + Mountain::ORM.sql_int(id))) > 0\n  end\n");

    orm_sb_putf(&sb, "  def self.exists_where?(conditions : String) : Bool\n    Mountain::ORM.count_records(");
    orm_sb_quote(&sb, table);
    orm_sb_putf(&sb, ", Mountain::ORM.and_conditions(%s.__orm_scope_conditions(), conditions)) > 0\n  end\n", m->name);

    for (int si = 0; si < m->orm_scope_count; si++) {
        OrmScope *sc = &m->orm_scopes[si];
        if (!orm_has_method(m, sc->name, true)) {
            orm_sb_putf(&sb, "  def self.%s : Mountain::Relation(%s)\n    %s.where(", sc->name, m->name, m->name);
            orm_sb_quote(&sb, sc->conditions ? sc->conditions : "");
            sb_puts(&sb, ").order(");
            orm_sb_quote(&sb, sc->order ? sc->order : "");
            orm_sb_putf(&sb, ").limit(%d).offset(%d)\n  end\n", sc->limit, sc->offset);
        }
        orm_add_relation_scope_method(c, m, sc);
    }
    if (is_sti_sub) {
        ModuleDecl *scope_base = sti_base;
        int scope_depth = 0;
        while (scope_base != NULL && scope_depth < 16) {
            for (int si = 0; si < scope_base->orm_scope_count; si++) {
                OrmScope *sc = &scope_base->orm_scopes[si];
                bool own_scope = false;
                for (int sk = 0; sk < m->orm_scope_count; sk++) {
                    if (strcmp(m->orm_scopes[sk].name, sc->name) == 0) {
                        own_scope = true;
                        break;
                    }
                }
                if (own_scope) continue;
                if (!orm_has_method(m, sc->name, true)) {
                    orm_sb_putf(&sb, "  def self.%s : Mountain::Relation(%s)\n    %s.where(", sc->name, m->name, m->name);
                    orm_sb_quote(&sb, sc->conditions ? sc->conditions : "");
                    sb_puts(&sb, ").order(");
                    orm_sb_quote(&sb, sc->order ? sc->order : "");
                    orm_sb_putf(&sb, ").limit(%d).offset(%d)\n  end\n", sc->limit, sc->offset);
                }
                orm_add_relation_scope_method(c, m, sc);
            }
            scope_base = orm_find_sti_base(c, scope_base, 0);
            scope_depth++;
        }
    }

    orm_sb_putf(&sb, "  def self.build(attrs : Hash(String, String) = {}) : %s\n    m = %s.new()\n    m.__orm_ensure_sti_type()\n    m.assign_attributes(attrs)\n    m\n  end\n", m->name, m->name);

    orm_sb_putf(&sb, "  def self.create(attrs : Hash(String, String) = {}) : %s\n    m = %s.build(attrs)\n    m.save()\n    m\n  end\n", m->name, m->name);

    orm_sb_putf(&sb, "  def self.create(group : Mountain::ParameterGroup) : %s\n    m = %s.new()\n    m.__orm_ensure_sti_type()\n    m.save(group)\n    m\n  end\n", m->name, m->name);

    orm_sb_putf(&sb, "  def self.update(id : Int, attrs : Hash(String, String)) : Bool\n    m = %s.find(id)\n    return false unless m.persisted?\n    m.assign_attributes(attrs)\n    m.save()\n  end\n", m->name);

    orm_sb_putf(&sb, "  def self.destroy(id : Int) : Bool\n    m = %s.find(id)\n    return false unless m.persisted?\n    m.destroy()\n  end\n", m->name);

    OrmFieldInfo *owner_pk = &fields[pk_index];
    bool need_before_destroy = false;
    bool need_after_create = false;
    bool need_after_update = false;
    bool need_after_destroy = false;
    for (int ai = 0; ai < m->orm_association_count; ai++) {
        OrmAssociation *assoc = &m->orm_associations[ai];
        ModuleDecl *target_mod = orm_find_target_module(c, m, assoc);
        char *target = orm_association_target(c, m, assoc);
        char *fk = orm_assoc_fk_field(m, assoc);
        bool is_through = assoc->through != NULL && assoc->through[0] != '\0';
        if (strcmp(assoc->kind, "belongs_to") == 0) {
            if (assoc->polymorphic) {
                orm_emit_polymorphic_belongs_to(&sb, c, m, assoc, fields, field_count);
            } else if (assoc->primary_key != NULL && assoc->primary_key[0] != '\0') {
                OrmFieldInfo *fkf = orm_find_field_or_column(fields, field_count, fk);
                orm_sb_putf(&sb, "  def %s : %s\n    %s.where(Mountain::ORM.quote_ident(", assoc->name, target, target);
                orm_sb_quote(&sb, assoc->primary_key);
                sb_puts(&sb, ") + \" = \" + ");
                orm_emit_field_sql_expr(&sb, fkf);
                sb_puts(&sb, ").first()\n  end\n");
            } else {
                orm_sb_putf(&sb, "  def %s : %s\n    %s.find(@%s)\n  end\n",
                            assoc->name, target, target, fk);
            }
            if (orm_assoc_has_dependent(assoc)) need_before_destroy = true;
            if (orm_assoc_has_counter(assoc)) {
                need_after_create = true;
                need_after_destroy = true;
            }
            if (orm_assoc_has_touch(assoc)) {
                need_after_create = true;
                need_after_update = true;
                need_after_destroy = true;
            }
        } else if (strcmp(assoc->kind, "has_many") == 0 || strcmp(assoc->kind, "has_one") == 0) {
            StrBuf cond;
            sb_init(&cond);
            if (is_through) {
                orm_emit_through_condition(&cond, c, m, fields, field_count, owner_pk, assoc, target_mod);
            } else {
                orm_emit_assoc_condition(&cond, c, m, fields, field_count, owner_pk, assoc, fk);
            }
            char *cond_src = sb_take(&cond);
            if (strcmp(assoc->kind, "has_many") == 0) {
                orm_sb_putf(&sb, "  def %s : Mountain::Relation(%s)\n    %s.where(", assoc->name, target, target);
                sb_puts(&sb, cond_src ? cond_src : "\"\"");
                sb_puts(&sb, ")\n  end\n");
            } else {
                orm_sb_putf(&sb, "  def %s : %s\n    %s.where(", assoc->name, target, target);
                sb_puts(&sb, cond_src ? cond_src : "\"\"");
                sb_puts(&sb, ").first()\n  end\n");
            }
            free(cond_src);
            if (orm_assoc_has_dependent(assoc)) need_before_destroy = true;
        }
        free(target);
        free(fk);
    }

    if (need_before_destroy) {
        sb_puts(&sb, "  def __orm_before_destroy : Bool\n    ok = true\n");
        for (int ai = 0; ai < m->orm_association_count; ai++) {
            OrmAssociation *assoc = &m->orm_associations[ai];
            if (!orm_assoc_has_dependent(assoc)) continue;
            const char *dep = assoc->dependent;
            if (strcmp(assoc->kind, "belongs_to") == 0) {
                if (assoc->polymorphic) {
                    fatal_line(assoc->line, "polymorphic belongs_to '%s' does not support dependent: %s",
                               assoc->name, dep);
                }
                bool is_destroy = strcmp(dep, "destroy") == 0;
                bool is_delete = strcmp(dep, "delete") == 0;
                if (is_destroy || is_delete) {
                    orm_sb_putf(&sb, "    r_%d = self.%s()\n    if r_%d.persisted?\n", ai, assoc->name, ai);
                    orm_sb_putf(&sb, "      if !r_%d.%s()\n        ok = false\n      end\n    end\n",
                                ai, is_destroy ? "destroy" : "delete");
                } else {
                    fatal_line(assoc->line, "belongs_to '%s' supports dependent: destroy, delete (got %s)",
                               assoc->name, dep);
                }
            } else {
                ModuleDecl *target_mod = orm_find_target_module(c, m, assoc);
                char *target = orm_association_target(c, m, assoc);
                char *fk = orm_assoc_fk_field(m, assoc);
                StrBuf cond;
                sb_init(&cond);
                if (assoc->through != NULL && assoc->through[0] != '\0') {
                    orm_emit_through_condition(&cond, c, m, fields, field_count, owner_pk, assoc, target_mod);
                } else {
                    orm_emit_assoc_condition(&cond, c, m, fields, field_count, owner_pk, assoc, fk);
                }
                char *cond_src = sb_take(&cond);
                bool is_destroy = strcmp(dep, "destroy") == 0;
                bool is_delete = strcmp(dep, "delete") == 0 || strcmp(dep, "delete_all") == 0;
                bool is_nullify = strcmp(dep, "nullify") == 0;
                bool is_restrict = strcmp(dep, "restrict_with_error") == 0 ||
                                   strcmp(dep, "restrict_with_exception") == 0;
                if (is_destroy || is_delete) {
                    orm_sb_putf(&sb, "    rows_%d = %s.where(", ai, target);
                    sb_puts(&sb, cond_src ? cond_src : "\"\"");
                    orm_sb_putf(&sb, ").to_a()\n    i_%d = 0\n    while i_%d < rows_%d.length\n      child_%d = rows_%d[i_%d]\n      if child_%d.persisted?\n", ai, ai, ai, ai, ai, ai, ai);
                    orm_sb_putf(&sb, "        if !child_%d.%s()\n          ok = false\n        end\n",
                                ai, is_destroy ? "destroy" : "delete");
                    orm_sb_putf(&sb, "      end\n      i_%d = i_%d + 1\n    end\n", ai, ai);
                } else if (is_nullify) {
                    char *target_table = target_mod != NULL ? orm_model_table_name(c, target_mod) : xstrdup("resources");
                    char *null_fk = NULL;
                    if (assoc->as != NULL && assoc->as[0] != '\0') {
                        null_fk = (assoc->foreign_key && assoc->foreign_key[0])
                            ? xstrdup(assoc->foreign_key) : xasprintf("%s_id", assoc->as);
                    } else {
                        null_fk = xstrdup(fk);
                    }
                    sb_puts(&sb, "    Mountain::ORM.exec(\"update \" + Mountain::ORM.quote_ident(");
                    orm_sb_quote(&sb, target_table);
                    sb_puts(&sb, ") + \" set \" + Mountain::ORM.quote_ident(");
                    orm_sb_quote(&sb, null_fk);
                    sb_puts(&sb, ") + \" = NULL where \" + ");
                    sb_puts(&sb, cond_src ? cond_src : "\"\"");
                    sb_puts(&sb, ")\n");
                    free(target_table);
                    free(null_fk);
                } else if (is_restrict) {
                    orm_sb_putf(&sb, "    if %s.where(", target);
                    sb_puts(&sb, cond_src ? cond_src : "\"\"");
                    sb_puts(&sb, ").count() > 0\n");
                    if (strcmp(dep, "restrict_with_exception") == 0) {
                        orm_sb_putf(&sb, "      panic(\"Cannot delete %s because %s are still present\")\n",
                                    m->name, assoc->name);
                    } else {
                        sb_puts(&sb, "      ok = false\n");
                    }
                    sb_puts(&sb, "    end\n");
                } else {
                    fatal_line(assoc->line, "unknown dependent option '%s' for association '%s'",
                               dep, assoc->name);
                }
                free(cond_src);
                free(target);
                free(fk);
            }
        }
        sb_puts(&sb, "    ok\n  end\n");
    }

    if (need_after_create || need_after_update || need_after_destroy) {
        for (int phase = 0; phase < 3; phase++) {
            bool needed = phase == 0 ? need_after_create :
                          (phase == 1 ? need_after_update : need_after_destroy);
            if (!needed) continue;
            const char *hook = phase == 0 ? "__orm_after_create" :
                               (phase == 1 ? "__orm_after_update" : "__orm_after_destroy");
            orm_sb_putf(&sb, "  def %s\n", hook);
            for (int ai = 0; ai < m->orm_association_count; ai++) {
                OrmAssociation *assoc = &m->orm_associations[ai];
                if (strcmp(assoc->kind, "belongs_to") != 0) continue;
                bool do_counter = orm_assoc_has_counter(assoc) &&
                    (phase == 0 || phase == 2);
                bool do_touch = orm_assoc_has_touch(assoc);
                if (!do_counter && !do_touch) continue;
                ModuleDecl *target_mod = orm_find_target_module(c, m, assoc);
                if (target_mod == NULL) continue;
                char *target = orm_association_target(c, m, assoc);
                char *fk = orm_assoc_fk_field(m, assoc);
                OrmFieldInfo *fkf = orm_find_field_or_column(fields, field_count, fk);
                char *target_table = orm_model_table_name(c, target_mod);
                const char *target_pk = orm_module_pk_column(target_mod, assoc->primary_key);
                if (fkf != NULL) {
                    if (fkf->kind == 1) {
                        orm_sb_putf(&sb, "    if @%s > 0\n", fkf->name);
                    } else if (fkf->kind == 0) {
                        orm_sb_putf(&sb, "    if @%s != \"\"\n", fkf->name);
                    } else {
                        orm_sb_putf(&sb, "    if @%s != 0.0\n", fkf->name);
                    }
                }
                StrBuf sets;
                sb_init(&sets);
                if (do_counter) {
                    const char *counter_col = (assoc->counter_cache != NULL &&
                        strcmp(assoc->counter_cache, "true") != 0 && assoc->counter_cache[0] != '\0')
                        ? assoc->counter_cache : NULL;
                    char *default_counter = orm_default_table_name(m->name);
                    char *counter_name = counter_col != NULL ? xstrdup(counter_col)
                        : xasprintf("%s_count", default_counter);
                    free(default_counter);
                    sb_puts(&sets, "Mountain::ORM.quote_ident(");
                    orm_sb_quote(&sets, counter_name);
                    sb_puts(&sets, ") + \" = coalesce(\" + Mountain::ORM.quote_ident(");
                    orm_sb_quote(&sets, counter_name);
                    sb_puts(&sets, ") + \",0) ");
                    sb_puts(&sets, phase == 0 ? "+ 1\"" : "- 1\"");
                    free(counter_name);
                }
                if (do_touch) {
                    const char *touch_col = (assoc->touch != NULL &&
                        strcmp(assoc->touch, "true") != 0 && assoc->touch[0] != '\0')
                        ? assoc->touch : "updated_at";
                    if (sets.len > 0) sb_puts(&sets, " + \", \" + ");
                    sb_puts(&sets, "Mountain::ORM.quote_ident(");
                    orm_sb_quote(&sets, touch_col);
                    sb_puts(&sets, ") + \" = \" + Mountain::ORM.sql_value(Mountain::ORM.now_string())");
                }
                char *sets_src = sb_take(&sets);
                sb_puts(&sb, "      Mountain::ORM.exec(\"update \" + Mountain::ORM.quote_ident(");
                orm_sb_quote(&sb, target_table);
                sb_puts(&sb, ") + \" set \" + ");
                sb_puts(&sb, sets_src ? sets_src : "\"\"");
                sb_puts(&sb, " + \" where \" + Mountain::ORM.quote_ident(");
                orm_sb_quote(&sb, target_pk);
                sb_puts(&sb, ") + \" = \" + ");
                orm_emit_field_sql_expr(&sb, fkf);
                sb_puts(&sb, ")\n");
                if (fkf != NULL) sb_puts(&sb, "    end\n");
                free(sets_src);
                free(target_table);
                free(target);
                free(fk);
            }
            sb_puts(&sb, "  end\n");
        }
    }

    orm_emit_nested_attributes_methods(&sb, c, m, fields, field_count, pk_index,
                                       is_sti_sub ? sti_base : NULL);

    orm_sb_putf(&sb, "end\n");

    char *src = sb_take(&sb);
    char *file = xasprintf("<orm:%s>", m->name);
    ParsedUnit *unit = parse_source(src, file);
    free(src);
    free(file);
    if (unit == NULL || unit->module_count < 1) {
        fatal_line(m->line, "failed to generate ORM methods for '%s'", m->name);
    }
    ModuleDecl *gm = unit->modules[0];
    for (int i = 0; i < gm->method_count; i++) {
        DefDecl *d = gm->methods[i];
        if (orm_has_generated_signature(c, m, d, false)) continue;
        cg_module_add_method(&m->methods, &m->method_count, &m->method_cap, d);
    }
    for (int i = 0; i < gm->type_method_count; i++) {
        DefDecl *d = gm->type_methods[i];
        if (orm_has_generated_signature(c, m, d, true)) continue;
        cg_module_add_method(&m->type_methods, &m->type_method_count, &m->type_method_cap, d);
    }
    free(fields);
    free(default_table);
}

static void resolve_module(Compiler *c, ModuleDecl *m) {
    if (m->resolve_state == 3) return;
    if (m->resolve_state == 2) fatal_line(m->line, "module include/extend cycle involving '%s'", m->name);
    if (m->type_param_count > 0 && (m->type_args == NULL || m->type_arg_count == 0)) {
        m->resolve_state = 3;
        return;
    }
    m->resolve_state = 2;
    bool is_trait = module_is_trait(m);
    if (is_trait) {
        if (m->field_count > 0) {
            fatal_line(m->line, "trait module '%s' cannot declare fields", m->name);
        }
        for (int i = 0; i < m->method_count; i++) {
            DefDecl *d = m->methods[i];
            if (d->forall_count > 0) {
                fatal_line(d->line, "generic methods in trait modules are not supported");
            }
            if (d->is_abstract && d->visibility != 0) {
                fatal_line(d->line, "abstract trait method '%s#%s' must be public", m->name, d->name);
            }
        }
    }
    const char *saved_scope = c->scope;
    c->scope = m->name;
    inject_schema_fields(c, m);
    int orm_own_field_count = m->field_count;

    for (int i = 0; i < m->include_count; i++) {
        ModuleDecl *inc = find_module_spec(c, m->name, m->includes[i], m->line);
        if (!inc) fatal_line(m->line, "module '%s' includes unknown module '%s'", m->name, m->includes[i]);
        if (inc != m) inc->included_as_mixin = true;
        resolve_module(c, inc);
        bool inc_resolved = inc->type_param_count == 0 ||
                            (inc->type_args != NULL && inc->type_arg_count > 0);
        for (int k = 0; k < inc->field_count; k++) {
            FieldDecl f = inc->fields[k];
            if (inc_resolved) {
                Type ft = resolve_owner_type(c, inc, f.type_name, f.line);
                f.type_name = xstrdup(type_str(ft));
            }
            bool found = false;
            for (int z = 0; z < m->field_count; z++) {
                if (strcmp(m->fields[z].name, f.name) == 0) {
                    found = true;
                    Type mt = resolve_owner_type(c, m, m->fields[z].type_name, m->fields[z].line);
                    Type it = resolve_owner_type(c, inc, inc->fields[k].type_name,
                                                 inc->fields[k].line);
                    if (!type_eq(mt, it)) {
                        fatal_line(m->line, "conflicting mixin field '@%s' from module '%s' in '%s'",
                                   f.name, inc->name, m->name);
                    }
                    if (m->fields[z].default_expr == NULL && f.default_expr != NULL) {
                        m->fields[z].default_expr = f.default_expr;
                    }
                    break;
                }
            }
            if (!found) cg_module_add_field(m, f);
        }
    }
    for (int i = 0; i < m->extend_count; i++) {
        ModuleDecl *ext = find_module_spec(c, m->name, m->extends[i], m->line);
        if (!ext) fatal_line(m->line, "module '%s' extends unknown module '%s'", m->name, m->extends[i]);
        resolve_module(c, ext);
    }
    /* Rails-style per-action companion view injection: a concrete `XController`
     * (one including Mountain::ControllerBase) gets each action's view module
     * `X<Action>View` (including Mountain::RequestView) injected as own methods.
     * The view's `render` method becomes `render_<action>`. View and controller
     * share one instance, so controller fields are visible inside the view. */
    if (m->type_param_count == 0 && module_includes(c, m, "Mountain::ControllerBase", 0)) {
        const char *std_actions[] = {"index", "show", "new", "create", "edit", "update", "destroy"};
        int orig_method_count = m->method_count;
        const char **view_actions = NULL;
        int view_action_count = 0;
        int view_action_cap = 0;
        for (int ai = 0; ai < 7 + orig_method_count; ai++) {
            const char *action = ai < 7 ? std_actions[ai] : m->methods[ai - 7]->name;
            if (action == NULL) continue;
            bool seen = false;
            for (int k = 0; k < ai; k++) {
                const char *prev = k < 7 ? std_actions[k] : m->methods[k - 7]->name;
                if (strcmp(prev, action) == 0) { seen = true; break; }
            }
            if (seen) continue;
            char *vname = action_view_module_name(m->name, action);
            if (vname == NULL) continue;
            ModuleDecl *v = program_find_module(c->prog, vname);
            if (v != NULL && v != m && v->type_param_count == 0 &&
                module_includes(c, v, "Mountain::RequestView", 0)) {
                resolve_module(c, v);
                for (int fi = 0; fi < v->field_count; fi++) {
                    FieldDecl vf = v->fields[fi];
                    bool found = false;
                    for (int z = 0; z < m->field_count; z++) {
                        if (strcmp(m->fields[z].name, vf.name) == 0) {
                            found = true;
                            Type mt = resolve_owner_type(c, m, m->fields[z].type_name, m->fields[z].line);
                            Type vt = resolve_owner_type(c, v, vf.type_name, vf.line);
                            if (!type_eq(mt, vt)) {
                                fatal_line(m->line, "conflicting mixin field '@%s' from module '%s' in '%s'",
                                           vf.name, v->name, m->name);
                            }
                            break;
                        }
                    }
                    if (!found) cg_module_add_field(m, vf);
                }
                for (int vi = 0; vi < v->resolved_method_count; vi++) {
                    MethodEntry *ve = &v->resolved_methods[vi];
                    if (ve->decl->is_abstract || strcmp(ve->decl->name, "initialize") == 0) continue;
                    char *mname = NULL;
                    if (strcmp(ve->decl->name, "render") == 0) {
                        mname = xasprintf("view_action_%s", action);
                    } else {
                        mname = xstrdup(ve->decl->name);
                    }
                    bool exists = false;
                    for (int z = 0; z < m->method_count; z++) {
                        if (strcmp(m->methods[z]->name, mname) == 0) { exists = true; break; }
                    }
                    if (!exists) {
                        DefDecl *copy = xcalloc(1, sizeof(DefDecl));
                        *copy = *ve->decl;
                        copy->name = mname;
                        copy->synthetic = true;
                        cg_module_add_method(&m->methods, &m->method_count, &m->method_cap, copy);
                    } else {
                        free(mname);
                    }
                }
                if (view_action_count == view_action_cap) {
                    view_action_cap = view_action_cap ? view_action_cap * 2 : 8;
                    view_actions = xrealloc(view_actions, sizeof(char *) * (size_t)view_action_cap);
                }
                view_actions[view_action_count++] = action;
            }
            free(vname);
        }
        if (view_action_count > 0) {
            bool has_template_for = false;
            for (int z = 0; z < m->method_count; z++) {
                if (strcmp(m->methods[z]->name, "template_for") == 0) { has_template_for = true; break; }
            }
            if (!has_template_for) {
                DefDecl *tp = xcalloc(1, sizeof(DefDecl));
                tp->name = xstrdup("template_for");
                tp->return_type = xstrdup("String");
                tp->line = m->line;
                tp->param_count = 1;
                tp->params = xcalloc(1, sizeof(Param));
                tp->params[0].name = xstrdup("action");
                tp->params[0].type_name = xstrdup("String");
                for (int va = 0; va < view_action_count; va++) {
                    const char *act = view_actions[va];
                    Expr *lhs = xcalloc(1, sizeof(Expr));
                    lhs->kind = EX_IDENT; lhs->line = m->line;
                    lhs->u.ident.name = xstrdup("action");
                    Expr *rhs = xcalloc(1, sizeof(Expr));
                    rhs->kind = EX_STRING; rhs->line = m->line;
                    rhs->u.str_lit.count = 1;
                    rhs->u.str_lit.parts = xcalloc(1, sizeof(StrLitPart));
                    rhs->u.str_lit.parts[0].is_expr = false;
                    rhs->u.str_lit.parts[0].text = xstrdup(act);
                    Expr *cond = xcalloc(1, sizeof(Expr));
                    cond->kind = EX_BINARY; cond->line = m->line;
                    cond->u.binary.op = xstrdup("==");
                    cond->u.binary.left = lhs;
                    cond->u.binary.right = rhs;
                    Expr *call = xcalloc(1, sizeof(Expr));
                    call->kind = EX_CALL; call->line = m->line;
                    call->u.call.name = xasprintf("view_action_%s", act);
                    call->u.call.args = NULL;
                    call->u.call.argc = 0;
                    Stmt *ret = xcalloc(1, sizeof(Stmt));
                    ret->kind = ST_RETURN; ret->line = m->line;
                    ret->u.ret.has_value = true;
                    ret->u.ret.value = call;
                    IfBranch *br = xcalloc(1, sizeof(IfBranch));
                    br->cond = cond;
                    memset(&br->body, 0, sizeof(StmtList));
                    stmt_list_push(&br->body, ret);
                    Stmt *ifs = xcalloc(1, sizeof(Stmt));
                    ifs->kind = ST_IF; ifs->line = m->line;
                    ifs->u.if_stmt.branches = br;
                    ifs->u.if_stmt.branch_count = 1;
                    ifs->u.if_stmt.branch_cap = 1;
                    ifs->u.if_stmt.has_else = false;
                    memset(&ifs->u.if_stmt.else_body, 0, sizeof(StmtList));
                    stmt_list_push(&tp->body, ifs);
                }
                Expr *empty = xcalloc(1, sizeof(Expr));
                empty->kind = EX_STRING; empty->line = m->line;
                empty->u.str_lit.count = 1;
                empty->u.str_lit.parts = xcalloc(1, sizeof(StrLitPart));
                empty->u.str_lit.parts[0].is_expr = false;
                empty->u.str_lit.parts[0].text = xstrdup("");
                Stmt *ret_empty = xcalloc(1, sizeof(Stmt));
                ret_empty->kind = ST_RETURN; ret_empty->line = m->line;
                ret_empty->u.ret.has_value = true;
                ret_empty->u.ret.value = empty;
                stmt_list_push(&tp->body, ret_empty);
                cg_module_add_method(&m->methods, &m->method_count, &m->method_cap, tp);
            }
        }
        free(view_actions);
    }
    inject_orm_model(c, m, orm_own_field_count);
    c->scope = m->name;

    StmtList combined_body = {0};
    ModuleDecl *visited[64];
    int vcount = 0;
    collect_module_body_stmts(c, m, visited, &vcount, &combined_body);
    if (combined_body.count > 0) {
        DefDecl *mb = xcalloc(1, sizeof(DefDecl));
        mb->name = xstrdup("__mountain_module_body");
        mb->return_type = NULL;
        mb->body = combined_body;
        mb->visibility = 0;
        mb->line = m->line;
        cg_module_add_method(&m->methods, &m->method_count, &m->method_cap, mb);
    }

    int cap = 0;
    for (int i = 0; i < m->method_count; i++) {
        DefDecl *d = m->methods[i];
        if (resolved_find_overload(c, m->resolved_methods, m->resolved_method_count, m, d)) {
            fatal_line(d->line, "duplicate method '%s' in module '%s'", d->name, m->name);
        }
        resolved_add(m, &m->resolved_methods, &m->resolved_method_count, &cap,
                     (MethodEntry){ d->name, d, m });
    }
    for (int i = 0; i < m->include_count; i++) {
        ModuleDecl *inc = find_module_spec(c, m->name, m->includes[i], m->line);
        if (inc != m) inc->included_as_mixin = true;
        for (int j = 0; j < inc->resolved_method_count; j++) {
            MethodEntry *e = &inc->resolved_methods[j];
            if (e->decl->is_abstract && !is_trait) continue;
            ModuleDecl *e_owner = e->owner != NULL ? e->owner : inc;
            MethodEntry *existing = resolved_find_overload(c, m->resolved_methods,
                                                           m->resolved_method_count, e_owner, e->decl);
            if (existing != NULL) {
                if (existing->decl == e->decl) continue;
                if (existing->decl->is_abstract && !e->decl->is_abstract) {
                    *existing = (MethodEntry){ e->name, e->decl, e->owner };
                    continue;
                }
                if (module_has_own_overload(c, m, e_owner, e->decl)) continue; /* own wins */
                if (e->decl->is_abstract) continue; /* existing concrete implementation wins */
                fatal_line(m->line, "conflicting mixin method '%s' in module '%s'", e->name, m->name);
            }
            resolved_add(m, &m->resolved_methods, &m->resolved_method_count, &cap,
                         (MethodEntry){ e->name, e->decl, e->owner });
        }
    }

    cap = 0;
    for (int i = 0; i < m->type_method_count; i++) {
        DefDecl *d = m->type_methods[i];
        if (resolved_find_overload(c, m->resolved_type_methods, m->resolved_type_method_count, m, d)) {
            fatal_line(d->line, "duplicate type method '%s' in module '%s'", d->name, m->name);
        }
        resolved_add(m, &m->resolved_type_methods, &m->resolved_type_method_count, &cap,
                     (MethodEntry){ d->name, d, m });
    }
    for (int i = 0; i < m->include_count; i++) {
        ModuleDecl *inc = find_module_spec(c, m->name, m->includes[i], m->line);
        if (inc == NULL || inc->orm_sti_column == NULL || inc->orm_sti_column[0] == '\0') continue;
        for (int j = 0; j < inc->resolved_type_method_count; j++) {
            MethodEntry *e = &inc->resolved_type_methods[j];
            ModuleDecl *e_owner = e->owner != NULL ? e->owner : inc;
            MethodEntry *existing = resolved_find_overload(c, m->resolved_type_methods,
                                                           m->resolved_type_method_count, e_owner, e->decl);
            if (existing != NULL) continue;
            resolved_add(m, &m->resolved_type_methods, &m->resolved_type_method_count, &cap,
                         (MethodEntry){ e->name, e->decl, e->owner });
        }
    }
    for (int i = 0; i < m->extend_count; i++) {
        ModuleDecl *ext = find_module_spec(c, m->name, m->extends[i], m->line);
        for (int j = 0; j < ext->resolved_type_method_count; j++) {
            MethodEntry *e = &ext->resolved_type_methods[j];
            ModuleDecl *e_owner = e->owner != NULL ? e->owner : ext;
            MethodEntry *existing = resolved_find_overload(c, m->resolved_type_methods,
                                                           m->resolved_type_method_count, e_owner, e->decl);
            if (existing != NULL) {
                if (existing->decl == e->decl) continue;
                fatal_line(m->line, "conflicting extended type method '%s' in module '%s'", e->name, m->name);
            }
            resolved_add(m, &m->resolved_type_methods, &m->resolved_type_method_count, &cap,
                         (MethodEntry){ e->name, e->decl, e->owner });
        }
    }

    /* resolve own field types */
    for (int i = 0; i < m->field_count; i++) {
        Type ft = resolve_type(c, m->fields[i].type_name, NULL, m->fields[i].line);
        if (ft.kind == TY_VOID) fatal_line(m->fields[i].line, "field '%s' cannot have type Void", m->fields[i].name);
        if (m->fields[i].default_expr != NULL) {
            ivar_walk_expr(m, m->fields[i].default_expr, true);
        }
    }
    m->struct_size = m->field_count > 0 ? m->field_count * 8 : 8;

    /* Validate instance methods against the receiver. Stateless modules may be
     * mixins whose @field references belong to the including module, so only
     * validate here when this module actually has storage; including modules
     * validate copied mixin methods against their own fields. */
    if (m->field_count > 0 && m->type_param_count == 0) {
        for (int i = 0; i < m->resolved_method_count; i++) {
            DefDecl *d = m->resolved_methods[i].decl;
            ivar_walk_stmt_list(m, &d->body, true);
            for (int pi = 0; pi < d->param_count; pi++) {
                if (d->params[pi].default_expr != NULL) {
                    ivar_walk_expr(m, d->params[pi].default_expr, true);
                }
            }
        }
    }
    for (int i = 0; i < m->resolved_type_method_count; i++) {
        DefDecl *d = m->resolved_type_methods[i].decl;
        ivar_walk_stmt_list(m, &d->body, false);
        for (int pi = 0; pi < d->param_count; pi++) {
            if (d->params[pi].default_expr != NULL) {
                ivar_walk_expr(m, d->params[pi].default_expr, false);
            }
        }
    }
    c->scope = saved_scope;
    m->resolve_state = 3;
    validate_module_traits(c, m);
}

static char *subst_type_name_str(const char *type_name, ModuleDecl *tmpl, ModuleDecl *inst) {
    if (type_name == NULL) return NULL;
    StrBuf sb;
    sb_init(&sb);
    const char *s = type_name;
    while (*s != '\0') {
        if (isalpha((unsigned char)*s) || *s == '_') {
            const char *start = s;
            while (isalnum((unsigned char)*s) || *s == '_') s++;
            size_t len = (size_t)(s - start);
            bool replaced = false;
            for (int i = 0; i < tmpl->type_param_count; i++) {
                if (strlen(tmpl->type_params[i]) == len &&
                    strncmp(tmpl->type_params[i], start, len) == 0) {
                    sb_puts(&sb, inst->type_args[i]);
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                for (const char *p = start; p < s; p++) sb_putc(&sb, *p);
            }
        } else {
            sb_putc(&sb, *s++);
        }
    }
    return sb_take(&sb);
}

static DefDecl *clone_def_subst(DefDecl *src, ModuleDecl *tmpl, ModuleDecl *inst) {
    DefDecl *d = xcalloc(1, sizeof(DefDecl));
    d->name = src->name;
    d->line = src->line;
    d->is_type_method = src->is_type_method;
    d->is_abstract = src->is_abstract;
    d->visibility = src->visibility;
    d->return_type = subst_type_name_str(src->return_type, tmpl, inst);
    d->param_count = src->param_count;
    if (src->param_count > 0) {
        d->params = xcalloc((size_t)src->param_count, sizeof(Param));
        for (int i = 0; i < src->param_count; i++) {
            d->params[i].name = src->params[i].name;
            d->params[i].type_name = subst_type_name_str(src->params[i].type_name, tmpl, inst);
            d->params[i].ivar = src->params[i].ivar;
            d->params[i].optional = src->params[i].optional;
            d->params[i].keyword = src->params[i].keyword;
            d->params[i].default_expr = src->params[i].default_expr;
        }
    }
    d->body = src->body;
    d->forall_count = src->forall_count;
    d->forall = src->forall;
    d->constraint_count = src->constraint_count;
    d->constraints = src->constraints;
    return d;
}

static void cg_module_add_field(ModuleDecl *m, FieldDecl f) {
    if (m->field_count == m->field_cap) {
        m->field_cap = m->field_cap ? m->field_cap * 2 : 4;
        m->fields = xrealloc(m->fields, sizeof(FieldDecl) * (size_t)m->field_cap);
    }
    m->fields[m->field_count++] = f;
}

static void cg_module_add_method(DefDecl ***arr, int *count, int *cap, DefDecl *d) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = xrealloc(*arr, sizeof(DefDecl *) * (size_t)*cap);
    }
    (*arr)[(*count)++] = d;
}

static void cg_module_add_string(char ***arr, int *count, int *cap, char *s) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = xrealloc(*arr, sizeof(char *) * (size_t)*cap);
    }
    (*arr)[(*count)++] = s;
}

static ModuleDecl *instantiate_generic_module(Compiler *c, ModuleDecl *tmpl,
                                              char **type_args, int type_arg_count, int line) {
    if (type_arg_count != tmpl->type_param_count) {
        fatal_line(line, "module '%s' expects %d type argument(s), got %d",
                   tmpl->name, tmpl->type_param_count, type_arg_count);
    }
    StrBuf name_sb;
    sb_init(&name_sb);
    sb_puts(&name_sb, tmpl->name);
    sb_putc(&name_sb, '(');
    for (int i = 0; i < type_arg_count; i++) {
        if (i > 0) sb_putc(&name_sb, ',');
        sb_puts(&name_sb, type_args[i]);
    }
    sb_putc(&name_sb, ')');
    char *inst_name = sb_take(&name_sb);
    ModuleDecl *existing = program_find_module(c->prog, inst_name);
    if (existing != NULL) {
        free(inst_name);
        return existing;
    }
    ModuleDecl *inst = xcalloc(1, sizeof(ModuleDecl));
    inst->name = inst_name;
    inst->line = line != 0 ? line : tmpl->line;
    inst->type_param_count = tmpl->type_param_count;
    inst->type_params = tmpl->type_params;
    inst->type_arg_count = type_arg_count;
    inst->type_args = xcalloc((size_t)type_arg_count, sizeof(char *));
    for (int i = 0; i < type_arg_count; i++) inst->type_args[i] = xstrdup(type_args[i]);
    for (int i = 0; i < tmpl->field_count; i++) {
        FieldDecl f = tmpl->fields[i];
        f.type_name = subst_type_name_str(f.type_name, tmpl, inst);
        cg_module_add_field(inst, f);
    }
    for (int i = 0; i < tmpl->method_count; i++) {
        DefDecl *d = clone_def_subst(tmpl->methods[i], tmpl, inst);
        cg_module_add_method(&inst->methods, &inst->method_count, &inst->method_cap, d);
    }
    for (int i = 0; i < tmpl->type_method_count; i++) {
        DefDecl *d = clone_def_subst(tmpl->type_methods[i], tmpl, inst);
        cg_module_add_method(&inst->type_methods, &inst->type_method_count,
                             &inst->type_method_cap, d);
    }
    for (int i = 0; i < tmpl->include_count; i++) {
        cg_module_add_string(&inst->includes, &inst->include_count, &inst->include_cap,
                             subst_type_name_str(tmpl->includes[i], tmpl, inst));
    }
    for (int i = 0; i < tmpl->extend_count; i++) {
        cg_module_add_string(&inst->extends, &inst->extend_count, &inst->extend_cap,
                             subst_type_name_str(tmpl->extends[i], tmpl, inst));
    }
    program_add_module(c->prog, inst);
    resolve_module(c, inst);
    return inst;
}

static MethodEntry *find_resolved_method(ModuleDecl *m, const char *name) {
    return resolved_find(m->resolved_methods, m->resolved_method_count, name);
}

static MethodEntry *find_resolved_type_method(ModuleDecl *m, const char *name) {
    return resolved_find(m->resolved_type_methods, m->resolved_type_method_count, name);
}

static int field_index(ModuleDecl *m, const char *name) {
    for (int i = 0; i < m->field_count; i++) {
        if (strcmp(m->fields[i].name, name) == 0) return i;
    }
    return -1;
}

/* ================================================================== */
/* Runtime function cache                                             */
/* ================================================================== */

typedef struct RuntimeDef {
    const char *name;
    int ret; /* TYG scalar or TYG_VOID */
    int nparams;
    int params[8];
} RuntimeDef;

static const RuntimeDef RUNTIME_DEFS[] = {
    { "stone_alloc", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_trait_new", TYG_PTR, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_trait_data", TYG_PTR, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_trait_type", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_str_new", TYG_PTR, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_str_empty", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_str_concat", TYG_PTR, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_str_concat3", TYG_PTR, 3, { TYG_PTR, TYG_PTR, TYG_PTR, 0 } },
    { "stone_str_concat4", TYG_PTR, 4, { TYG_PTR, TYG_PTR, TYG_PTR, TYG_PTR } },
    { "stone_str_eq", TYG_I8, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_int_to_str", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_float_to_str", TYG_PTR, 1, { TYG_F64, 0, 0, 0 } },
    { "stone_bool_to_str", TYG_PTR, 1, { TYG_I8, 0, 0, 0 } },
    { "stone_bool_to_sql_str", TYG_PTR, 1, { TYG_I8, 0, 0, 0 } },
    { "stone_puts_str", TYG_VOID, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_puts_i64", TYG_VOID, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_puts_f64", TYG_VOID, 1, { TYG_F64, 0, 0, 0 } },
    { "stone_puts_bool", TYG_VOID, 1, { TYG_I8, 0, 0, 0 } },
    { "stone_union_new", TYG_PTR, 2, { TYG_I32, TYG_PTR, 0, 0 } },
    { "stone_result_new", TYG_PTR, 2, { TYG_I32, TYG_I64, 0, 0 } },
    { "stone_result_tag", TYG_I32, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_result_payload", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_panic", TYG_VOID, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_array_new", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_array_empty_int", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_array_with_len", TYG_PTR, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_array_with_len_atomic", TYG_PTR, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_array_push", TYG_VOID, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_array_get", TYG_I64, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_array_get_fast", TYG_I64, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_array_get_unchecked", TYG_I64, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_array_set", TYG_VOID, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_array_set_fast", TYG_VOID, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_array_set_unchecked", TYG_VOID, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_array_len", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_array_len_fast", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_array_pop", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_array_clear", TYG_VOID, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_slice_new", TYG_PTR, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_slice_len", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_slice_get", TYG_I64, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_slice_set", TYG_VOID, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_hash_new", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_hash_has", TYG_I8, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_hash_get", TYG_I64, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_hash_delete", TYG_I8, 3, { TYG_PTR, TYG_I64, TYG_I64, 0 } },
    { "stone_hash_set", TYG_VOID, 4, { TYG_PTR, TYG_I64, TYG_I64, TYG_I64 } },
    { "stone_hash_len", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_hash_key_at", TYG_I64, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_hash_value_at", TYG_I64, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_hash_clear", TYG_VOID, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_proc_new", TYG_PTR, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_proc_fn", TYG_PTR, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_proc_env", TYG_PTR, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_spawn_raw", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_spawn_dirty_raw", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_spawn_dirty_named_raw", TYG_I64, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_process_spawn_named_raw", TYG_I64, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_process_spawn_link_raw", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_link_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_unlink_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_trap_exit_raw", TYG_I8, 1, { TYG_I8, 0, 0, 0 } },
    { "stone_process_exit_raw", TYG_I8, 2, { TYG_I64, TYG_PTR, 0, 0 } },
    { "stone_process_exit_self_raw", TYG_VOID, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_self", TYG_I64, 0, { 0, 0, 0, 0 } },
    { "stone_process_send_raw", TYG_I8, 2, { TYG_I64, TYG_PTR, 0, 0 } },
    { "stone_process_send_named_raw", TYG_I8, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_process_send_term_raw", TYG_I8, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_process_send_named_term_raw", TYG_I8, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_process_receive_term_raw", TYG_I64, 0, { 0, 0, 0, 0 } },
    { "stone_process_try_receive_term_raw", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_process_receive_term_timeout_raw", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_receive_term_if_raw", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_receive_term_if_timeout_raw", TYG_PTR, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_process_receive_raw", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_process_try_receive_raw", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_process_receive_timeout_raw", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_receive_if_raw", TYG_PTR, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_receive_if_timeout_raw", TYG_PTR, 2, { TYG_PTR, TYG_I64, 0, 0 } },
    { "stone_process_whereis_raw", TYG_PTR, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_sleep_raw", TYG_VOID, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_yield_raw", TYG_VOID, 0, { 0, 0, 0, 0 } },
    { "stone_process_alive_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_failed_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_monitor_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_demonitor_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_monitor_ref_raw", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_demonitor_ref_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_info_raw", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_register_factory_raw", TYG_I8, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_process_unregister_factory_raw", TYG_I8, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_spawn_factory_raw", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_put_raw", TYG_PTR, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_process_get_raw", TYG_PTR, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_erase_raw", TYG_PTR, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_process_erase_all_raw", TYG_VOID, 0, { 0, 0, 0, 0 } },
    { "stone_process_send_after_raw", TYG_I64, 3, { TYG_I64, TYG_I64, TYG_PTR, 0 } },
    { "stone_process_cancel_timer_raw", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_process_count_raw", TYG_I64, 0, { 0, 0, 0, 0 } },
    { "stone_process_tick", TYG_VOID, 0, { 0, 0, 0, 0 } },
    { "stone_ets_create", TYG_I64, 2, { TYG_PTR, TYG_PTR, 0, 0 } },
    { "stone_ets_find", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_ets_delete", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_ets_name", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_ets_kind", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_ets_insert", TYG_I8, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_ets_lookup_count", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_ets_lookup_at", TYG_I64, 3, { TYG_I64, TYG_I64, TYG_I64, 0 } },
    { "stone_ets_get", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_ets_member", TYG_I8, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_ets_count", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_ets_delete_key", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_ets_delete_term", TYG_I8, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_ets_delete_all", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_ets_all_count", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_ets_all_at", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_node_start", TYG_PTR, 3, { TYG_PTR, TYG_PTR, TYG_I64, 0 } },
    { "stone_node_connect", TYG_PTR, 3, { TYG_PTR, TYG_PTR, TYG_I64, 0 } },
    { "stone_node_send", TYG_I8, 3, { TYG_PTR, TYG_PTR, TYG_PTR, 0 } },
    { "stone_node_send_term", TYG_I8, 3, { TYG_PTR, TYG_PTR, TYG_I64, 0 } },
    { "stone_node_disconnect", TYG_I8, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_node_stop", TYG_I8, 0, { 0, 0, 0, 0 } },
    { "stone_node_local_name", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_try_begin", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_try_end", TYG_VOID, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_exc_raise", TYG_VOID, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_exc_take", TYG_PTR, 0, { 0, 0, 0, 0 } },
    { "stone_exc_reraise", TYG_VOID, 0, { 0, 0, 0, 0 } },
    { "stone_exc_pop", TYG_VOID, 0, { 0, 0, 0, 0 } },
    { "stone_pow_int", TYG_I64, 2, { TYG_I64, TYG_I64 } },
    { "stone_pow_f64", TYG_F64, 2, { TYG_F64, TYG_F64 } },
    { "stone_str_len", TYG_I64, 1, { TYG_PTR } },
    { "stone_sm_byte_at", TYG_I64, 2, { TYG_PTR, TYG_I64 } },
    { "stone_str_hash", TYG_I64, 1, { TYG_PTR } },
    { "stone_sm_substring", TYG_PTR, 3, { TYG_PTR, TYG_I64, TYG_I64 } },
    { "stone_sm_contains", TYG_I8, 2, { TYG_PTR, TYG_PTR } },
    { "stone_sm_starts_with", TYG_I8, 2, { TYG_PTR, TYG_PTR } },
    { "stone_sm_ends_with", TYG_I8, 2, { TYG_PTR, TYG_PTR } },
    { "stone_sm_index_of", TYG_I64, 2, { TYG_PTR, TYG_PTR } },
    { "stone_sm_strip", TYG_PTR, 1, { TYG_PTR } },
    { "stone_sm_blank", TYG_I8, 1, { TYG_PTR } },
    { "stone_sm_collapse_ws", TYG_PTR, 1, { TYG_PTR } },
    { "stone_sm_downcase", TYG_PTR, 1, { TYG_PTR } },
    { "stone_sm_to_i", TYG_I64, 1, { TYG_PTR } },
    { "stone_json_parse", TYG_PTR, 1, { TYG_PTR } },
    { "stone_json_stringify", TYG_PTR, 1, { TYG_I64 } },
    { "stone_json_kind", TYG_I64, 1, { TYG_I64 } },
    { "stone_json_is_null", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_is_bool", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_is_int", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_is_float", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_is_string", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_is_array", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_is_object", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_as_bool", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_as_int", TYG_I64, 1, { TYG_I64 } },
    { "stone_json_as_float", TYG_F64, 1, { TYG_I64 } },
    { "stone_json_as_string", TYG_PTR, 1, { TYG_I64 } },
    { "stone_json_array_len", TYG_I64, 1, { TYG_I64 } },
    { "stone_json_array_get", TYG_I64, 2, { TYG_I64, TYG_I64 } },
    { "stone_json_object_len", TYG_I64, 1, { TYG_I64 } },
    { "stone_json_object_key", TYG_PTR, 2, { TYG_I64, TYG_I64 } },
    { "stone_json_object_value", TYG_I64, 2, { TYG_I64, TYG_I64 } },
    { "stone_json_get", TYG_PTR, 2, { TYG_I64, TYG_PTR } },
    { "stone_json_lookup", TYG_I64, 2, { TYG_I64, TYG_PTR } },
    { "stone_json_field", TYG_I64, 2, { TYG_I64, TYG_PTR } },
    { "stone_json_marker", TYG_I64, 1, { TYG_I64 } },
    { "stone_json_get_str", TYG_PTR, 2, { TYG_I64, TYG_PTR } },
    { "stone_json_rb_jstr", TYG_PTR, 3, { TYG_I64, TYG_PTR, TYG_PTR } },
    { "stone_json_rb_to_s", TYG_PTR, 1, { TYG_I64 } },
    { "stone_json_get_int", TYG_I64, 3, { TYG_I64, TYG_PTR, TYG_I64 } },
    { "stone_json_get_bool", TYG_I8, 3, { TYG_I64, TYG_PTR, TYG_I8 } },
    { "stone_json_get_obj", TYG_I64, 2, { TYG_I64, TYG_PTR } },
    { "stone_json_get_arr", TYG_I64, 2, { TYG_I64, TYG_PTR } },
    { "stone_json_has", TYG_I8, 2, { TYG_I64, TYG_PTR } },
    { "stone_json_null", TYG_I64, 0, { 0 } },
    { "stone_json_truthy", TYG_I8, 1, { TYG_I64 } },
    { "stone_json_from_bool", TYG_I64, 1, { TYG_I8 } },
    { "stone_json_from_int", TYG_I64, 1, { TYG_I64 } },
    { "stone_json_from_float", TYG_I64, 1, { TYG_F64 } },
    { "stone_json_from_string", TYG_I64, 1, { TYG_PTR } },
    { "stone_json_array_new", TYG_I64, 0, { 0 } },
    { "stone_json_array_push", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_json_object_new", TYG_I64, 0, { 0 } },
    { "stone_json_object_new_capacity", TYG_I64, 1, { TYG_I64 } },
    { "stone_json_object_set", TYG_VOID, 3, { TYG_I64, TYG_PTR, TYG_I64 } },
    { "stone_json_object_append", TYG_VOID, 3, { TYG_I64, TYG_PTR, TYG_I64 } },
    { "stone_json_escape", TYG_PTR, 1, { TYG_PTR } },
    { "stone_json_merge", TYG_I64, 2, { TYG_I64, TYG_I64 } },
    { "stone_yaml_parse", TYG_PTR, 1, { TYG_PTR } },
    { "stone_yaml_stringify", TYG_PTR, 1, { TYG_I64 } },
    { "stone_term_atom", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_term_string", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_term_binary", TYG_I64, 1, { TYG_PTR, 0, 0, 0 } },
    { "stone_term_int", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_float", TYG_I64, 1, { TYG_F64, 0, 0, 0 } },
    { "stone_term_pid", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_tuple_new", TYG_I64, 0, { 0, 0, 0, 0 } },
    { "stone_term_list_new", TYG_I64, 0, { 0, 0, 0, 0 } },
    { "stone_term_map_new", TYG_I64, 0, { 0, 0, 0, 0 } },
    { "stone_term_tuple_add", TYG_I8, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_term_list_add", TYG_I8, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_term_map_put", TYG_I8, 3, { TYG_I64, TYG_I64, TYG_I64, 0 } },
    { "stone_term_is_atom", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_int", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_float", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_string", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_binary", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_pid", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_tuple", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_list", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_is_map", TYG_I8, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_as_atom", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_as_string", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_as_binary", TYG_PTR, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_as_int", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_as_float", TYG_F64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_as_pid", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_tuple_len", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_tuple_get", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_term_list_len", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_list_get", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_term_map_len", TYG_I64, 1, { TYG_I64, 0, 0, 0 } },
    { "stone_term_map_key", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_term_map_value", TYG_I64, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_term_map_get", TYG_PTR, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_term_equal", TYG_I8, 2, { TYG_I64, TYG_I64, 0, 0 } },
    { "stone_buf_new", TYG_I64, 0, { 0 } },
    { "stone_buf_reserve", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_buf_append", TYG_VOID, 2, { TYG_I64, TYG_PTR } },
    { "stone_buf_append_int", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_buf_append_byte", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_buf_append_escaped", TYG_VOID, 2, { TYG_I64, TYG_PTR } },
    { "stone_buf_append_attr", TYG_VOID, 3, { TYG_I64, TYG_PTR, TYG_PTR } },
    { "stone_buf_append_opts_attrs", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_buf_append_expr", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_buf_append_raw_expr", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_buf_to_string", TYG_PTR, 1, { TYG_I64 } },
    { "stone_buf_take_string", TYG_PTR, 1, { TYG_I64 } },
    { "stone_html_escape", TYG_PTR, 1, { TYG_PTR } },
    { "stone_url_decode", TYG_PTR, 1, { TYG_PTR } },
    { "stone_url_encode", TYG_PTR, 1, { TYG_PTR } },
    { "stone_url_query_get", TYG_PTR, 2, { TYG_PTR, TYG_PTR } },
    { "stone_crypto_sha256_hex", TYG_PTR, 1, { TYG_PTR } },
    { "stone_crypto_hmac_sha256_hex", TYG_PTR, 2, { TYG_PTR, TYG_PTR } },
    { "stone_crypto_hmac_sha1_hex", TYG_PTR, 2, { TYG_PTR, TYG_PTR } },
    { "stone_crypto_pbkdf2_hmac_sha1", TYG_PTR, 4, { TYG_PTR, TYG_PTR, TYG_I64, TYG_I64 } },
    { "stone_crypto_pbkdf2_hmac_sha256", TYG_PTR, 4, { TYG_PTR, TYG_PTR, TYG_I64, TYG_I64 } },
    { "stone_base64_encode", TYG_PTR, 1, { TYG_PTR } },
    { "stone_base64_decode", TYG_PTR, 1, { TYG_PTR } },
    { "stone_env_get", TYG_PTR, 1, { TYG_PTR } },
    { "stone_env_set", TYG_VOID, 2, { TYG_PTR, TYG_PTR } },
    { "stone_env_int", TYG_I64, 2, { TYG_PTR, TYG_I64 } },
    { "stone_env_args", TYG_PTR, 0, { 0 } },
    { "stone_app_configure", TYG_VOID, 2, { TYG_I64, TYG_PTR } },
    { "stone_app_db", TYG_I64, 0, { 0 } },
    { "stone_app_root", TYG_PTR, 0, { 0 } },
    { "stone_web_set_application", TYG_VOID, 1, { TYG_PTR } },
    { "stone_web_application", TYG_PTR, 0, { 0 } },
    { "stone_cache_get", TYG_PTR, 1, { TYG_PTR } },
    { "stone_cache_set", TYG_VOID, 2, { TYG_PTR, TYG_PTR } },
    { "stone_cache_clear", TYG_VOID, 0, { 0 } },
    { "stone_cache_clear_prefix", TYG_VOID, 1, { TYG_PTR } },
    { "stone_handle_cache_get", TYG_I64, 1, { TYG_PTR } },
    { "stone_handle_cache_set", TYG_VOID, 2, { TYG_PTR, TYG_I64 } },
    { "stone_gzip_compress", TYG_PTR, 1, { TYG_PTR } },
    { "stone_crc32", TYG_I64, 1, { TYG_PTR } },
    { "stone_content_hash", TYG_I64, 1, { TYG_PTR } },
    { "stone_spec_begin_group", TYG_VOID, 1, { TYG_PTR } },
    { "stone_spec_end_group", TYG_VOID, 0, { 0 } },
    { "stone_spec_add_example", TYG_VOID, 2, { TYG_PTR, TYG_PTR } },
    { "stone_spec_before_each", TYG_VOID, 1, { TYG_PTR } },
    { "stone_spec_after_each", TYG_VOID, 1, { TYG_PTR } },
    { "stone_spec_before_all", TYG_VOID, 1, { TYG_PTR } },
    { "stone_spec_after_all", TYG_VOID, 1, { TYG_PTR } },
    { "stone_spec_fail", TYG_VOID, 1, { TYG_PTR } },
    { "stone_spec_pending", TYG_VOID, 1, { TYG_PTR } },
    { "stone_bcrypt_verify", TYG_I8, 2, { TYG_PTR, TYG_PTR } },
    { "stone_bcrypt_hash", TYG_PTR, 1, { TYG_PTR } },
    { "stone_session_create", TYG_PTR, 2, { TYG_I64, TYG_I64 } },
    { "stone_session_user", TYG_I64, 1, { TYG_PTR } },
    { "stone_session_destroy", TYG_VOID, 1, { TYG_PTR } },
    { "stone_fs_write", TYG_PTR, 2, { TYG_PTR, TYG_PTR } },
    { "stone_fs_read", TYG_PTR, 1, { TYG_PTR } },
    { "stone_fs_remove", TYG_PTR, 1, { TYG_PTR } },
    { "stone_fs_mkdirs", TYG_PTR, 1, { TYG_PTR } },
    { "stone_fs_run", TYG_I8, 1, { TYG_PTR } },
    { "stone_fs_capture", TYG_PTR, 1, { TYG_PTR } },
    { "stone_fs_exists", TYG_I8, 1, { TYG_PTR } },
    { "stone_fs_copy", TYG_I8, 2, { TYG_PTR, TYG_PTR } },
    { "stone_fs_list", TYG_PTR, 1, { TYG_PTR } },
    { "stone_fs_size", TYG_I64, 1, { TYG_PTR } },
    { "stone_image_generate", TYG_PTR, 6, { TYG_PTR, TYG_PTR, TYG_PTR, TYG_PTR, TYG_PTR, TYG_PTR } },
    { "stone_image_process", TYG_PTR, 3, { TYG_PTR, TYG_PTR, TYG_PTR } },
    { "stone_sqlite_open", TYG_PTR, 1, { TYG_PTR } },
    { "stone_sqlite_close", TYG_VOID, 1, { TYG_I64 } },
    { "stone_sqlite_exec", TYG_PTR, 2, { TYG_I64, TYG_PTR } },
    { "stone_sqlite_query", TYG_PTR, 2, { TYG_I64, TYG_PTR } },
    { "stone_sqlite_rows", TYG_I64, 1, { TYG_I64 } },
    { "stone_sqlite_cols", TYG_I64, 1, { TYG_I64 } },
    { "stone_sqlite_get", TYG_PTR, 3, { TYG_I64, TYG_I64, TYG_I64 } },
    { "stone_sqlite_get_int", TYG_I64, 3, { TYG_I64, TYG_I64, TYG_I64 } },
    { "stone_sqlite_is_null", TYG_I8, 3, { TYG_I64, TYG_I64, TYG_I64 } },
    { "stone_sqlite_free_result", TYG_VOID, 1, { TYG_I64 } },
    { "stone_sqlite_quote", TYG_PTR, 1, { TYG_PTR } },
    { "stone_redis_connect", TYG_PTR, 2, { TYG_PTR, TYG_I64 } },
    { "stone_redis_close", TYG_VOID, 1, { TYG_I64 } },
    { "stone_redis_cmd", TYG_PTR, 2, { TYG_I64, TYG_PTR } },
    { "stone_redis_get", TYG_PTR, 2, { TYG_I64, TYG_PTR } },
    { "stone_redis_set", TYG_PTR, 3, { TYG_I64, TYG_PTR, TYG_PTR } },
    { "stone_redis_del", TYG_PTR, 2, { TYG_I64, TYG_PTR } },
    { "stone_http_server_with_handler", TYG_I64, 1, { TYG_PTR } },
    { "stone_http_bind_tcp", TYG_PTR, 2, { TYG_I64, TYG_I64 } },
    { "stone_http_run", TYG_VOID, 2, { TYG_I64, TYG_I64 } },
    { "stone_http_close", TYG_VOID, 1, { TYG_I64 } },
    { "stone_http_serve_static", TYG_I8, 3, { TYG_PTR, TYG_PTR, TYG_PTR } },
    { "stone_http_stream_start", TYG_I8, 4, { TYG_PTR, TYG_PTR, TYG_PTR, TYG_PTR } },
    { "stone_http_websocket_start", TYG_I8, 2, { TYG_PTR, TYG_PTR } },
    { "stone_http_stream_write", TYG_I8, 2, { TYG_I64, TYG_PTR } },
    { "stone_http_stream_close", TYG_I8, 1, { TYG_I64 } },
    { "stone_http_stream_closed", TYG_I8, 1, { TYG_I64 } },
    { "stone_http_ws_send_text", TYG_I8, 2, { TYG_I64, TYG_PTR } },
    { "stone_http_ws_send_binary", TYG_I8, 2, { TYG_I64, TYG_PTR } },
    { "stone_http_ws_recv", TYG_PTR, 1, { TYG_I64 } },
    { "stone_http_ws_close", TYG_I8, 3, { TYG_I64, TYG_I64, TYG_PTR } },
    { "stone_http_enable_http2", TYG_VOID, 2, { TYG_I64, TYG_I8 } },
    { "stone_http_enable_page_cache", TYG_VOID, 2, { TYG_I64, TYG_PTR } },
    { "stone_http_fast_cache_key", TYG_PTR, 1, { TYG_PTR } },
    { "stone_now_ms", TYG_I64, 0, { 0 } },
    { "stone_time_year_str", TYG_PTR, 0, { 0 } },
    { "stone_sleep_ms", TYG_VOID, 1, { TYG_I64 } },
    { "stone_crypto_sha1_hex", TYG_PTR, 1, { TYG_PTR } },
    { "stone_crypto_random_hex", TYG_PTR, 1, { TYG_I64 } },
    { "stone_crypto_aes_encrypt", TYG_PTR, 3, { TYG_PTR, TYG_PTR, TYG_PTR } },
    { "stone_crypto_aes_decrypt", TYG_PTR, 3, { TYG_PTR, TYG_PTR, TYG_PTR } },
};

typedef struct StdFunctionDef {
    const char *name;
    const char *c_name;
    const char *ret_type;
    int nparams;
    const char *param_types[6];
} StdFunctionDef;

static const StdFunctionDef STD_FUNCTIONS[] = {
    { "Std::Json.parse", "stone_json_parse", "Result(Int,String)", 1, { "String" } },
    { "Std::Json.stringify", "stone_json_stringify", "String", 1, { "Int" } },
    { "Std::Json.kind", "stone_json_kind", "Int", 1, { "Int" } },
    { "Std::Json.is_null", "stone_json_is_null", "Bool", 1, { "Int" } },
    { "Std::Json.is_bool", "stone_json_is_bool", "Bool", 1, { "Int" } },
    { "Std::Json.is_int", "stone_json_is_int", "Bool", 1, { "Int" } },
    { "Std::Json.is_float", "stone_json_is_float", "Bool", 1, { "Int" } },
    { "Std::Json.is_string", "stone_json_is_string", "Bool", 1, { "Int" } },
    { "Std::Json.is_array", "stone_json_is_array", "Bool", 1, { "Int" } },
    { "Std::Json.is_object", "stone_json_is_object", "Bool", 1, { "Int" } },
    { "Std::Json.as_bool", "stone_json_as_bool", "Bool", 1, { "Int" } },
    { "Std::Json.as_int", "stone_json_as_int", "Int", 1, { "Int" } },
    { "Std::Json.as_float", "stone_json_as_float", "Float", 1, { "Int" } },
    { "Std::Json.as_string", "stone_json_as_string", "String", 1, { "Int" } },
    { "Std::Json.array_len", "stone_json_array_len", "Int", 1, { "Int" } },
    { "Std::Json.array_get", "stone_json_array_get", "Int", 2, { "Int", "Int" } },
    { "Std::Json.object_len", "stone_json_object_len", "Int", 1, { "Int" } },
    { "Std::Json.object_key", "stone_json_object_key", "String", 2, { "Int", "Int" } },
    { "Std::Json.object_value", "stone_json_object_value", "Int", 2, { "Int", "Int" } },
    { "Std::Json.get", "stone_json_get", "Option(Int)", 2, { "Int", "String" } },
    { "Std::Json.lookup", "stone_json_lookup", "Int", 2, { "Int", "String" } },
    { "Std::Json.lookup", "stone_json_lookup", "Int", 2, { "Int", "String" } },
    { "Std::Json.field", "stone_json_field", "Int", 2, { "Int", "String" } },
    { "Std::Array.empty_int", "stone_array_empty_int", "Array(Int)", 0, { 0 } },
    { "Std::Json.marker", "stone_json_marker", "Int", 1, { "Int" } },
    { "Std::Json.get_str", "stone_json_get_str", "String", 2, { "Int", "String" } },
    { "Std::Json.rb_jstr", "stone_json_rb_jstr", "String", 3, { "Int", "String", "String" } },
    { "Std::Json.rb_to_s", "stone_json_rb_to_s", "String", 1, { "Int" } },
    { "Std::Json.get_int", "stone_json_get_int", "Int", 3, { "Int", "String", "Int" } },
    { "Std::Json.get_bool", "stone_json_get_bool", "Bool", 3, { "Int", "String", "Bool" } },
    { "Std::Json.get_obj", "stone_json_get_obj", "Int", 2, { "Int", "String" } },
    { "Std::Json.get_arr", "stone_json_get_arr", "Int", 2, { "Int", "String" } },
    { "Std::Json.has", "stone_json_has", "Bool", 2, { "Int", "String" } },
    { "Std::Json.null", "stone_json_null", "Int", 0, { 0 } },
    { "Std::Json.truthy", "stone_json_truthy", "Bool", 1, { "Int" } },
    { "Std::Json.from_bool", "stone_json_from_bool", "Int", 1, { "Bool" } },
    { "Std::Json.from_int", "stone_json_from_int", "Int", 1, { "Int" } },
    { "Std::Json.from_float", "stone_json_from_float", "Int", 1, { "Float" } },
    { "Std::Json.from_string", "stone_json_from_string", "Int", 1, { "String" } },
    { "Std::Json.array_new", "stone_json_array_new", "Int", 0, { 0 } },
    { "Std::Json.array_push", "stone_json_array_push", "Void", 2, { "Int", "Int" } },
    { "Std::Json.object_new", "stone_json_object_new", "Int", 0, { 0 } },
    { "Std::Json.object_new_capacity", "stone_json_object_new_capacity", "Int", 1, { "Int" } },
    { "Std::Json.object_set", "stone_json_object_set", "Void", 3, { "Int", "String", "Int" } },
    { "Std::Json.object_append", "stone_json_object_append", "Void", 3, { "Int", "String", "Int" } },
    { "Std::Json.escape", "stone_json_escape", "String", 1, { "String" } },
    { "Std::Json.merge", "stone_json_merge", "Int", 2, { "Int", "Int" } },
    { "Std::Yaml.parse", "stone_yaml_parse", "Result(Int,String)", 1, { "String" } },
    { "Std::Yaml.load", "stone_yaml_parse", "Result(Int,String)", 1, { "String" } },
    { "Std::Yaml.stringify", "stone_yaml_stringify", "String", 1, { "Int" } },
    { "Std::Yaml.dump", "stone_yaml_stringify", "String", 1, { "Int" } },
    { "Std::Yaml.kind", "stone_json_kind", "Int", 1, { "Int" } },
    { "Std::Yaml.is_null", "stone_json_is_null", "Bool", 1, { "Int" } },
    { "Std::Yaml.is_bool", "stone_json_is_bool", "Bool", 1, { "Int" } },
    { "Std::Yaml.is_int", "stone_json_is_int", "Bool", 1, { "Int" } },
    { "Std::Yaml.is_float", "stone_json_is_float", "Bool", 1, { "Int" } },
    { "Std::Yaml.is_string", "stone_json_is_string", "Bool", 1, { "Int" } },
    { "Std::Yaml.is_array", "stone_json_is_array", "Bool", 1, { "Int" } },
    { "Std::Yaml.is_object", "stone_json_is_object", "Bool", 1, { "Int" } },
    { "Std::Yaml.as_bool", "stone_json_as_bool", "Bool", 1, { "Int" } },
    { "Std::Yaml.as_int", "stone_json_as_int", "Int", 1, { "Int" } },
    { "Std::Yaml.as_float", "stone_json_as_float", "Float", 1, { "Int" } },
    { "Std::Yaml.as_string", "stone_json_as_string", "String", 1, { "Int" } },
    { "Std::Yaml.array_len", "stone_json_array_len", "Int", 1, { "Int" } },
    { "Std::Yaml.array_get", "stone_json_array_get", "Int", 2, { "Int", "Int" } },
    { "Std::Yaml.object_len", "stone_json_object_len", "Int", 1, { "Int" } },
    { "Std::Yaml.object_key", "stone_json_object_key", "String", 2, { "Int", "Int" } },
    { "Std::Yaml.object_value", "stone_json_object_value", "Int", 2, { "Int", "Int" } },
    { "Std::Yaml.get", "stone_json_get", "Option(Int)", 2, { "Int", "String" } },
    { "Std::Yaml.lookup", "stone_json_lookup", "Int", 2, { "Int", "String" } },
    { "Std::Yaml.field", "stone_json_field", "Int", 2, { "Int", "String" } },
    { "Std::Yaml.get_str", "stone_json_get_str", "String", 2, { "Int", "String" } },
    { "Std::Yaml.get_int", "stone_json_get_int", "Int", 3, { "Int", "String", "Int" } },
    { "Std::Yaml.get_bool", "stone_json_get_bool", "Bool", 3, { "Int", "String", "Bool" } },
    { "Std::Yaml.get_obj", "stone_json_get_obj", "Int", 2, { "Int", "String" } },
    { "Std::Yaml.get_arr", "stone_json_get_arr", "Int", 2, { "Int", "String" } },
    { "Std::Yaml.has", "stone_json_has", "Bool", 2, { "Int", "String" } },
    { "Std::Yaml.null", "stone_json_null", "Int", 0, { 0 } },
    { "Std::Yaml.truthy", "stone_json_truthy", "Bool", 1, { "Int" } },
    { "Std::Yaml.from_bool", "stone_json_from_bool", "Int", 1, { "Bool" } },
    { "Std::Yaml.from_int", "stone_json_from_int", "Int", 1, { "Int" } },
    { "Std::Yaml.from_float", "stone_json_from_float", "Int", 1, { "Float" } },
    { "Std::Yaml.from_string", "stone_json_from_string", "Int", 1, { "String" } },
    { "Std::Yaml.array_new", "stone_json_array_new", "Int", 0, { 0 } },
    { "Std::Yaml.array_push", "stone_json_array_push", "Void", 2, { "Int", "Int" } },
    { "Std::Yaml.object_new", "stone_json_object_new", "Int", 0, { 0 } },
    { "Std::Yaml.object_new_capacity", "stone_json_object_new_capacity", "Int", 1, { "Int" } },
    { "Std::Yaml.object_set", "stone_json_object_set", "Void", 3, { "Int", "String", "Int" } },
    { "Std::Yaml.object_append", "stone_json_object_append", "Void", 3, { "Int", "String", "Int" } },
    { "Std::Yaml.merge", "stone_json_merge", "Int", 2, { "Int", "Int" } },
    { "Std::Sqlite.open", "stone_sqlite_open", "Result(Int,String)", 1, { "String" } },
    { "Std::Sqlite.close", "stone_sqlite_close", "Void", 1, { "Int" } },
    { "Std::Sqlite.exec", "stone_sqlite_exec", "Result(Int,String)", 2, { "Int", "String" } },
    { "Std::Sqlite.query", "stone_sqlite_query", "Result(Int,String)", 2, { "Int", "String" } },
    { "Std::Sqlite.rows", "stone_sqlite_rows", "Int", 1, { "Int" } },
    { "Std::Sqlite.cols", "stone_sqlite_cols", "Int", 1, { "Int" } },
    { "Std::Sqlite.get", "stone_sqlite_get", "String", 3, { "Int", "Int", "Int" } },
    { "Std::Sqlite.get_int", "stone_sqlite_get_int", "Int", 3, { "Int", "Int", "Int" } },
    { "Std::Sqlite.is_null", "stone_sqlite_is_null", "Bool", 3, { "Int", "Int", "Int" } },
    { "Std::Sqlite.free_result", "stone_sqlite_free_result", "Void", 1, { "Int" } },
    { "Std::Sqlite.quote", "stone_sqlite_quote", "String", 1, { "String" } },
    { "Std::Redis.connect", "stone_redis_connect", "Result(Int,String)", 2, { "String", "Int" } },
    { "Std::Redis.close", "stone_redis_close", "Void", 1, { "Int" } },
    { "Std::Redis.cmd", "stone_redis_cmd", "Result(String,String)", 2, { "Int", "String" } },
    { "Std::Redis.get", "stone_redis_get", "Result(String,String)", 2, { "Int", "String" } },
    { "Std::Redis.set", "stone_redis_set", "Result(String,String)", 3, { "Int", "String", "String" } },
    { "Std::Redis.del", "stone_redis_del", "Result(Int,String)", 2, { "Int", "String" } },
    { "Std::Http.bind_tcp", "stone_http_bind_tcp", "String", 2, { "Int", "Int" } },
    { "Std::Http.run", "stone_http_run", "Void", 2, { "Int", "Int" } },
    { "Std::Http.close", "stone_http_close", "Void", 1, { "Int" } },
    { "Std::Http.serve_static", "stone_http_serve_static", "Bool", 3, { "Std::Http::Context", "String", "String" } },
    { "Std::Http.stream_start", "stone_http_stream_start", "Bool", 4, { "Std::Http::Context", "Proc(Int, Void)", "String", "String" } },
    { "Std::Http.websocket_start", "stone_http_websocket_start", "Bool", 2, { "Std::Http::Context", "Proc(Int, Void)" } },
    { "Std::Http.stream_write", "stone_http_stream_write", "Bool", 2, { "Int", "String" } },
    { "Std::Http.stream_close", "stone_http_stream_close", "Bool", 1, { "Int" } },
    { "Std::Http.stream_closed", "stone_http_stream_closed", "Bool", 1, { "Int" } },
    { "Std::Http.ws_send_text", "stone_http_ws_send_text", "Bool", 2, { "Int", "String" } },
    { "Std::Http.ws_send_binary", "stone_http_ws_send_binary", "Bool", 2, { "Int", "String" } },
    { "Std::Http.ws_recv", "stone_http_ws_recv", "String", 1, { "Int" } },
    { "Std::Http.ws_close", "stone_http_ws_close", "Bool", 3, { "Int", "Int", "String" } },
    { "Std::Http.enable_http2", "stone_http_enable_http2", "Void", 2, { "Int", "Bool" } },
    { "Std::Http.enable_page_cache", "stone_http_enable_page_cache", "Void", 2, { "Int", "String" } },
    { "Std::Http.fast_cache_key", "stone_http_fast_cache_key", "String", 1, { "Std::Http::Context" } },
    { "Std::Term.atom_new_raw", "stone_term_atom", "Int", 1, { "String" } },
    { "Std::Term.string_new_raw", "stone_term_string", "Int", 1, { "String" } },
    { "Std::Term.binary_new_raw", "stone_term_binary", "Int", 1, { "String" } },
    { "Std::Term.int_new_raw", "stone_term_int", "Int", 1, { "Int" } },
    { "Std::Term.float_new_raw", "stone_term_float", "Int", 1, { "Float" } },
    { "Std::Term.pid_new_raw", "stone_term_pid", "Int", 1, { "Int" } },
    { "Std::Term.tuple_new_raw", "stone_term_tuple_new", "Int", 0, { 0 } },
    { "Std::Term.list_new_raw", "stone_term_list_new", "Int", 0, { 0 } },
    { "Std::Term.map_new_raw", "stone_term_map_new", "Int", 0, { 0 } },
    { "Std::Term.tuple_add_raw", "stone_term_tuple_add", "Bool", 2, { "Int", "Int" } },
    { "Std::Term.list_add_raw", "stone_term_list_add", "Bool", 2, { "Int", "Int" } },
    { "Std::Term.map_put_raw", "stone_term_map_put", "Bool", 3, { "Int", "Int", "Int" } },
    { "Std::Term.is_atom_raw", "stone_term_is_atom", "Bool", 1, { "Int" } },
    { "Std::Term.is_int_raw", "stone_term_is_int", "Bool", 1, { "Int" } },
    { "Std::Term.is_float_raw", "stone_term_is_float", "Bool", 1, { "Int" } },
    { "Std::Term.is_string_raw", "stone_term_is_string", "Bool", 1, { "Int" } },
    { "Std::Term.is_binary_raw", "stone_term_is_binary", "Bool", 1, { "Int" } },
    { "Std::Term.is_pid_raw", "stone_term_is_pid", "Bool", 1, { "Int" } },
    { "Std::Term.is_tuple_raw", "stone_term_is_tuple", "Bool", 1, { "Int" } },
    { "Std::Term.is_list_raw", "stone_term_is_list", "Bool", 1, { "Int" } },
    { "Std::Term.is_map_raw", "stone_term_is_map", "Bool", 1, { "Int" } },
    { "Std::Term.atom_value_raw", "stone_term_as_atom", "String", 1, { "Int" } },
    { "Std::Term.string_value_raw", "stone_term_as_string", "String", 1, { "Int" } },
    { "Std::Term.binary_value_raw", "stone_term_as_binary", "String", 1, { "Int" } },
    { "Std::Term.int_value_raw", "stone_term_as_int", "Int", 1, { "Int" } },
    { "Std::Term.float_value_raw", "stone_term_as_float", "Float", 1, { "Int" } },
    { "Std::Term.pid_value_raw", "stone_term_as_pid", "Int", 1, { "Int" } },
    { "Std::Term.tuple_len_raw", "stone_term_tuple_len", "Int", 1, { "Int" } },
    { "Std::Term.tuple_get_raw", "stone_term_tuple_get", "Int", 2, { "Int", "Int" } },
    { "Std::Term.list_len_raw", "stone_term_list_len", "Int", 1, { "Int" } },
    { "Std::Term.list_get_raw", "stone_term_list_get", "Int", 2, { "Int", "Int" } },
    { "Std::Term.map_len_raw", "stone_term_map_len", "Int", 1, { "Int" } },
    { "Std::Term.map_key_raw", "stone_term_map_key", "Int", 2, { "Int", "Int" } },
    { "Std::Term.map_value_raw", "stone_term_map_value", "Int", 2, { "Int", "Int" } },
    { "Std::Term.map_get_raw", "stone_term_map_get", "Option(Int)", 2, { "Int", "Int" } },
    { "Std::Term.equal_raw", "stone_term_equal", "Bool", 2, { "Int", "Int" } },
    { "Std::Process.spawn_raw", "stone_process_spawn_raw", "Int", 1, { "Proc(Void)" } },
    { "Std::Process.spawn_dirty_raw", "stone_process_spawn_dirty_raw", "Int", 1, { "Proc(Void)" } },
    { "Std::Process.spawn_dirty_named_raw", "stone_process_spawn_dirty_named_raw", "Int", 2, { "String", "Proc(Void)" } },
    { "Std::Process.spawn_named_raw", "stone_process_spawn_named_raw", "Int", 2, { "String", "Proc(Void)" } },
    { "Std::Process.spawn_link_raw", "stone_process_spawn_link_raw", "Int", 1, { "Proc(Void)" } },
    { "Std::Process.link_raw", "stone_process_link_raw", "Bool", 1, { "Int" } },
    { "Std::Process.unlink_raw", "stone_process_unlink_raw", "Bool", 1, { "Int" } },
    { "Std::Process.trap_exit_raw", "stone_process_trap_exit_raw", "Bool", 1, { "Bool" } },
    { "Std::Process.exit_raw", "stone_process_exit_raw", "Bool", 2, { "Int", "String" } },
    { "Std::Process.exit_self_raw", "stone_process_exit_self_raw", "Void", 1, { "String" } },
    { "Std::Process.current_raw", "stone_process_self", "Int", 0, { 0 } },
    { "Std::Process.send_raw", "stone_process_send_raw", "Bool", 2, { "Int", "String" } },
    { "Std::Process.send_named_raw", "stone_process_send_named_raw", "Bool", 2, { "String", "String" } },
    { "Std::Process.send_term_raw", "stone_process_send_term_raw", "Bool", 2, { "Int", "Int" } },
    { "Std::Process.send_named_term_raw", "stone_process_send_named_term_raw", "Bool", 2, { "String", "Int" } },
    { "Std::Process.receive_term_raw", "stone_process_receive_term_raw", "Int", 0, { 0 } },
    { "Std::Process.try_receive_term_raw", "stone_process_try_receive_term_raw", "Option(Int)", 0, { 0 } },
    { "Std::Process.receive_term_timeout_raw", "stone_process_receive_term_timeout_raw", "Option(Int)", 1, { "Int" } },
    { "Std::Process.receive_term_if_raw", "stone_process_receive_term_if_raw", "Int", 1, { "Proc(Int,Bool)" } },
    { "Std::Process.receive_term_if_timeout_raw", "stone_process_receive_term_if_timeout_raw", "Option(Int)", 2, { "Proc(Int,Bool)", "Int" } },
    { "Std::Process.receive_raw", "stone_process_receive_raw", "String", 0, { 0 } },
    { "Std::Process.try_receive_raw", "stone_process_try_receive_raw", "Option(String)", 0, { 0 } },
    { "Std::Process.receive_timeout_raw", "stone_process_receive_timeout_raw", "Option(String)", 1, { "Int" } },
    { "Std::Process.receive_if_raw", "stone_process_receive_if_raw", "String", 1, { "Proc(String,Bool)" } },
    { "Std::Process.receive_if_timeout_raw", "stone_process_receive_if_timeout_raw", "Option(String)", 2, { "Proc(String,Bool)", "Int" } },
    { "Std::Process.whereis_raw", "stone_process_whereis_raw", "Option(Int)", 1, { "String" } },
    { "Std::Process.sleep_raw", "stone_process_sleep_raw", "Void", 1, { "Int" } },
    { "Std::Process.yield_raw", "stone_process_yield_raw", "Void", 0, { 0 } },
    { "Std::Process.alive_raw", "stone_process_alive_raw", "Bool", 1, { "Int" } },
    { "Std::Process.failed_raw", "stone_process_failed_raw", "Bool", 1, { "Int" } },
    { "Std::Process.monitor_raw", "stone_process_monitor_raw", "Bool", 1, { "Int" } },
    { "Std::Process.demonitor_raw", "stone_process_demonitor_raw", "Bool", 1, { "Int" } },
    { "Std::Process.monitor_ref_raw", "stone_process_monitor_ref_raw", "Int", 1, { "Int" } },
    { "Std::Process.demonitor_ref_raw", "stone_process_demonitor_ref_raw", "Bool", 1, { "Int" } },
    { "Std::Process.info_raw", "stone_process_info_raw", "Int", 1, { "Int" } },
    { "Std::Supervisor.register_factory_raw", "stone_process_register_factory_raw", "Bool", 2, { "String", "Proc(Void)" } },
    { "Std::Supervisor.unregister_factory_raw", "stone_process_unregister_factory_raw", "Bool", 1, { "String" } },
    { "Std::Supervisor.spawn_registered_raw", "stone_process_spawn_factory_raw", "Int", 1, { "String" } },
    { "Std::Process.put_raw", "stone_process_put_raw", "Option(String)", 2, { "String", "String" } },
    { "Std::Process.get_raw", "stone_process_get_raw", "Option(String)", 1, { "String" } },
    { "Std::Process.erase_raw", "stone_process_erase_raw", "Option(String)", 1, { "String" } },
    { "Std::Process.erase_all_raw", "stone_process_erase_all_raw", "Void", 0, { 0 } },
    { "Std::Process.send_after_raw", "stone_process_send_after_raw", "Int", 3, { "Int", "Int", "String" } },
    { "Std::Process.cancel_timer_raw", "stone_process_cancel_timer_raw", "Bool", 1, { "Int" } },
    { "Std::Process.count_raw", "stone_process_count_raw", "Int", 0, { 0 } },
    { "Std::Ets::Table.create_raw", "stone_ets_create", "Int", 2, { "String", "String" } },
    { "Std::Ets::Table.find_raw", "stone_ets_find", "Int", 1, { "String" } },
    { "Std::Ets::Table.delete_raw", "stone_ets_delete", "Bool", 1, { "Int" } },
    { "Std::Ets::Table.name_raw", "stone_ets_name", "String", 1, { "Int" } },
    { "Std::Ets::Table.kind_raw", "stone_ets_kind", "String", 1, { "Int" } },
    { "Std::Ets::Table.insert_raw", "stone_ets_insert", "Bool", 2, { "Int", "Int" } },
    { "Std::Ets::Table.lookup_count_raw", "stone_ets_lookup_count", "Int", 2, { "Int", "Int" } },
    { "Std::Ets::Table.lookup_at_raw", "stone_ets_lookup_at", "Int", 3, { "Int", "Int", "Int" } },
    { "Std::Ets::Table.get_raw", "stone_ets_get", "Int", 2, { "Int", "Int" } },
    { "Std::Ets::Table.member_raw", "stone_ets_member", "Bool", 2, { "Int", "Int" } },
    { "Std::Ets::Table.count_raw", "stone_ets_count", "Int", 1, { "Int" } },
    { "Std::Ets::Table.delete_key_raw", "stone_ets_delete_key", "Int", 2, { "Int", "Int" } },
    { "Std::Ets::Table.delete_term_raw", "stone_ets_delete_term", "Bool", 2, { "Int", "Int" } },
    { "Std::Ets::Table.delete_all_raw", "stone_ets_delete_all", "Int", 1, { "Int" } },
    { "Std::Ets::Table.all_count_raw", "stone_ets_all_count", "Int", 1, { "Int" } },
    { "Std::Ets::Table.all_at_raw", "stone_ets_all_at", "Int", 2, { "Int", "Int" } },
    { "Std::Node.start_raw", "stone_node_start", "Result(Int,String)", 3, { "String", "String", "Int" } },
    { "Std::Node.connect_raw", "stone_node_connect", "Result(Int,String)", 3, { "String", "String", "Int" } },
    { "Std::Node.send_raw", "stone_node_send", "Bool", 3, { "String", "String", "String" } },
    { "Std::Node.send_term_raw", "stone_node_send_term", "Bool", 3, { "String", "String", "Int" } },
    { "Std::Node.disconnect_raw", "stone_node_disconnect", "Bool", 1, { "String" } },
    { "Std::Node.stop_raw", "stone_node_stop", "Bool", 0, { 0 } },
    { "Std::Node.local_name_raw", "stone_node_local_name", "String", 0, { 0 } },
    { "Std::Time.now_ms", "stone_now_ms", "Int", 0, { 0 } },
    { "Std::Time.year", "stone_time_year_str", "String", 0, { 0 } },
    { "Std::Time.sleep_ms", "stone_sleep_ms", "Void", 1, { "Int" } },
    { "Std::Crypto.sha1_hex", "stone_crypto_sha1_hex", "String", 1, { "String" } },
    { "Std::Crypto.random_hex", "stone_crypto_random_hex", "String", 1, { "Int" } },
    { "Std::Crypto.aes_encrypt", "stone_crypto_aes_encrypt", "String", 3, { "String", "String", "String" } },
    { "Std::Crypto.aes_decrypt", "stone_crypto_aes_decrypt", "String", 3, { "String", "String", "String" } },
    { "Std::Compression.gzip", "stone_gzip_compress", "String", 1, { "String" } },
    { "Std::Compression.crc32", "stone_crc32", "Int", 1, { "String" } },
    { "Std::Compression.content_hash", "stone_content_hash", "Int", 1, { "String" } },
    { "Std::SpecRunner.begin_group", "stone_spec_begin_group", "Void", 1, { "String" } },
    { "Std::SpecRunner.end_group", "stone_spec_end_group", "Void", 0, { 0 } },
    { "Std::SpecRunner.add_example", "stone_spec_add_example", "Void", 2, { "String", "Proc(Void)" } },
    { "Std::SpecRunner.before_each", "stone_spec_before_each", "Void", 1, { "Proc(Void)" } },
    { "Std::SpecRunner.after_each", "stone_spec_after_each", "Void", 1, { "Proc(Void)" } },
    { "Std::SpecRunner.before_all", "stone_spec_before_all", "Void", 1, { "Proc(Void)" } },
    { "Std::SpecRunner.after_all", "stone_spec_after_all", "Void", 1, { "Proc(Void)" } },
    { "Std::SpecRunner.fail", "stone_spec_fail", "Void", 1, { "String" } },
    { "Std::SpecRunner.pending", "stone_spec_pending", "Void", 1, { "String" } },
    { "Std::Buf.new", "stone_buf_new", "Int", 0, { 0 } },
    { "Std::Buf.reserve", "stone_buf_reserve", "Void", 2, { "Int", "Int" } },
    { "Std::Buf.append", "stone_buf_append", "Void", 2, { "Int", "String" } },
    { "Std::Buf.append_int", "stone_buf_append_int", "Void", 2, { "Int", "Int" } },
    { "Std::Buf.append_byte", "stone_buf_append_byte", "Void", 2, { "Int", "Int" } },
    { "Std::Buf.append_escaped", "stone_buf_append_escaped", "Void", 2, { "Int", "String" } },
    { "Std::Buf.append_attr", "stone_buf_append_attr", "Void", 3, { "Int", "String", "String" } },
    { "Std::Buf.append_opts_attrs", "stone_buf_append_opts_attrs", "Void", 2, { "Int", "Int" } },
    { "Std::Buf.append_expr", "stone_buf_append_expr", "Void", 2, { "Int", "Int" } },
    { "Std::Buf.append_raw_expr", "stone_buf_append_raw_expr", "Void", 2, { "Int", "Int" } },
    { "Std::Buf.to_string", "stone_buf_to_string", "String", 1, { "Int" } },
    { "Std::Buf.take", "stone_buf_take_string", "String", 1, { "Int" } },
    { "Std::Html.escape", "stone_html_escape", "String", 1, { "String" } },
    { "Std::Url.decode", "stone_url_decode", "String", 1, { "String" } },
    { "Std::Url.encode", "stone_url_encode", "String", 1, { "String" } },
    { "Std::Url.query_get", "stone_url_query_get", "String", 2, { "String", "String" } },
    { "Std::Crypto.sha256_hex", "stone_crypto_sha256_hex", "String", 1, { "String" } },
    { "Std::Crypto.hmac_sha256_hex", "stone_crypto_hmac_sha256_hex", "String", 2, { "String", "String" } },
    { "Std::Crypto.hmac_sha1_hex", "stone_crypto_hmac_sha1_hex", "String", 2, { "String", "String" } },
    { "Std::Crypto.pbkdf2_hmac_sha1", "stone_crypto_pbkdf2_hmac_sha1", "String", 4, { "String", "String", "Int", "Int" } },
    { "Std::Crypto.pbkdf2_hmac_sha256", "stone_crypto_pbkdf2_hmac_sha256", "String", 4, { "String", "String", "Int", "Int" } },
    { "Std::Crypto.base64_encode", "stone_base64_encode", "String", 1, { "String" } },
    { "Std::Crypto.base64_decode", "stone_base64_decode", "String", 1, { "String" } },
    { "Std::Env.get", "stone_env_get", "String", 1, { "String" } },
    { "Std::Env.set", "stone_env_set", "Void", 2, { "String", "String" } },
    { "Std::Env.get_int", "stone_env_int", "Int", 2, { "String", "Int" } },
    { "Std::Env.args", "stone_env_args", "Array(String)", 0, { 0 } },
    { "Std::App.configure", "stone_app_configure", "Void", 2, { "Int", "String" } },
    { "Std::App.db", "stone_app_db", "Int", 0, { 0 } },
    { "Std::App.root", "stone_app_root", "String", 0, { 0 } },
    { "Std::App.set_application", "stone_web_set_application", "Void", 1, { "Std::App::Application" } },
    { "Std::App.application", "stone_web_application", "Std::App::Application", 0, { 0 } },
    { "Std::Web.set_application", "stone_web_set_application", "Void", 1, { "Std::Web::Application" } },
    { "Std::Web.application", "stone_web_application", "Std::Web::Application", 0, { 0 } },
    { "Std::Cache.get", "stone_cache_get", "String", 1, { "String" } },
    { "Std::Cache.set", "stone_cache_set", "Void", 2, { "String", "String" } },
    { "Std::Cache.clear", "stone_cache_clear", "Void", 0, { 0 } },
    { "Std::Cache.clear_prefix", "stone_cache_clear_prefix", "Void", 1, { "String" } },
    { "Std::Cache.get_handle", "stone_handle_cache_get", "Int", 1, { "String" } },
    { "Std::Cache.set_handle", "stone_handle_cache_set", "Void", 2, { "String", "Int" } },
    { "Std::Auth.bcrypt_verify", "stone_bcrypt_verify", "Bool", 2, { "String", "String" } },
    { "Std::Auth.bcrypt_hash", "stone_bcrypt_hash", "String", 1, { "String" } },
    { "Std::Session.create", "stone_session_create", "String", 2, { "Int", "Int" } },
    { "Std::Session.user_id", "stone_session_user", "Int", 1, { "String" } },
    { "Std::Session.destroy", "stone_session_destroy", "Void", 1, { "String" } },
    { "Std::Fs.write", "stone_fs_write", "Result(Int,String)", 2, { "String", "String" } },
    { "Std::Fs.read", "stone_fs_read", "String", 1, { "String" } },
    { "Std::Fs.remove", "stone_fs_remove", "Result(Int,String)", 1, { "String" } },
    { "Std::Fs.mkdirs", "stone_fs_mkdirs", "Result(Int,String)", 1, { "String" } },
    { "Std::Fs.run", "stone_fs_run", "Bool", 1, { "String" } },
    { "Std::Fs.capture", "stone_fs_capture", "String", 1, { "String" } },
    { "Std::Fs.exists", "stone_fs_exists", "Bool", 1, { "String" } },
    { "Std::Fs.copy", "stone_fs_copy", "Bool", 2, { "String", "String" } },
    { "Std::Fs.list", "stone_fs_list", "String", 1, { "String" } },
    { "Std::Fs.size", "stone_fs_size", "Int", 1, { "String" } },
    { "Std::Image.generate", "stone_image_generate", "String", 6, { "String", "String", "String", "String", "String", "String" } },
    { "Std::Image.process", "stone_image_process", "String", 3, { "String", "String", "String" } },
};

static const StdFunctionDef *find_std_function(const char *name) {
    for (size_t i = 0; i < sizeof(STD_FUNCTIONS) / sizeof(STD_FUNCTIONS[0]); i++) {
        if (strcmp(STD_FUNCTIONS[i].name, name) == 0) return &STD_FUNCTIONS[i];
    }
    return NULL;
}

static RuntimeFn *get_runtime(Compiler *c, const char *name) {
    for (int i = 0; i < c->runtime_count; i++) {
        if (strcmp(c->runtimes[i].name, name) == 0) return &c->runtimes[i];
    }
    const RuntimeDef *def = NULL;
    for (size_t i = 0; i < sizeof(RUNTIME_DEFS) / sizeof(RUNTIME_DEFS[0]); i++) {
        if (strcmp(RUNTIME_DEFS[i].name, name) == 0) { def = &RUNTIME_DEFS[i]; break; }
    }
    if (!def) fatal("internal: unknown runtime function '%s'", name);
    tyg_sym sym = tyg_symbol(c->m, name, TYG_SYM_FUNC | TYG_SYM_GLOBAL | TYG_SYM_FOREIGN | TYG_SYM_DECLARED);
    if (sym == TYG_NO_SYM) tinygen_die(c, "runtime symbol");
    const tyg_type *ret = def->ret == TYG_VOID ? c->void_type : c->scalar[def->ret];
    const tyg_type *params[8];
    for (int i = 0; i < def->nparams; i++) params[i] = c->scalar[def->params[i]];
    tyg_sig *sig = tyg_sig_new(c->m, ret, params, def->nparams, 0);
    if (!sig) tinygen_die(c, "runtime signature");
    if (c->runtime_count == c->runtime_cap) {
        c->runtime_cap = c->runtime_cap ? c->runtime_cap * 2 : 16;
        c->runtimes = xrealloc(c->runtimes, sizeof(RuntimeFn) * (size_t)c->runtime_cap);
    }
    RuntimeFn *rf = &c->runtimes[c->runtime_count++];
    rf->name = def->name;
    rf->sym = sym;
    rf->sig = sig;
    return rf;
}

/* ================================================================== */
/* Codegen context and variables                                      */
/* ================================================================== */

typedef struct Var {
    char *name;
    Type type;
    bool has_local;
    tyg_local local;
    tyg_val direct;
} Var;

typedef enum LoopStepMode {
    LSTEP_ASC_INCLUSIVE = 1,
    LSTEP_ASC_EXCLUSIVE,
    LSTEP_DESC_INCLUSIVE,
    LSTEP_CUSTOM
} LoopStepMode;

typedef struct LoopFrame {
    bool is_for;
    bool is_do_while;
    LoopStepMode mode;
    tyg_local var_local;
    tyg_local end_local;
    tyg_local step_local;
    int scalar;
    Expr *do_cond;
    bool do_until;
} LoopFrame;

typedef struct TryFrame {
    tyg_val env;
    bool has_handler;
    bool pop_exception;
    bool clear_exception;
    StmtList *ensure_body;
    int loop_depth;
    struct TryFrame *prev;
} TryFrame;

typedef struct Ctx {
    Compiler *c;
    tyg_proc *p;
    ModuleDecl *module; /* receiver module for instance methods; target for type methods */
    bool has_self;
    bool is_script;
    tyg_local self_local;
    Type return_type;
    Subst subst;
    BlockSpec *block;
    BlockSpec *closure;
    tyg_val block_env;
    bool has_env;
    bool is_block_body;
    bool void_as_empty_string;
    Var *vars;
    int var_count;
    int var_cap;
    LoopFrame *loop_stack;
    int loop_count;
    int loop_cap;
    TryFrame *try_stack;
    Expr **unchecked_accesses;
    int unchecked_count;
    int unchecked_cap;
} Ctx;

typedef struct CVal {
    tyg_val val;
    Type type;
} CVal;

static int new_local(Ctx *ctx) {
    int l = tyg_local_new(ctx->p, 8, 8);
    if (l < 0) fatal("internal: cannot allocate local");
    return l;
}

static tyg_val load_local(Ctx *ctx, tyg_local l, int scalar) {
    return tyg_load(ctx->p, scalar, tyg_at_local(l, 0));
}

static void store_local(Ctx *ctx, tyg_local l, int scalar, tyg_val v) {
    (void)scalar;
    tyg_store(ctx->p, tyg_at_local(l, 0), v);
}

static void ctx_push_var(Ctx *ctx, Var v) {
    if (ctx->var_count == ctx->var_cap) {
        ctx->var_cap = ctx->var_cap ? ctx->var_cap * 2 : 16;
        ctx->vars = xrealloc(ctx->vars, sizeof(Var) * (size_t)ctx->var_cap);
    }
    ctx->vars[ctx->var_count++] = v;
}

static Var *ctx_find_var(Ctx *ctx, const char *name) {
    for (int i = ctx->var_count - 1; i >= 0; i--) {
        if (strcmp(ctx->vars[i].name, name) == 0) return &ctx->vars[i];
    }
    return NULL;
}

static bool ctx_is_unchecked(Ctx *ctx, Expr *e) {
    for (int i = ctx->unchecked_count - 1; i >= 0; i--) {
        if (ctx->unchecked_accesses[i] == e) return true;
    }
    return false;
}

static void ctx_push_unchecked(Ctx *ctx, Expr *e) {
    if (ctx->unchecked_count == ctx->unchecked_cap) {
        ctx->unchecked_cap = ctx->unchecked_cap ? ctx->unchecked_cap * 2 : 8;
        ctx->unchecked_accesses = xrealloc(ctx->unchecked_accesses,
                                           sizeof(Expr *) * (size_t)ctx->unchecked_cap);
    }
    ctx->unchecked_accesses[ctx->unchecked_count++] = e;
}

static void loop_push(Ctx *ctx, LoopFrame frame) {
    if (ctx->loop_count == ctx->loop_cap) {
        ctx->loop_cap = ctx->loop_cap ? ctx->loop_cap * 2 : 8;
        ctx->loop_stack = xrealloc(ctx->loop_stack, sizeof(LoopFrame) * (size_t)ctx->loop_cap);
    }
    ctx->loop_stack[ctx->loop_count++] = frame;
}

static void loop_pop(Ctx *ctx) {
    if (ctx->loop_count > 0) ctx->loop_count--;
}

static void ctx_declare_local(Ctx *ctx, const char *name, Type type, tyg_val init) {
    if (type.kind == TY_VOID) fatal("local '%s' cannot have type Void", name);
    tyg_local l = new_local(ctx);
    store_local(ctx, l, scalar_for_type(type), init);
    Var v;
    v.name = xstrdup(name);
    v.type = type;
    v.has_local = true;
    v.local = l;
    v.direct = 0;
    ctx_push_var(ctx, v);
}

static CVal cval(tyg_val v, Type t) {
    CVal r;
    r.val = v;
    r.type = t;
    return r;
}

static tyg_val call_setjmp(Ctx *ctx, tyg_val env) {
    tyg_sym sym = tyg_symbol(ctx->c->m, "_setjmp",
                             TYG_SYM_FUNC | TYG_SYM_GLOBAL | TYG_SYM_FOREIGN | TYG_SYM_DECLARED);
    const tyg_type *params[1] = { ctx->c->scalar[TYG_PTR] };
    tyg_sig *sig = tyg_sig_new(ctx->c->m, ctx->c->scalar[TYG_I32], params, 1,
                               TYG_SIG_RETURNS_TWICE);
    if (!sig) tinygen_die(ctx->c, "setjmp signature");
    tyg_arg a[1] = { tyg_arg_val(env) };
    return tyg_call(ctx->p, sig, tyg_direct(sym), a, 1, NULL, NULL);
}

static tyg_val runtime_call(Ctx *ctx, const char *name, tyg_val *args, int argc) {
    RuntimeFn *rf = get_runtime(ctx->c, name);
    tyg_arg *targs = xcalloc((size_t)(argc > 0 ? argc : 1), sizeof(tyg_arg));
    for (int i = 0; i < argc; i++) targs[i] = tyg_arg_val(args[i]);
    tyg_val v = tyg_call(ctx->p, rf->sig, tyg_direct(rf->sym), targs, argc, NULL, NULL);
    free(targs);
    return v;
}

static void emit_process_tick(Ctx *ctx) {
    if (ctx->c->preemptive_processes) {
        (void)runtime_call(ctx, "stone_process_tick", NULL, 0);
    }
}

static tyg_val bin(Ctx *ctx, int op, tyg_val a, tyg_val b) {
    return tyg_bin(ctx->p, op, a, b);
}

static tyg_val cmp(Ctx *ctx, int cond, tyg_val a, tyg_val b) {
    return tyg_cmp(ctx->p, cond, a, b);
}

static tyg_val iconst(Ctx *ctx, int scalar, int64_t v) {
    return tyg_iconst(ctx->p, scalar, v);
}

static tyg_val convert(Ctx *ctx, int op, int to, tyg_val v) {
    return tyg_convert(ctx->p, op, to, v);
}

static bool is_int(Type t) { return t.kind == TY_INT64 || t.kind == TY_INT32; }
static bool is_float(Type t) { return t.kind == TY_FLOAT64; }
static bool is_numeric(Type t) { return is_int(t) || is_float(t); }

static CVal compile_expr(Ctx *ctx, Expr *e, Type *expected);
static CVal compile_expr_raw(Ctx *ctx, Expr *e);
static CVal compile_assign_impl(Ctx *ctx, Expr *t, const char *op, Expr *value, const char *decl_type, int line);
static CVal compile_array_lit(Ctx *ctx, Expr *e, Type *expected);
static CVal compile_hash_lit(Ctx *ctx, Expr *e, Type *expected);
static CVal compile_index(Ctx *ctx, Expr *e);
static CVal call_instance_method(Ctx *ctx, ModuleDecl *m, tyg_val self_val, const char *name,
                                 Expr **args, int argc, int line);
static MethodEntry *resolve_method_entry(Ctx *ctx, ModuleDecl *m, MethodEntry *entries,
                                         int count, const char *name, Expr **args,
                                         int argc, int line);
static bool method_has_zero_arg_overload(ModuleDecl *m, MethodEntry *entries, int count,
                                         const char *name);
static DefDecl *resolve_function_entry(Ctx *ctx, const char *name, Expr **args,
                                       int argc, int line);
static DefDecl *resolve_function_entry_depth(Ctx *ctx, const char *name, Expr **args,
                                             int argc, int line, int depth);
static bool function_has_zero_arg_overload(Program *prog, const char *name);
static char *method_spec_key_with_signature(char *base, DefDecl *d);
static CVal compile_collection_method(Ctx *ctx, CVal base, const char *name,
                                      Expr **args, int argc, int line);
static CVal compile_proc_call(Ctx *ctx, CVal base, Expr **args, int argc, int line);
static CVal compile_proc_lit(Ctx *ctx, Expr *e, Type *expected);
static void emit_field_defaults(Ctx *ctx, ModuleDecl *m, tyg_val ptr);
static void check_method_visibility(Ctx *ctx, ModuleDecl *m, DefDecl *d, int line);
static FuncSpec *new_spec(Compiler *c, const char *key, DefDecl *decl, ModuleDecl *module,
                          FuncKind kind, Subst *subst, Type ret, Type *params, int param_count,
                          bool is_main, bool has_env);
static void compile_stmt(Ctx *ctx, Stmt *s);
static void compile_stmt_list(Ctx *ctx, StmtList *list);
static tyg_val encode_payload(Ctx *ctx, CVal v);
static CVal decode_payload(Ctx *ctx, tyg_val bits, Type t);
static CVal compile_constructor(Ctx *ctx, Expr *e, Type *expected);
static CVal compile_none(Ctx *ctx, Expr *e, Type *expected);
static CVal compile_try(Ctx *ctx, Expr *e, Type *expected);
static CVal compile_ternary(Ctx *ctx, Expr *e, Type *expected);
static CVal compile_if_value(Ctx *ctx, IfBranch *branches, int branch_count,
                             StmtList *else_body, bool has_else, Type *expected, int line);
static CVal compile_case_value(Ctx *ctx, Expr *subject, CaseWhen *whens, int when_count,
                               StmtList *else_body, bool has_else, Type *expected, int line);
static CVal compile_block_value(Ctx *ctx, StmtList *body, Type *expected, int line);
static CVal compile_block_body(Ctx *ctx, StmtList *body, Type *expected, int line);
static CVal compile_yield(Ctx *ctx, Expr *e, Type *expected);
static void emit_try_exit(Ctx *ctx);
static void persist_closure_captures(Ctx *ctx);
static CVal compile_block_call(Ctx *ctx, Expr *e);
static BlockSpec *build_block_spec(Ctx *ctx, Expr *e);
static FuncSpec *ensure_block_top_spec(Ctx *ctx, DefDecl *f, BlockSpec *block);
static FuncSpec *ensure_block_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *me, BlockSpec *block, bool init);
static FuncSpec *ensure_block_type_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *te, BlockSpec *block);
static bool def_contains_yield(DefDecl *d);

static tyg_val encode_payload(Ctx *ctx, CVal v) {
    switch (v.type.kind) {
        case TY_INT64: return v.val;
        case TY_INT32: return convert(ctx, TYG_SEXT, TYG_I64, v.val);
        case TY_BOOL: return convert(ctx, TYG_ZEXT, TYG_I64, v.val);
        case TY_FLOAT64: return convert(ctx, TYG_BITCAST, TYG_I64, v.val);
        case TY_STRING:
        case TY_SYMBOL:
        case TY_MODULE:
        case TY_TRAIT:
        case TY_UNION:
        case TY_RESULT:
        case TY_OPTION:
        case TY_ARRAY:
        case TY_HASH:
        case TY_SLICE:
        case TY_PROC:
            return convert(ctx, TYG_PTRTOINT, TYG_I64, v.val);
        default:
            fatal("cannot store value of type %s in Result/Option", type_str(v.type));
    }
}

static CVal decode_payload(Ctx *ctx, tyg_val bits, Type t) {
    switch (t.kind) {
        case TY_INT64: return cval(bits, t);
        case TY_INT32: return cval(convert(ctx, TYG_TRUNC, TYG_I32, bits), t);
        case TY_BOOL: return cval(convert(ctx, TYG_TRUNC, TYG_I8, bits), t);
        case TY_FLOAT64: return cval(convert(ctx, TYG_BITCAST, TYG_F64, bits), t);
        case TY_STRING:
        case TY_SYMBOL:
        case TY_MODULE:
        case TY_TRAIT:
        case TY_UNION:
        case TY_RESULT:
        case TY_OPTION:
        case TY_ARRAY:
        case TY_HASH:
        case TY_SLICE:
        case TY_PROC:
            return cval(convert(ctx, TYG_INTTOPTR, TYG_PTR, bits), t);
        default:
            fatal("cannot load value of type %s from Result/Option", type_str(t));
    }
}

static CVal coerce_value(Ctx *ctx, CVal v, Type target, int line) {
    if (type_eq(v.type, target)) return v;
    if (v.type.kind == TY_MODULE && target.kind == TY_TRAIT) {
        ModuleDecl *cm = program_find_module(ctx->c->prog, v.type.name);
        if (cm == NULL) fatal_line(line, "unknown module type '%s'", v.type.name);
        resolve_module(ctx->c, cm);
        if (!module_includes(ctx->c, cm, target.name, 0)) {
            fatal_line(line, "type mismatch: expected %s, got %s", type_str(target), type_str(v.type));
        }
        tyg_val args[2] = { v.val, iconst(ctx, TYG_I64, (int64_t)cm->type_id) };
        tyg_val box = runtime_call(ctx, "stone_trait_new", args, 2);
        return cval(box, target);
    }
    if (v.type.kind == TY_TRAIT && target.kind == TY_TRAIT) {
        ModuleDecl *src = program_find_module(ctx->c->prog, v.type.name);
        ModuleDecl *dst = program_find_module(ctx->c->prog, target.name);
        if (src == NULL || dst == NULL) {
            fatal_line(line, "type mismatch: expected %s, got %s", type_str(target), type_str(v.type));
        }
        bool allowed = module_includes(ctx->c, src, target.name, 0);
        if (!allowed) {
            bool any = false;
            int total = ctx->c->prog->module_count;
            allowed = true;
            for (int i = 0; i < total; i++) {
                ModuleDecl *m = ctx->c->prog->modules[i];
                if (module_is_trait(m)) continue;
                if (m->type_param_count > 0 && (m->type_args == NULL || m->type_arg_count == 0)) continue;
                if (!module_includes(ctx->c, m, src->name, 0)) continue;
                any = true;
                if (!module_includes(ctx->c, m, target.name, 0)) { allowed = false; break; }
            }
            if (!any) allowed = false;
        }
        if (!allowed) fatal_line(line, "type mismatch: expected %s, got %s", type_str(target), type_str(v.type));
        return cval(v.val, target);
    }
    if (v.type.kind == TY_MODULE && target.kind == TY_UNION) {
        AliasDecl *a = program_find_alias(ctx->c->prog, target.name);
        if (!a) fatal_line(line, "unknown union alias '%s'", target.name);
        int tag = union_tag(ctx->c, a, v.type.name, line);
        tyg_val args[2];
        args[0] = iconst(ctx, TYG_I32, tag);
        args[1] = v.val;
        tyg_val ptr = runtime_call(ctx, "stone_union_new", args, 2);
        return cval(ptr, target);
    }
    fatal_line(line, "type mismatch: expected %s, got %s", type_str(target), type_str(v.type));
}

static CVal compile_expr(Ctx *ctx, Expr *e, Type *expected) {
    if (e->kind == EX_TRY) return compile_try(ctx, e, expected);
    if (e->kind == EX_YIELD) return compile_yield(ctx, e, expected);
    if (e->kind == EX_ARRAY_LIT) return compile_array_lit(ctx, e, expected);
    if (e->kind == EX_HASH_LIT) return compile_hash_lit(ctx, e, expected);
    if (e->kind == EX_BLOCK_CALL && e->u.block_call.recv == NULL &&
        strcmp(e->u.block_call.method, "proc") == 0) {
        return compile_proc_lit(ctx, e, expected);
    }
    if (e->kind == EX_CALL &&
        (strcmp(e->u.call.name, "Ok") == 0 || strcmp(e->u.call.name, "Err") == 0 ||
         strcmp(e->u.call.name, "Some") == 0)) {
        return compile_constructor(ctx, e, expected);
    }
    if (e->kind == EX_IDENT && strcmp(e->u.ident.name, "None") == 0 &&
        ctx_find_var(ctx, e->u.ident.name) == NULL) {
        return compile_none(ctx, e, expected);
    }
    if (e->kind == EX_TERNARY) return compile_ternary(ctx, e, expected);
    if (e->kind == EX_IF) {
        return compile_if_value(ctx, e->u.if_expr.branches, e->u.if_expr.branch_count,
                                &e->u.if_expr.else_body, e->u.if_expr.has_else, expected, e->line);
    }
    if (e->kind == EX_CASE) {
        return compile_case_value(ctx, e->u.case_expr.subject, e->u.case_expr.whens,
                                  e->u.case_expr.when_count, &e->u.case_expr.else_body,
                                  e->u.case_expr.has_else, expected, e->line);
    }
    if (expected != NULL) {
        if (e->kind == EX_INT && expected->kind == TY_INT32) {
            if (e->u.int_lit.value < INT32_MIN || e->u.int_lit.value > INT32_MAX) {
                fatal_line(e->line, "integer literal out of Int32 range");
            }
            return cval(iconst(ctx, TYG_I32, e->u.int_lit.value), ty_int32());
        }
        if (e->kind == EX_INT && expected->kind == TY_INT64) {
            return cval(iconst(ctx, TYG_I64, e->u.int_lit.value), ty_int64());
        }
        if (e->kind == EX_FLOAT && expected->kind == TY_FLOAT64) {
            return cval(tyg_fconst(ctx->p, TYG_F64, e->u.float_lit.value), ty_float64());
        }
        if (e->kind == EX_BOOL && expected->kind == TY_BOOL) {
            return cval(iconst(ctx, TYG_I8, e->u.bool_lit.value ? 1 : 0), ty_bool());
        }
    }
    CVal v = compile_expr_raw(ctx, e);
    if (expected != NULL && v.type.kind == TY_VOID &&
        ctx->void_as_empty_string && expected->kind == TY_STRING) {
        return cval(runtime_call(ctx, "stone_str_empty", NULL, 0), ty_string());
    }
    if (expected != NULL && !(v.type.kind == TY_VOID && tyg_block_terminated(ctx->p))) {
        return coerce_value(ctx, v, *expected, e->line);
    }
    return v;
}

static CVal compile_constructor(Ctx *ctx, Expr *e, Type *expected) {
    const char *name = e->u.call.name;
    int argc = e->u.call.argc;
    Expr **args = e->u.call.args;
    if (strcmp(name, "Some") == 0) {
        if (expected == NULL) {
            fatal_line(e->line, "Some requires an expected Option(T) type context");
        }
        if (expected->kind != TY_OPTION) {
            fatal_line(e->line, "Some requires Option(T), got %s", type_str(*expected));
        }
        if (argc != 1) fatal_line(e->line, "Some expects 1 argument");
        Type inner = expected->args[0];
        if (inner.kind == TY_VOID) fatal_line(e->line, "Option(Void) is not supported");
        CVal v = compile_expr(ctx, args[0], &inner);
        tyg_val bits = encode_payload(ctx, v);
        tyg_val cargs[2] = { iconst(ctx, TYG_I32, 0), bits };
        tyg_val box = runtime_call(ctx, "stone_result_new", cargs, 2);
        return cval(box, *expected);
    }
    if (expected == NULL) {
        fatal_line(e->line, "%s requires an expected Result(T, E) type context", name);
    }
    if (expected->kind != TY_RESULT) {
        fatal_line(e->line, "%s requires Result(T, E), got %s", name, type_str(*expected));
    }
    if (argc != 1) fatal_line(e->line, "%s expects 1 argument", name);
    int is_err = strcmp(name, "Err") == 0;
    Type payload_type = expected->args[is_err ? 1 : 0];
    if (payload_type.kind == TY_VOID) {
        fatal_line(e->line, "Result/Option payload cannot be Void");
    }
    CVal v = compile_expr(ctx, args[0], &payload_type);
    tyg_val bits = encode_payload(ctx, v);
    tyg_val cargs[2] = { iconst(ctx, TYG_I32, is_err ? 1 : 0), bits };
    tyg_val box = runtime_call(ctx, "stone_result_new", cargs, 2);
    return cval(box, *expected);
}

static CVal compile_none(Ctx *ctx, Expr *e, Type *expected) {
    if (expected == NULL) {
        fatal_line(e->line, "None requires an expected Option(T) type context");
    }
    if (expected->kind != TY_OPTION) {
        fatal_line(e->line, "None requires Option(T), got %s", type_str(*expected));
    }
    tyg_val cargs[2] = { iconst(ctx, TYG_I32, 1), iconst(ctx, TYG_I64, 0) };
    tyg_val box = runtime_call(ctx, "stone_result_new", cargs, 2);
    return cval(box, *expected);
}

static CVal compile_try(Ctx *ctx, Expr *e, Type *expected) {
    CVal r = compile_expr_raw(ctx, e->u.try_expr.expr);
    if (r.type.kind != TY_RESULT && r.type.kind != TY_OPTION) {
        fatal_line(e->line, "try requires a Result(T, E) expression or an Option(T) expression, got %s",
                   type_str(r.type));
    }
    if (r.type.kind == TY_RESULT) {
        if (ctx->return_type.kind != TY_RESULT) {
            fatal_line(e->line, "try requires the enclosing function to return Result(T, E), got %s",
                       type_str(ctx->return_type));
        }
        if (!type_eq(ctx->return_type.args[1], r.type.args[1])) {
            fatal_line(e->line, "try error type mismatch: expected %s, got %s",
                       type_str(ctx->return_type.args[1]), type_str(r.type.args[1]));
        }
    } else {
        if (ctx->return_type.kind != TY_OPTION) {
            fatal_line(e->line, "try requires the enclosing function to return Result(T, E) or Option(T), got %s",
                       type_str(ctx->return_type));
        }
    }
    tyg_val tag_args[1] = { r.val };
    tyg_val tag = runtime_call(ctx, "stone_result_tag", tag_args, 1);
    tyg_val okcond = cmp(ctx, TYG_EQ, tag, iconst(ctx, TYG_I32, 0));
    tyg_if_not(ctx->p, okcond);
    emit_try_exit(ctx);
    if (!tyg_block_terminated(ctx->p)) {
        persist_closure_captures(ctx);
        tyg_ret(ctx->p, r.val);
    }
    tyg_endif(ctx->p);
    tyg_val payload_args[1] = { r.val };
    tyg_val bits = runtime_call(ctx, "stone_result_payload", payload_args, 1);
    CVal out = decode_payload(ctx, bits, r.type.args[0]);
    if (expected != NULL) out = coerce_value(ctx, out, *expected, e->line);
    return out;
}

/* ------------------------------------------------------------------ */
/* String helpers                                                     */
/* ------------------------------------------------------------------ */

static tyg_val emit_string_constant(Ctx *ctx, const char *text, size_t len) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)text[i];
        h *= UINT64_C(1099511628211);
    }
    Compiler *c = ctx->c;
    if (c->strlit_cap == 0 || (c->strlit_count + 1) * 10 >= c->strlit_cap * 7) {
        strlit_grow(c);
    }
    size_t idx = (size_t)(h & (c->strlit_cap - 1));
    while (c->strlits[idx].text != NULL) {
        StrLitEntry *e = &c->strlits[idx];
        if (e->hash == h && e->len == len &&
            (len == 0 || memcmp(e->text, text, len) == 0)) {
            return tyg_addr_of(ctx->p, tyg_at_sym(e->lit, 0));
        }
        idx = (idx + 1) & (c->strlit_cap - 1);
    }
    tyg_sym data_sym = TYG_NO_SYM;
    if (len > 0) {
        data_sym = tyg_symbol_local(c->m, "stone_str_data", 0);
        if (data_sym == TYG_NO_SYM) tinygen_die(c, "string data symbol");
        char *data = xcalloc(len + 1, 1);
        memcpy(data, text, len);
        int rc = tyg_data(c->m, data_sym, TYG_SECTION_RODATA, data, (int64_t)len + 1, 1);
        free(data);
        if (rc != 0) tinygen_die(c, "string data");
    }
    tyg_sym lit = tyg_symbol_local(c->m, "stone_str_lit", 0);
    if (lit == TYG_NO_SYM) tinygen_die(c, "string literal symbol");
    if (tyg_data_begin(c->m, lit, TYG_SECTION_DATA, 8) != 0) {
        tinygen_die(c, "string literal data begin");
    }
    int64_t slen = (int64_t)len;
    tyg_data_bytes(c->m, &slen, 8);
    if (len > 0) tyg_data_ptr(c->m, data_sym, 0);
    else tyg_data_zero(c->m, 8);
    tyg_data_bytes(c->m, &h, 8);
    tyg_data_zero(c->m, 8);
    if (tyg_data_end(c->m) != 0) {
        tinygen_die(c, "string literal data");
    }
    c->strlits[idx].text = xcalloc(len + 1, 1);
    if (len > 0) memcpy(c->strlits[idx].text, text, len);
    c->strlits[idx].len = len;
    c->strlits[idx].hash = h;
    c->strlits[idx].lit = lit;
    c->strlit_count++;
    return tyg_addr_of(ctx->p, tyg_at_sym(lit, 0));
}

static tyg_val emit_to_string(Ctx *ctx, CVal v, int line) {
    if (v.type.kind == TY_STRING || v.type.kind == TY_SYMBOL) return v.val;
    tyg_val args[1];
    if (v.type.kind == TY_INT64) {
        args[0] = v.val;
        return runtime_call(ctx, "stone_int_to_str", args, 1);
    }
    if (v.type.kind == TY_INT32) {
        args[0] = convert(ctx, TYG_SEXT, TYG_I64, v.val);
        return runtime_call(ctx, "stone_int_to_str", args, 1);
    }
    if (v.type.kind == TY_FLOAT64) {
        args[0] = v.val;
        return runtime_call(ctx, "stone_float_to_str", args, 1);
    }
    if (v.type.kind == TY_BOOL) {
        args[0] = v.val;
        return runtime_call(ctx, "stone_bool_to_str", args, 1);
    }
    fatal_line(line, "cannot interpolate value of type %s", type_str(v.type));
}

static CVal zero_value(Ctx *ctx, Type t) {
    int sc = scalar_for_type(t);
    if (t.kind == TY_FLOAT64) return cval(tyg_fconst(ctx->p, TYG_F64, 0.0), t);
    if (sc == TYG_PTR) return cval(tyg_null(ctx->p), t);
    return cval(iconst(ctx, sc, 0), t);
}

static CVal compile_array_lit(Ctx *ctx, Expr *e, Type *expected) {
    Type elem;
    bool infer = false;
    if (expected != NULL) {
        if (expected->kind != TY_ARRAY) {
            fatal_line(e->line, "array literal requires Array(T), got %s", type_str(*expected));
        }
        elem = expected->args[0];
    } else {
        if (e->u.array_lit.count == 0) {
            fatal_line(e->line, "empty array literal requires an expected Array(T) type");
        }
        infer = true;
        memset(&elem, 0, sizeof(elem));
    }
    tyg_val arr = runtime_call(ctx, "stone_array_new", NULL, 0);
    tyg_local arrloc = new_local(ctx);
    store_local(ctx, arrloc, TYG_PTR, arr);
    int start = 0;
    if (infer) {
        CVal first = compile_expr_raw(ctx, e->u.array_lit.items[0]);
        elem = first.type;
        tyg_val bits = encode_payload(ctx, first);
        tyg_val args[2] = { load_local(ctx, arrloc, TYG_PTR), bits };
        runtime_call(ctx, "stone_array_push", args, 2);
        start = 1;
    }
    for (int i = start; i < e->u.array_lit.count; i++) {
        CVal v = compile_expr(ctx, e->u.array_lit.items[i], &elem);
        tyg_val bits = encode_payload(ctx, v);
        tyg_val args[2] = { load_local(ctx, arrloc, TYG_PTR), bits };
        runtime_call(ctx, "stone_array_push", args, 2);
    }
    return cval(load_local(ctx, arrloc, TYG_PTR), ty_array(elem));
}

static CVal hash_string_value(Ctx *ctx, CVal v, int line) {
    if (v.type.kind == TY_STRING) return v;
    if (v.type.kind == TY_SYMBOL) return cval(v.val, ty_string());
    tyg_val args[1];
    if (v.type.kind == TY_INT64) {
        args[0] = v.val;
        return cval(runtime_call(ctx, "stone_int_to_str", args, 1), ty_string());
    }
    if (v.type.kind == TY_INT32) {
        args[0] = convert(ctx, TYG_SEXT, TYG_I64, v.val);
        return cval(runtime_call(ctx, "stone_int_to_str", args, 1), ty_string());
    }
    if (v.type.kind == TY_FLOAT64) {
        args[0] = v.val;
        return cval(runtime_call(ctx, "stone_float_to_str", args, 1), ty_string());
    }
    if (v.type.kind == TY_BOOL) {
        args[0] = v.val;
        return cval(runtime_call(ctx, "stone_bool_to_sql_str", args, 1), ty_string());
    }
    fatal_line(line, "cannot convert %s to String in hash literal", type_str(v.type));
    return v;
}

static CVal compile_hash_lit(Ctx *ctx, Expr *e, Type *expected) {
    Type kt, vt;
    bool infer = false;
    if (expected != NULL) {
        if (expected->kind != TY_HASH) {
            fatal_line(e->line, "hash literal requires Hash(K, V), got %s", type_str(*expected));
        }
        kt = expected->args[0];
        vt = expected->args[1];
    } else {
        if (e->u.hash_lit.count == 0) {
            fatal_line(e->line, "empty hash literal requires an expected Hash(K, V) type");
        }
        infer = true;
        memset(&kt, 0, sizeof(kt));
        memset(&vt, 0, sizeof(vt));
    }
    tyg_val hash = runtime_call(ctx, "stone_hash_new", NULL, 0);
    tyg_local hloc = new_local(ctx);
    store_local(ctx, hloc, TYG_PTR, hash);
    int start = 0;
    if (infer) {
        CVal k = compile_expr_raw(ctx, e->u.hash_lit.keys[0]);
        CVal v = compile_expr_raw(ctx, e->u.hash_lit.values[0]);
        kt = k.type;
        vt = v.type;
        tyg_val kb = encode_payload(ctx, k);
        tyg_val vb = encode_payload(ctx, v);
        tyg_val kk = iconst(ctx, TYG_I64, (kt.kind == TY_STRING || kt.kind == TY_SYMBOL) ? 1 : 0);
        tyg_val args[4] = { load_local(ctx, hloc, TYG_PTR), kb, vb, kk };
        runtime_call(ctx, "stone_hash_set", args, 4);
        start = 1;
    }
    for (int i = start; i < e->u.hash_lit.count; i++) {
        CVal k = compile_expr_raw(ctx, e->u.hash_lit.keys[i]);
        if (kt.kind == TY_STRING && !type_eq(k.type, kt)) {
            k = hash_string_value(ctx, k, e->line);
        } else {
            k = coerce_value(ctx, k, kt, e->line);
        }
        CVal v = compile_expr_raw(ctx, e->u.hash_lit.values[i]);
        if (vt.kind == TY_STRING && !type_eq(v.type, vt)) {
            v = hash_string_value(ctx, v, e->line);
        } else {
            v = coerce_value(ctx, v, vt, e->line);
        }
        tyg_val kb = encode_payload(ctx, k);
        tyg_val vb = encode_payload(ctx, v);
        tyg_val kk = iconst(ctx, TYG_I64, (kt.kind == TY_STRING || kt.kind == TY_SYMBOL) ? 1 : 0);
        tyg_val args[4] = { load_local(ctx, hloc, TYG_PTR), kb, vb, kk };
        runtime_call(ctx, "stone_hash_set", args, 4);
    }
    return cval(load_local(ctx, hloc, TYG_PTR), ty_hash(kt, vt));
}

static CVal compile_index(Ctx *ctx, Expr *e) {
    Expr *ie = e;
    CVal base = compile_expr_raw(ctx, ie->u.index_expr.obj);
    Type int_type = ty_int64();
    if (ie->u.index_expr.is_slice) {
        if (base.type.kind != TY_ARRAY) {
            fatal_line(e->line, "slice index requires an Array receiver, got %s", type_str(base.type));
        }
        CVal start = compile_expr(ctx, ie->u.index_expr.index, &int_type);
        CVal end = compile_expr(ctx, ie->u.index_expr.slice_end, &int_type);
        tyg_val len = bin(ctx, TYG_SUB, end.val, start.val);
        if (ie->u.index_expr.inclusive) len = bin(ctx, TYG_ADD, len, iconst(ctx, TYG_I64, 1));
        tyg_val args[3] = { base.val, start.val, len };
        tyg_val slice = runtime_call(ctx, "stone_slice_new", args, 3);
        return cval(slice, ty_slice(base.type.args[0]));
    }
    if (base.type.kind == TY_ARRAY || base.type.kind == TY_SLICE) {
        CVal idx = compile_expr(ctx, ie->u.index_expr.index, &int_type);
        tyg_val args[2] = { base.val, idx.val };
        const char *fn = "stone_slice_get";
        if (base.type.kind == TY_ARRAY) {
            fn = ctx_is_unchecked(ctx, ie) ? "stone_array_get_unchecked" : "stone_array_get_fast";
        }
        tyg_val bits = runtime_call(ctx, fn, args, 2);
        return decode_payload(ctx, bits, base.type.args[0]);
    }
    if (base.type.kind == TY_HASH) {
        Type kt = base.type.args[0];
        CVal key = compile_expr(ctx, ie->u.index_expr.index, &kt);
        tyg_val kb = encode_payload(ctx, key);
        tyg_val kk = iconst(ctx, TYG_I64, (kt.kind == TY_STRING || kt.kind == TY_SYMBOL) ? 1 : 0);
        tyg_val args[3] = { base.val, kb, kk };
        tyg_val bits = runtime_call(ctx, "stone_hash_get", args, 3);
        return decode_payload(ctx, bits, base.type.args[1]);
    }
    if (base.type.kind == TY_MODULE) {
        ModuleDecl *m = program_find_module(ctx->c->prog, base.type.name);
        if (m != NULL && find_resolved_method(m, "index_get") != NULL) {
            return call_instance_method(ctx, m, base.val, "index_get",
                                        &ie->u.index_expr.index, 1, e->line);
        }
    }
    fatal_line(e->line, "indexing requires Array, Slice, Hash, or a module with index_get, got %s", type_str(base.type));
}

static CVal compile_collection_method(Ctx *ctx, CVal base, const char *name,
                                      Expr **args, int argc, int line) {
    Type t = base.type;
    Type int_type = ty_int64();
    if (strcmp(name, "length") == 0 || strcmp(name, "size") == 0) {
        if (argc != 0) fatal_line(line, "%s#%s takes no arguments", type_str(t), name);
        const char *fn = t.kind == TY_ARRAY ? "stone_array_len" :
                         t.kind == TY_SLICE ? "stone_slice_len" : "stone_hash_len";
        tyg_val args2[1] = { base.val };
        return cval(runtime_call(ctx, fn, args2, 1), ty_int64());
    }
    if (strcmp(name, "empty?") == 0) {
        if (argc != 0) fatal_line(line, "%s#empty? takes no arguments", type_str(t));
        const char *fn = t.kind == TY_ARRAY ? "stone_array_len" :
                         t.kind == TY_SLICE ? "stone_slice_len" : "stone_hash_len";
        tyg_val args2[1] = { base.val };
        tyg_val n = runtime_call(ctx, fn, args2, 1);
        return cval(cmp(ctx, TYG_EQ, n, iconst(ctx, TYG_I64, 0)), ty_bool());
    }
    if (strcmp(name, "clear") == 0) {
        if (argc != 0) fatal_line(line, "%s#clear takes no arguments", type_str(t));
        if (t.kind == TY_SLICE) fatal_line(line, "Slice#clear is not supported");
        const char *fn = t.kind == TY_ARRAY ? "stone_array_clear" : "stone_hash_clear";
        tyg_val args2[1] = { base.val };
        runtime_call(ctx, fn, args2, 1);
        return cval(0, ty_void());
    }
    if (t.kind == TY_ARRAY || t.kind == TY_SLICE) {
        Type elem = t.args[0];
        if (strcmp(name, "push") == 0) {
            if (t.kind != TY_ARRAY) fatal_line(line, "Slice#push is not supported");
            if (argc != 1) fatal_line(line, "Array#push expects 1 argument");
            CVal v = compile_expr(ctx, args[0], &elem);
            tyg_val bits = encode_payload(ctx, v);
            tyg_val args2[2] = { base.val, bits };
            runtime_call(ctx, "stone_array_push", args2, 2);
            return base;
        }
        if (strcmp(name, "pop") == 0) {
            if (t.kind != TY_ARRAY) fatal_line(line, "Slice#pop is not supported");
            if (argc != 0) fatal_line(line, "Array#pop takes no arguments");
            tyg_val args2[1] = { base.val };
            tyg_val bits = runtime_call(ctx, "stone_array_pop", args2, 1);
            return decode_payload(ctx, bits, elem);
        }
        fatal_line(line, "%s has no method '%s'", type_str(t), name);
    }
    if (t.kind == TY_HASH) {
        Type kt = t.args[0];
        if ((strcmp(name, "has?") == 0 || strcmp(name, "has_key?") == 0 ||
             strcmp(name, "key?") == 0) && argc == 1) {
            CVal key = compile_expr(ctx, args[0], &kt);
            tyg_val kb = encode_payload(ctx, key);
            tyg_val kk = iconst(ctx, TYG_I64, (kt.kind == TY_STRING || kt.kind == TY_SYMBOL) ? 1 : 0);
            tyg_val args2[3] = { base.val, kb, kk };
            tyg_val v = runtime_call(ctx, "stone_hash_has", args2, 3);
            return cval(v, ty_bool());
        }
        if (strcmp(name, "delete") == 0 && argc == 1) {
            CVal key = compile_expr(ctx, args[0], &kt);
            tyg_val kb = encode_payload(ctx, key);
            tyg_val kk = iconst(ctx, TYG_I64, (kt.kind == TY_STRING || kt.kind == TY_SYMBOL) ? 1 : 0);
            tyg_val args2[3] = { base.val, kb, kk };
            tyg_val v = runtime_call(ctx, "stone_hash_delete", args2, 3);
            return cval(v, ty_bool());
        }
        fatal_line(line, "Hash has no method '%s'", name);
    }
    (void)int_type;
    fatal_line(line, "%s has no method '%s'", type_str(t), name);
}

static CVal compile_proc_call(Ctx *ctx, CVal base, Expr **args, int argc, int line) {
    Type pt = base.type;
    int pc = pt.arg_count - 1;
    Type ret = pt.args[pc];
    if (argc != pc) {
        fatal_line(line, "Proc#call expects %d argument(s), got %d", pc, argc);
    }
    tyg_val *vals = xcalloc((size_t)(pc + 1), sizeof(tyg_val));
    for (int i = 0; i < pc; i++) {
        CVal v = compile_expr(ctx, args[i], &pt.args[i]);
        vals[i] = v.val;
    }
    tyg_val pa[1] = { base.val };
    tyg_val fn = runtime_call(ctx, "stone_proc_fn", pa, 1);
    tyg_val env = runtime_call(ctx, "stone_proc_env", pa, 1);
    const tyg_type *sp[16];
    int n = 0;
    for (int i = 0; i < pc; i++) sp[n++] = tyg_scalar_type(ctx->c, pt.args[i]);
    sp[n++] = ctx->c->scalar[TYG_PTR];
    tyg_sig *sig = tyg_sig_new(ctx->c->m, tyg_scalar_type(ctx->c, ret), sp, n, 0);
    if (!sig) tinygen_die(ctx->c, "proc signature");
    vals[pc] = env;
    tyg_arg *targs = xcalloc((size_t)(pc + 1), sizeof(tyg_arg));
    for (int i = 0; i <= pc; i++) targs[i] = tyg_arg_val(vals[i]);
    tyg_val rv = tyg_call(ctx->p, sig, tyg_indirect(fn), targs, pc + 1, NULL, NULL);
    free(targs);
    free(vals);
    return cval(ret.kind == TY_VOID ? 0 : rv, ret);
}

static CVal compile_string_lit(Ctx *ctx, Expr *e) {
    int part_count = e->u.str_lit.count;
    if (part_count == 3 || part_count == 4) {
        tyg_val parts[4];
        for (int i = 0; i < part_count; i++) {
            StrLitPart *p = &e->u.str_lit.parts[i];
            if (p->is_expr) {
                CVal v = compile_expr(ctx, p->expr, NULL);
                parts[i] = emit_to_string(ctx, v, e->line);
            } else {
                parts[i] = emit_string_constant(ctx, p->text, strlen(p->text));
            }
        }
        tyg_val out = part_count == 3
            ? runtime_call(ctx, "stone_str_concat3", parts, 3)
            : runtime_call(ctx, "stone_str_concat4", parts, 4);
        return cval(out, ty_string());
    }
    CVal acc = { 0, ty_string() };
    bool have = false;
    for (int i = 0; i < e->u.str_lit.count; i++) {
        StrLitPart *p = &e->u.str_lit.parts[i];
        tyg_val part;
        if (p->is_expr) {
            CVal v = compile_expr(ctx, p->expr, NULL);
            part = emit_to_string(ctx, v, e->line);
        } else {
            part = emit_string_constant(ctx, p->text, strlen(p->text));
        }
        if (!have) {
            acc.val = part;
            have = true;
        } else {
            tyg_val args[2] = { acc.val, part };
            acc.val = runtime_call(ctx, "stone_str_concat", args, 2);
        }
    }
    if (!have) {
        acc.val = emit_string_constant(ctx, "", 0);
    }
    return acc;
}

/* forward declarations for spec handling */
static FuncSpec *ensure_top_function(Ctx *ctx, DefDecl *f, Subst *subst);
static FuncSpec *ensure_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *me);
static FuncSpec *ensure_type_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *te);
static FuncSpec *ensure_method_spec_subst(Ctx *ctx, ModuleDecl *m, MethodEntry *me, Subst *subst);
static FuncSpec *ensure_type_method_spec_subst(Ctx *ctx, ModuleDecl *m, MethodEntry *te, Subst *subst);
static CVal call_generic_instance_method(Ctx *ctx, ModuleDecl *m, tyg_val self_val,
                                         MethodEntry *me, Expr **args, int argc, int line);
static CVal call_generic_type_method(Ctx *ctx, ModuleDecl *m, MethodEntry *te,
                                     Expr **args, int argc, int line);

static CVal call_spec(Ctx *ctx, FuncSpec *spec, tyg_val *args, int argc) {
    tyg_arg *targs = xcalloc((size_t)(argc > 0 ? argc : 1), sizeof(tyg_arg));
    for (int i = 0; i < argc; i++) targs[i] = tyg_arg_val(args[i]);
    tyg_val rv = tyg_call(ctx->p, spec->sig, tyg_direct(spec->sym), targs, argc, NULL, NULL);
    free(targs);
    CVal r;
    r.type = spec->ret_type;
    r.val = spec->ret_type.kind == TY_VOID ? 0 : rv;
    return r;
}

static CVal call_spec_env(Ctx *ctx, FuncSpec *spec, tyg_val *args, int argc, tyg_val env) {
    tyg_arg *targs = xcalloc((size_t)(argc + 1), sizeof(tyg_arg));
    for (int i = 0; i < argc; i++) targs[i] = tyg_arg_val(args[i]);
    targs[argc] = tyg_arg_val(env);
    tyg_val rv = tyg_call(ctx->p, spec->sig, tyg_direct(spec->sym), targs, argc + 1, NULL, NULL);
    free(targs);
    CVal r;
    r.type = spec->ret_type;
    r.val = spec->ret_type.kind == TY_VOID ? 0 : rv;
    return r;
}

/* ------------------------------------------------------------------ */
/* Calls and generics                                                 */
/* ------------------------------------------------------------------ */

static int forall_index(DefDecl *f, const char *name) {
    for (int i = 0; i < f->forall_count; i++) {
        if (strcmp(f->forall[i], name) == 0) return i;
    }
    return -1;
}

static void fill_missing_args(Ctx *ctx, FuncSpec *spec, ModuleDecl *m, bool has_self,
                              tyg_val self_val, tyg_val *vals, bool *provided, int line);

static void map_generic_arg_exprs(DefDecl *d, Expr **args, int argc, int line,
                                  Expr ***out_exprs, bool **out_provided,
                                  tyg_val **out_vals) {
    (void)line;
    int pc = d->param_count;
    Expr **exprs = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Expr *));
    bool *provided = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(bool));
    tyg_val *vals = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(tyg_val));
    int next_pos = 0;
    for (int a = 0; a < argc; a++) {
        Expr *arg = args[a];
        if (arg->kind == EX_NAMED_ARG) {
            int pi = -1;
            for (int i = 0; i < pc; i++) {
                if (strcmp(d->params[i].name, arg->u.named_arg.name) == 0) { pi = i; break; }
            }
            if (pi < 0) {
                fatal_line(arg->line, "unknown keyword argument '%s' for '%s'",
                           arg->u.named_arg.name, d->name);
            }
            if (provided[pi]) {
                fatal_line(arg->line, "duplicate argument '%s' for '%s'",
                           arg->u.named_arg.name, d->name);
            }
            exprs[pi] = arg->u.named_arg.value;
            provided[pi] = true;
        } else {
            while (next_pos < pc && (d->params[next_pos].keyword || provided[next_pos])) next_pos++;
            if (next_pos >= pc) {
                fatal_line(arg->line, "too many arguments for '%s': expected at most %d, got %d",
                           d->name, pc, argc);
            }
            exprs[next_pos] = arg;
            provided[next_pos] = true;
            next_pos++;
        }
    }
    *out_exprs = exprs;
    *out_provided = provided;
    *out_vals = vals;
}

static void validate_generic_constraints(Ctx *ctx, DefDecl *d, Subst *subst, int line) {
    for (int i = 0; i < d->forall_count; i++) {
        bool found = false;
        (void)subst_lookup(subst, d->forall[i], &found);
        if (!found) fatal_line(line, "cannot infer type variable '%s' in call to '%s'", d->forall[i], d->name);
    }
    for (int i = 0; i < d->constraint_count; i++) {
        Constraint *con = &d->constraints[i];
        bool found = false;
        Type actual = subst_lookup(subst, con->tvar, &found);
        if (!found) fatal_line(line, "constraint refers to unbound type variable '%s'", con->tvar);
        ModuleDecl *mixin = program_find_module(ctx->c->prog, con->mixin);
        if (!mixin) fatal_line(line, "constraint refers to unknown module '%s'", con->mixin);
        if (actual.kind != TY_MODULE && actual.kind != TY_TRAIT) {
            fatal_line(line, "constraint violation: %s does not include %s", type_str(actual), con->mixin);
        }
        ModuleDecl *actual_mod = program_find_module(ctx->c->prog, actual.name);
        if (!actual_mod || !module_includes(ctx->c, actual_mod, con->mixin, 0)) {
            fatal_line(line, "constraint violation: %s does not include %s", actual.name, con->mixin);
        }
    }
}

static Subst bind_generic_provided_args(Ctx *ctx, DefDecl *d, ModuleDecl *scope_mod,
                                        Expr **args, int argc, int line,
                                        tyg_val **out_vals, bool **out_provided) {
    Expr **exprs = NULL;
    bool *provided = NULL;
    tyg_val *vals = NULL;
    map_generic_arg_exprs(d, args, argc, line, &exprs, &provided, &vals);
    int pc = d->param_count;
    bool *done = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(bool));
    Subst subst;
    memset(&subst, 0, sizeof(subst));
    for (int i = 0; i < pc; i++) {
        if (!provided[i]) continue;
        Param *p = &d->params[i];
        if (forall_index(d, p->type_name) >= 0) {
            bool found = false;
            Type bound = subst_lookup(&subst, p->type_name, &found);
            CVal v;
            if (found) {
                v = compile_expr(ctx, exprs[i], &bound);
            } else {
                v = compile_expr_raw(ctx, exprs[i]);
                if (v.type.kind == TY_VOID) {
                    fatal_line(exprs[i]->line, "cannot infer type variable '%s' from Void",
                               p->type_name);
                }
                subst_set(&subst, p->type_name, v.type);
            }
            vals[i] = v.val;
            done[i] = true;
        }
    }
    for (int i = 0; i < pc; i++) {
        if (!provided[i] && d->params[i].default_expr == NULL) {
            fatal_line(line, "missing %sargument '%s' for '%s'",
                       d->params[i].keyword ? "keyword " : "", d->params[i].name, d->name);
        }
    }
    for (int i = 0; i < pc; i++) {
        if (!provided[i] || done[i]) continue;
        Param *p = &d->params[i];
        Type pt = resolve_decl_type(ctx->c, scope_mod, p->type_name, &subst, line);
        CVal v = compile_expr(ctx, exprs[i], &pt);
        vals[i] = v.val;
        done[i] = true;
    }
    free(exprs);
    free(done);
    validate_generic_constraints(ctx, d, &subst, line);
    *out_vals = vals;
    *out_provided = provided;
    return subst;
}

static CVal call_generic_function(Ctx *ctx, DefDecl *f, Expr **args, int argc, int line) {
    tyg_val *vals = NULL;
    bool *provided = NULL;
    Subst subst = bind_generic_provided_args(ctx, f, NULL, args, argc, line,
                                             &vals, &provided);
    FuncSpec *spec = ensure_top_function(ctx, f, &subst);
    fill_missing_args(ctx, spec, NULL, false, 0, vals, provided, line);
    CVal r = call_spec(ctx, spec, vals, f->param_count);
    free(vals);
    free(provided);
    return r;
}

/* ------------------------------------------------------------------ */
/* Method / type method calls                                         */
/* ------------------------------------------------------------------ */

static int find_param_index(DefDecl *d, const char *name) {
    for (int i = 0; i < d->param_count; i++) {
        if (strcmp(d->params[i].name, name) == 0) return i;
    }
    return -1;
}

static CVal compile_default_arg(Ctx *ctx, FuncSpec *spec, ModuleDecl *m, bool has_self,
                                tyg_val self_val, int index, tyg_val *bound, bool *provided,
                                int line) {
    DefDecl *d = spec->decl;
    Type expected = spec->param_types[index];
    ModuleDecl *saved_module = ctx->module;
    bool saved_has_self = ctx->has_self;
    tyg_local saved_self = ctx->self_local;
    const char *saved_scope = ctx->c->scope;
    Subst saved_subst = ctx->subst;
    int saved_vars = ctx->var_count;
    ctx->module = m;
    ctx->has_self = has_self;
    ctx->c->scope = m != NULL ? m->name : NULL;
    ctx->subst = spec->subst;
    if (has_self) {
        ctx->self_local = new_local(ctx);
        store_local(ctx, ctx->self_local, TYG_PTR, self_val);
    }
    for (int i = 0; i < d->param_count; i++) {
        if (i == index || !provided[i]) continue;
        tyg_local loc = new_local(ctx);
        store_local(ctx, loc, scalar_for_type(spec->param_types[i]), bound[i]);
        Var v;
        v.name = d->params[i].name;
        v.type = spec->param_types[i];
        v.has_local = true;
        v.local = loc;
        v.direct = 0;
        ctx_push_var(ctx, v);
    }
    CVal v = compile_expr(ctx, d->params[index].default_expr, &expected);
    ctx->var_count = saved_vars;
    ctx->module = saved_module;
    ctx->has_self = saved_has_self;
    ctx->self_local = saved_self;
    ctx->c->scope = saved_scope;
    ctx->subst = saved_subst;
    (void)line;
    return v;
}

static tyg_val *bind_call_args(Ctx *ctx, FuncSpec *spec, ModuleDecl *m,
                               tyg_val self_val, bool has_self,
                               Expr **args, int argc, int line, int *out_total) {
    DefDecl *d = spec->decl;
    int pc = spec->param_count;
    tyg_val *vals = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(tyg_val));
    bool *provided = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(bool));
    int next_pos = 0;
    for (int a = 0; a < argc; a++) {
        Expr *arg = args[a];
        if (arg->kind == EX_NAMED_ARG) {
            int pi = find_param_index(d, arg->u.named_arg.name);
            if (pi < 0) {
                fatal_line(arg->line, "unknown keyword argument '%s' for '%s'",
                           arg->u.named_arg.name, d->name);
            }
            if (provided[pi]) {
                fatal_line(arg->line, "duplicate argument '%s' for '%s'",
                           arg->u.named_arg.name, d->name);
            }
            CVal v = compile_expr(ctx, arg->u.named_arg.value, &spec->param_types[pi]);
            vals[pi] = v.val;
            provided[pi] = true;
        } else {
            while (next_pos < pc && (d->params[next_pos].keyword || provided[next_pos])) next_pos++;
            if (next_pos >= pc) {
                fatal_line(arg->line, "too many arguments for '%s': expected at most %d, got %d",
                           d->name, pc, argc);
            }
            CVal v = compile_expr(ctx, arg, &spec->param_types[next_pos]);
            vals[next_pos] = v.val;
            provided[next_pos] = true;
            next_pos++;
        }
    }
    for (int i = 0; i < pc; i++) {
        if (provided[i]) continue;
        if (d->params[i].default_expr == NULL) {
            fatal_line(line, "missing %sargument '%s' for '%s'",
                       d->params[i].keyword ? "keyword " : "", d->params[i].name, d->name);
        }
        CVal v = compile_default_arg(ctx, spec, m, has_self, self_val, i, vals, provided, line);
        vals[i] = v.val;
        provided[i] = true;
    }
    int total = pc + (has_self ? 1 : 0);
    tyg_val *out = xcalloc((size_t)(total > 0 ? total : 1), sizeof(tyg_val));
    if (has_self) out[0] = self_val;
    for (int i = 0; i < pc; i++) out[i + (has_self ? 1 : 0)] = vals[i];
    free(provided);
    free(vals);
    *out_total = total;
    return out;
}

static tyg_val *bind_call_args_with_proc(Ctx *ctx, FuncSpec *spec, ModuleDecl *m,
                                         tyg_val self_val, bool has_self,
                                         Expr **args, int argc, CVal proc_val,
                                         int line, int *out_total) {
    DefDecl *d = spec->decl;
    int pc = spec->param_count;
    tyg_val *vals = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(tyg_val));
    bool *provided = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(bool));
    int proc_index = pc - 1;
    int next_pos = 0;
    for (int a = 0; a < argc; a++) {
        Expr *arg = args[a];
        if (arg->kind == EX_NAMED_ARG) {
            int pi = find_param_index(d, arg->u.named_arg.name);
            if (pi < 0) {
                fatal_line(arg->line, "unknown keyword argument '%s' for '%s'",
                           arg->u.named_arg.name, d->name);
            }
            if (pi == proc_index || provided[pi]) {
                fatal_line(arg->line, "duplicate argument '%s' for '%s'",
                           arg->u.named_arg.name, d->name);
            }
            CVal v = compile_expr(ctx, arg->u.named_arg.value, &spec->param_types[pi]);
            vals[pi] = v.val;
            provided[pi] = true;
        } else {
            while (next_pos < pc && (d->params[next_pos].keyword || provided[next_pos])) next_pos++;
            if (next_pos >= proc_index) {
                fatal_line(arg->line, "too many arguments for '%s': expected at most %d, got %d",
                           d->name, proc_index, argc);
            }
            CVal v = compile_expr(ctx, arg, &spec->param_types[next_pos]);
            vals[next_pos] = v.val;
            provided[next_pos] = true;
            next_pos++;
        }
    }
    for (int i = 0; i < proc_index; i++) {
        if (provided[i]) continue;
        if (d->params[i].default_expr == NULL) {
            fatal_line(line, "missing %sargument '%s' for '%s'",
                       d->params[i].keyword ? "keyword " : "", d->params[i].name, d->name);
        }
        CVal v = compile_default_arg(ctx, spec, m, has_self, self_val, i, vals, provided, line);
        vals[i] = v.val;
        provided[i] = true;
    }
    vals[proc_index] = proc_val.val;
    provided[proc_index] = true;
    int total = pc + (has_self ? 1 : 0);
    tyg_val *out = xcalloc((size_t)(total > 0 ? total : 1), sizeof(tyg_val));
    if (has_self) out[0] = self_val;
    for (int i = 0; i < pc; i++) out[i + (has_self ? 1 : 0)] = vals[i];
    free(provided);
    free(vals);
    *out_total = total;
    return out;
}

static void check_method_visibility(Ctx *ctx, ModuleDecl *m, DefDecl *d, int line) {
    if (d->visibility == 0) return;
    if (ctx->module != NULL && strcmp(ctx->module->name, m->name) == 0) return;
    fatal_line(line, "%s method '%s.%s' is not accessible",
               d->visibility == 1 ? "private" : "protected", m->name, d->name);
}

static void fill_missing_args(Ctx *ctx, FuncSpec *spec, ModuleDecl *m, bool has_self,
                              tyg_val self_val, tyg_val *vals, bool *provided, int line) {
    DefDecl *d = spec->decl;
    for (int i = 0; i < spec->param_count; i++) {
        if (provided[i]) continue;
        if (d->params[i].default_expr == NULL) {
            fatal_line(line, "missing %sargument '%s' for '%s'",
                       d->params[i].keyword ? "keyword " : "", d->params[i].name, d->name);
        }
        CVal v = compile_default_arg(ctx, spec, m, has_self, self_val, i, vals, provided, line);
        vals[i] = v.val;
        provided[i] = true;
    }
}

static CVal call_generic_instance_method(Ctx *ctx, ModuleDecl *m, tyg_val self_val,
                                         MethodEntry *me, Expr **args, int argc, int line) {
    DefDecl *d = me->decl;
    tyg_val *vals = NULL;
    bool *provided = NULL;
    Subst subst = bind_generic_provided_args(ctx, d, m, args, argc, line, &vals, &provided);
    FuncSpec *spec = ensure_method_spec_subst(ctx, m, me, &subst);
    fill_missing_args(ctx, spec, m, true, self_val, vals, provided, line);
    tyg_val *full = xcalloc((size_t)(d->param_count + 1), sizeof(tyg_val));
    full[0] = self_val;
    for (int i = 0; i < d->param_count; i++) full[i + 1] = vals[i];
    CVal r = call_spec(ctx, spec, full, d->param_count + 1);
    free(full);
    free(vals);
    free(provided);
    return r;
}

static CVal call_generic_type_method(Ctx *ctx, ModuleDecl *m, MethodEntry *te,
                                     Expr **args, int argc, int line) {
    DefDecl *d = te->decl;
    tyg_val *vals = NULL;
    bool *provided = NULL;
    Subst subst = bind_generic_provided_args(ctx, d, m, args, argc, line, &vals, &provided);
    FuncSpec *spec = ensure_type_method_spec_subst(ctx, m, te, &subst);
    fill_missing_args(ctx, spec, m, false, 0, vals, provided, line);
    CVal r = call_spec(ctx, spec, vals, d->param_count);
    free(vals);
    free(provided);
    return r;
}

static int overload_find_named_param(DefDecl *d, const char *name);

static Expr *make_kw_string_expr(const char *text, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = EX_STRING;
    e->line = line;
    e->u.str_lit.count = 1;
    e->u.str_lit.parts = xcalloc(1, sizeof(StrLitPart));
    e->u.str_lit.parts[0].is_expr = false;
    e->u.str_lit.parts[0].text = xstrdup(text);
    return e;
}

static bool method_param_is_string_hash(Ctx *ctx, ModuleDecl *m, DefDecl *d, int pi) {
    if (pi < 0 || pi >= d->param_count) return false;
    const char *tn = d->params[pi].type_name;
    if (tn == NULL || strcmp(tn, "Hash") == 0) return false;
    const char *saved = ctx->c->scope;
    ctx->c->scope = m->name;
    bool ok = false;
    Type pt = resolve_type(ctx->c, tn, NULL, d->line);
    if (pt.kind == TY_HASH && pt.arg_count == 2 &&
        pt.args[0].kind == TY_STRING && pt.args[1].kind == TY_STRING) {
        ok = true;
    }
    ctx->c->scope = saved;
    return ok;
}

static bool pack_keyword_hash_arg(Ctx *ctx, ModuleDecl *m, MethodEntry *entries, int count,
                                  const char *name, Expr **args, int argc,
                                  Expr ***out_args, int *out_argc) {
    if (argc == 0) return false;
    int pos = 0;
    bool seen_named = false;
    for (int i = 0; i < argc; i++) {
        if (args[i]->kind == EX_NAMED_ARG) {
            seen_named = true;
        } else if (seen_named) {
            return false;
        } else {
            pos++;
        }
    }
    if (!seen_named) return false;
    for (int ei = 0; ei < count; ei++) {
        MethodEntry *me = &entries[ei];
        if (strcmp(me->name, name) != 0) continue;
        DefDecl *d = me->decl;
        if (d->param_count <= pos) continue;
        bool matches_param_name = false;
        for (int i = pos; i < argc; i++) {
            if (args[i]->kind != EX_NAMED_ARG) continue;
            if (overload_find_named_param(d, args[i]->u.named_arg.name) >= 0) {
                matches_param_name = true;
                break;
            }
        }
        if (matches_param_name) continue;
        if (!method_param_is_string_hash(ctx, m, d, pos)) continue;
        bool later_required = false;
        for (int pi = pos + 1; pi < d->param_count; pi++) {
            if (d->params[pi].default_expr == NULL) {
                later_required = true;
                break;
            }
        }
        if (later_required) continue;
        int named_count = argc - pos;
        Expr *hash = xcalloc(1, sizeof(Expr));
        hash->kind = EX_HASH_LIT;
        hash->line = args[pos]->line;
        hash->u.hash_lit.count = named_count;
        hash->u.hash_lit.keys = xcalloc((size_t)named_count, sizeof(Expr *));
        hash->u.hash_lit.values = xcalloc((size_t)named_count, sizeof(Expr *));
        for (int i = 0; i < named_count; i++) {
            Expr *arg = args[pos + i];
            hash->u.hash_lit.keys[i] = make_kw_string_expr(arg->u.named_arg.name, arg->line);
            hash->u.hash_lit.values[i] = arg->u.named_arg.value;
        }
        Expr **packed = xcalloc((size_t)(pos + 1), sizeof(Expr *));
        for (int i = 0; i < pos; i++) packed[i] = args[i];
        packed[pos] = hash;
        *out_args = packed;
        *out_argc = pos + 1;
        return true;
    }
    return false;
}

static CVal call_instance_method(Ctx *ctx, ModuleDecl *m, tyg_val self_val, const char *name,
                                 Expr **args, int argc, int line) {
    Expr **packed_args = NULL;
    int packed_argc = 0;
    if (pack_keyword_hash_arg(ctx, m, m->resolved_methods, m->resolved_method_count,
                              name, args, argc, &packed_args, &packed_argc)) {
        args = packed_args;
        argc = packed_argc;
    }
    MethodEntry *me = resolve_method_entry(ctx, m, m->resolved_methods,
                                           m->resolved_method_count, name, args, argc, line);
    if (!me) fatal_line(line, "module '%s' has no method '%s'", m->name, name);
    check_method_visibility(ctx, m, me->decl, line);
    if (me->decl->forall_count > 0) {
        CVal gr = call_generic_instance_method(ctx, m, self_val, me, args, argc, line);
        free(packed_args);
        return gr;
    }
    FuncSpec *spec = ensure_method_spec(ctx, m, me);
    int total = 0;
    tyg_val *vals = bind_call_args(ctx, spec, m, self_val, true, args, argc, line, &total);
    CVal r = call_spec(ctx, spec, vals, total);
    free(vals);
    free(packed_args);
    return r;
}

static CVal call_type_method(Ctx *ctx, ModuleDecl *m, const char *name, Expr **args, int argc, int line) {
    Expr **packed_args = NULL;
    int packed_argc = 0;
    if (pack_keyword_hash_arg(ctx, m, m->resolved_type_methods, m->resolved_type_method_count,
                              name, args, argc, &packed_args, &packed_argc)) {
        args = packed_args;
        argc = packed_argc;
    }
    MethodEntry *te = resolve_method_entry(ctx, m, m->resolved_type_methods,
                                           m->resolved_type_method_count, name, args, argc, line);
    if (!te) fatal_line(line, "module '%s' has no type method '%s'", m->name, name);
    check_method_visibility(ctx, m, te->decl, line);
    if (te->decl->forall_count > 0) {
        CVal gr = call_generic_type_method(ctx, m, te, args, argc, line);
        free(packed_args);
        return gr;
    }
    FuncSpec *spec = ensure_type_method_spec(ctx, m, te);
    int total = 0;
    tyg_val *vals = bind_call_args(ctx, spec, m, 0, false, args, argc, line, &total);
    CVal r = call_spec(ctx, spec, vals, total);
    free(vals);
    free(packed_args);
    return r;
}

static bool find_extended_method(Compiler *c, const char *name, int line,
                                 ModuleDecl **out_m, bool *out_is_type);
static CVal call_extended_instance(Ctx *ctx, ModuleDecl *m, const char *name,
                                   Expr **args, int argc, int line);

static CVal compile_new(Ctx *ctx, ModuleDecl *m, Expr **args, int argc, int line) {
    if (!m) fatal_line(line, "unknown module");
    if (module_is_trait(m)) {
        fatal_line(line, "trait module '%s' cannot be instantiated", m->name);
    }
    if (m->type_param_count > 0 && (m->type_args == NULL || m->type_arg_count == 0)) {
        fatal_line(line, "module '%s' is generic; instantiate it as %s(...).new",
                   m->name, m->name);
    }
    tyg_val tmp = new_local(ctx);
    tyg_val size_val = iconst(ctx, TYG_I64, m->struct_size);
    tyg_val args_alloc[1] = { size_val };
    tyg_val ptr = runtime_call(ctx, "stone_alloc", args_alloc, 1);
    store_local(ctx, tmp, TYG_PTR, ptr);
    emit_field_defaults(ctx, m, load_local(ctx, tmp, TYG_PTR));

    MethodEntry *init = resolve_method_entry(ctx, m, m->resolved_methods,
                                             m->resolved_method_count, "initialize",
                                             args, argc, line);
    if (!init) {
        if (argc != 0) fatal_line(line, "module '%s' has no initialize and takes no arguments", m->name);
        return cval(load_local(ctx, tmp, TYG_PTR), ty_module(m->name));
    }
    if (init->decl->forall_count > 0) fatal_line(line, "generic initialize is not supported");
    FuncSpec *spec = ensure_method_spec(ctx, m, init);
    int total = 0;
    tyg_val *vals = bind_call_args(ctx, spec, m, load_local(ctx, tmp, TYG_PTR), true,
                                   args, argc, line, &total);
    (void)call_spec(ctx, spec, vals, total);
    free(vals);
    return cval(load_local(ctx, tmp, TYG_PTR), ty_module(m->name));
}

/* ------------------------------------------------------------------ */
/* Expressions                                                        */
/* ------------------------------------------------------------------ */

static tyg_val load_field_from_ptr(Ctx *ctx, tyg_val ptr, ModuleDecl *m, int fi) {
    Type ft = resolve_decl_type(ctx->c, m, m->fields[fi].type_name, NULL, m->fields[fi].line);
    return tyg_load(ctx->p, scalar_for_type(ft), tyg_at_val(ptr, (int64_t)fi * 8));
}

static void store_field_to_ptr(Ctx *ctx, tyg_val ptr, ModuleDecl *m, int fi, CVal v) {
    Type ft = resolve_decl_type(ctx->c, m, m->fields[fi].type_name, NULL, m->fields[fi].line);
    CVal cv = coerce_value(ctx, v, ft, 0);
    tyg_store(ctx->p, tyg_at_val(ptr, (int64_t)fi * 8), cv.val);
}

static void emit_field_defaults(Ctx *ctx, ModuleDecl *m, tyg_val ptr) {
    bool any = false;
    for (int i = 0; i < m->field_count; i++) {
        if (m->fields[i].default_expr != NULL) { any = true; break; }
    }
    if (!any) return;
    ModuleDecl *saved_module = ctx->module;
    bool saved_has_self = ctx->has_self;
    tyg_local saved_self = ctx->self_local;
    const char *saved_scope = ctx->c->scope;
    Subst saved_subst = ctx->subst;
    Subst mod_subst;
    memset(&mod_subst, 0, sizeof(mod_subst));
    if (m->type_param_count > 0 && m->type_arg_count > 0) {
        for (int ti = 0; ti < m->type_param_count && ti < m->type_arg_count; ti++) {
            Type at = resolve_decl_type(ctx->c, m, m->type_args[ti], NULL, m->line);
            subst_set(&mod_subst, m->type_params[ti], at);
        }
    }
    ctx->module = m;
    ctx->has_self = true;
    ctx->c->scope = m->name;
    ctx->subst = mod_subst;
    ctx->self_local = new_local(ctx);
    store_local(ctx, ctx->self_local, TYG_PTR, ptr);
    for (int i = 0; i < m->field_count; i++) {
        Expr *de = m->fields[i].default_expr;
        if (de == NULL) continue;
        Type ft = resolve_decl_type(ctx->c, m, m->fields[i].type_name, NULL, de->line);
        CVal v = compile_expr(ctx, de, &ft);
        store_field_to_ptr(ctx, ptr, m, i, v);
    }
    ctx->module = saved_module;
    ctx->has_self = saved_has_self;
    ctx->self_local = saved_self;
    ctx->c->scope = saved_scope;
    ctx->subst = saved_subst;
    free(mod_subst.items);
}

static tyg_val current_self_ptr(Ctx *ctx, int line) {
    if (!ctx->has_self) fatal_line(line, "'self' and '@fields' are only available in instance methods");
    return load_local(ctx, ctx->self_local, TYG_PTR);
}

static CVal compile_call(Ctx *ctx, Expr *e) {
    const char *name = e->u.call.name;
    Expr **args = e->u.call.args;
    int argc = e->u.call.argc;
    if (strcmp(name, "Ok") == 0 || strcmp(name, "Err") == 0 || strcmp(name, "Some") == 0) {
        return compile_constructor(ctx, e, NULL);
    }
    if (strcmp(name, "raise") == 0) {
        if (argc > 1) fatal_line(e->line, "raise expects zero or one String argument");
        if (argc == 1) {
            CVal msg = compile_expr(ctx, args[0], &(Type){ TY_STRING, "String", NULL, 0 });
            tyg_val pargs[1] = { msg.val };
            (void)runtime_call(ctx, "stone_exc_raise", pargs, 1);
        } else {
            (void)runtime_call(ctx, "stone_exc_reraise", NULL, 0);
        }
        tyg_trap(ctx->p);
        return cval(0, ty_void());
    }
    if (strcmp(name, "panic") == 0) {
        if (argc != 1) fatal_line(e->line, "panic expects exactly one String argument");
        CVal msg = compile_expr(ctx, args[0], &(Type){ TY_STRING, "String", NULL, 0 });
        tyg_val pargs[1] = { msg.val };
        (void)runtime_call(ctx, "stone_panic", pargs, 1);
        tyg_trap(ctx->p);
        return cval(0, ty_void());
    }
    if (strcmp(name, "puts") == 0) {
        if (argc != 1) fatal_line(e->line, "puts expects exactly one argument");
        CVal v = compile_expr_raw(ctx, args[0]);
        tyg_val cargs[1];
        if (v.type.kind == TY_STRING || v.type.kind == TY_SYMBOL) {
            cargs[0] = v.val;
            (void)runtime_call(ctx, "stone_puts_str", cargs, 1);
        } else if (v.type.kind == TY_INT64) {
            cargs[0] = v.val;
            (void)runtime_call(ctx, "stone_puts_i64", cargs, 1);
        } else if (v.type.kind == TY_INT32) {
            cargs[0] = convert(ctx, TYG_SEXT, TYG_I64, v.val);
            (void)runtime_call(ctx, "stone_puts_i64", cargs, 1);
        } else if (v.type.kind == TY_FLOAT64) {
            cargs[0] = v.val;
            (void)runtime_call(ctx, "stone_puts_f64", cargs, 1);
        } else if (v.type.kind == TY_BOOL) {
            cargs[0] = v.val;
            (void)runtime_call(ctx, "stone_puts_bool", cargs, 1);
        } else {
            fatal_line(e->line, "puts cannot print type %s", type_str(v.type));
        }
        return cval(0, ty_void());
    }
    const char *qsep = NULL;
    for (const char *scan = name; (scan = strstr(scan, "::")) != NULL; scan += 2) {
        qsep = scan;
    }
    if (qsep != NULL) {
        char *modname = xstrndup(name, (size_t)(qsep - name));
        const char *fn = qsep + 2;
        ModuleDecl *qm = program_find_module(ctx->c->prog, modname);
        if (qm == NULL) {
            const char *scope = ctx->module ? ctx->module->name : ctx->c->scope;
            qm = find_module_scoped(ctx->c->prog, scope, modname);
        }
        free(modname);
        if (qm != NULL) {
            resolve_module(ctx->c, qm);
            if (strcmp(fn, "new") == 0) return compile_new(ctx, qm, args, argc, e->line);
            if (qm->type_param_count > 0) {
                fatal_line(e->line, "generic module '%s' requires type arguments", qm->name);
            }
            return call_type_method(ctx, qm, fn, args, argc, e->line);
        }
    }
    DefDecl *f = resolve_function_entry(ctx, name, args, argc, e->line);
    if (f != NULL) {
        if (f->forall_count > 0) return call_generic_function(ctx, f, args, argc, e->line);
        FuncSpec *spec = ensure_top_function(ctx, f, NULL);
        int total = 0;
        tyg_val *vals = bind_call_args(ctx, spec, NULL, 0, false, args, argc, e->line, &total);
        CVal r = call_spec(ctx, spec, vals, total);
        free(vals);
        return r;
    }
    if (ctx->has_self) {
        MethodEntry *me = find_resolved_method(ctx->module, name);
        if (me != NULL) {
            tyg_val selfp = current_self_ptr(ctx, e->line);
            return call_instance_method(ctx, ctx->module, selfp, name, args, argc, e->line);
        }
    }
    if (ctx->module == NULL) {
        ModuleDecl *ext = NULL;
        bool is_type = false;
        if (find_extended_method(ctx->c, name, e->line, &ext, &is_type)) {
            if (is_type) return call_type_method(ctx, ext, name, args, argc, e->line);
            return call_extended_instance(ctx, ext, name, args, argc, e->line);
        }
    }
    fatal_line(e->line, "unknown function '%s'", name);
}

static CVal apply_binary_values(Ctx *ctx, const char *op, CVal l, CVal r, int line) {
    if (strcmp(op, "+") == 0 && l.type.kind == TY_STRING && r.type.kind == TY_STRING) {
        tyg_val args[2] = { l.val, r.val };
        return cval(runtime_call(ctx, "stone_str_concat", args, 2), ty_string());
    }
    if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "===") == 0) {
        if (l.type.kind == TY_STRING && r.type.kind == TY_STRING) {
            tyg_val args[2] = { l.val, r.val };
            tyg_val eq = runtime_call(ctx, "stone_str_eq", args, 2);
            if (strcmp(op, "!=") == 0) eq = cmp(ctx, TYG_EQ, eq, iconst(ctx, TYG_I8, 0));
            return cval(eq, ty_bool());
        }
        if (l.type.kind == TY_SYMBOL && r.type.kind == TY_SYMBOL) {
            tyg_val args[2] = { l.val, r.val };
            tyg_val eq = runtime_call(ctx, "stone_str_eq", args, 2);
            if (strcmp(op, "!=") == 0) eq = cmp(ctx, TYG_EQ, eq, iconst(ctx, TYG_I8, 0));
            return cval(eq, ty_bool());
        }
    }
    if (!type_eq(l.type, r.type)) {
        fatal_line(line, "type mismatch in '%s': %s and %s", op, type_str(l.type), type_str(r.type));
    }
    Type t = l.type;
    if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "===") == 0) {
        int cond = (strcmp(op, "!=") == 0) ? TYG_NE : TYG_EQ;
        if (t.kind == TY_FLOAT64) cond = (strcmp(op, "!=") == 0) ? TYG_FNE : TYG_FEQ;
        return cval(cmp(ctx, cond, l.val, r.val), ty_bool());
    }
    if (strcmp(op, "<=>") == 0) {
        if (!is_numeric(t)) fatal_line(line, "'<=>' is not defined for %s", type_str(t));
        int gt = t.kind == TY_FLOAT64 ? TYG_FGT : TYG_SGT;
        int lt = t.kind == TY_FLOAT64 ? TYG_FLT : TYG_SLT;
        tyg_val is_gt = cmp(ctx, gt, l.val, r.val);
        tyg_val is_lt = cmp(ctx, lt, l.val, r.val);
        tyg_val one = iconst(ctx, TYG_I64, 1);
        tyg_val zero = iconst(ctx, TYG_I64, 0);
        tyg_val neg = iconst(ctx, TYG_I64, -1);
        return cval(tyg_select(ctx->p, is_gt, one, tyg_select(ctx->p, is_lt, neg, zero)), ty_int64());
    }
    if (strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
        if (!is_numeric(t)) fatal_line(line, "operator '%s' is not defined for %s", op, type_str(t));
        int cond = 0;
        if (t.kind == TY_FLOAT64) {
            cond = strcmp(op, "<") == 0 ? TYG_FLT : strcmp(op, "<=") == 0 ? TYG_FLE :
                   strcmp(op, ">") == 0 ? TYG_FGT : TYG_FGE;
        } else {
            cond = strcmp(op, "<") == 0 ? TYG_SLT : strcmp(op, "<=") == 0 ? TYG_SLE :
                   strcmp(op, ">") == 0 ? TYG_SGT : TYG_SGE;
        }
        return cval(cmp(ctx, cond, l.val, r.val), ty_bool());
    }
    if (strcmp(op, "**") == 0) {
        if (t.kind == TY_FLOAT64) {
            tyg_val args[2] = { l.val, r.val };
            return cval(runtime_call(ctx, "stone_pow_f64", args, 2), t);
        }
        if (t.kind != TY_INT64) fatal_line(line, "'**' is not supported for %s", type_str(t));
        tyg_val args[2] = { l.val, r.val };
        return cval(runtime_call(ctx, "stone_pow_int", args, 2), t);
    }
    if (strcmp(op, "&") == 0 || strcmp(op, "|") == 0 || strcmp(op, "^") == 0 ||
        strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0) {
        if (!is_int(t)) fatal_line(line, "operator '%s' is not defined for %s", op, type_str(t));
        int bop = strcmp(op, "&") == 0 ? TYG_AND : strcmp(op, "|") == 0 ? TYG_OR :
                  strcmp(op, "^") == 0 ? TYG_XOR : strcmp(op, "<<") == 0 ? TYG_SHL : TYG_ASHR;
        return cval(bin(ctx, bop, l.val, r.val), t);
    }
    if (!is_numeric(t)) fatal_line(line, "operator '%s' is not defined for %s", op, type_str(t));
    if (t.kind == TY_FLOAT64) {
        if (strcmp(op, "%") == 0) fatal_line(line, "'%' is not defined for Float64");
        int bop = strcmp(op, "+") == 0 ? TYG_FADD : strcmp(op, "-") == 0 ? TYG_FSUB :
                  strcmp(op, "*") == 0 ? TYG_FMUL : TYG_FDIV;
        return cval(bin(ctx, bop, l.val, r.val), t);
    }
    int bop = strcmp(op, "+") == 0 ? TYG_ADD : strcmp(op, "-") == 0 ? TYG_SUB :
              strcmp(op, "*") == 0 ? TYG_MUL : strcmp(op, "/") == 0 ? TYG_SDIV : TYG_SREM;
    return cval(bin(ctx, bop, l.val, r.val), t);
}

static bool is_int_lit_expr(Expr *e) { return e->kind == EX_INT; }

static CVal compile_binary(Ctx *ctx, Expr *e) {
    const char *op = e->u.binary.op;
    if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
        CVal left = compile_expr(ctx, e->u.binary.left, &(Type){ TY_BOOL, "Bool", NULL, 0 });
        tyg_local tmp = new_local(ctx);
        if (strcmp(op, "&&") == 0) {
            tyg_if(ctx->p, left.val);
            CVal right = compile_expr(ctx, e->u.binary.right, &(Type){ TY_BOOL, "Bool", NULL, 0 });
            store_local(ctx, tmp, TYG_I8, right.val);
            tyg_else(ctx->p);
            store_local(ctx, tmp, TYG_I8, iconst(ctx, TYG_I8, 0));
            tyg_endif(ctx->p);
        } else {
            tyg_if(ctx->p, left.val);
            store_local(ctx, tmp, TYG_I8, iconst(ctx, TYG_I8, 1));
            tyg_else(ctx->p);
            CVal right = compile_expr(ctx, e->u.binary.right, &(Type){ TY_BOOL, "Bool", NULL, 0 });
            store_local(ctx, tmp, TYG_I8, right.val);
            tyg_endif(ctx->p);
        }
        return cval(load_local(ctx, tmp, TYG_I8), ty_bool());
    }
    CVal l, r;
    if (is_int_lit_expr(e->u.binary.left) && !is_int_lit_expr(e->u.binary.right)) {
        r = compile_expr_raw(ctx, e->u.binary.right);
        if (is_int(r.type)) l = compile_expr(ctx, e->u.binary.left, &r.type);
        else l = compile_expr_raw(ctx, e->u.binary.left);
    } else {
        l = compile_expr_raw(ctx, e->u.binary.left);
        if (is_int_lit_expr(e->u.binary.right) && is_int(l.type)) {
            r = compile_expr(ctx, e->u.binary.right, &l.type);
        } else {
            r = compile_expr_raw(ctx, e->u.binary.right);
        }
    }
    return apply_binary_values(ctx, op, l, r, e->line);
}

static bool def_params_all_optional(DefDecl *d) {
    if (d == NULL) return false;
    for (int i = 0; i < d->param_count; i++) {
        if (d->params[i].default_expr == NULL) return false;
    }
    return true;
}

static CVal compile_ident(Ctx *ctx, Expr *e) {
    Var *v = ctx_find_var(ctx, e->u.ident.name);
    if (v == NULL && strcmp(e->u.ident.name, "None") == 0) {
        fatal_line(e->line, "None requires an expected Option(T) type context");
    }
    if (v != NULL) {
        if (v->has_local) {
            return cval(load_local(ctx, v->local, scalar_for_type(v->type)), v->type);
        }
        return cval(v->direct, v->type);
    }
    /* Ruby-like zero-argument call without parentheses. Locals shadow functions. */
    if (function_has_zero_arg_overload(ctx->c->prog, e->u.ident.name)) {
        DefDecl *f = resolve_function_entry(ctx, e->u.ident.name, NULL, 0, e->line);
        if (f != NULL && f->forall_count == 0) {
            FuncSpec *spec = ensure_top_function(ctx, f, NULL);
            if (f->param_count == 0) return call_spec(ctx, spec, NULL, 0);
            int total = 0;
            tyg_val *vals = bind_call_args(ctx, spec, NULL, 0, false, NULL, 0, e->line, &total);
            CVal r = call_spec(ctx, spec, vals, total);
            free(vals);
            return r;
        }
    }
    if (ctx->has_self) {
        MethodEntry *me = find_resolved_method(ctx->module, e->u.ident.name);
        if (me != NULL &&
            method_has_zero_arg_overload(ctx->module, ctx->module->resolved_methods,
                                         ctx->module->resolved_method_count, e->u.ident.name)) {
            tyg_val selfp = current_self_ptr(ctx, e->line);
            return call_instance_method(ctx, ctx->module, selfp, e->u.ident.name, NULL, 0, e->line);
        }
    }
    if (ctx->module == NULL) {
        ModuleDecl *ext = NULL;
        bool is_type = false;
        if (find_extended_method(ctx->c, e->u.ident.name, e->line, &ext, &is_type)) {
            if (is_type) {
                MethodEntry *te = find_resolved_type_method(ext, e->u.ident.name);
                if (te->decl->forall_count == 0 &&
                    (te->decl->param_count == 0 || def_params_all_optional(te->decl))) {
                    return call_type_method(ctx, ext, e->u.ident.name, NULL, 0, e->line);
                }
            } else {
                MethodEntry *me = find_resolved_method(ext, e->u.ident.name);
                if (me != NULL &&
                    method_has_zero_arg_overload(ext, ext->resolved_methods,
                                                 ext->resolved_method_count, e->u.ident.name)) {
                    return call_extended_instance(ctx, ext, e->u.ident.name, NULL, 0, e->line);
                }
            }
        }
    }
    fatal_line(e->line, "unknown variable '%s'", e->u.ident.name);
}

static void emit_panic_message(Ctx *ctx, const char *message) {
    tyg_val msg = emit_string_constant(ctx, message, (int64_t)strlen(message));
    tyg_val pargs[1] = { msg };
    (void)runtime_call(ctx, "stone_panic", pargs, 1);
    tyg_trap(ctx->p);
}

static tyg_val result_box_tag(Ctx *ctx, CVal base) {
    tyg_val args[1] = { base.val };
    return runtime_call(ctx, "stone_result_tag", args, 1);
}

static CVal result_box_extract(Ctx *ctx, CVal base, int expected_tag, Type payload_type,
                               const char *panic_message) {
    tyg_val tag = result_box_tag(ctx, base);
    tyg_val ok = cmp(ctx, TYG_EQ, tag, iconst(ctx, TYG_I32, expected_tag));
    tyg_if_not(ctx->p, ok);
    emit_panic_message(ctx, panic_message);
    tyg_endif(ctx->p);
    tyg_val args[1] = { base.val };
    tyg_val bits = runtime_call(ctx, "stone_result_payload", args, 1);
    return decode_payload(ctx, bits, payload_type);
}

static CVal compile_result_method(Ctx *ctx, CVal base, const char *name, int argc, int line) {
    if (argc != 0) fatal_line(line, "Result method '%s' takes no arguments", name);
    if (strcmp(name, "ok?") == 0) {
        return cval(cmp(ctx, TYG_EQ, result_box_tag(ctx, base), iconst(ctx, TYG_I32, 0)), ty_bool());
    }
    if (strcmp(name, "err?") == 0) {
        return cval(cmp(ctx, TYG_EQ, result_box_tag(ctx, base), iconst(ctx, TYG_I32, 1)), ty_bool());
    }
    if (strcmp(name, "value") == 0 || strcmp(name, "unwrap") == 0) {
        return result_box_extract(ctx, base, 0, base.type.args[0], "unwrap on Err");
    }
    if (strcmp(name, "error") == 0 || strcmp(name, "unwrap_err") == 0) {
        return result_box_extract(ctx, base, 1, base.type.args[1], "unwrap_err on Ok");
    }
    fatal_line(line, "unknown Result method '%s'", name);
}

static CVal compile_option_method(Ctx *ctx, CVal base, const char *name, int argc, int line) {
    if (argc != 0) fatal_line(line, "Option method '%s' takes no arguments", name);
    if (strcmp(name, "some?") == 0) {
        return cval(cmp(ctx, TYG_EQ, result_box_tag(ctx, base), iconst(ctx, TYG_I32, 0)), ty_bool());
    }
    if (strcmp(name, "none?") == 0) {
        return cval(cmp(ctx, TYG_EQ, result_box_tag(ctx, base), iconst(ctx, TYG_I32, 1)), ty_bool());
    }
    if (strcmp(name, "value") == 0 || strcmp(name, "unwrap") == 0) {
        return result_box_extract(ctx, base, 0, base.type.args[0], "unwrap on None");
    }
    fatal_line(line, "unknown Option method '%s'", name);
}

static CVal compile_std_call(Ctx *ctx, const StdFunctionDef *def, Expr **args, int argc, int line) {
    if (argc != def->nparams) {
        fatal_line(line, "%s expects %d argument(s), got %d", def->name, def->nparams, argc);
    }
    Type ret = resolve_type(ctx->c, def->ret_type, NULL, line);
    tyg_val *vals = xcalloc((size_t)(argc > 0 ? argc : 1), sizeof(tyg_val));
    for (int i = 0; i < argc; i++) {
        Type pt = resolve_type(ctx->c, def->param_types[i], NULL, line);
        CVal v = compile_expr(ctx, args[i], &pt);
        vals[i] = v.val;
    }
    tyg_val call = runtime_call(ctx, def->c_name, vals, argc);
    free(vals);
    if (ret.kind == TY_VOID) return cval(0, ret);
    return cval(call, ret);
}

static CVal compile_string_method(Ctx *ctx, CVal base, const char *name, Expr **args, int argc, int line) {
    if (strcmp(name, "length") == 0 || strcmp(name, "size") == 0) {
        if (argc != 0) fatal_line(line, "String#%s takes no arguments", name);
        tyg_val a[1] = { base.val };
        return cval(runtime_call(ctx, "stone_str_len", a, 1), ty_int64());
    }
    if (strcmp(name, "byte_at") == 0) {
        if (argc != 1) fatal_line(line, "String#byte_at expects 1 argument");
        CVal idx = compile_expr(ctx, args[0], &(Type){ TY_INT64, "Int64", NULL, 0 });
        tyg_val a[2] = { base.val, idx.val };
        return cval(runtime_call(ctx, "stone_sm_byte_at", a, 2), ty_int64());
    }
    if (strcmp(name, "hash") == 0) {
        if (argc != 0) fatal_line(line, "String#hash takes no arguments");
        tyg_val a[1] = { base.val };
        return cval(runtime_call(ctx, "stone_str_hash", a, 1), ty_int64());
    }
    if (strcmp(name, "substring") == 0) {
        if (argc != 2) fatal_line(line, "String#substring expects 2 arguments");
        CVal start = compile_expr(ctx, args[0], &(Type){ TY_INT64, "Int64", NULL, 0 });
        CVal len = compile_expr(ctx, args[1], &(Type){ TY_INT64, "Int64", NULL, 0 });
        tyg_val a[3] = { base.val, start.val, len.val };
        return cval(runtime_call(ctx, "stone_sm_substring", a, 3), ty_string());
    }
    if (strcmp(name, "contains") == 0 || strcmp(name, "starts_with") == 0 || strcmp(name, "ends_with") == 0) {
        if (argc != 1) fatal_line(line, "String#%s expects 1 String argument", name);
        CVal needle = compile_expr(ctx, args[0], &(Type){ TY_STRING, "String", NULL, 0 });
        const char *rt = strcmp(name, "contains") == 0 ? "stone_sm_contains" :
                         strcmp(name, "starts_with") == 0 ? "stone_sm_starts_with" : "stone_sm_ends_with";
        tyg_val a[2] = { base.val, needle.val };
        return cval(runtime_call(ctx, rt, a, 2), ty_bool());
    }
    if (strcmp(name, "index_of") == 0) {
        if (argc != 1) fatal_line(line, "String#index_of expects 1 String argument");
        CVal needle = compile_expr(ctx, args[0], &(Type){ TY_STRING, "String", NULL, 0 });
        tyg_val a[2] = { base.val, needle.val };
        return cval(runtime_call(ctx, "stone_sm_index_of", a, 2), ty_int64());
    }
    if (strcmp(name, "strip") == 0) {
        if (argc != 0) fatal_line(line, "String#strip takes no arguments");
        tyg_val a[1] = { base.val };
        return cval(runtime_call(ctx, "stone_sm_strip", a, 1), ty_string());
    }
    if (strcmp(name, "blank?") == 0) {
        if (argc != 0) fatal_line(line, "String#blank? takes no arguments");
        tyg_val a[1] = { base.val };
        return cval(runtime_call(ctx, "stone_sm_blank", a, 1), ty_bool());
    }
    if (strcmp(name, "collapse_ws") == 0) {
        if (argc != 0) fatal_line(line, "String#collapse_ws takes no arguments");
        tyg_val a[1] = { base.val };
        return cval(runtime_call(ctx, "stone_sm_collapse_ws", a, 1), ty_string());
    }
    if (strcmp(name, "downcase") == 0) {
        if (argc != 0) fatal_line(line, "String#downcase takes no arguments");
        tyg_val a[1] = { base.val };
        return cval(runtime_call(ctx, "stone_sm_downcase", a, 1), ty_string());
    }
    if (strcmp(name, "to_i") == 0) {
        if (argc != 0) fatal_line(line, "String#to_i takes no arguments");
        tyg_val a[1] = { base.val };
        return cval(runtime_call(ctx, "stone_sm_to_i", a, 1), ty_int64());
    }
    fatal_line(line, "String has no method '%s'", name);
    return cval(0, ty_void());
}

static char *expr_type_name(Expr *e) {
    if (e->kind == EX_IDENT) return xstrdup(e->u.ident.name);
    if (e->kind == EX_CALL) {
        StrBuf sb;
        sb_init(&sb);
        sb_puts(&sb, e->u.call.name);
        sb_putc(&sb, '(');
        for (int i = 0; i < e->u.call.argc; i++) {
            if (i > 0) sb_putc(&sb, ',');
            char *arg = expr_type_name(e->u.call.args[i]);
            sb_puts(&sb, arg);
        }
        sb_putc(&sb, ')');
        return sb_take(&sb);
    }
    fatal_line(e->line, "expected a type name in generic module arguments");
}

static void resolve_type_expr(Ctx *ctx, Expr *e, Type *out, int line) {
    if (e->kind == EX_IDENT) {
        *out = resolve_type(ctx->c, e->u.ident.name, &ctx->subst, line);
        return;
    }
    if (e->kind == EX_CALL) {
        char *tn = expr_type_name(e);
        *out = resolve_type(ctx->c, tn, &ctx->subst, line);
        free(tn);
        return;
    }
    fatal_line(e->line, "is_a? expects a module or trait type name");
}

static CVal compile_array_constructor(Ctx *ctx, Expr *type_call, Expr **args, int argc, int line) {
    if (type_call->u.call.argc != 1) {
        fatal_line(type_call->line, "Array expects 1 type argument, got %d", type_call->u.call.argc);
    }
    Type elem;
    resolve_type_expr(ctx, type_call->u.call.args[0], &elem, type_call->line);
    if (elem.kind == TY_VOID) fatal_line(line, "Array element type cannot be Void");
    if (argc > 2) fatal_line(line, "Array.new expects at most 2 arguments, got %d", argc);
    if (argc == 0) {
        tyg_val arr = runtime_call(ctx, "stone_array_new", NULL, 0);
        return cval(arr, ty_array(elem));
    }

    Type int_type = ty_int64();
    CVal length = compile_expr(ctx, args[0], &int_type);
    CVal fill;
    if (argc == 2) {
        fill = compile_expr(ctx, args[1], &elem);
        fill = coerce_value(ctx, fill, elem, args[1]->line);
    } else if (elem.kind == TY_INT64) {
        fill = cval(iconst(ctx, TYG_I64, 0), elem);
    } else if (elem.kind == TY_INT32) {
        fill = cval(iconst(ctx, TYG_I32, 0), elem);
    } else if (elem.kind == TY_FLOAT64) {
        fill = cval(tyg_fconst(ctx->p, TYG_F64, 0.0), elem);
    } else if (elem.kind == TY_BOOL) {
        fill = cval(iconst(ctx, TYG_I8, 0), elem);
    } else if (elem.kind == TY_STRING || elem.kind == TY_SYMBOL) {
        tyg_val empty = runtime_call(ctx, "stone_str_empty", NULL, 0);
        fill = cval(empty, elem);
    } else {
        fatal_line(line, "Array(%s).new requires an initial value", type_str(elem));
    }

    tyg_val fill_bits = encode_payload(ctx, fill);
    tyg_val cargs[2] = { length.val, fill_bits };
    bool primitive = elem.kind == TY_INT64 || elem.kind == TY_INT32 ||
                     elem.kind == TY_FLOAT64 || elem.kind == TY_BOOL;
    const char *allocfn = primitive ? "stone_array_with_len_atomic" : "stone_array_with_len";
    tyg_val arr = runtime_call(ctx, allocfn, cargs, 2);
    return cval(arr, ty_array(elem));
}

static CVal compile_is_a(Ctx *ctx, CVal base, Expr **args, int argc, int line) {
    if (argc != 1) fatal_line(line, "is_a? expects exactly one type argument");
    Type target;
    resolve_type_expr(ctx, args[0], &target, line);
    if (base.type.kind == TY_MODULE) {
        ModuleDecl *bm = program_find_module(ctx->c->prog, base.type.name);
        if (!bm) fatal_line(line, "unknown module type '%s'", base.type.name);
        bool result = false;
        if (target.kind == TY_TRAIT) {
            result = module_includes(ctx->c, bm, target.name, 0);
        } else if (target.kind == TY_MODULE) {
            result = strcmp(base.type.name, target.name) == 0;
        } else {
            fatal_line(line, "is_a? argument must be a module or trait type, got %s", type_str(target));
        }
        return cval(iconst(ctx, TYG_I8, result ? 1 : 0), ty_bool());
    }
    if (base.type.kind != TY_TRAIT) {
        fatal_line(line, "is_a? requires a module or trait value, got %s", type_str(base.type));
    }
    ModuleDecl *src = program_find_module(ctx->c->prog, base.type.name);
    if (!src) fatal_line(line, "unknown trait '%s'", base.type.name);
    tyg_val tid_args[1] = { base.val };
    tyg_val tid = runtime_call(ctx, "stone_trait_type", tid_args, 1);
    if (target.kind == TY_MODULE) {
        ModuleDecl *tm = program_find_module(ctx->c->prog, target.name);
        if (!tm) fatal_line(line, "unknown module type '%s'", target.name);
        tyg_val eq = cmp(ctx, TYG_EQ, tid, iconst(ctx, TYG_I64, (int64_t)tm->type_id));
        return cval(eq, ty_bool());
    }
    if (target.kind == TY_TRAIT) {
        tyg_local res = new_local(ctx);
        store_local(ctx, res, TYG_I8, iconst(ctx, TYG_I8, 0));
        int total = ctx->c->prog->module_count;
        for (int i = 0; i < total; i++) {
            ModuleDecl *m = ctx->c->prog->modules[i];
            if (module_is_trait(m)) continue;
            if (m->type_param_count > 0 && (m->type_args == NULL || m->type_arg_count == 0)) continue;
            if (!module_includes(ctx->c, m, src->name, 0)) continue;
            if (!module_includes(ctx->c, m, target.name, 0)) continue;
            tyg_val eq = cmp(ctx, TYG_EQ, tid, iconst(ctx, TYG_I64, (int64_t)m->type_id));
            tyg_val old = load_local(ctx, res, TYG_I8);
            store_local(ctx, res, TYG_I8, bin(ctx, TYG_OR, old, eq));
        }
        return cval(load_local(ctx, res, TYG_I8), ty_bool());
    }
    fatal_line(line, "is_a? argument must be a module or trait type, got %s", type_str(target));
    return cval(0, ty_bool());
}

static CVal compile_trait_dispatch(Ctx *ctx, CVal base, const char *name,
                                   Expr **args, int argc, int line) {
    ModuleDecl *trait = program_find_module(ctx->c->prog, base.type.name);
    if (!trait) fatal_line(line, "unknown trait '%s'", base.type.name);
    resolve_module(ctx->c, trait);
    MethodEntry *te = resolve_method_entry(ctx, trait, trait->resolved_methods,
                                           trait->resolved_method_count, name, args, argc, line);
    if (!te) fatal_line(line, "trait '%s' has no method '%s'", trait->name, name);
    check_method_visibility(ctx, trait, te->decl, line);
    if (te->decl->forall_count > 0) {
        fatal_line(line, "generic trait methods are not supported");
    }
    ModuleDecl *owner = te->owner != NULL ? te->owner : trait;
    Type ret = resolve_owner_type(ctx->c, owner, te->decl->return_type, te->decl->line);
    ModuleDecl **impls = NULL;
    int impl_count = 0;
    int total_modules = ctx->c->prog->module_count;
    for (int i = 0; i < total_modules; i++) {
        ModuleDecl *m = ctx->c->prog->modules[i];
        if (module_is_trait(m)) continue;
        if (m->type_param_count > 0 && (m->type_args == NULL || m->type_arg_count == 0)) continue;
        if (!module_includes(ctx->c, m, trait->name, 0)) continue;
        impls = xrealloc(impls, sizeof(ModuleDecl *) * (size_t)(impl_count + 1));
        impls[impl_count++] = m;
    }
    if (impl_count == 0) {
        fatal_line(line, "trait '%s' has no implementing modules", trait->name);
    }
    tyg_val tid_args[1] = { base.val };
    tyg_val tid = runtime_call(ctx, "stone_trait_type", tid_args, 1);
    tyg_val data = runtime_call(ctx, "stone_trait_data", tid_args, 1);
    tyg_local result_local = 0;
    if (ret.kind != TY_VOID) {
        result_local = new_local(ctx);
        CVal z = zero_value(ctx, ret);
        store_local(ctx, result_local, scalar_for_type(ret), z.val);
    }
    int64_t *values = xcalloc((size_t)impl_count, sizeof(int64_t));
    int *cases = xcalloc((size_t)impl_count, sizeof(int));
    for (int i = 0; i < impl_count; i++) {
        values[i] = (int64_t)impls[i]->type_id;
        cases[i] = i;
    }
    tyg_switch(ctx->p, tid, impl_count, values, cases, impl_count);
    for (int i = 0; i < impl_count; i++) {
        tyg_case(ctx->p, i);
        ModuleDecl *impl = impls[i];
        MethodEntry *ime = NULL;
        ModuleDecl *te_owner = te->owner != NULL ? te->owner : trait;
        for (int rj = 0; rj < impl->resolved_method_count; rj++) {
            MethodEntry *cand = &impl->resolved_methods[rj];
            if (strcmp(cand->name, name) != 0) continue;
            ModuleDecl *cand_owner = cand->owner != NULL ? cand->owner : impl;
            if (defs_match_signature(ctx->c, te_owner, te->decl, cand_owner, cand->decl)) {
                ime = cand;
                break;
            }
        }
        if (!ime || ime->decl->is_abstract) {
            fatal_line(line, "trait method '%s#%s' is not implemented by '%s'", trait->name, name, impl->name);
        }
        if (ime->decl->forall_count > 0) fatal_line(line, "generic trait methods are not supported");
        FuncSpec *spec = ensure_method_spec(ctx, impl, ime);
        int full_count = 0;
        tyg_val *vals = bind_call_args(ctx, spec, impl, data, true, args, argc, line, &full_count);
        CVal r = call_spec(ctx, spec, vals, full_count);
        free(vals);
        if (ret.kind != TY_VOID) {
            CVal cv = coerce_value(ctx, r, ret, line);
            store_local(ctx, result_local, scalar_for_type(ret), cv.val);
        }
    }
    tyg_default(ctx->p);
    emit_panic_message(ctx, "trait dispatch: unknown implementation");
    tyg_trap(ctx->p);
    tyg_endswitch(ctx->p);
    free(values);
    free(cases);
    free(impls);
    if (ret.kind == TY_VOID) return cval(0, ty_void());
    return cval(load_local(ctx, result_local, scalar_for_type(ret)), ret);
}

static CVal compile_member(Ctx *ctx, Expr *e) {
    Expr *obj = e->u.member.obj;
    const char *name = e->u.member.name;
    Expr **args = e->u.member.args;
    int argc = e->u.member.argc;

    if (obj->kind == EX_CALL && strcmp(obj->u.call.name, "Array") == 0 &&
        strcmp(name, "new") == 0 && ctx_find_var(ctx, "Array") == NULL) {
        return compile_array_constructor(ctx, obj, args, argc, e->line);
    }
    if (obj->kind == EX_CALL) {
        const char *scope = ctx->module ? ctx->module->name : ctx->c->scope;
        ModuleDecl *tmpl = find_module_scoped(ctx->c->prog, scope, obj->u.call.name);
        if (tmpl != NULL && tmpl->type_param_count > 0) {
            int n = obj->u.call.argc;
            if (n != tmpl->type_param_count) {
                fatal_line(obj->line, "module '%s' expects %d type argument(s), got %d",
                           tmpl->name, tmpl->type_param_count, n);
            }
            char **canon = xcalloc((size_t)n, sizeof(char *));
            for (int i = 0; i < n; i++) {
                char *tn = expr_type_name(obj->u.call.args[i]);
                Type t = resolve_type(ctx->c, tn, &ctx->subst, obj->line);
                free(tn);
                if (t.kind == TY_MODULE || t.kind == TY_TRAIT) {
                    canon[i] = (t.name[0] == ':') ? xstrdup(t.name) : xasprintf("::%s", t.name);
                } else {
                    canon[i] = xstrdup(type_str(t));
                }
            }
            ModuleDecl *inst = instantiate_generic_module(ctx->c, tmpl, canon, n, obj->line);
            resolve_module(ctx->c, inst);
            if (strcmp(name, "new") == 0) return compile_new(ctx, inst, args, argc, e->line);
            return call_type_method(ctx, inst, name, args, argc, e->line);
        }
    }
    if (obj->kind == EX_IDENT && ctx_find_var(ctx, obj->u.ident.name) == NULL) {
        bool subst_found = false;
        Type subst_type = subst_lookup(&ctx->subst, obj->u.ident.name, &subst_found);
        if (subst_found && subst_type.kind == TY_MODULE) {
            ModuleDecl *sm = program_find_module(ctx->c->prog, subst_type.name);
            if (sm != NULL) {
                resolve_module(ctx->c, sm);
                if (strcmp(name, "new") == 0) return compile_new(ctx, sm, args, argc, e->line);
                return call_type_method(ctx, sm, name, args, argc, e->line);
            }
        }
        char *full = xasprintf("%s.%s", obj->u.ident.name, name);
        const StdFunctionDef *sd = find_std_function(full);
        free(full);
        if (sd != NULL) {
            if (!e->u.member.parens && sd->nparams != 0) {
                fatal_line(e->line, "%s must be called with parentheses", sd->name);
            }
            return compile_std_call(ctx, sd, args, argc, e->line);
        }
        const char *scope = ctx->module ? ctx->module->name : ctx->c->scope;
        ModuleDecl *m = find_module_scoped(ctx->c->prog, scope, obj->u.ident.name);
        if (m != NULL) {
            resolve_module(ctx->c, m);
            if (strcmp(name, "new") == 0) return compile_new(ctx, m, args, argc, e->line);
            return call_type_method(ctx, m, name, args, argc, e->line);
        }
    }

    CVal base = compile_expr_raw(ctx, obj);
    if (strcmp(name, "is_a?") == 0 &&
        (base.type.kind == TY_MODULE || base.type.kind == TY_TRAIT)) {
        return compile_is_a(ctx, base, args, argc, e->line);
    }
    if (base.type.kind == TY_STRING) {
        return compile_string_method(ctx, base, name, args, argc, e->line);
    }
    if (base.type.kind == TY_SYMBOL) {
        if ((strcmp(name, "to_s") == 0 || strcmp(name, "to_string") == 0) && argc == 0) {
            return cval(base.val, ty_string());
        }
        fatal_line(e->line, "Symbol has no method '%s'", name);
    }
    if (base.type.kind == TY_ARRAY || base.type.kind == TY_SLICE || base.type.kind == TY_HASH) {
        return compile_collection_method(ctx, base, name, args, argc, e->line);
    }
    if (base.type.kind == TY_PROC) {
        if (strcmp(name, "call") != 0) fatal_line(e->line, "Proc has no method '%s'", name);
        return compile_proc_call(ctx, base, args, argc, e->line);
    }
    if (base.type.kind == TY_RESULT) {
        return compile_result_method(ctx, base, name, argc, e->line);
    }
    if (base.type.kind == TY_OPTION) {
        return compile_option_method(ctx, base, name, argc, e->line);
    }
    if (base.type.kind == TY_TRAIT) {
        return compile_trait_dispatch(ctx, base, name, args, argc, e->line);
    }
    if (base.type.kind != TY_MODULE) {
        fatal_line(e->line, "member '%s' is only supported on module, Result, or Option values, not %s",
                   name, type_str(base.type));
    }
    ModuleDecl *m = program_find_module(ctx->c->prog, base.type.name);
    if (!m) fatal_line(e->line, "unknown module type '%s'", base.type.name);
    /* Explicit methods shadow schema fields, matching Rails attribute methods
     * (used by rich-text/plain-text presentation accessors). Raw storage stays
     * reachable inside the model through @field and ORM generated methods. */
    MethodEntry *method = find_resolved_method(m, name);
    if (method != NULL) {
        return call_instance_method(ctx, m, base.val, name, args, argc, e->line);
    }
    int fi = field_index(m, name);
    if (fi >= 0 && argc == 0 && !e->u.member.parens) {
        return cval(load_field_from_ptr(ctx, base.val, m, fi),
                    resolve_decl_type(ctx->c, m, m->fields[fi].type_name, NULL, e->line));
    }
    if (fi >= 0) fatal_line(e->line, "field '%s.%s' is not callable", m->name, name);
    return call_instance_method(ctx, m, base.val, name, args, argc, e->line);
}

static bool find_extended_method(Compiler *c, const char *name, int line,
                                 ModuleDecl **out_m, bool *out_is_type) {
    ModuleDecl *found = NULL;
    bool found_type = false;
    for (int i = 0; i < c->prog->extend_count; i++) {
        const char *modname = c->prog->extends[i];
        ModuleDecl *m = program_find_module(c->prog, modname);
        if (!m) fatal_line(line, "top-level extend refers to unknown module '%s'", modname);
        bool is_type = find_resolved_type_method(m, name) != NULL;
        bool is_instance = !is_type && m->field_count == 0 && find_resolved_method(m, name) != NULL;
        if (!is_type && !is_instance) continue;
        if (found != NULL) {
            fatal_line(line, "ambiguous extended method '%s' in modules '%s' and '%s'",
                       name, found->name, m->name);
        }
        found = m;
        found_type = is_type;
    }
    if (found == NULL) return false;
    *out_m = found;
    *out_is_type = found_type;
    return true;
}

static CVal call_extended_instance(Ctx *ctx, ModuleDecl *m, const char *name,
                                   Expr **args, int argc, int line) {
    tyg_val size_v = iconst(ctx, TYG_I64, m->struct_size);
    tyg_val alloc_args[1] = { size_v };
    tyg_val ptr = runtime_call(ctx, "stone_alloc", alloc_args, 1);
    return call_instance_method(ctx, m, ptr, name, args, argc, line);
}

typedef struct NameList {
    char **items;
    int count;
    int cap;
} NameList;

static void name_list_add(NameList *nl, const char *name) {
    for (int i = 0; i < nl->count; i++) {
        if (strcmp(nl->items[i], name) == 0) return;
    }
    if (nl->count == nl->cap) {
        nl->cap = nl->cap ? nl->cap * 2 : 8;
        nl->items = xrealloc(nl->items, sizeof(char *) * (size_t)nl->cap);
    }
    nl->items[nl->count++] = xstrdup(name);
}

static void collect_names_expr(NameList *nl, Expr *e);
static void collect_names_stmt_list(NameList *nl, StmtList *list);

static void collect_names_stmt(NameList *nl, Stmt *s) {
    if (!s) return;
    switch (s->kind) {
        case ST_EXPR: collect_names_expr(nl, s->u.expr_stmt.expr); break;
        case ST_ASSIGN:
            collect_names_expr(nl, s->u.assign.target);
            collect_names_expr(nl, s->u.assign.value);
            break;
        case ST_RETURN:
            if (s->u.ret.has_value) collect_names_expr(nl, s->u.ret.value);
            break;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                collect_names_expr(nl, s->u.if_stmt.branches[i].cond);
                collect_names_stmt_list(nl, &s->u.if_stmt.branches[i].body);
            }
            if (s->u.if_stmt.has_else) collect_names_stmt_list(nl, &s->u.if_stmt.else_body);
            break;
        case ST_WHILE:
            collect_names_expr(nl, s->u.while_stmt.cond);
            collect_names_stmt_list(nl, &s->u.while_stmt.body);
            break;
        case ST_DO_WHILE:
            collect_names_expr(nl, s->u.do_while_stmt.cond);
            collect_names_stmt_list(nl, &s->u.do_while_stmt.body);
            break;
        case ST_LOOP: collect_names_stmt_list(nl, &s->u.loop_stmt.body); break;
        case ST_FOR_RANGE:
            collect_names_expr(nl, s->u.for_stmt.start);
            collect_names_expr(nl, s->u.for_stmt.end);
            collect_names_stmt_list(nl, &s->u.for_stmt.body);
            break;
        case ST_ITER:
            collect_names_expr(nl, s->u.iter_stmt.recv);
            for (int i = 0; i < s->u.iter_stmt.argc; i++) collect_names_expr(nl, s->u.iter_stmt.args[i]);
            collect_names_stmt_list(nl, &s->u.iter_stmt.body);
            break;
        case ST_CASE:
            collect_names_expr(nl, s->u.case_stmt.subject);
            for (int w = 0; w < s->u.case_stmt.when_count; w++) {
                for (int p = 0; p < s->u.case_stmt.whens[w].pattern_count; p++) {
                    collect_names_expr(nl, s->u.case_stmt.whens[w].patterns[p].expr);
                }
                collect_names_stmt_list(nl, &s->u.case_stmt.whens[w].body);
            }
            if (s->u.case_stmt.has_else) collect_names_stmt_list(nl, &s->u.case_stmt.else_body);
            break;
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            break;
        case ST_TRY:
            collect_names_stmt_list(nl, &s->u.try_stmt.body);
            collect_names_stmt_list(nl, &s->u.try_stmt.rescue_body);
            collect_names_stmt_list(nl, &s->u.try_stmt.ensure_body);
            break;
    }
}

static void collect_names_stmt_list(NameList *nl, StmtList *list) {
    for (int i = 0; i < list->count; i++) collect_names_stmt(nl, list->items[i]);
}

static void collect_names_expr(NameList *nl, Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EX_IDENT: name_list_add(nl, e->u.ident.name); break;
        case EX_STRING:
            for (int i = 0; i < e->u.str_lit.count; i++) {
                if (e->u.str_lit.parts[i].is_expr) collect_names_expr(nl, e->u.str_lit.parts[i].expr);
            }
            break;
        case EX_SYMBOL:
            break;
        case EX_UNARY: collect_names_expr(nl, e->u.unary.expr); break;
        case EX_BINARY:
            collect_names_expr(nl, e->u.binary.left);
            collect_names_expr(nl, e->u.binary.right);
            break;
        case EX_ASSIGN:
            collect_names_expr(nl, e->u.assign_expr.target);
            collect_names_expr(nl, e->u.assign_expr.value);
            break;
        case EX_CALL:
            for (int i = 0; i < e->u.call.argc; i++) collect_names_expr(nl, e->u.call.args[i]);
            break;
        case EX_MEMBER:
            collect_names_expr(nl, e->u.member.obj);
            for (int i = 0; i < e->u.member.argc; i++) collect_names_expr(nl, e->u.member.args[i]);
            break;
        case EX_TERNARY:
            collect_names_expr(nl, e->u.ternary.cond);
            collect_names_expr(nl, e->u.ternary.then_expr);
            collect_names_expr(nl, e->u.ternary.else_expr);
            break;
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                collect_names_expr(nl, e->u.if_expr.branches[i].cond);
                collect_names_stmt_list(nl, &e->u.if_expr.branches[i].body);
            }
            if (e->u.if_expr.has_else) collect_names_stmt_list(nl, &e->u.if_expr.else_body);
            break;
        case EX_CASE:
            collect_names_expr(nl, e->u.case_expr.subject);
            for (int w = 0; w < e->u.case_expr.when_count; w++) {
                for (int p = 0; p < e->u.case_expr.whens[w].pattern_count; p++) {
                    collect_names_expr(nl, e->u.case_expr.whens[w].patterns[p].expr);
                }
                collect_names_stmt_list(nl, &e->u.case_expr.whens[w].body);
            }
            if (e->u.case_expr.has_else) collect_names_stmt_list(nl, &e->u.case_expr.else_body);
            break;
        case EX_TRY: collect_names_expr(nl, e->u.try_expr.expr); break;
        case EX_BLOCK_CALL:
            collect_names_expr(nl, e->u.block_call.recv);
            for (int i = 0; i < e->u.block_call.argc; i++) collect_names_expr(nl, e->u.block_call.args[i]);
            collect_names_stmt_list(nl, &e->u.block_call.body);
            break;
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) collect_names_expr(nl, e->u.array_lit.items[i]);
            break;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                collect_names_expr(nl, e->u.hash_lit.keys[i]);
                collect_names_expr(nl, e->u.hash_lit.values[i]);
            }
            break;
        case EX_INDEX:
            collect_names_expr(nl, e->u.index_expr.obj);
            collect_names_expr(nl, e->u.index_expr.index);
            if (e->u.index_expr.slice_end) collect_names_expr(nl, e->u.index_expr.slice_end);
            break;
        case EX_NAMED_ARG:
            collect_names_expr(nl, e->u.named_arg.value);
            break;
        case EX_YIELD:
            for (int i = 0; i < e->u.yield_expr.argc; i++) collect_names_expr(nl, e->u.yield_expr.args[i]);
            break;
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_SELF:
        case EX_FIELD:
            break;
    }
}

static bool block_param_contains(char **params, int count, const char *name) {
    for (int i = 0; i < count; i++) {
        if (strcmp(params[i], name) == 0) return true;
    }
    return false;
}

static BlockSpec *build_block_spec(Ctx *ctx, Expr *e) {
    BlockSpec *b = xcalloc(1, sizeof(BlockSpec));
    b->params = e->u.block_call.params;
    b->param_count = e->u.block_call.param_count;
    b->body = &e->u.block_call.body;
    b->line = e->line;
    b->caller_module = ctx->module;
    b->caller_has_self = ctx->has_self;
    b->caller_scope = ctx->c->scope ? xstrdup(ctx->c->scope) : NULL;
    NameList nl;
    memset(&nl, 0, sizeof(nl));
    collect_names_stmt_list(&nl, b->body);
    for (int i = 0; i < nl.count; i++) {
        if (block_param_contains(b->params, b->param_count, nl.items[i])) continue;
        Var *v = ctx_find_var(ctx, nl.items[i]);
        if (!v) continue;
        b->captures = xrealloc(b->captures, sizeof(BlockCapture) * (size_t)(b->capture_count + 1));
        b->captures[b->capture_count].name = xstrdup(nl.items[i]);
        b->captures[b->capture_count].type = v->type;
        b->capture_count++;
    }
    b->self_slot = ctx->has_self ? b->capture_count : -1;
    return b;
}

static tyg_val prepare_block_env(Ctx *ctx, BlockSpec *b) {
    int slots = b->capture_count + (b->caller_has_self ? 1 : 0);
    if (slots == 0) return tyg_null(ctx->p);
    tyg_val size = iconst(ctx, TYG_I64, (int64_t)slots * 8);
    tyg_val a[1] = { size };
    tyg_val envp = runtime_call(ctx, "stone_alloc", a, 1);
    tyg_local envl = new_local(ctx);
    store_local(ctx, envl, TYG_PTR, envp);
    for (int i = 0; i < b->capture_count; i++) {
        Var *v = ctx_find_var(ctx, b->captures[i].name);
        if (!v) fatal("internal: block capture '%s' not found", b->captures[i].name);
        tyg_val val = v->has_local ? load_local(ctx, v->local, scalar_for_type(v->type)) : v->direct;
        tyg_store(ctx->p, tyg_at_val(envp, (int64_t)i * 8), val);
    }
    if (b->caller_has_self) {
        tyg_val selfv = current_self_ptr(ctx, b->line);
        tyg_store(ctx->p, tyg_at_val(envp, (int64_t)b->self_slot * 8), selfv);
    }
    return load_local(ctx, envl, TYG_PTR);
}

static void finish_block_env(Ctx *ctx, BlockSpec *b, tyg_val envp) {
    if (b->capture_count == 0) return;
    for (int i = 0; i < b->capture_count; i++) {
        Var *v = ctx_find_var(ctx, b->captures[i].name);
        if (!v || !v->has_local) continue;
        tyg_val val = tyg_load(ctx->p, scalar_for_type(v->type), tyg_at_val(envp, (int64_t)i * 8));
        store_local(ctx, v->local, scalar_for_type(v->type), val);
    }
}

static CVal invoke_block_spec(Ctx *ctx, FuncSpec *spec, tyg_val *prefix, int prefix_count,
                              Expr **args, int argc, BlockSpec *block, int line) {
    bool has_self = prefix_count > 0;
    tyg_val self_val = iconst(ctx, TYG_I64, 0);
    if (has_self) self_val = prefix[0];
    int total = 0;
    tyg_val *vals = bind_call_args(ctx, spec, spec->module, self_val, has_self,
                                   args, argc, line, &total);
    tyg_val env = prepare_block_env(ctx, block);
    CVal r = call_spec_env(ctx, spec, vals, total, env);
    finish_block_env(ctx, block, env);
    free(vals);
    return r;
}

static CVal compile_yield(Ctx *ctx, Expr *e, Type *expected) {
    BlockSpec *b = ctx->block;
    if (!b) fatal_line(e->line, "'yield' outside a block call");
    if (ctx->is_block_body) fatal_line(e->line, "'yield' inside a block is not supported");
    int argc = e->u.yield_expr.argc;
    tyg_val *vals = xcalloc((size_t)(argc > 0 ? argc : 1), sizeof(tyg_val));
    Type *types = xcalloc((size_t)(argc > 0 ? argc : 1), sizeof(Type));
    for (int i = 0; i < argc; i++) {
        CVal v = compile_expr(ctx, e->u.yield_expr.args[i], NULL);
        if (v.type.kind == TY_VOID) fatal_line(e->line, "cannot yield a Void value");
        vals[i] = v.val;
        types[i] = v.type;
    }
    if (b->param_count > argc) {
        fatal_line(e->line, "block expects %d parameter(s), but yield passes %d", b->param_count, argc);
    }
    if (b->param_count > 0) {
        if (!b->types_set) {
            b->yield_types = xcalloc((size_t)b->param_count, sizeof(Type));
            for (int i = 0; i < b->param_count; i++) b->yield_types[i] = types[i];
            b->types_set = true;
        } else {
            for (int i = 0; i < b->param_count; i++) {
                if (!type_eq(b->yield_types[i], types[i])) {
                    fatal_line(e->line, "block parameter type mismatch: expected %s, got %s",
                               type_str(b->yield_types[i]), type_str(types[i]));
                }
            }
        }
    }
    Ctx bctx;
    memset(&bctx, 0, sizeof(bctx));
    bctx.c = ctx->c;
    bctx.p = ctx->p;
    bctx.module = b->caller_module;
    bctx.has_self = b->caller_has_self;
    bctx.return_type = ty_void();
    bctx.subst = ctx->subst;
    bctx.is_block_body = true;
    tyg_local *capture_locs = NULL;
    if (b->capture_count > 0) capture_locs = xcalloc((size_t)b->capture_count, sizeof(tyg_local));
    for (int i = 0; i < b->capture_count; i++) {
        Type ct = b->captures[i].type;
        tyg_val loaded = tyg_load(ctx->p, scalar_for_type(ct), tyg_at_val(ctx->block_env, (int64_t)i * 8));
        tyg_local loc = new_local(&bctx);
        store_local(&bctx, loc, scalar_for_type(ct), loaded);
        capture_locs[i] = loc;
        Var v;
        v.name = b->captures[i].name;
        v.type = ct;
        v.has_local = true;
        v.local = loc;
        v.direct = 0;
        ctx_push_var(&bctx, v);
    }
    if (b->caller_has_self && b->self_slot >= 0) {
        tyg_val selfv = tyg_load(ctx->p, TYG_PTR, tyg_at_val(ctx->block_env, (int64_t)b->self_slot * 8));
        bctx.self_local = new_local(&bctx);
        store_local(&bctx, bctx.self_local, TYG_PTR, selfv);
    } else {
        bctx.has_self = false;
    }
    for (int i = 0; i < b->param_count; i++) {
        Type pt = b->yield_types[i];
        tyg_local loc = new_local(&bctx);
        store_local(&bctx, loc, scalar_for_type(pt), vals[i]);
        Var v;
        v.name = b->params[i];
        v.type = pt;
        v.has_local = true;
        v.local = loc;
        v.direct = 0;
        ctx_push_var(&bctx, v);
    }
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = b->caller_scope;
    CVal result = compile_block_body(&bctx, b->body, expected, e->line);
    ctx->c->scope = saved_scope;
    for (int i = 0; i < b->capture_count; i++) {
        Type ct = b->captures[i].type;
        tyg_val val = load_local(&bctx, capture_locs[i], scalar_for_type(ct));
        tyg_store(ctx->p, tyg_at_val(ctx->block_env, (int64_t)i * 8), val);
    }
    free(capture_locs);
    free(vals);
    free(types);
    if (expected != NULL) {
        if (expected->kind == TY_VOID) return cval(0, ty_void());
        if (result.type.kind != TY_VOID) result = coerce_value(ctx, result, *expected, e->line);
    }
    return result;
}

static bool expr_has_yield(Expr *e);
static bool stmt_list_has_yield(StmtList *l);

static bool stmt_has_yield(Stmt *s) {
    if (!s) return false;
    switch (s->kind) {
        case ST_EXPR: return expr_has_yield(s->u.expr_stmt.expr);
        case ST_ASSIGN:
            return expr_has_yield(s->u.assign.target) || expr_has_yield(s->u.assign.value);
        case ST_RETURN: return s->u.ret.has_value && expr_has_yield(s->u.ret.value);
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                if (expr_has_yield(s->u.if_stmt.branches[i].cond) ||
                    stmt_list_has_yield(&s->u.if_stmt.branches[i].body)) return true;
            }
            return s->u.if_stmt.has_else && stmt_list_has_yield(&s->u.if_stmt.else_body);
        case ST_WHILE:
            return expr_has_yield(s->u.while_stmt.cond) || stmt_list_has_yield(&s->u.while_stmt.body);
        case ST_DO_WHILE:
            return expr_has_yield(s->u.do_while_stmt.cond) || stmt_list_has_yield(&s->u.do_while_stmt.body);
        case ST_LOOP: return stmt_list_has_yield(&s->u.loop_stmt.body);
        case ST_FOR_RANGE:
            return expr_has_yield(s->u.for_stmt.start) || expr_has_yield(s->u.for_stmt.end) ||
                   stmt_list_has_yield(&s->u.for_stmt.body);
        case ST_ITER:
            if (expr_has_yield(s->u.iter_stmt.recv)) return true;
            for (int i = 0; i < s->u.iter_stmt.argc; i++) {
                if (expr_has_yield(s->u.iter_stmt.args[i])) return true;
            }
            return stmt_list_has_yield(&s->u.iter_stmt.body);
        case ST_CASE:
            if (expr_has_yield(s->u.case_stmt.subject)) return true;
            for (int w = 0; w < s->u.case_stmt.when_count; w++) {
                for (int p = 0; p < s->u.case_stmt.whens[w].pattern_count; p++) {
                    if (expr_has_yield(s->u.case_stmt.whens[w].patterns[p].expr)) return true;
                }
                if (stmt_list_has_yield(&s->u.case_stmt.whens[w].body)) return true;
            }
            return s->u.case_stmt.has_else && stmt_list_has_yield(&s->u.case_stmt.else_body);
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            return false;
        case ST_TRY:
            if (stmt_list_has_yield(&s->u.try_stmt.body)) return true;
            if (stmt_list_has_yield(&s->u.try_stmt.rescue_body)) return true;
            return stmt_list_has_yield(&s->u.try_stmt.ensure_body);
    }
    return false;
}

static bool stmt_list_has_yield(StmtList *l) {
    for (int i = 0; i < l->count; i++) {
        if (stmt_has_yield(l->items[i])) return true;
    }
    return false;
}

static bool expr_has_yield(Expr *e) {
    if (!e) return false;
    switch (e->kind) {
        case EX_YIELD: return true;
        case EX_STRING:
            for (int i = 0; i < e->u.str_lit.count; i++) {
                if (e->u.str_lit.parts[i].is_expr && expr_has_yield(e->u.str_lit.parts[i].expr)) return true;
            }
            return false;
        case EX_SYMBOL: return false;
        case EX_UNARY: return expr_has_yield(e->u.unary.expr);
        case EX_BINARY: return expr_has_yield(e->u.binary.left) || expr_has_yield(e->u.binary.right);
        case EX_ASSIGN:
            return expr_has_yield(e->u.assign_expr.target) || expr_has_yield(e->u.assign_expr.value);
        case EX_CALL:
            for (int i = 0; i < e->u.call.argc; i++) if (expr_has_yield(e->u.call.args[i])) return true;
            return false;
        case EX_MEMBER:
            if (expr_has_yield(e->u.member.obj)) return true;
            for (int i = 0; i < e->u.member.argc; i++) if (expr_has_yield(e->u.member.args[i])) return true;
            return false;
        case EX_TERNARY:
            return expr_has_yield(e->u.ternary.cond) || expr_has_yield(e->u.ternary.then_expr) ||
                   expr_has_yield(e->u.ternary.else_expr);
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                if (expr_has_yield(e->u.if_expr.branches[i].cond) ||
                    stmt_list_has_yield(&e->u.if_expr.branches[i].body)) return true;
            }
            return e->u.if_expr.has_else && stmt_list_has_yield(&e->u.if_expr.else_body);
        case EX_CASE:
            if (expr_has_yield(e->u.case_expr.subject)) return true;
            for (int w = 0; w < e->u.case_expr.when_count; w++) {
                for (int p = 0; p < e->u.case_expr.whens[w].pattern_count; p++) {
                    if (expr_has_yield(e->u.case_expr.whens[w].patterns[p].expr)) return true;
                }
                if (stmt_list_has_yield(&e->u.case_expr.whens[w].body)) return true;
            }
            return e->u.case_expr.has_else && stmt_list_has_yield(&e->u.case_expr.else_body);
        case EX_TRY: return expr_has_yield(e->u.try_expr.expr);
        case EX_BLOCK_CALL:
            if (expr_has_yield(e->u.block_call.recv)) return true;
            for (int i = 0; i < e->u.block_call.argc; i++) {
                if (expr_has_yield(e->u.block_call.args[i])) return true;
            }
            return stmt_list_has_yield(&e->u.block_call.body);
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) {
                if (expr_has_yield(e->u.array_lit.items[i])) return true;
            }
            return false;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                if (expr_has_yield(e->u.hash_lit.keys[i]) ||
                    expr_has_yield(e->u.hash_lit.values[i])) return true;
            }
            return false;
        case EX_INDEX:
            if (expr_has_yield(e->u.index_expr.obj) ||
                expr_has_yield(e->u.index_expr.index)) return true;
            return e->u.index_expr.slice_end && expr_has_yield(e->u.index_expr.slice_end);
        case EX_NAMED_ARG:
            return expr_has_yield(e->u.named_arg.value);
        case EX_IDENT:
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_SELF:
        case EX_FIELD:
            return false;
    }
    return false;
}

static bool def_contains_yield(DefDecl *d) {
    return d && stmt_list_has_yield(&d->body);
}

static CVal compile_http_block_expr(Ctx *ctx, Expr *e) {
    if (strcmp(e->u.block_call.method, "new") != 0) {
        fatal_line(e->line, "unsupported 'do' block on '%s' (use Std::Http::Server.new do |context| ... end)",
                   e->u.block_call.method);
    }
    if (e->u.block_call.recv->kind != EX_IDENT) {
        fatal_line(e->line, "Server.new block requires the Std::Http::Server receiver");
    }
    const char *modname = e->u.block_call.recv->u.ident.name;
    ModuleDecl *m = program_find_module(ctx->c->prog, modname);
    if (m == NULL || strcmp(m->name, "Std::Http::Server") != 0) {
        fatal_line(e->line, "block constructor is only supported for Std::Http::Server");
    }
    if (e->u.block_call.argc != 0) {
        fatal_line(e->line, "Std::Http::Server.new with a handler block takes no arguments");
    }
    if (e->u.block_call.param_count != 1) {
        fatal_line(e->line, "HTTP handler block expects one parameter: |context|");
    }
    resolve_module(ctx->c, m);
    BlockSpec *block = build_block_spec(ctx, e);
    char *key = xasprintf("stone_http_context_handler_%d", ctx->c->anon_counter++);
    DefDecl *h = xcalloc(1, sizeof(DefDecl));
    h->name = key;
    h->line = e->line;
    h->return_type = NULL;
    h->param_count = 1;
    h->params = xcalloc(1, sizeof(Param));
    h->params[0].name = e->u.block_call.params[0];
    h->params[0].type_name = "Std::Http::Context";
    h->body = e->u.block_call.body;
    Type ptype = resolve_type(ctx->c, "Std::Http::Context", NULL, e->line);
    FuncSpec *spec = new_spec(ctx->c, key, h, NULL, FK_FUNCTION, NULL, ty_void(), &ptype, 1, false, false);
    spec->is_http_handler = true;
    spec->block = block;
    if (block->capture_count > 0 || block->caller_has_self) {
        char *env_name = xasprintf("stone_http_env_%d", ctx->c->anon_counter++);
        tyg_sym env_sym = tyg_symbol_local(ctx->c->m, env_name, 0);
        free(env_name);
        if (env_sym == TYG_NO_SYM) tinygen_die(ctx->c, "http env symbol");
        if (tyg_data_begin(ctx->c->m, env_sym, TYG_SECTION_DATA, 8) != 0) {
            tinygen_die(ctx->c, "http env data");
        }
        tyg_data_zero(ctx->c->m, 8);
        if (tyg_data_end(ctx->c->m) != 0) tinygen_die(ctx->c, "http env data");
        spec->has_http_env = true;
        spec->http_env_sym = env_sym;
        tyg_val env = prepare_block_env(ctx, block);
        tyg_store(ctx->p, tyg_at_sym(env_sym, 0), env);
    }
    if (tyg_symbol_prototype(ctx->c->m, spec->sym, spec->sig) != 0) {
        tinygen_die(ctx->c, "context handler prototype");
    }
    tyg_val fnptr = tyg_addr_of(ctx->p, tyg_at_sym(spec->sym, 0));
    tyg_val hargs[1] = { fnptr };
    tyg_val handle = runtime_call(ctx, "stone_http_server_with_handler", hargs, 1);
    tyg_val size_v = iconst(ctx, TYG_I64, m->struct_size);
    tyg_val alloc_args[1] = { size_v };
    tyg_val ptr = runtime_call(ctx, "stone_alloc", alloc_args, 1);
    int fi = field_index(m, "handle");
    if (fi < 0) fatal_line(e->line, "module '%s' has no handle field", m->name);
    store_field_to_ptr(ctx, ptr, m, fi, cval(handle, ty_int64()));
    return cval(ptr, ty_module(m->name));
}

static CVal compile_proc_lit(Ctx *ctx, Expr *e, Type *expected) {
    if (expected == NULL || expected->kind != TY_PROC) {
        fatal_line(e->line, "proc literal requires an expected Proc(...) type");
    }
    int pc = expected->arg_count - 1;
    if (e->u.block_call.param_count != pc) {
        fatal_line(e->line, "proc literal expects %d parameter(s), got %d",
                   pc, e->u.block_call.param_count);
    }
    Type ret = expected->args[pc];
    BlockSpec *block = build_block_spec(ctx, e);
    char *key = xasprintf("stone_proc_%d", ctx->c->anon_counter++);
    DefDecl *h = xcalloc(1, sizeof(DefDecl));
    h->name = key;
    h->line = e->line;
    h->param_count = pc;
    if (pc > 0) {
        h->params = xcalloc((size_t)pc, sizeof(Param));
        for (int i = 0; i < pc; i++) {
            h->params[i].name = e->u.block_call.params[i];
            h->params[i].type_name = (char *)"";
            h->params[i].ivar = false;
        }
    }
    h->body = e->u.block_call.body;
    Type *ptypes = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Type));
    for (int i = 0; i < pc; i++) ptypes[i] = expected->args[i];
    FuncSpec *spec = new_spec(ctx->c, key, h, NULL, FK_PROC, NULL, ret, ptypes, pc, false, true);
    spec->block = block;
    if (tyg_symbol_prototype(ctx->c->m, spec->sym, spec->sig) != 0) {
        tinygen_die(ctx->c, "proc prototype");
    }
    free(ptypes);
    tyg_val fnptr = tyg_addr_of(ctx->p, tyg_at_sym(spec->sym, 0));
    tyg_val env = prepare_block_env(ctx, block);
    tyg_val args[2] = { fnptr, env };
    tyg_val proc = runtime_call(ctx, "stone_proc_new", args, 2);
    return cval(proc, *expected);
}

static bool proc_block_for_decl(Ctx *ctx, Expr *e, DefDecl *d, Type *out_type, CVal *out) {
    if (d == NULL || d->forall_count > 0 || d->param_count == 0) return false;
    Type last = resolve_type(ctx->c, d->params[d->param_count - 1].type_name, NULL, e->line);
    if (last.kind != TY_PROC) return false;
    *out_type = last;
    *out = compile_proc_lit(ctx, e, &last);
    return true;
}

static CVal compile_block_call(Ctx *ctx, Expr *e) {
    const char *name = e->u.block_call.method;
    Expr **args = e->u.block_call.args;
    int argc = e->u.block_call.argc;
    if (e->u.block_call.recv != NULL && e->u.block_call.recv->kind == EX_IDENT &&
        strcmp(e->u.block_call.recv->u.ident.name, "Std::Http::Server") == 0 &&
        strcmp(name, "new") == 0) {
        return compile_http_block_expr(ctx, e);
    }
    BlockSpec *block = build_block_spec(ctx, e);
    if (e->u.block_call.recv == NULL) {
        DefDecl *f = resolve_function_entry(ctx, name, args, argc, e->line);
        if (f != NULL) {
            if (f->forall_count > 0) fatal_line(e->line, "generic functions with blocks are not supported");
            CVal pv;
            Type ptype;
            if (proc_block_for_decl(ctx, e, f, &ptype, &pv)) {
                FuncSpec *spec = ensure_top_function(ctx, f, NULL);
                int total = 0;
                tyg_val *vals = bind_call_args_with_proc(ctx, spec, NULL, 0, false,
                                                         args, argc, pv, e->line, &total);
                CVal r = call_spec(ctx, spec, vals, total);
                free(vals);
                return r;
            }
            FuncSpec *spec = ensure_block_top_spec(ctx, f, block);
            return invoke_block_spec(ctx, spec, NULL, 0, args, argc, block, e->line);
        }
        if (ctx->has_self) {
            MethodEntry *me = find_resolved_method(ctx->module, name);
            if (me != NULL) {
                if (me->decl->forall_count > 0) fatal_line(e->line, "generic methods with blocks are not supported");
                CVal pv;
                Type ptype;
                if (proc_block_for_decl(ctx, e, me->decl, &ptype, &pv)) {
                    FuncSpec *spec = ensure_method_spec(ctx, ctx->module, me);
                    int total = 0;
                    tyg_val *vals = bind_call_args_with_proc(ctx, spec, ctx->module,
                                                             current_self_ptr(ctx, e->line), true,
                                                             args, argc, pv, e->line, &total);
                    CVal r = call_spec(ctx, spec, vals, total);
                    free(vals);
                    return r;
                }
                FuncSpec *spec = ensure_block_method_spec(ctx, ctx->module, me, block, false);
                tyg_val selfv = current_self_ptr(ctx, e->line);
                tyg_val prefix[1] = { selfv };
                return invoke_block_spec(ctx, spec, prefix, 1, args, argc, block, e->line);
            }
        }
        if (ctx->module == NULL) {
            ModuleDecl *ext = NULL;
            bool is_type = false;
            if (find_extended_method(ctx->c, name, e->line, &ext, &is_type)) {
                resolve_module(ctx->c, ext);
                if (is_type) {
                    MethodEntry *te = find_resolved_type_method(ext, name);
                    if (te->decl->forall_count > 0) fatal_line(e->line, "generic type methods with blocks are not supported");
                    FuncSpec *spec = ensure_block_type_method_spec(ctx, ext, te, block);
                    return invoke_block_spec(ctx, spec, NULL, 0, args, argc, block, e->line);
                }
                MethodEntry *me = find_resolved_method(ext, name);
                if (me->decl->forall_count > 0) fatal_line(e->line, "generic methods with blocks are not supported");
                FuncSpec *spec = ensure_block_method_spec(ctx, ext, me, block, false);
                tyg_val sizev = iconst(ctx, TYG_I64, ext->struct_size);
                tyg_val alloc_args[1] = { sizev };
                tyg_val selfv = runtime_call(ctx, "stone_alloc", alloc_args, 1);
                tyg_val prefix[1] = { selfv };
                return invoke_block_spec(ctx, spec, prefix, 1, args, argc, block, e->line);
            }
        }
        fatal_line(e->line, "unknown function '%s'", name);
    }
    Expr *recv = e->u.block_call.recv;
    if (recv->kind == EX_IDENT && ctx_find_var(ctx, recv->u.ident.name) == NULL) {
        const char *scope = ctx->module ? ctx->module->name : ctx->c->scope;
        ModuleDecl *m = find_module_scoped(ctx->c->prog, scope, recv->u.ident.name);
        if (m != NULL) {
            resolve_module(ctx->c, m);
            if (strcmp(name, "new") == 0) {
                MethodEntry *init = find_resolved_method(m, "initialize");
                if (!init || !def_contains_yield(init->decl)) {
                    fatal_line(e->line, "module '%s' has no block-taking initialize", m->name);
                }
                if (init->decl->forall_count > 0) fatal_line(e->line, "generic initialize is not supported");
                FuncSpec *spec = ensure_block_method_spec(ctx, m, init, block, true);
                tyg_local tmp = new_local(ctx);
                tyg_val sizev = iconst(ctx, TYG_I64, m->struct_size);
                tyg_val alloc_args[1] = { sizev };
                tyg_val ptr = runtime_call(ctx, "stone_alloc", alloc_args, 1);
                store_local(ctx, tmp, TYG_PTR, ptr);
                emit_field_defaults(ctx, m, load_local(ctx, tmp, TYG_PTR));
                tyg_val prefix[1] = { load_local(ctx, tmp, TYG_PTR) };
                (void)invoke_block_spec(ctx, spec, prefix, 1, args, argc, block, e->line);
                return cval(load_local(ctx, tmp, TYG_PTR), ty_module(m->name));
            }
            MethodEntry *te = find_resolved_type_method(m, name);
            if (te == NULL) fatal_line(e->line, "module '%s' has no type method '%s'", m->name, name);
            if (te->decl->forall_count > 0) fatal_line(e->line, "generic type methods with blocks are not supported");
            CVal pv;
            Type ptype;
            if (proc_block_for_decl(ctx, e, te->decl, &ptype, &pv)) {
                FuncSpec *spec = ensure_type_method_spec(ctx, m, te);
                int total = 0;
                tyg_val *vals = bind_call_args_with_proc(ctx, spec, m, 0, false,
                                                         args, argc, pv, e->line, &total);
                CVal r = call_spec(ctx, spec, vals, total);
                free(vals);
                return r;
            }
            FuncSpec *spec = ensure_block_type_method_spec(ctx, m, te, block);
            return invoke_block_spec(ctx, spec, NULL, 0, args, argc, block, e->line);
        }
    }
    CVal base = compile_expr_raw(ctx, recv);
    if (base.type.kind != TY_MODULE) {
        fatal_line(e->line, "block call receiver has type %s, expected a module value", type_str(base.type));
    }
    ModuleDecl *m = program_find_module(ctx->c->prog, base.type.name);
    if (!m) fatal_line(e->line, "unknown module type '%s'", base.type.name);
    MethodEntry *me = find_resolved_method(m, name);
    if (!me) fatal_line(e->line, "module '%s' has no method '%s'", m->name, name);
    if (me->decl->forall_count > 0) fatal_line(e->line, "generic methods with blocks are not supported");
    CVal pv;
    Type ptype;
    if (proc_block_for_decl(ctx, e, me->decl, &ptype, &pv)) {
        FuncSpec *spec = ensure_method_spec(ctx, m, me);
        int total = 0;
        tyg_val *vals = bind_call_args_with_proc(ctx, spec, m, base.val, true,
                                                 args, argc, pv, e->line, &total);
        CVal r = call_spec(ctx, spec, vals, total);
        free(vals);
        return r;
    }
    FuncSpec *spec = ensure_block_method_spec(ctx, m, me, block, false);
    tyg_val prefix[1] = { base.val };
    return invoke_block_spec(ctx, spec, prefix, 1, args, argc, block, e->line);
}

static CVal compile_expr_raw(Ctx *ctx, Expr *e) {
    switch (e->kind) {
        case EX_INT:
            return cval(iconst(ctx, TYG_I64, e->u.int_lit.value), ty_int64());
        case EX_FLOAT:
            return cval(tyg_fconst(ctx->p, TYG_F64, e->u.float_lit.value), ty_float64());
        case EX_BOOL:
            return cval(iconst(ctx, TYG_I8, e->u.bool_lit.value ? 1 : 0), ty_bool());
        case EX_STRING:
            return compile_string_lit(ctx, e);
        case EX_SYMBOL: {
            char *name = e->u.symbol.name;
            tyg_val lit = emit_string_constant(ctx, name, strlen(name));
            return cval(lit, ty_symbol());
        }
        case EX_IDENT:
            return compile_ident(ctx, e);
        case EX_SELF:
            if (!ctx->has_self) fatal_line(e->line, "'self' is only available in instance methods");
            return cval(current_self_ptr(ctx, e->line), ty_module(ctx->module->name));
        case EX_FIELD: {
            if (!ctx->has_self) fatal_line(e->line, "'@%s' is only available in instance methods", e->u.field.name);
            int idx = field_index(ctx->module, e->u.field.name);
            if (idx < 0) fatal_line(e->line, "module '%s' has no field '@%s'", ctx->module->name, e->u.field.name);
            tyg_val selfp = current_self_ptr(ctx, e->line);
            return cval(load_field_from_ptr(ctx, selfp, ctx->module, idx),
                        resolve_decl_type(ctx->c, ctx->module, ctx->module->fields[idx].type_name,
                                          NULL, e->line));
        }
        case EX_UNARY: {
            const char *op = e->u.unary.op;
            if (strcmp(op, "-") == 0) {
                CVal v = compile_expr_raw(ctx, e->u.unary.expr);
                if (!is_numeric(v.type)) fatal_line(e->line, "unary '-' requires a number");
                int uop = v.type.kind == TY_FLOAT64 ? TYG_FNEG : TYG_NEG;
                return cval(tyg_un(ctx->p, uop, v.val), v.type);
            }
            if (strcmp(op, "+") == 0) {
                CVal v = compile_expr_raw(ctx, e->u.unary.expr);
                if (!is_numeric(v.type)) fatal_line(e->line, "unary '+' requires a number");
                return v;
            }
            if (strcmp(op, "~") == 0) {
                CVal v = compile_expr_raw(ctx, e->u.unary.expr);
                if (!is_int(v.type)) fatal_line(e->line, "unary '~' requires an integer");
                tyg_val neg1 = iconst(ctx, v.type.kind == TY_INT32 ? TYG_I32 : TYG_I64, -1);
                return cval(bin(ctx, TYG_XOR, v.val, neg1), v.type);
            }
            CVal v = compile_expr(ctx, e->u.unary.expr, &(Type){ TY_BOOL, "Bool", NULL, 0 });
            return cval(cmp(ctx, TYG_EQ, v.val, iconst(ctx, TYG_I8, 0)), ty_bool());
        }
        case EX_BINARY:
            return compile_binary(ctx, e);
        case EX_CALL:
            return compile_call(ctx, e);
        case EX_MEMBER:
            return compile_member(ctx, e);
        case EX_TERNARY:
            return compile_ternary(ctx, e, NULL);
        case EX_IF:
            return compile_if_value(ctx, e->u.if_expr.branches, e->u.if_expr.branch_count,
                                    &e->u.if_expr.else_body, e->u.if_expr.has_else, NULL, e->line);
        case EX_CASE:
            return compile_case_value(ctx, e->u.case_expr.subject, e->u.case_expr.whens,
                                      e->u.case_expr.when_count, &e->u.case_expr.else_body,
                                      e->u.case_expr.has_else, NULL, e->line);
        case EX_TRY:
            return compile_try(ctx, e, NULL);
        case EX_BLOCK_CALL:
            return compile_block_call(ctx, e);
        case EX_YIELD:
            return compile_yield(ctx, e, NULL);
        case EX_ARRAY_LIT:
            return compile_array_lit(ctx, e, NULL);
        case EX_HASH_LIT:
            return compile_hash_lit(ctx, e, NULL);
        case EX_INDEX:
            return compile_index(ctx, e);
        case EX_ASSIGN:
            return compile_assign_impl(ctx, e->u.assign_expr.target, e->u.assign_expr.op,
                                       e->u.assign_expr.value, NULL, e->line);
        case EX_NAMED_ARG:
            return compile_expr_raw(ctx, e->u.named_arg.value);
    }
    fatal_line(e->line, "internal: unhandled expression");
}

/* ------------------------------------------------------------------ */
/* Assignments and statements                                         */
/* ------------------------------------------------------------------ */

static const char *compound_binary_op(const char *op) {
    if (strcmp(op, "+=") == 0) return "+";
    if (strcmp(op, "-=") == 0) return "-";
    if (strcmp(op, "*=") == 0) return "*";
    if (strcmp(op, "**=") == 0) return "**";
    if (strcmp(op, "/=") == 0) return "/";
    if (strcmp(op, "%=") == 0) return "%";
    if (strcmp(op, "&=") == 0) return "&";
    if (strcmp(op, "|=") == 0) return "|";
    if (strcmp(op, "^=") == 0) return "^";
    if (strcmp(op, "<<=") == 0) return "<<";
    if (strcmp(op, ">>=") == 0) return ">>";
    return op;
}

static ModuleDecl *resolve_static_module_expr(Ctx *ctx, Expr *obj) {
    if (obj == NULL || obj->kind != EX_IDENT) return NULL;
    if (ctx_find_var(ctx, obj->u.ident.name) != NULL) return NULL;
    const char *scope = ctx->module ? ctx->module->name : ctx->c->scope;
    return find_module_scoped(ctx->c->prog, scope, obj->u.ident.name);
}

static CVal compile_assign(Ctx *ctx, Stmt *s) {
    return compile_assign_impl(ctx, s->u.assign.target, s->u.assign.op,
                               s->u.assign.value, s->u.assign.decl_type, s->line);
}

static CVal compile_assign_impl(Ctx *ctx, Expr *t, const char *op, Expr *value,
                                const char *decl_type, int line) {
    /* `||=` and `&&=` work on module properties and on Bool/Option lvalues. */
    if (strcmp(op, "||=") == 0 || strcmp(op, "&&=") == 0) {
        if (t->kind == EX_MEMBER) {
            ModuleDecl *m = resolve_static_module_expr(ctx, t->u.member.obj);
            if (m != NULL) {
                resolve_module(ctx->c, m);
                char *pred_name = xasprintf("%s?", t->u.member.name);
                MethodEntry *pred = find_resolved_type_method(m, pred_name);
                if (pred != NULL) {
                    CVal present = call_type_method(ctx, m, pred_name, NULL, 0, line);
                    free(pred_name);
                    MethodEntry *getter = find_resolved_type_method(m, t->u.member.name);
                    if (getter == NULL) fatal_line(line, "module '%s' has no getter '%s'", m->name, t->u.member.name);
                    char *setter_name = xasprintf("set_%s", t->u.member.name);
                    MethodEntry *setter = find_resolved_type_method(m, setter_name);
                    if (setter == NULL) fatal_line(line, "module '%s' has no setter for '%s'", m->name, t->u.member.name);
                    FuncSpec *gsp = ensure_type_method_spec(ctx, m, getter);
                    Type vt = gsp->ret_type;
                    tyg_local tmp = new_local(ctx);
                    tyg_if(ctx->p, present.val);
                    if (strcmp(op, "||=") == 0) {
                        CVal gv = call_type_method(ctx, m, t->u.member.name, NULL, 0, line);
                        store_local(ctx, tmp, scalar_for_type(vt), gv.val);
                    } else {
                        Expr *set_args[1] = { value };
                        CVal sv = call_type_method(ctx, m, setter_name, set_args, 1, line);
                        CVal cv = coerce_value(ctx, sv, vt, line);
                        store_local(ctx, tmp, scalar_for_type(vt), cv.val);
                    }
                    tyg_else(ctx->p);
                    if (strcmp(op, "||=") == 0) {
                        Expr *set_args[1] = { value };
                        CVal sv = call_type_method(ctx, m, setter_name, set_args, 1, line);
                        CVal cv = coerce_value(ctx, sv, vt, line);
                        store_local(ctx, tmp, scalar_for_type(vt), cv.val);
                    } else {
                        CVal gv = call_type_method(ctx, m, t->u.member.name, NULL, 0, line);
                        store_local(ctx, tmp, scalar_for_type(vt), gv.val);
                    }
                    tyg_endif(ctx->p);
                    free(setter_name);
                    return cval(load_local(ctx, tmp, scalar_for_type(vt)), vt);
                }
                free(pred_name);
            }
        }
        if (t->kind == EX_IDENT && ctx_find_var(ctx, t->u.ident.name) == NULL) {
            if (strcmp(op, "||=") == 0) {
                return compile_assign_impl(ctx, t, "=", value, NULL, line);
            }
            fatal_line(line, "unknown variable '%s'", t->u.ident.name);
        }
        CVal oldv = compile_expr_raw(ctx, t);
        CVal truthy;
        if (oldv.type.kind == TY_BOOL) {
            truthy = oldv;
        } else if (oldv.type.kind == TY_OPTION) {
            truthy = compile_option_method(ctx, oldv, "some?", 0, line);
        } else {
            fatal_line(line, "%s requires a Bool/Option target or a module property with a predicate method, got %s",
                       op, type_str(oldv.type));
        }
        Type vt = oldv.type;
        tyg_local tmp = new_local(ctx);
        tyg_if(ctx->p, truthy.val);
        if (strcmp(op, "||=") == 0) {
            store_local(ctx, tmp, scalar_for_type(vt), oldv.val);
        } else {
            CVal sv = compile_assign_impl(ctx, t, "=", value, NULL, line);
            CVal cv = coerce_value(ctx, sv, vt, line);
            store_local(ctx, tmp, scalar_for_type(vt), cv.val);
        }
        tyg_else(ctx->p);
        if (strcmp(op, "||=") == 0) {
            CVal sv = compile_assign_impl(ctx, t, "=", value, NULL, line);
            CVal cv = coerce_value(ctx, sv, vt, line);
            store_local(ctx, tmp, scalar_for_type(vt), cv.val);
        } else {
            store_local(ctx, tmp, scalar_for_type(vt), oldv.val);
        }
        tyg_endif(ctx->p);
        return cval(load_local(ctx, tmp, scalar_for_type(vt)), vt);
    }
    if (strcmp(op, "||=") == 0) {
        if (t->kind != EX_MEMBER) {
            fatal_line(line, "||= is only supported for module properties with predicate methods");
        }
        ModuleDecl *m = resolve_static_module_expr(ctx, t->u.member.obj);
        if (m == NULL) fatal_line(line, "||= target must be a module property");
        resolve_module(ctx->c, m);
        char *pred_name = xasprintf("%s?", t->u.member.name);
        MethodEntry *pred = find_resolved_type_method(m, pred_name);
        free(pred_name);
        if (pred == NULL) {
            fatal_line(line, "module '%s' property '%s' has no predicate '%s?' for ||=",
                       m->name, t->u.member.name, t->u.member.name);
        }
        CVal present = call_type_method(ctx, m, xasprintf("%s?", t->u.member.name), NULL, 0, line);
        tyg_local tmp = new_local(ctx);
        Type vt = ty_void();
        MethodEntry *getter = find_resolved_type_method(m, t->u.member.name);
        if (getter == NULL) fatal_line(line, "module '%s' has no getter '%s'", m->name, t->u.member.name);
        char *setter_name = xasprintf("set_%s", t->u.member.name);
        MethodEntry *setter = find_resolved_type_method(m, setter_name);
        if (setter == NULL) fatal_line(line, "module '%s' has no setter for '%s'", m->name, t->u.member.name);
        /* Compile both branches to discover common result type. */
        FuncSpec *gsp = ensure_type_method_spec(ctx, m, getter);
        vt = gsp->ret_type;
        tyg_if(ctx->p, present.val);
        CVal gv = call_type_method(ctx, m, t->u.member.name, NULL, 0, line);
        store_local(ctx, tmp, scalar_for_type(vt), gv.val);
        tyg_else(ctx->p);
        Expr *set_args[1] = { value };
        CVal sv = call_type_method(ctx, m, setter_name, set_args, 1, line);
        CVal cv = coerce_value(ctx, sv, vt, line);
        store_local(ctx, tmp, scalar_for_type(vt), cv.val);
        tyg_endif(ctx->p);
        free(setter_name);
        return cval(load_local(ctx, tmp, scalar_for_type(vt)), vt);
    }
    if (t->kind == EX_INDEX) {
        if (t->u.index_expr.is_slice) fatal_line(line, "cannot assign to a slice range");
        CVal base = compile_expr_raw(ctx, t->u.index_expr.obj);
        Type int_type = ty_int64();
        if (base.type.kind == TY_MODULE) {
            ModuleDecl *m = program_find_module(ctx->c->prog, base.type.name);
            if (m != NULL && find_resolved_method(m, "index_set") != NULL) {
                if (strcmp(op, "=") != 0) {
                    fatal_line(line, "compound indexed assignment is not supported on %s", m->name);
                }
                Expr *iset_args[2] = { t->u.index_expr.index, value };
                return call_instance_method(ctx, m, base.val, "index_set", iset_args, 2, line);
            }
        }
        if (base.type.kind == TY_HASH) {
            Type kt = base.type.args[0];
            Type vt = base.type.args[1];
            CVal key = compile_expr(ctx, t->u.index_expr.index, &kt);
            tyg_val kb = encode_payload(ctx, key);
            tyg_val kk = iconst(ctx, TYG_I64, (kt.kind == TY_STRING || kt.kind == TY_SYMBOL) ? 1 : 0);
            CVal val;
            if (strcmp(op, "=") != 0) {
                tyg_val ga[3] = { base.val, kb, kk };
                tyg_val oldbits = runtime_call(ctx, "stone_hash_get", ga, 3);
                CVal oldv = decode_payload(ctx, oldbits, vt);
                CVal rhs = compile_expr(ctx, value, &oldv.type);
                CVal res = apply_binary_values(ctx, compound_binary_op(op), oldv, rhs, line);
                val = coerce_value(ctx, res, vt, line);
            } else {
                val = compile_expr(ctx, value, &vt);
            }
            tyg_val vb = encode_payload(ctx, val);
            tyg_val sa[4] = { base.val, kb, vb, kk };
            runtime_call(ctx, "stone_hash_set", sa, 4);
            return val;
        }
        if (base.type.kind == TY_ARRAY || base.type.kind == TY_SLICE) {
            CVal idx = compile_expr(ctx, t->u.index_expr.index, &int_type);
            Type elem = base.type.args[0];
            CVal val;
            if (strcmp(op, "=") != 0) {
                const char *getfn = "stone_slice_get";
                if (base.type.kind == TY_ARRAY) {
                    getfn = ctx_is_unchecked(ctx, t) ? "stone_array_get_unchecked" : "stone_array_get_fast";
                }
                tyg_val ga[2] = { base.val, idx.val };
                tyg_val oldbits = runtime_call(ctx, getfn, ga, 2);
                CVal oldv = decode_payload(ctx, oldbits, elem);
                CVal rhs = compile_expr(ctx, value, &oldv.type);
                CVal res = apply_binary_values(ctx, compound_binary_op(op), oldv, rhs, line);
                val = coerce_value(ctx, res, elem, line);
            } else {
                val = compile_expr(ctx, value, &elem);
            }
            tyg_val bits = encode_payload(ctx, val);
            tyg_val sa[3] = { base.val, idx.val, bits };
            const char *setfn = "stone_slice_set";
            if (base.type.kind == TY_ARRAY) {
                setfn = ctx_is_unchecked(ctx, t) ? "stone_array_set_unchecked" : "stone_array_set_fast";
            }
            runtime_call(ctx, setfn, sa, 3);
            return val;
        }
        fatal_line(line, "indexed assignment requires Array, Slice, Hash, or a module with index_set, got %s", type_str(base.type));
    }
    if (strcmp(op, "=") != 0) {
        /* compound assignment */
        if (t->kind == EX_MEMBER) fatal_line(line, "compound assignment to a member is not supported");
        CVal oldv = compile_expr_raw(ctx, t);
        CVal rhs = compile_expr(ctx, value, &oldv.type);
        CVal res = apply_binary_values(ctx, compound_binary_op(op), oldv, rhs, line);
        if (t->kind == EX_IDENT) {
            Var *v = ctx_find_var(ctx, t->u.ident.name);
            if (!v) fatal_line(line, "unknown variable '%s'", t->u.ident.name);
            if (!v->has_local) fatal_line(line, "cannot assign to narrowed variable '%s'", t->u.ident.name);
            if (v->type.kind == TY_VOID) fatal_line(line, "local '%s' cannot have type Void", t->u.ident.name);
            CVal cv = coerce_value(ctx, res, v->type, line);
            store_local(ctx, v->local, scalar_for_type(v->type), cv.val);
            return cv;
        } else if (t->kind == EX_FIELD) {
            if (!ctx->has_self) fatal_line(line, "field assignment outside instance method");
            int fi = field_index(ctx->module, t->u.field.name);
            if (fi < 0) fatal_line(line, "module '%s' has no field '@%s'", ctx->module->name, t->u.field.name);
            Type ft = resolve_decl_type(ctx->c, ctx->module, ctx->module->fields[fi].type_name,
                                        &ctx->subst, line);
            CVal cv = coerce_value(ctx, res, ft, line);
            tyg_val selfp = current_self_ptr(ctx, line);
            store_field_to_ptr(ctx, selfp, ctx->module, fi, cv);
            return cv;
        } else {
            fatal_line(line, "invalid compound assignment target");
        }
    }

    if (decl_type != NULL) {
        if (t->kind != EX_IDENT) fatal_line(line, "typed declaration requires a local name");
        Type dt = resolve_type(ctx->c, decl_type, &ctx->subst, line);
        if (dt.kind == TY_VOID) fatal_line(line, "local '%s' cannot have type Void", t->u.ident.name);
        CVal v = compile_expr(ctx, value, &dt);
        if (v.type.kind == TY_VOID && !tyg_block_terminated(ctx->p)) {
            fatal_line(line, "cannot assign a Void value to local '%s'", t->u.ident.name);
        }
        Var *existing = ctx_find_var(ctx, t->u.ident.name);
        if (existing) {
            if (!existing->has_local) fatal_line(line, "cannot redeclare narrowed variable '%s'", t->u.ident.name);
            if (!type_eq(existing->type, dt)) {
                fatal_line(line, "local '%s' already declared with type %s", t->u.ident.name, type_str(existing->type));
            }
            store_local(ctx, existing->local, scalar_for_type(dt), v.val);
        } else {
            ctx_declare_local(ctx, t->u.ident.name, dt, v.val);
        }
        return v;
    }

    if (t->kind == EX_IDENT) {
        Var *v = ctx_find_var(ctx, t->u.ident.name);
        if (v == NULL) {
            CVal init = compile_expr_raw(ctx, value);
            if (init.type.kind == TY_VOID) {
                fatal_line(line, "local '%s' cannot have type Void", t->u.ident.name);
            }
            ctx_declare_local(ctx, t->u.ident.name, init.type, init.val);
            return init;
        } else {
            if (!v->has_local) fatal_line(line, "cannot assign to narrowed variable '%s'", t->u.ident.name);
            if (v->type.kind == TY_VOID) fatal_line(line, "local '%s' cannot have type Void", t->u.ident.name);
            CVal vv = compile_expr(ctx, value, &v->type);
            if (vv.type.kind == TY_VOID && !tyg_block_terminated(ctx->p)) {
                fatal_line(line, "cannot assign a Void value to local '%s'", t->u.ident.name);
            }
            store_local(ctx, v->local, scalar_for_type(v->type), vv.val);
            return vv;
        }
    }
    if (t->kind == EX_FIELD) {
        if (!ctx->has_self) fatal_line(line, "field assignment outside instance method");
        int fi = field_index(ctx->module, t->u.field.name);
        if (fi < 0) fatal_line(line, "module '%s' has no field '@%s'", ctx->module->name, t->u.field.name);
        Type ft = resolve_decl_type(ctx->c, ctx->module, ctx->module->fields[fi].type_name,
                                    &ctx->subst, line);
        CVal v = compile_expr(ctx, value, &ft);
        tyg_val selfp = current_self_ptr(ctx, line);
        store_field_to_ptr(ctx, selfp, ctx->module, fi, v);
        return v;
    }
    if (t->kind == EX_MEMBER) {
        ModuleDecl *sm = resolve_static_module_expr(ctx, t->u.member.obj);
        if (sm != NULL) {
            resolve_module(ctx->c, sm);
            char *setter_name = xasprintf("set_%s", t->u.member.name);
            MethodEntry *setter = find_resolved_type_method(sm, setter_name);
            if (setter != NULL) {
                Expr *set_args[1] = { value };
                CVal sv = call_type_method(ctx, sm, setter_name, set_args, 1, line);
                free(setter_name);
                return sv;
            }
            free(setter_name);
        }
        CVal base = compile_expr_raw(ctx, t->u.member.obj);
        if (base.type.kind != TY_MODULE) fatal_line(line, "field assignment requires a module value");
        ModuleDecl *m = program_find_module(ctx->c->prog, base.type.name);
        int fi = field_index(m, t->u.member.name);
        if (fi < 0) fatal_line(line, "module '%s' has no field '%s'", m->name, t->u.member.name);
        Type ft = resolve_decl_type(ctx->c, m, m->fields[fi].type_name, &ctx->subst, line);
        CVal v = compile_expr(ctx, value, &ft);
        store_field_to_ptr(ctx, base.val, m, fi, v);
        return v;
    }
    fatal_line(line, "invalid assignment target");
}

static void emit_clear_current_exception(Ctx *ctx) {
    tyg_val exc = runtime_call(ctx, "stone_exc_take", NULL, 0);
    tyg_val pi = convert(ctx, TYG_PTRTOINT, TYG_I64, exc);
    tyg_val nz = cmp(ctx, TYG_NE, pi, iconst(ctx, TYG_I64, 0));
    tyg_if(ctx->p, nz);
    runtime_call(ctx, "stone_exc_pop", NULL, 0);
    tyg_endif(ctx->p);
}

static void emit_try_frame_cleanup(Ctx *ctx, TryFrame *f) {
    if (f->pop_exception) {
        runtime_call(ctx, "stone_exc_pop", NULL, 0);
    }
    if (f->clear_exception) {
        emit_clear_current_exception(ctx);
    }
    if (f->has_handler) {
        tyg_val ea[1] = { f->env };
        runtime_call(ctx, "stone_try_end", ea, 1);
    }
    if (f->ensure_body != NULL) {
        compile_stmt_list(ctx, f->ensure_body);
    }
}

static void emit_try_exit(Ctx *ctx) {
    TryFrame *saved_stack = ctx->try_stack;
    TryFrame *cursor = saved_stack;
    while (cursor != NULL) {
        TryFrame *f = cursor;
        cursor = f->prev;
        ctx->try_stack = cursor;
        emit_try_frame_cleanup(ctx, f);
        if (tyg_block_terminated(ctx->p)) break;
    }
    ctx->try_stack = saved_stack;
}

static void emit_try_exit_loops(Ctx *ctx, int min_loop_depth) {
    TryFrame *saved_stack = ctx->try_stack;
    TryFrame *cursor = saved_stack;
    while (cursor != NULL && cursor->loop_depth >= min_loop_depth) {
        TryFrame *f = cursor;
        cursor = f->prev;
        ctx->try_stack = cursor;
        emit_try_frame_cleanup(ctx, f);
        if (tyg_block_terminated(ctx->p)) break;
    }
    ctx->try_stack = saved_stack;
}

static void persist_closure_captures(Ctx *ctx) {
    if (ctx->closure == NULL) return;
    BlockSpec *b = ctx->closure;
    for (int i = 0; i < b->capture_count; i++) {
        Var *v = ctx_find_var(ctx, b->captures[i].name);
        if (v == NULL || !v->has_local) continue;
        tyg_val val = load_local(ctx, v->local, scalar_for_type(v->type));
        tyg_store(ctx->p, tyg_at_val(ctx->block_env, (int64_t)i * 8), val);
    }
}

static void compile_return(Ctx *ctx, Stmt *s) {
    if (ctx->is_block_body) {
        fatal_line(s->line, "'return' inside a block is not supported");
    }
    if (ctx->is_script) {
        if (s->u.ret.has_value) fatal_line(s->line, "top-level return cannot return a value");
        emit_try_exit(ctx);
        if (!tyg_block_terminated(ctx->p)) {
            tyg_ret(ctx->p, iconst(ctx, TYG_I64, 0));
        }
        return;
    }
    if (s->u.ret.has_value) {
        if (ctx->return_type.kind == TY_VOID) {
            fatal_line(s->line, "Void function cannot return a value");
        }
        CVal v = compile_expr(ctx, s->u.ret.value, &ctx->return_type);
        emit_try_exit(ctx);
        if (!tyg_block_terminated(ctx->p)) {
            persist_closure_captures(ctx);
            tyg_ret(ctx->p, v.val);
        }
    } else {
        if (ctx->return_type.kind != TY_VOID) {
            fatal_line(s->line, "function must return a value of type %s", type_str(ctx->return_type));
        }
        emit_try_exit(ctx);
        if (!tyg_block_terminated(ctx->p)) {
            persist_closure_captures(ctx);
            tyg_ret_void(ctx->p);
        }
    }
}

static bool block_always_returns(const StmtList *l);

static bool stmt_always_returns(const Stmt *s) {
    switch (s->kind) {
        case ST_RETURN:
            return true;
        case ST_IF: {
            if (!s->u.if_stmt.has_else) return false;
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                if (!block_always_returns(&s->u.if_stmt.branches[i].body)) return false;
            }
            return block_always_returns(&s->u.if_stmt.else_body);
        }
        case ST_CASE: {
            if (!s->u.case_stmt.has_else) return false;
            for (int i = 0; i < s->u.case_stmt.when_count; i++) {
                if (!block_always_returns(&s->u.case_stmt.whens[i].body)) return false;
            }
            return block_always_returns(&s->u.case_stmt.else_body);
        }
        default:
            return false;
    }
}

static bool block_always_returns(const StmtList *l) {
    for (int i = 0; i < l->count; i++) {
        if (stmt_always_returns(l->items[i])) return true;
    }
    return false;
}

static CVal case_branch_result(Ctx *ctx, CVal v, Type *result, bool *have,
                               Type *expected, int line) {
    if (v.type.kind == TY_VOID) {
        if (ctx->void_as_empty_string) {
            v = cval(runtime_call(ctx, "stone_str_empty", NULL, 0), ty_string());
        } else {
            fatal_line(line, "expression branch has type Void");
        }
    }
    if (!*have) {
        if (expected != NULL) {
            *result = *expected;
        } else {
            *result = v.type;
        }
        *have = true;
    }
    if (!type_eq(v.type, *result)) v = coerce_value(ctx, v, *result, line);
    return v;
}

static CVal compile_ternary(Ctx *ctx, Expr *e, Type *expected) {
    CVal cond = compile_expr(ctx, e->u.ternary.cond, &(Type){ TY_BOOL, "Bool", NULL, 0 });
    tyg_local tmp = new_local(ctx);
    Type result;
    memset(&result, 0, sizeof(result));
    bool have = false;

    tyg_if(ctx->p, cond.val);
    int saved = ctx->var_count;
    CVal a = compile_expr(ctx, e->u.ternary.then_expr, expected);
    ctx->var_count = saved;
    a = case_branch_result(ctx, a, &result, &have, expected, e->line);
    store_local(ctx, tmp, scalar_for_type(result), a.val);

    tyg_else(ctx->p);
    saved = ctx->var_count;
    CVal b = compile_expr(ctx, e->u.ternary.else_expr, &result);
    ctx->var_count = saved;
    b = case_branch_result(ctx, b, &result, &have, expected, e->line);
    store_local(ctx, tmp, scalar_for_type(result), b.val);
    tyg_endif(ctx->p);

    return cval(load_local(ctx, tmp, scalar_for_type(result)), result);
}

static CVal compile_if_value(Ctx *ctx, IfBranch *branches, int branch_count,
                             StmtList *else_body, bool has_else, Type *expected, int line) {
    if (!has_else) fatal_line(line, "if/unless expression requires an else branch");
    if (branch_count <= 0) fatal_line(line, "if/unless expression needs a condition");
    tyg_local tmp = new_local(ctx);
    Type result;
    memset(&result, 0, sizeof(result));
    bool have = false;

    for (int i = 0; i < branch_count; i++) {
        if (i > 0) tyg_else(ctx->p);
        CVal cond = compile_expr(ctx, branches[i].cond, &(Type){ TY_BOOL, "Bool", NULL, 0 });
        tyg_if(ctx->p, cond.val);
        int saved = ctx->var_count;
        CVal v = compile_block_value(ctx, &branches[i].body, have ? &result : expected,
                                     branches[i].cond->line);
        ctx->var_count = saved;
        v = case_branch_result(ctx, v, &result, &have, expected, line);
        store_local(ctx, tmp, scalar_for_type(result), v.val);
    }

    tyg_else(ctx->p);
    int saved = ctx->var_count;
    CVal ev = compile_block_value(ctx, else_body, have ? &result : expected, line);
    ctx->var_count = saved;
    ev = case_branch_result(ctx, ev, &result, &have, expected, line);
    store_local(ctx, tmp, scalar_for_type(result), ev.val);

    for (int i = 0; i < branch_count; i++) tyg_endif(ctx->p);
    return cval(load_local(ctx, tmp, scalar_for_type(result)), result);
}

static CVal compile_block_value(Ctx *ctx, StmtList *body, Type *expected, int line) {
    if (body->count == 0) fatal_line(line, "expression branch requires a value");
    for (int i = 0; i < body->count - 1; i++) {
        if (tyg_block_terminated(ctx->p)) {
            fatal_line(body->items[i]->line, "branch terminates before producing a value");
        }
        compile_stmt(ctx, body->items[i]);
    }
    if (tyg_block_terminated(ctx->p)) {
        fatal_line(body->items[body->count - 1]->line, "branch terminates without producing a value");
    }
    Stmt *last = body->items[body->count - 1];
    switch (last->kind) {
        case ST_EXPR:
            return compile_expr(ctx, last->u.expr_stmt.expr, expected);
        case ST_IF:
            return compile_if_value(ctx, last->u.if_stmt.branches, last->u.if_stmt.branch_count,
                                    &last->u.if_stmt.else_body, last->u.if_stmt.has_else,
                                    expected, last->line);
        case ST_CASE:
            return compile_case_value(ctx, last->u.case_stmt.subject, last->u.case_stmt.whens,
                                      last->u.case_stmt.when_count, &last->u.case_stmt.else_body,
                                      last->u.case_stmt.has_else, expected, last->line);
        case ST_ASSIGN:
            return compile_assign(ctx, last);
        default:
            fatal_line(last->line, "expression branch must end with an expression");
    }
}

static void compile_if(Ctx *ctx, Stmt *s) {
    int n = s->u.if_stmt.branch_count;
    for (int i = 0; i < n; i++) {
        if (i > 0) {
            tyg_else(ctx->p);
        }
        IfBranch *b = &s->u.if_stmt.branches[i];
        CVal cond = compile_expr(ctx, b->cond, &(Type){ TY_BOOL, "Bool", NULL, 0 });
        tyg_if(ctx->p, cond.val);
        int saved = ctx->var_count;
        compile_stmt_list(ctx, &b->body);
        ctx->var_count = saved;
    }
    if (s->u.if_stmt.has_else) {
        tyg_else(ctx->p);
        int saved = ctx->var_count;
        compile_stmt_list(ctx, &s->u.if_stmt.else_body);
        ctx->var_count = saved;
    }
    for (int i = 0; i < n; i++) tyg_endif(ctx->p);

    bool all_return = s->u.if_stmt.has_else && block_always_returns(&s->u.if_stmt.else_body);
    if (all_return) {
        for (int i = 0; i < n; i++) {
            if (!block_always_returns(&s->u.if_stmt.branches[i].body)) { all_return = false; break; }
        }
    }
    if (all_return) tyg_unreachable(ctx->p);
}

static void emit_loop_step(Ctx *ctx, LoopFrame *f, int break_depth) {
    switch (f->mode) {
        case LSTEP_ASC_INCLUSIVE: {
            tyg_val cur = load_local(ctx, f->var_local, f->scalar);
            tyg_val end = load_local(ctx, f->end_local, f->scalar);
            tyg_val done = cmp(ctx, TYG_EQ, cur, end);
            tyg_if(ctx->p, done);
            tyg_break(ctx->p, break_depth);
            tyg_else(ctx->p);
            tyg_val next = bin(ctx, TYG_ADD, load_local(ctx, f->var_local, f->scalar),
                               iconst(ctx, f->scalar, 1));
            store_local(ctx, f->var_local, f->scalar, next);
            tyg_endif(ctx->p);
            break;
        }
        case LSTEP_ASC_EXCLUSIVE: {
            tyg_val next = bin(ctx, TYG_ADD, load_local(ctx, f->var_local, f->scalar),
                               iconst(ctx, f->scalar, 1));
            store_local(ctx, f->var_local, f->scalar, next);
            break;
        }
        case LSTEP_DESC_INCLUSIVE: {
            tyg_val cur = load_local(ctx, f->var_local, f->scalar);
            tyg_val end = load_local(ctx, f->end_local, f->scalar);
            tyg_val done = cmp(ctx, TYG_EQ, cur, end);
            tyg_if(ctx->p, done);
            tyg_break(ctx->p, break_depth);
            tyg_else(ctx->p);
            tyg_val next = bin(ctx, TYG_SUB, load_local(ctx, f->var_local, f->scalar),
                               iconst(ctx, f->scalar, 1));
            store_local(ctx, f->var_local, f->scalar, next);
            tyg_endif(ctx->p);
            break;
        }
        case LSTEP_CUSTOM: {
            tyg_val cur = load_local(ctx, f->var_local, f->scalar);
            tyg_val step = load_local(ctx, f->step_local, f->scalar);
            tyg_val overflow;
            tyg_val next = tyg_bin_ovf(ctx->p, TYG_SADD_OVF, cur, step, &overflow);
            tyg_if(ctx->p, overflow);
            tyg_break(ctx->p, break_depth);
            tyg_else(ctx->p);
            store_local(ctx, f->var_local, f->scalar, next);
            tyg_endif(ctx->p);
            break;
        }
    }
}

static void emit_iter_cond_break(Ctx *ctx, LoopFrame *f) {
    tyg_val cond;
    if (f->mode == LSTEP_CUSTOM) {
        tyg_val cur = load_local(ctx, f->var_local, f->scalar);
        tyg_val end = load_local(ctx, f->end_local, f->scalar);
        tyg_val step = load_local(ctx, f->step_local, f->scalar);
        tyg_local cond_local = new_local(ctx);
        store_local(ctx, cond_local, TYG_I8, iconst(ctx, TYG_I8, 0));
        tyg_if(ctx->p, cmp(ctx, TYG_SGT, step, iconst(ctx, f->scalar, 0)));
        store_local(ctx, cond_local, TYG_I8, cmp(ctx, TYG_SLE, cur, end));
        tyg_else(ctx->p);
        tyg_if(ctx->p, cmp(ctx, TYG_SLT, step, iconst(ctx, f->scalar, 0)));
        store_local(ctx, cond_local, TYG_I8, cmp(ctx, TYG_SGE, cur, end));
        tyg_endif(ctx->p);
        tyg_endif(ctx->p);
        cond = load_local(ctx, cond_local, TYG_I8);
    } else {
        tyg_val cur = load_local(ctx, f->var_local, f->scalar);
        tyg_val end = load_local(ctx, f->end_local, f->scalar);
        int c = f->mode == LSTEP_ASC_INCLUSIVE ? TYG_SLE
              : f->mode == LSTEP_ASC_EXCLUSIVE ? TYG_SLT : TYG_SGE;
        cond = cmp(ctx, c, cur, end);
    }
    tyg_if_not(ctx->p, cond);
    tyg_break(ctx->p, 0);
    tyg_endif(ctx->p);
}

static void emit_do_while_check(Ctx *ctx, LoopFrame *f, int break_depth) {
    CVal cond = compile_expr(ctx, f->do_cond, &(Type){ TY_BOOL, "Bool", NULL, 0 });
    if (f->do_until) {
        tyg_if(ctx->p, cond.val);
        tyg_break(ctx->p, break_depth);
        tyg_endif(ctx->p);
    } else {
        tyg_if_not(ctx->p, cond.val);
        tyg_break(ctx->p, break_depth);
        tyg_endif(ctx->p);
    }
}

typedef struct ModSet {
    const char **names;
    int *counts;
    int count;
    int cap;
} ModSet;

typedef struct AccessList {
    Expr **items;
    int count;
    int cap;
} AccessList;

typedef struct GuardList {
    tyg_val *items;
    int count;
    int cap;
} GuardList;

typedef struct Ival {
    tyg_val min;
    tyg_val max;
    bool nonneg;
} Ival;

static int modset_count(ModSet *ms, const char *name) {
    for (int i = 0; i < ms->count; i++) {
        if (strcmp(ms->names[i], name) == 0) return ms->counts[i];
    }
    return 0;
}

static void modset_add(ModSet *ms, const char *name) {
    for (int i = 0; i < ms->count; i++) {
        if (strcmp(ms->names[i], name) == 0) {
            ms->counts[i]++;
            return;
        }
    }
    if (ms->count == ms->cap) {
        ms->cap = ms->cap ? ms->cap * 2 : 8;
        ms->names = xrealloc(ms->names, sizeof(char *) * (size_t)ms->cap);
        ms->counts = xrealloc(ms->counts, sizeof(int) * (size_t)ms->cap);
    }
    ms->names[ms->count] = name;
    ms->counts[ms->count] = 1;
    ms->count++;
}

static void modset_free(ModSet *ms) {
    free(ms->names);
    free(ms->counts);
    ms->names = NULL;
    ms->counts = NULL;
    ms->count = 0;
    ms->cap = 0;
}

static void access_add(AccessList *list, Expr *e) {
    for (int i = 0; i < list->count; i++) {
        if (list->items[i] == e) return;
    }
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 8;
        list->items = xrealloc(list->items, sizeof(Expr *) * (size_t)list->cap);
    }
    list->items[list->count++] = e;
}

static void guard_add(GuardList *list, tyg_val v) {
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 8;
        list->items = xrealloc(list->items, sizeof(tyg_val) * (size_t)list->cap);
    }
    list->items[list->count++] = v;
}

static void guard_merge(GuardList *dst, GuardList *src) {
    for (int i = 0; i < src->count; i++) guard_add(dst, src->items[i]);
    free(src->items);
    src->items = NULL;
    src->count = 0;
    src->cap = 0;
}

static bool scan_expr_mods(Ctx *ctx, Expr *e, ModSet *mods);
static bool scan_stmt_mods(Ctx *ctx, Stmt *s, ModSet *mods);

static bool scan_stmt_list_mods(Ctx *ctx, StmtList *list, ModSet *mods) {
    for (int i = 0; i < list->count; i++) {
        if (scan_stmt_mods(ctx, list->items[i], mods)) return true;
    }
    return false;
}

static bool scan_expr_mods(Ctx *ctx, Expr *e, ModSet *mods) {
    if (e == NULL) return false;
    switch (e->kind) {
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_SYMBOL:
        case EX_SELF:
            return false;
        case EX_STRING:
            for (int i = 0; i < e->u.str_lit.count; i++) {
                if (e->u.str_lit.parts[i].is_expr &&
                    scan_expr_mods(ctx, e->u.str_lit.parts[i].expr, mods)) return true;
            }
            return false;
        case EX_IDENT:
            return ctx_find_var(ctx, e->u.ident.name) == NULL &&
                   modset_count(mods, e->u.ident.name) == 0;
        case EX_FIELD:
            return false;
        case EX_UNARY:
            return scan_expr_mods(ctx, e->u.unary.expr, mods);
        case EX_BINARY:
            return scan_expr_mods(ctx, e->u.binary.left, mods) ||
                   scan_expr_mods(ctx, e->u.binary.right, mods);
        case EX_ASSIGN:
            return scan_expr_mods(ctx, e->u.assign_expr.target, mods) ||
                   scan_expr_mods(ctx, e->u.assign_expr.value, mods);
        case EX_CALL:
        case EX_MEMBER:
        case EX_BLOCK_CALL:
        case EX_YIELD:
            return true;
        case EX_TERNARY:
            return scan_expr_mods(ctx, e->u.ternary.cond, mods) ||
                   scan_expr_mods(ctx, e->u.ternary.then_expr, mods) ||
                   scan_expr_mods(ctx, e->u.ternary.else_expr, mods);
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                if (scan_expr_mods(ctx, e->u.if_expr.branches[i].cond, mods) ||
                    scan_stmt_list_mods(ctx, &e->u.if_expr.branches[i].body, mods)) return true;
            }
            return scan_stmt_list_mods(ctx, &e->u.if_expr.else_body, mods);
        case EX_CASE:
            if (scan_expr_mods(ctx, e->u.case_expr.subject, mods)) return true;
            for (int i = 0; i < e->u.case_expr.when_count; i++) {
                CaseWhen *w = &e->u.case_expr.whens[i];
                for (int j = 0; j < w->pattern_count; j++) {
                    if (scan_expr_mods(ctx, w->patterns[j].expr, mods)) return true;
                }
                if (scan_stmt_list_mods(ctx, &w->body, mods)) return true;
            }
            return scan_stmt_list_mods(ctx, &e->u.case_expr.else_body, mods);
        case EX_TRY:
            return scan_expr_mods(ctx, e->u.try_expr.expr, mods);
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) {
                if (scan_expr_mods(ctx, e->u.array_lit.items[i], mods)) return true;
            }
            return false;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                if (scan_expr_mods(ctx, e->u.hash_lit.keys[i], mods) ||
                    scan_expr_mods(ctx, e->u.hash_lit.values[i], mods)) return true;
            }
            return false;
        case EX_INDEX:
            if (e->u.index_expr.is_slice && scan_expr_mods(ctx, e->u.index_expr.slice_end, mods)) return true;
            return scan_expr_mods(ctx, e->u.index_expr.obj, mods) ||
                   scan_expr_mods(ctx, e->u.index_expr.index, mods);
        case EX_NAMED_ARG:
            return scan_expr_mods(ctx, e->u.named_arg.value, mods);
    }
    return true;
}

static bool scan_stmt_mods(Ctx *ctx, Stmt *s, ModSet *mods) {
    switch (s->kind) {
        case ST_EXPR:
            return scan_expr_mods(ctx, s->u.expr_stmt.expr, mods);
        case ST_ASSIGN: {
            Expr *target = s->u.assign.target;
            if (target->kind == EX_IDENT) {
                modset_add(mods, target->u.ident.name);
            } else if (target->kind == EX_INDEX) {
                if (scan_expr_mods(ctx, target->u.index_expr.obj, mods) ||
                    scan_expr_mods(ctx, target->u.index_expr.index, mods)) return true;
                if (target->u.index_expr.is_slice &&
                    scan_expr_mods(ctx, target->u.index_expr.slice_end, mods)) return true;
            } else {
                return true;
            }
            return scan_expr_mods(ctx, s->u.assign.value, mods);
        }
        case ST_RETURN:
            return s->u.ret.has_value && scan_expr_mods(ctx, s->u.ret.value, mods);
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                if (scan_expr_mods(ctx, s->u.if_stmt.branches[i].cond, mods) ||
                    scan_stmt_list_mods(ctx, &s->u.if_stmt.branches[i].body, mods)) return true;
            }
            return s->u.if_stmt.has_else &&
                   scan_stmt_list_mods(ctx, &s->u.if_stmt.else_body, mods);
        case ST_WHILE:
            return scan_expr_mods(ctx, s->u.while_stmt.cond, mods) ||
                   scan_stmt_list_mods(ctx, &s->u.while_stmt.body, mods);
        case ST_DO_WHILE:
            return scan_stmt_list_mods(ctx, &s->u.do_while_stmt.body, mods) ||
                   scan_expr_mods(ctx, s->u.do_while_stmt.cond, mods);
        case ST_LOOP:
            return scan_stmt_list_mods(ctx, &s->u.loop_stmt.body, mods);
        case ST_FOR_RANGE:
            modset_add(mods, s->u.for_stmt.var);
            return scan_expr_mods(ctx, s->u.for_stmt.start, mods) ||
                   scan_expr_mods(ctx, s->u.for_stmt.end, mods) ||
                   scan_stmt_list_mods(ctx, &s->u.for_stmt.body, mods);
        case ST_ITER:
            return true;
        case ST_CASE:
            if (scan_expr_mods(ctx, s->u.case_stmt.subject, mods)) return true;
            for (int i = 0; i < s->u.case_stmt.when_count; i++) {
                CaseWhen *w = &s->u.case_stmt.whens[i];
                for (int j = 0; j < w->pattern_count; j++) {
                    if (scan_expr_mods(ctx, w->patterns[j].expr, mods)) return true;
                }
                if (scan_stmt_list_mods(ctx, &w->body, mods)) return true;
            }
            return s->u.case_stmt.has_else &&
                   scan_stmt_list_mods(ctx, &s->u.case_stmt.else_body, mods);
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            return false;
        case ST_TRY:
            return scan_stmt_list_mods(ctx, &s->u.try_stmt.body, mods) ||
                   scan_stmt_list_mods(ctx, &s->u.try_stmt.rescue_body, mods) ||
                   scan_stmt_list_mods(ctx, &s->u.try_stmt.ensure_body, mods);
    }
    return true;
}

static void collect_access_expr(Expr *e, AccessList *out);
static void collect_access_stmt(Stmt *s, AccessList *out);

static void collect_access_list(StmtList *list, AccessList *out) {
    for (int i = 0; i < list->count; i++) collect_access_stmt(list->items[i], out);
}

static void collect_access_expr(Expr *e, AccessList *out) {
    if (e == NULL) return;
    switch (e->kind) {
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_SYMBOL:
        case EX_SELF:
        case EX_IDENT:
        case EX_FIELD:
            return;
        case EX_STRING:
            for (int i = 0; i < e->u.str_lit.count; i++) {
                if (e->u.str_lit.parts[i].is_expr) collect_access_expr(e->u.str_lit.parts[i].expr, out);
            }
            return;
        case EX_UNARY:
            collect_access_expr(e->u.unary.expr, out);
            return;
        case EX_BINARY:
            collect_access_expr(e->u.binary.left, out);
            collect_access_expr(e->u.binary.right, out);
            return;
        case EX_ASSIGN:
            collect_access_expr(e->u.assign_expr.target, out);
            collect_access_expr(e->u.assign_expr.value, out);
            return;
        case EX_CALL:
            for (int i = 0; i < e->u.call.argc; i++) collect_access_expr(e->u.call.args[i], out);
            return;
        case EX_MEMBER:
            collect_access_expr(e->u.member.obj, out);
            for (int i = 0; i < e->u.member.argc; i++) collect_access_expr(e->u.member.args[i], out);
            return;
        case EX_TERNARY:
            collect_access_expr(e->u.ternary.cond, out);
            collect_access_expr(e->u.ternary.then_expr, out);
            collect_access_expr(e->u.ternary.else_expr, out);
            return;
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                collect_access_expr(e->u.if_expr.branches[i].cond, out);
                collect_access_list(&e->u.if_expr.branches[i].body, out);
            }
            collect_access_list(&e->u.if_expr.else_body, out);
            return;
        case EX_CASE:
            collect_access_expr(e->u.case_expr.subject, out);
            for (int i = 0; i < e->u.case_expr.when_count; i++) {
                CaseWhen *w = &e->u.case_expr.whens[i];
                for (int j = 0; j < w->pattern_count; j++) {
                    collect_access_expr(w->patterns[j].expr, out);
                }
                collect_access_list(&w->body, out);
            }
            collect_access_list(&e->u.case_expr.else_body, out);
            return;
        case EX_TRY:
            collect_access_expr(e->u.try_expr.expr, out);
            return;
        case EX_BLOCK_CALL:
            collect_access_expr(e->u.block_call.recv, out);
            for (int i = 0; i < e->u.block_call.argc; i++) {
                collect_access_expr(e->u.block_call.args[i], out);
            }
            return;
        case EX_YIELD:
            for (int i = 0; i < e->u.yield_expr.argc; i++) {
                collect_access_expr(e->u.yield_expr.args[i], out);
            }
            return;
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) {
                collect_access_expr(e->u.array_lit.items[i], out);
            }
            return;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                collect_access_expr(e->u.hash_lit.keys[i], out);
                collect_access_expr(e->u.hash_lit.values[i], out);
            }
            return;
        case EX_INDEX:
            if (!e->u.index_expr.is_slice) access_add(out, e);
            collect_access_expr(e->u.index_expr.obj, out);
            collect_access_expr(e->u.index_expr.index, out);
            if (e->u.index_expr.is_slice) collect_access_expr(e->u.index_expr.slice_end, out);
            return;
        case EX_NAMED_ARG:
            collect_access_expr(e->u.named_arg.value, out);
            return;
    }
}

static void collect_access_stmt(Stmt *s, AccessList *out) {
    switch (s->kind) {
        case ST_EXPR:
            collect_access_expr(s->u.expr_stmt.expr, out);
            return;
        case ST_ASSIGN:
            collect_access_expr(s->u.assign.target, out);
            collect_access_expr(s->u.assign.value, out);
            return;
        case ST_RETURN:
            if (s->u.ret.has_value) collect_access_expr(s->u.ret.value, out);
            return;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                collect_access_expr(s->u.if_stmt.branches[i].cond, out);
                collect_access_list(&s->u.if_stmt.branches[i].body, out);
            }
            collect_access_list(&s->u.if_stmt.else_body, out);
            return;
        case ST_CASE:
            collect_access_expr(s->u.case_stmt.subject, out);
            for (int i = 0; i < s->u.case_stmt.when_count; i++) {
                CaseWhen *w = &s->u.case_stmt.whens[i];
                for (int j = 0; j < w->pattern_count; j++) {
                    collect_access_expr(w->patterns[j].expr, out);
                }
                collect_access_list(&w->body, out);
            }
            collect_access_list(&s->u.case_stmt.else_body, out);
            return;
        case ST_TRY:
            collect_access_list(&s->u.try_stmt.body, out);
            collect_access_list(&s->u.try_stmt.rescue_body, out);
            collect_access_list(&s->u.try_stmt.ensure_body, out);
            return;
        case ST_WHILE:
        case ST_DO_WHILE:
        case ST_LOOP:
        case ST_FOR_RANGE:
        case ST_ITER:
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            return;
    }
}

static void aux_scan_list(StmtList *list, const char *name, int depth, int *inc, bool *ok);
static void aux_scan_expr(Expr *e, const char *name, int depth, int *inc, bool *ok);

static void aux_scan_stmt(Stmt *s, const char *name, int depth, int *inc, bool *ok) {
    if (!*ok || s == NULL) return;
    switch (s->kind) {
        case ST_EXPR:
            aux_scan_expr(s->u.expr_stmt.expr, name, depth, inc, ok);
            return;
        case ST_ASSIGN: {
            Expr *target = s->u.assign.target;
            if (target->kind == EX_IDENT && strcmp(target->u.ident.name, name) == 0) {
                Expr *value = s->u.assign.value;
                if (depth > 0 || strcmp(s->u.assign.op, "+=") != 0 ||
                    value->kind != EX_INT || value->u.int_lit.value <= 0) {
                    *ok = false;
                    return;
                }
                if (value->u.int_lit.value > 1000000) {
                    *ok = false;
                    return;
                }
                *inc += (int)value->u.int_lit.value;
                return;
            }
            aux_scan_expr(target, name, depth, inc, ok);
            aux_scan_expr(s->u.assign.value, name, depth, inc, ok);
            return;
        }
        case ST_RETURN:
            if (s->u.ret.has_value) aux_scan_expr(s->u.ret.value, name, depth, inc, ok);
            return;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                aux_scan_expr(s->u.if_stmt.branches[i].cond, name, depth, inc, ok);
                aux_scan_list(&s->u.if_stmt.branches[i].body, name, depth, inc, ok);
            }
            if (s->u.if_stmt.has_else) {
                aux_scan_list(&s->u.if_stmt.else_body, name, depth, inc, ok);
            }
            return;
        case ST_WHILE:
            aux_scan_expr(s->u.while_stmt.cond, name, depth + 1, inc, ok);
            aux_scan_list(&s->u.while_stmt.body, name, depth + 1, inc, ok);
            return;
        case ST_DO_WHILE:
            aux_scan_list(&s->u.do_while_stmt.body, name, depth + 1, inc, ok);
            aux_scan_expr(s->u.do_while_stmt.cond, name, depth + 1, inc, ok);
            return;
        case ST_LOOP:
            aux_scan_list(&s->u.loop_stmt.body, name, depth + 1, inc, ok);
            return;
        case ST_FOR_RANGE:
            if (strcmp(s->u.for_stmt.var, name) == 0) *ok = false;
            aux_scan_expr(s->u.for_stmt.start, name, depth + 1, inc, ok);
            aux_scan_expr(s->u.for_stmt.end, name, depth + 1, inc, ok);
            aux_scan_list(&s->u.for_stmt.body, name, depth + 1, inc, ok);
            return;
        case ST_ITER:
            if ((s->u.iter_stmt.var != NULL && strcmp(s->u.iter_stmt.var, name) == 0) ||
                (s->u.iter_stmt.var2 != NULL && strcmp(s->u.iter_stmt.var2, name) == 0)) {
                *ok = false;
            }
            aux_scan_expr(s->u.iter_stmt.recv, name, depth + 1, inc, ok);
            for (int i = 0; i < s->u.iter_stmt.argc; i++) {
                aux_scan_expr(s->u.iter_stmt.args[i], name, depth + 1, inc, ok);
            }
            aux_scan_list(&s->u.iter_stmt.body, name, depth + 1, inc, ok);
            return;
        case ST_CASE:
            aux_scan_expr(s->u.case_stmt.subject, name, depth, inc, ok);
            for (int i = 0; i < s->u.case_stmt.when_count; i++) {
                CaseWhen *w = &s->u.case_stmt.whens[i];
                for (int j = 0; j < w->pattern_count; j++) {
                    aux_scan_expr(w->patterns[j].expr, name, depth, inc, ok);
                }
                aux_scan_list(&w->body, name, depth, inc, ok);
            }
            if (s->u.case_stmt.has_else) {
                aux_scan_list(&s->u.case_stmt.else_body, name, depth, inc, ok);
            }
            return;
        case ST_TRY:
            aux_scan_list(&s->u.try_stmt.body, name, depth, inc, ok);
            aux_scan_list(&s->u.try_stmt.rescue_body, name, depth, inc, ok);
            aux_scan_list(&s->u.try_stmt.ensure_body, name, depth, inc, ok);
            return;
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            return;
    }
    *ok = false;
}

static void aux_scan_expr(Expr *e, const char *name, int depth, int *inc, bool *ok) {
    if (!*ok || e == NULL) return;
    switch (e->kind) {
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_SYMBOL:
        case EX_IDENT:
        case EX_SELF:
        case EX_FIELD:
            return;
        case EX_STRING:
            for (int i = 0; i < e->u.str_lit.count; i++) {
                if (e->u.str_lit.parts[i].is_expr) {
                    aux_scan_expr(e->u.str_lit.parts[i].expr, name, depth, inc, ok);
                }
            }
            return;
        case EX_UNARY:
            aux_scan_expr(e->u.unary.expr, name, depth, inc, ok);
            return;
        case EX_BINARY:
            aux_scan_expr(e->u.binary.left, name, depth, inc, ok);
            aux_scan_expr(e->u.binary.right, name, depth, inc, ok);
            return;
        case EX_ASSIGN:
            aux_scan_expr(e->u.assign_expr.target, name, depth, inc, ok);
            aux_scan_expr(e->u.assign_expr.value, name, depth, inc, ok);
            return;
        case EX_CALL:
            for (int i = 0; i < e->u.call.argc; i++) {
                aux_scan_expr(e->u.call.args[i], name, depth, inc, ok);
            }
            return;
        case EX_MEMBER:
            aux_scan_expr(e->u.member.obj, name, depth, inc, ok);
            for (int i = 0; i < e->u.member.argc; i++) {
                aux_scan_expr(e->u.member.args[i], name, depth, inc, ok);
            }
            return;
        case EX_TERNARY:
            aux_scan_expr(e->u.ternary.cond, name, depth, inc, ok);
            aux_scan_expr(e->u.ternary.then_expr, name, depth, inc, ok);
            aux_scan_expr(e->u.ternary.else_expr, name, depth, inc, ok);
            return;
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                aux_scan_expr(e->u.if_expr.branches[i].cond, name, depth, inc, ok);
                aux_scan_list(&e->u.if_expr.branches[i].body, name, depth, inc, ok);
            }
            aux_scan_list(&e->u.if_expr.else_body, name, depth, inc, ok);
            return;
        case EX_CASE:
            aux_scan_expr(e->u.case_expr.subject, name, depth, inc, ok);
            for (int i = 0; i < e->u.case_expr.when_count; i++) {
                CaseWhen *w = &e->u.case_expr.whens[i];
                for (int j = 0; j < w->pattern_count; j++) {
                    aux_scan_expr(w->patterns[j].expr, name, depth, inc, ok);
                }
                aux_scan_list(&w->body, name, depth, inc, ok);
            }
            aux_scan_list(&e->u.case_expr.else_body, name, depth, inc, ok);
            return;
        case EX_TRY:
            aux_scan_expr(e->u.try_expr.expr, name, depth, inc, ok);
            return;
        case EX_BLOCK_CALL:
            aux_scan_expr(e->u.block_call.recv, name, depth, inc, ok);
            for (int i = 0; i < e->u.block_call.argc; i++) {
                aux_scan_expr(e->u.block_call.args[i], name, depth, inc, ok);
            }
            aux_scan_list(&e->u.block_call.body, name, depth, inc, ok);
            return;
        case EX_YIELD:
            for (int i = 0; i < e->u.yield_expr.argc; i++) {
                aux_scan_expr(e->u.yield_expr.args[i], name, depth, inc, ok);
            }
            return;
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) {
                aux_scan_expr(e->u.array_lit.items[i], name, depth, inc, ok);
            }
            return;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                aux_scan_expr(e->u.hash_lit.keys[i], name, depth, inc, ok);
                aux_scan_expr(e->u.hash_lit.values[i], name, depth, inc, ok);
            }
            return;
        case EX_INDEX:
            aux_scan_expr(e->u.index_expr.obj, name, depth, inc, ok);
            aux_scan_expr(e->u.index_expr.index, name, depth, inc, ok);
            if (e->u.index_expr.is_slice) {
                aux_scan_expr(e->u.index_expr.slice_end, name, depth, inc, ok);
            }
            return;
        case EX_NAMED_ARG:
            aux_scan_expr(e->u.named_arg.value, name, depth, inc, ok);
            return;
    }
    *ok = false;
}

static void aux_scan_list(StmtList *list, const char *name, int depth, int *inc, bool *ok) {
    for (int i = 0; i < list->count && *ok; i++) {
        aux_scan_stmt(list->items[i], name, depth, inc, ok);
    }
}

typedef struct LenCacheEntry {
    const char *name;
    tyg_val len;
} LenCacheEntry;

typedef struct LoopGuardInfo {
    const char *loop_var;
    tyg_val loop_min;
    tyg_val loop_max;
    StmtList *body;
    bool has_iter_bound;
    tyg_val iter_bound;
    ModSet *mods;
    LenCacheEntry *len_cache;
    int len_cache_count;
    int len_cache_cap;
} LoopGuardInfo;

static tyg_val interval_ovf_check(Ctx *ctx, GuardList *conds, tyg_ovfop op,
                                  tyg_val a, tyg_val b) {
    tyg_val ovf = 0;
    tyg_val r = tyg_bin_ovf(ctx->p, op, a, b, &ovf);
    guard_add(conds, cmp(ctx, TYG_EQ, ovf, iconst(ctx, TYG_I8, 0)));
    return r;
}

static tyg_val interval_add(Ctx *ctx, GuardList *conds, tyg_val a, tyg_val b) {
    return interval_ovf_check(ctx, conds, TYG_SADD_OVF, a, b);
}

static tyg_val interval_sub(Ctx *ctx, GuardList *conds, tyg_val a, tyg_val b) {
    return interval_ovf_check(ctx, conds, TYG_SSUB_OVF, a, b);
}

static tyg_val interval_mul(Ctx *ctx, GuardList *conds, tyg_val a, tyg_val b) {
    return interval_ovf_check(ctx, conds, TYG_SMUL_OVF, a, b);
}

static bool build_interval(Ctx *ctx, Expr *e, LoopGuardInfo *info,
                           GuardList *conds, Ival *out) {
    if (e == NULL) return false;
    if (e->kind == EX_INT) {
        tyg_val c = iconst(ctx, TYG_I64, e->u.int_lit.value);
        out->min = c;
        out->max = c;
        out->nonneg = e->u.int_lit.value >= 0;
        return true;
    }
    if (e->kind == EX_IDENT) {
        Var *v = ctx_find_var(ctx, e->u.ident.name);
        if (v == NULL || !v->has_local || scalar_for_type(v->type) != TYG_I64) return false;
        if (strcmp(e->u.ident.name, info->loop_var) == 0) {
            out->min = info->loop_min;
            out->max = info->loop_max;
            out->nonneg = true;
            return true;
        }
        if (modset_count(info->mods, e->u.ident.name) > 0) {
            if (!info->has_iter_bound) return false;
            int inc = 0;
            bool ok = true;
            aux_scan_list(info->body, e->u.ident.name, 0, &inc, &ok);
            if (!ok || inc <= 0) return false;
            tyg_val entry = load_local(ctx, v->local, TYG_I64);
            tyg_val extra = interval_mul(ctx, conds, iconst(ctx, TYG_I64, inc),
                                         info->iter_bound);
            out->min = entry;
            out->max = interval_add(ctx, conds, entry, extra);
            out->nonneg = false;
            return true;
        }
        tyg_val val = load_local(ctx, v->local, TYG_I64);
        out->min = val;
        out->max = val;
        out->nonneg = false;
        return true;
    }
    if (e->kind != EX_BINARY) return false;
    const char *op = e->u.binary.op;
    if (strcmp(op, "+") != 0 && strcmp(op, "-") != 0 && strcmp(op, "*") != 0) return false;
    Ival a, b;
    if (!build_interval(ctx, e->u.binary.left, info, conds, &a)) return false;
    if (!build_interval(ctx, e->u.binary.right, info, conds, &b)) return false;
    if (strcmp(op, "+") == 0) {
        out->min = interval_add(ctx, conds, a.min, b.min);
        out->max = interval_add(ctx, conds, a.max, b.max);
        out->nonneg = a.nonneg && b.nonneg;
        return true;
    }
    if (strcmp(op, "-") == 0) {
        out->min = interval_sub(ctx, conds, a.min, b.max);
        out->max = interval_sub(ctx, conds, a.max, b.min);
        out->nonneg = false;
        return true;
    }
    if (!a.nonneg) {
        guard_add(conds, cmp(ctx, TYG_SGE, a.min, iconst(ctx, TYG_I64, 0)));
        a.nonneg = true;
    }
    if (!b.nonneg) {
        guard_add(conds, cmp(ctx, TYG_SGE, b.min, iconst(ctx, TYG_I64, 0)));
        b.nonneg = true;
    }
    out->min = interval_mul(ctx, conds, a.min, b.min);
    out->max = interval_mul(ctx, conds, a.max, b.max);
    out->nonneg = true;
    return true;
}

static bool build_access_guard(Ctx *ctx, Expr *e, LoopGuardInfo *info,
                               GuardList *conds) {
    if (e->kind != EX_INDEX || e->u.index_expr.is_slice) return false;
    Expr *base = e->u.index_expr.obj;
    if (base->kind != EX_IDENT) return false;
    Var *bv = ctx_find_var(ctx, base->u.ident.name);
    if (bv == NULL || !bv->has_local || bv->type.kind != TY_ARRAY) return false;
    if (modset_count(info->mods, base->u.ident.name) > 0) return false;
    Ival idx;
    if (!build_interval(ctx, e->u.index_expr.index, info, conds, &idx)) {
        return false;
    }
    if (!idx.nonneg) {
        guard_add(conds, cmp(ctx, TYG_SGE, idx.min, iconst(ctx, TYG_I64, 0)));
    }
    tyg_val len = 0;
    bool found = false;
    for (int i = 0; i < info->len_cache_count; i++) {
        if (strcmp(info->len_cache[i].name, base->u.ident.name) == 0) {
            len = info->len_cache[i].len;
            found = true;
            break;
        }
    }
    if (!found) {
        tyg_val arrp = load_local(ctx, bv->local, TYG_PTR);
        len = runtime_call(ctx, "stone_array_len_fast", &arrp, 1);
        if (info->len_cache_count == info->len_cache_cap) {
            info->len_cache_cap = info->len_cache_cap ? info->len_cache_cap * 2 : 4;
            info->len_cache = xrealloc(info->len_cache,
                                       sizeof(LenCacheEntry) * (size_t)info->len_cache_cap);
        }
        info->len_cache[info->len_cache_count].name = base->u.ident.name;
        info->len_cache[info->len_cache_count].len = len;
        info->len_cache_count++;
    }
    guard_add(conds, cmp(ctx, TYG_SLT, idx.max, len));
    return true;
}

static bool analyze_while_guard(Ctx *ctx, Stmt *s, GuardList *out_conds, AccessList *out_accesses) {
    if (s->u.while_stmt.is_until) return false;
    Expr *cond = s->u.while_stmt.cond;
    if (cond == NULL || cond->kind != EX_BINARY) return false;
    const char *op = cond->u.binary.op;
    bool inclusive;
    if (strcmp(op, "<") == 0) inclusive = false;
    else if (strcmp(op, "<=") == 0) inclusive = true;
    else return false;
    Expr *left = cond->u.binary.left;
    Expr *right = cond->u.binary.right;
    if (left->kind != EX_IDENT) return false;
    const char *loop_var = left->u.ident.name;
    Var *lv = ctx_find_var(ctx, loop_var);
    if (lv == NULL || !lv->has_local || scalar_for_type(lv->type) != TYG_I64) return false;

    Var *limit_var = NULL;
    tyg_val limit_val;
    if (right->kind == EX_INT) {
        limit_val = iconst(ctx, TYG_I64, right->u.int_lit.value);
    } else if (right->kind == EX_IDENT) {
        if (strcmp(right->u.ident.name, loop_var) == 0) return false;
        limit_var = ctx_find_var(ctx, right->u.ident.name);
        if (limit_var == NULL || !limit_var->has_local ||
            scalar_for_type(limit_var->type) != TYG_I64) return false;
        limit_val = load_local(ctx, limit_var->local, TYG_I64);
    } else {
        return false;
    }

    StmtList *body = &s->u.while_stmt.body;
    if (body->count == 0) return false;
    Stmt *last = body->items[body->count - 1];
    if (last->kind != ST_ASSIGN || strcmp(last->u.assign.op, "+=") != 0 ||
        last->u.assign.target->kind != EX_IDENT ||
        strcmp(last->u.assign.target->u.ident.name, loop_var) != 0) {
        return false;
    }
    Expr *step = last->u.assign.value;
    if (step->kind != EX_INT && step->kind != EX_IDENT) return false;
    if (step->kind == EX_INT && step->u.int_lit.value < 0) return false;

    ModSet mods;
    memset(&mods, 0, sizeof(mods));
    bool unsafe = scan_stmt_list_mods(ctx, body, &mods);
    if (unsafe || modset_count(&mods, loop_var) != 1) {
        modset_free(&mods);
        return false;
    }
    if (limit_var != NULL && modset_count(&mods, right->u.ident.name) > 0) {
        modset_free(&mods);
        return false;
    }
    Var *step_var = NULL;
    if (step->kind == EX_IDENT) {
        if (strcmp(step->u.ident.name, loop_var) == 0) {
            modset_free(&mods);
            return false;
        }
        step_var = ctx_find_var(ctx, step->u.ident.name);
        if (step_var == NULL || !step_var->has_local ||
            scalar_for_type(step_var->type) != TYG_I64 ||
            modset_count(&mods, step->u.ident.name) > 0) {
            modset_free(&mods);
            return false;
        }
    }

    AccessList candidates;
    memset(&candidates, 0, sizeof(candidates));
    collect_access_list(body, &candidates);
    if (candidates.count == 0) {
        modset_free(&mods);
        free(candidates.items);
        return false;
    }

    tyg_val loop_min = load_local(ctx, lv->local, TYG_I64);
    tyg_val one = iconst(ctx, TYG_I64, 1);
    GuardList g;
    memset(&g, 0, sizeof(g));
    tyg_val zero = iconst(ctx, TYG_I64, 0);
    guard_add(&g, cmp(ctx, TYG_SGE, loop_min, zero));
    guard_add(&g, cmp(ctx, inclusive ? TYG_SGE : TYG_SGT, limit_val, loop_min));
    tyg_val loop_max = inclusive ? limit_val
                                 : interval_sub(ctx, &g, limit_val, one);
    tyg_val step_val;
    bool step_positive;
    if (step_var != NULL) {
        step_val = load_local(ctx, step_var->local, TYG_I64);
        guard_add(&g, cmp(ctx, TYG_SGE, step_val, one));
        step_positive = true;
    } else {
        step_val = iconst(ctx, TYG_I64, step->u.int_lit.value);
        step_positive = step->u.int_lit.value > 0;
    }
    if (step_var != NULL || step->u.int_lit.value > 0) {
        tyg_val max_before = interval_sub(ctx, &g, iconst(ctx, TYG_I64, INT64_MAX), step_val);
        guard_add(&g, cmp(ctx, TYG_SLE, limit_val, max_before));
    }
    tyg_val iter_bound = interval_sub(ctx, &g, limit_val, loop_min);
    if (inclusive) iter_bound = interval_add(ctx, &g, iter_bound, one);
    LoopGuardInfo info;
    info.loop_var = loop_var;
    info.loop_min = loop_min;
    info.loop_max = loop_max;
    info.body = body;
    info.has_iter_bound = step_positive;
    info.iter_bound = iter_bound;
    info.mods = &mods;
    info.len_cache = NULL;
    info.len_cache_count = 0;
    info.len_cache_cap = 0;

    for (int i = 0; i < candidates.count; i++) {
        GuardList temp;
        memset(&temp, 0, sizeof(temp));
        if (build_access_guard(ctx, candidates.items[i], &info, &temp)) {
            access_add(out_accesses, candidates.items[i]);
            guard_merge(&g, &temp);
        } else {
            free(temp.items);
        }
    }
    free(info.len_cache);
    free(candidates.items);
    modset_free(&mods);
    if (out_accesses->count == 0) {
        free(g.items);
        return false;
    }
    *out_conds = g;
    return true;
}

static void compile_while_core(Ctx *ctx, Stmt *s) {
    tyg_loop(ctx->p);
    CVal cond = compile_expr(ctx, s->u.while_stmt.cond, &(Type){ TY_BOOL, "Bool", NULL, 0 });
    if (s->u.while_stmt.is_until) {
        cond.val = cmp(ctx, TYG_EQ, cond.val, iconst(ctx, TYG_I8, 0));
    }
    tyg_if_not(ctx->p, cond.val);
    tyg_break(ctx->p, 0);
    tyg_endif(ctx->p);
    int saved = ctx->var_count;
    loop_push(ctx, (LoopFrame){ 0 });
    tyg_loop(ctx->p);
    emit_process_tick(ctx);
    compile_stmt_list(ctx, &s->u.while_stmt.body);
    if (!tyg_block_terminated(ctx->p)) tyg_break(ctx->p, 0);
    tyg_endloop(ctx->p);
    loop_pop(ctx);
    ctx->var_count = saved;
    tyg_endloop(ctx->p);
}

static bool unroll_expr_safe(Expr *e) {
    if (e == NULL) return false;
    switch (e->kind) {
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_SYMBOL:
        case EX_IDENT:
        case EX_SELF:
        case EX_FIELD:
            return true;
        case EX_STRING:
            for (int i = 0; i < e->u.str_lit.count; i++) {
                if (e->u.str_lit.parts[i].is_expr &&
                    !unroll_expr_safe(e->u.str_lit.parts[i].expr)) return false;
            }
            return true;
        case EX_UNARY:
            return unroll_expr_safe(e->u.unary.expr);
        case EX_BINARY:
            return unroll_expr_safe(e->u.binary.left) &&
                   unroll_expr_safe(e->u.binary.right);
        case EX_INDEX:
            if (e->u.index_expr.is_slice) return false;
            return unroll_expr_safe(e->u.index_expr.obj) &&
                   unroll_expr_safe(e->u.index_expr.index);
        default:
            return false;
    }
}

static bool unroll_stmt_safe(Ctx *ctx, Stmt *s) {
    if (s->kind == ST_EXPR) return unroll_expr_safe(s->u.expr_stmt.expr);
    if (s->kind != ST_ASSIGN) return false;
    Expr *target = s->u.assign.target;
    if (target->kind == EX_IDENT) {
        if (ctx_find_var(ctx, target->u.ident.name) == NULL) return false;
    } else if (target->kind == EX_INDEX) {
        if (target->u.index_expr.is_slice || !unroll_expr_safe(target)) return false;
        Expr *base = target->u.index_expr.obj;
        if (base->kind != EX_IDENT || ctx_find_var(ctx, base->u.ident.name) == NULL) return false;
    } else {
        return false;
    }
    return unroll_expr_safe(s->u.assign.value);
}

static bool while_can_unroll(Ctx *ctx, Stmt *s) {
    Expr *cond = s->u.while_stmt.cond;
    if (cond == NULL || cond->kind != EX_BINARY) return false;
    if (strcmp(cond->u.binary.op, "<") != 0 && strcmp(cond->u.binary.op, "<=") != 0) return false;
    if (cond->u.binary.left->kind != EX_IDENT) return false;
    if (cond->u.binary.right->kind != EX_INT && cond->u.binary.right->kind != EX_IDENT) return false;
    StmtList *body = &s->u.while_stmt.body;
    if (body->count == 0) return false;
    Stmt *last = body->items[body->count - 1];
    if (last->kind != ST_ASSIGN || strcmp(last->u.assign.op, "+=") != 0) return false;
    if (last->u.assign.target->kind != EX_IDENT) return false;
    if (strcmp(last->u.assign.target->u.ident.name, cond->u.binary.left->u.ident.name) != 0) return false;
    if (last->u.assign.value->kind != EX_INT) return false;
    int64_t step = last->u.assign.value->u.int_lit.value;
    if (step <= 0 || step > 1000000) return false;
    for (int i = 0; i < body->count; i++) {
        if (!unroll_stmt_safe(ctx, body->items[i])) return false;
    }
    return true;
}

static void compile_while_unrolled_core(Ctx *ctx, Stmt *s, int factor) {
    Expr *cond = s->u.while_stmt.cond;
    bool inclusive = strcmp(cond->u.binary.op, "<=") == 0;
    const char *loop_var = cond->u.binary.left->u.ident.name;
    Var *lv = ctx_find_var(ctx, loop_var);
    Expr *right = cond->u.binary.right;
    StmtList *body = &s->u.while_stmt.body;
    Stmt *last = body->items[body->count - 1];
    int64_t step = last->u.assign.value->u.int_lit.value;
    int64_t offset = (int64_t)(factor - 1) * step;
    int64_t lim_const = 0;
    Var *lim_var = NULL;
    if (right->kind == EX_INT) {
        lim_const = right->u.int_lit.value;
    } else {
        lim_var = ctx_find_var(ctx, right->u.ident.name);
    }
    tyg_loop(ctx->p);
    tyg_val lim = lim_var != NULL ? load_local(ctx, lim_var->local, TYG_I64)
                                  : iconst(ctx, TYG_I64, lim_const);
    tyg_val threshold = bin(ctx, TYG_SUB, lim, iconst(ctx, TYG_I64, offset));
    tyg_val lv_val = load_local(ctx, lv->local, TYG_I64);
    tyg_val check = cmp(ctx, inclusive ? TYG_SLE : TYG_SLT, lv_val, threshold);
    tyg_if_not(ctx->p, check);
    tyg_break(ctx->p, 0);
    tyg_endif(ctx->p);
    loop_push(ctx, (LoopFrame){ 0 });
    for (int u = 0; u < factor; u++) {
        for (int i = 0; i < body->count; i++) compile_stmt(ctx, body->items[i]);
    }
    loop_pop(ctx);
    tyg_endloop(ctx->p);
    compile_while_core(ctx, s);
}

static void compile_while(Ctx *ctx, Stmt *s) {
    GuardList conds;
    AccessList approved;
    memset(&conds, 0, sizeof(conds));
    memset(&approved, 0, sizeof(approved));
    if (!analyze_while_guard(ctx, s, &conds, &approved)) {
        compile_while_core(ctx, s);
        return;
    }
    tyg_local guard_local = new_local(ctx);
    store_local(ctx, guard_local, TYG_I8, iconst(ctx, TYG_I8, 1));
    for (int i = 0; i < conds.count; i++) {
        tyg_if_not(ctx->p, conds.items[i]);
        store_local(ctx, guard_local, TYG_I8, iconst(ctx, TYG_I8, 0));
        tyg_endif(ctx->p);
    }
    tyg_if(ctx->p, load_local(ctx, guard_local, TYG_I8));
    int saved_unchecked = ctx->unchecked_count;
    for (int i = 0; i < approved.count; i++) ctx_push_unchecked(ctx, approved.items[i]);
    if (while_can_unroll(ctx, s)) {
        compile_while_unrolled_core(ctx, s, 4);
    } else {
        compile_while_core(ctx, s);
    }
    ctx->unchecked_count = saved_unchecked;
    tyg_else(ctx->p);
    compile_while_core(ctx, s);
    tyg_endif(ctx->p);
    free(conds.items);
    free(approved.items);
}

static void compile_do_while(Ctx *ctx, Stmt *s) {
    LoopFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.is_do_while = true;
    frame.do_cond = s->u.do_while_stmt.cond;
    frame.do_until = s->u.do_while_stmt.is_until;

    tyg_loop(ctx->p);
    int saved = ctx->var_count;
    loop_push(ctx, frame);
    tyg_loop(ctx->p);
    emit_process_tick(ctx);
    compile_stmt_list(ctx, &s->u.do_while_stmt.body);
    if (!tyg_block_terminated(ctx->p)) tyg_break(ctx->p, 0);
    tyg_endloop(ctx->p);
    loop_pop(ctx);
    ctx->var_count = saved;
    emit_do_while_check(ctx, &frame, 0);
    tyg_endloop(ctx->p);
}

static void compile_loop(Ctx *ctx, Stmt *s) {
    tyg_loop(ctx->p);
    int saved = ctx->var_count;
    loop_push(ctx, (LoopFrame){ 0 });
    tyg_loop(ctx->p);
    emit_process_tick(ctx);
    compile_stmt_list(ctx, &s->u.loop_stmt.body);
    if (!tyg_block_terminated(ctx->p)) tyg_break(ctx->p, 0);
    tyg_endloop(ctx->p);
    loop_pop(ctx);
    ctx->var_count = saved;
    tyg_endloop(ctx->p);
}

static void compile_int_pair(Ctx *ctx, Expr *a, Expr *b, CVal *av, CVal *bv,
                             const char *what, const char *aname, const char *bname, int line) {
    if (is_int_lit_expr(a) && !is_int_lit_expr(b)) {
        *bv = compile_expr_raw(ctx, b);
        if (!is_int(bv->type)) {
            fatal_line(line, "%s %s must be integer, got %s", what, bname, type_str(bv->type));
        }
        *av = compile_expr(ctx, a, &bv->type);
    } else {
        *av = compile_expr_raw(ctx, a);
        if (!is_int(av->type)) {
            fatal_line(line, "%s %s must be integer, got %s", what, aname, type_str(av->type));
        }
        if (is_int_lit_expr(b)) {
            *bv = compile_expr(ctx, b, &av->type);
        } else {
            *bv = compile_expr_raw(ctx, b);
        }
    }
    if (!is_int(bv->type)) {
        fatal_line(line, "%s %s must be integer, got %s", what, bname, type_str(bv->type));
    }
    if (!type_eq(av->type, bv->type)) {
        fatal_line(line, "type mismatch in %s: %s and %s", what, type_str(av->type), type_str(bv->type));
    }
}

static void emit_counted_loop(Ctx *ctx, Type loop_type, CVal startv, CVal endv,
                              LoopStepMode mode, CVal *stepv, const char *var,
                              StmtList *body, int line) {
    (void)line;
    int scalar = scalar_for_type(loop_type);
    tyg_local end_local = new_local(ctx);
    store_local(ctx, end_local, scalar, endv.val);
    tyg_local step_local = 0;
    if (mode == LSTEP_CUSTOM) {
        if (stepv == NULL) fatal_line(line, "internal: missing step value");
        step_local = new_local(ctx);
        store_local(ctx, step_local, scalar, stepv->val);
    }

    int saved_before = ctx->var_count;
    tyg_local var_local;
    if (var != NULL) {
        ctx_declare_local(ctx, var, loop_type, startv.val);
        var_local = ctx->vars[ctx->var_count - 1].local;
    } else {
        var_local = new_local(ctx);
        store_local(ctx, var_local, scalar, startv.val);
    }
    int saved_body = ctx->var_count;

    LoopFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.is_for = true;
    frame.mode = mode;
    frame.var_local = var_local;
    frame.end_local = end_local;
    frame.step_local = step_local;
    frame.scalar = scalar;

    tyg_loop(ctx->p);
    emit_iter_cond_break(ctx, &frame);
    loop_push(ctx, frame);
    tyg_loop(ctx->p);
    emit_process_tick(ctx);
    compile_stmt_list(ctx, body);
    if (!tyg_block_terminated(ctx->p)) tyg_break(ctx->p, 0);
    tyg_endloop(ctx->p);
    loop_pop(ctx);
    ctx->var_count = saved_body;
    emit_loop_step(ctx, &frame, 0);
    tyg_endloop(ctx->p);
    ctx->var_count = saved_before;
}

static void compile_for(Ctx *ctx, Stmt *s) {
    CVal startv, endv;
    compile_int_pair(ctx, s->u.for_stmt.start, s->u.for_stmt.end, &startv, &endv,
                     "for range", "start", "end", s->line);
    emit_counted_loop(ctx, startv.type, startv, endv,
                      s->u.for_stmt.inclusive ? LSTEP_ASC_INCLUSIVE : LSTEP_ASC_EXCLUSIVE,
                      NULL, s->u.for_stmt.var, &s->u.for_stmt.body, s->line);
}

static void compile_each(Ctx *ctx, Stmt *s) {
    if (s->u.iter_stmt.argc != 0) fatal_line(s->line, "each takes no arguments");
    CVal recv = compile_expr_raw(ctx, s->u.iter_stmt.recv);
    Type rt = recv.type;
    if (rt.kind != TY_ARRAY && rt.kind != TY_SLICE && rt.kind != TY_HASH) {
        fatal_line(s->line, "each requires Array, Slice, or Hash, got %s", type_str(rt));
    }
    const char *var = s->u.iter_stmt.var;
    const char *var2 = s->u.iter_stmt.var2;
    if (rt.kind == TY_HASH) {
        if (!var || !var2) fatal_line(s->line, "Hash#each requires two block parameters: |key, value|");
    } else if (var2 != NULL) {
        fatal_line(s->line, "each accepts one block parameter");
    }
    tyg_local recv_local = new_local(ctx);
    store_local(ctx, recv_local, TYG_PTR, recv.val);
    tyg_val rpv = load_local(ctx, recv_local, TYG_PTR);
    const char *lenfn = rt.kind == TY_HASH ? "stone_hash_len" :
                        rt.kind == TY_ARRAY ? "stone_array_len" : "stone_slice_len";
    tyg_val la[1] = { rpv };
    tyg_val lenv = runtime_call(ctx, lenfn, la, 1);
    tyg_local end_local = new_local(ctx);
    store_local(ctx, end_local, TYG_I64, lenv);
    int saved_before = ctx->var_count;
    tyg_local idx_local = new_local(ctx);
    store_local(ctx, idx_local, TYG_I64, iconst(ctx, TYG_I64, 0));
    tyg_local elem_local = 0, elem2_local = 0;
    if (var != NULL) {
        Type vt = rt.kind == TY_HASH ? rt.args[0] : rt.args[0];
        CVal z = zero_value(ctx, vt);
        ctx_declare_local(ctx, var, vt, z.val);
        elem_local = ctx->vars[ctx->var_count - 1].local;
    }
    if (var2 != NULL) {
        Type vt2 = rt.args[1];
        CVal z = zero_value(ctx, vt2);
        ctx_declare_local(ctx, var2, vt2, z.val);
        elem2_local = ctx->vars[ctx->var_count - 1].local;
    }
    int saved_body = ctx->var_count;
    LoopFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.is_for = true;
    frame.mode = LSTEP_ASC_EXCLUSIVE;
    frame.var_local = idx_local;
    frame.end_local = end_local;
    frame.scalar = TYG_I64;

    tyg_loop(ctx->p);
    emit_iter_cond_break(ctx, &frame);
    loop_push(ctx, frame);
    tyg_loop(ctx->p);
    if (!tyg_block_terminated(ctx->p)) {
        tyg_val idxv = load_local(ctx, idx_local, TYG_I64);
        tyg_val recvp = load_local(ctx, recv_local, TYG_PTR);
        if (rt.kind == TY_HASH) {
            tyg_val ka[2] = { recvp, idxv };
            tyg_val kb = runtime_call(ctx, "stone_hash_key_at", ka, 2);
            CVal kv = decode_payload(ctx, kb, rt.args[0]);
            if (elem_local) store_local(ctx, elem_local, scalar_for_type(kv.type), kv.val);
            tyg_val va[2] = { recvp, idxv };
            tyg_val vb = runtime_call(ctx, "stone_hash_value_at", va, 2);
            CVal vv = decode_payload(ctx, vb, rt.args[1]);
            if (elem2_local) store_local(ctx, elem2_local, scalar_for_type(vv.type), vv.val);
        } else {
            const char *getfn = rt.kind == TY_ARRAY ? "stone_array_get_fast" : "stone_slice_get";
            tyg_val ga[2] = { recvp, idxv };
            tyg_val bits = runtime_call(ctx, getfn, ga, 2);
            CVal ev = decode_payload(ctx, bits, rt.args[0]);
            if (elem_local) store_local(ctx, elem_local, scalar_for_type(ev.type), ev.val);
        }
    }
    compile_stmt_list(ctx, &s->u.iter_stmt.body);
    if (!tyg_block_terminated(ctx->p)) tyg_break(ctx->p, 0);
    tyg_endloop(ctx->p);
    loop_pop(ctx);
    ctx->var_count = saved_body;
    emit_loop_step(ctx, &frame, 0);
    tyg_endloop(ctx->p);
    ctx->var_count = saved_before;
}

static void compile_iter(Ctx *ctx, Stmt *s) {
    const char *method = s->u.iter_stmt.method;
    Expr *recv_expr = s->u.iter_stmt.recv;
    int argc = s->u.iter_stmt.argc;
    Expr **args = s->u.iter_stmt.args;
    CVal startv, endv, stepv;

    if (strcmp(method, "each") == 0) {
        compile_each(ctx, s);
        return;
    }
    if (s->u.iter_stmt.var2 != NULL) {
        fatal_line(s->line, "%s accepts at most one block parameter", method);
    }
    if (strcmp(method, "times") == 0) {
        if (argc != 0) fatal_line(s->line, "times takes no arguments");
        CVal recv = compile_expr_raw(ctx, recv_expr);
        if (!is_int(recv.type)) {
            fatal_line(s->line, "times requires an integer receiver, got %s", type_str(recv.type));
        }
        int scalar = scalar_for_type(recv.type);
        startv = cval(iconst(ctx, scalar, 0), recv.type);
        endv = recv;
        emit_counted_loop(ctx, recv.type, startv, endv, LSTEP_ASC_EXCLUSIVE, NULL,
                          s->u.iter_stmt.var, &s->u.iter_stmt.body, s->line);
        return;
    }

    if (strcmp(method, "upto") == 0 || strcmp(method, "downto") == 0) {
        if (argc != 1) fatal_line(s->line, "%s expects 1 argument", method);
        compile_int_pair(ctx, recv_expr, args[0], &startv, &endv, method, "start", "limit", s->line);
        LoopStepMode mode = strcmp(method, "upto") == 0 ? LSTEP_ASC_INCLUSIVE : LSTEP_DESC_INCLUSIVE;
        emit_counted_loop(ctx, startv.type, startv, endv, mode, NULL,
                          s->u.iter_stmt.var, &s->u.iter_stmt.body, s->line);
        return;
    }

    if (strcmp(method, "step") == 0) {
        if (argc < 1 || argc > 2) fatal_line(s->line, "step expects 1 or 2 arguments");
        compile_int_pair(ctx, recv_expr, args[0], &startv, &endv, "step", "start", "limit", s->line);
        int scalar = scalar_for_type(startv.type);
        if (argc == 2) {
            if (args[1]->kind == EX_INT && args[1]->u.int_lit.value == 0) {
                fatal_line(args[1]->line, "step cannot be 0");
            }
            stepv = compile_expr(ctx, args[1], &startv.type);
            if (!is_int(stepv.type)) {
                fatal_line(args[1]->line, "step value must be integer, got %s", type_str(stepv.type));
            }
        } else {
            stepv = cval(iconst(ctx, scalar, 1), startv.type);
        }
        emit_counted_loop(ctx, startv.type, startv, endv, LSTEP_CUSTOM, &stepv,
                          s->u.iter_stmt.var, &s->u.iter_stmt.body, s->line);
        return;
    }
    fatal_line(s->line, "unsupported iterator method '%s'", method);
}

static bool case_value_type_supported(Type t) {
    return t.kind == TY_STRING || t.kind == TY_SYMBOL || t.kind == TY_INT64 || t.kind == TY_INT32 ||
           t.kind == TY_FLOAT64 || t.kind == TY_BOOL;
}

static tyg_val emit_value_match_cond(Ctx *ctx, tyg_local subj_local, Type subj_type,
                                     CaseWhen *cw, int line) {
    int scalar = scalar_for_type(subj_type);
    if (cw->pattern_count == 1) {
        CVal pv = compile_expr(ctx, cw->patterns[0].expr, &subj_type);
        CVal sv = cval(load_local(ctx, subj_local, scalar), subj_type);
        return apply_binary_values(ctx, "==", sv, pv, line).val;
    }
    tyg_local matched = new_local(ctx);
    store_local(ctx, matched, TYG_I8, iconst(ctx, TYG_I8, 0));
    for (int i = 0; i < cw->pattern_count; i++) {
        tyg_val done = load_local(ctx, matched, TYG_I8);
        tyg_if_not(ctx->p, done);
        CVal pv = compile_expr(ctx, cw->patterns[i].expr, &subj_type);
        CVal sv = cval(load_local(ctx, subj_local, scalar), subj_type);
        CVal eq = apply_binary_values(ctx, "==", sv, pv, line);
        store_local(ctx, matched, TYG_I8, eq.val);
        tyg_endif(ctx->p);
    }
    return load_local(ctx, matched, TYG_I8);
}

static tyg_val emit_cond_match_cond(Ctx *ctx, CaseWhen *cw, int line) {
    if (cw->pattern_count == 1) {
        return compile_expr(ctx, cw->patterns[0].expr, &(Type){ TY_BOOL, "Bool", NULL, 0 }).val;
    }
    tyg_local matched = new_local(ctx);
    store_local(ctx, matched, TYG_I8, iconst(ctx, TYG_I8, 0));
    for (int i = 0; i < cw->pattern_count; i++) {
        tyg_val done = load_local(ctx, matched, TYG_I8);
        tyg_if_not(ctx->p, done);
        CVal c = compile_expr(ctx, cw->patterns[i].expr, &(Type){ TY_BOOL, "Bool", NULL, 0 });
        store_local(ctx, matched, TYG_I8, c.val);
        tyg_endif(ctx->p);
    }
    return load_local(ctx, matched, TYG_I8);
    (void)line;
}

static void case_store_value(Ctx *ctx, tyg_local tmp, Type *result, bool *have,
                             Type *expected, CVal v, int line) {
    v = case_branch_result(ctx, v, result, have, expected, line);
    store_local(ctx, tmp, scalar_for_type(*result), v.val);
}

static CVal compile_case_trait(Ctx *ctx, CVal sv, Expr *subject, CaseWhen *whens, int when_count,
                               StmtList *else_body, bool has_else, bool value_result,
                               Type *expected, int line) {
    ModuleDecl *src = program_find_module(ctx->c->prog, sv.type.name);
    if (!src) fatal_line(line, "unknown trait '%s'", sv.type.name);
    tyg_val tid_args[1] = { sv.val };
    tyg_val tid = runtime_call(ctx, "stone_trait_type", tid_args, 1);
    tyg_val data = runtime_call(ctx, "stone_trait_data", tid_args, 1);
    ModuleDecl **impls = NULL;
    int impl_count = 0;
    int total = ctx->c->prog->module_count;
    for (int i = 0; i < total; i++) {
        ModuleDecl *m = ctx->c->prog->modules[i];
        if (module_is_trait(m)) continue;
        if (m->type_param_count > 0 && (m->type_args == NULL || m->type_arg_count == 0)) continue;
        if (!module_includes(ctx->c, m, src->name, 0)) continue;
        impls = xrealloc(impls, sizeof(ModuleDecl *) * (size_t)(impl_count + 1));
        impls[impl_count++] = m;
    }
    bool *covered = xcalloc((size_t)(impl_count > 0 ? impl_count : 1), sizeof(bool));
    tyg_local tmp = 0;
    if (value_result) {
        tmp = new_local(ctx);
        store_local(ctx, tmp, TYG_I64, iconst(ctx, TYG_I64, 0));
    }
    Type result;
    memset(&result, 0, sizeof(result));
    bool have = false;
    const char *subj_name = subject->kind == EX_IDENT ? subject->u.ident.name : NULL;
    for (int i = 0; i < when_count; i++) {
        if (i > 0) tyg_else(ctx->p);
        CaseWhen *cw = &whens[i];
        if (cw->pattern_count == 0) fatal_line(line, "when needs at least one pattern");
        tyg_local matched = new_local(ctx);
        store_local(ctx, matched, TYG_I8, iconst(ctx, TYG_I8, 0));
        for (int j = 0; j < cw->pattern_count; j++) {
            Expr *pe = cw->patterns[j].expr;
            Type pt;
            resolve_type_expr(ctx, pe, &pt, pe->line);
            tyg_val eq = iconst(ctx, TYG_I8, 0);
            if (pt.kind == TY_MODULE) {
                ModuleDecl *pm = program_find_module(ctx->c->prog, pt.name);
                if (!pm) fatal_line(pe->line, "unknown module type '%s'", pt.name);
                if (!module_includes(ctx->c, pm, src->name, 0)) {
                    fatal_line(pe->line, "case pattern '%s' does not implement trait '%s'",
                               pt.name, src->name);
                }
                for (int k = 0; k < impl_count; k++) {
                    if (impls[k]->type_id == pm->type_id) covered[k] = true;
                }
                eq = cmp(ctx, TYG_EQ, tid, iconst(ctx, TYG_I64, (int64_t)pm->type_id));
            } else if (pt.kind == TY_TRAIT) {
                ModuleDecl *tm = program_find_module(ctx->c->prog, pt.name);
                if (!tm) fatal_line(pe->line, "unknown trait '%s'", pt.name);
                for (int k = 0; k < impl_count; k++) {
                    if (!module_includes(ctx->c, impls[k], tm->name, 0)) continue;
                    covered[k] = true;
                    tyg_val cmpv = cmp(ctx, TYG_EQ, tid,
                                       iconst(ctx, TYG_I64, (int64_t)impls[k]->type_id));
                    eq = bin(ctx, TYG_OR, eq, cmpv);
                }
            } else {
                fatal_line(pe->line, "case pattern must be a module or trait type, got %s",
                           type_str(pt));
            }
            tyg_val old = load_local(ctx, matched, TYG_I8);
            store_local(ctx, matched, TYG_I8, bin(ctx, TYG_OR, old, eq));
        }
        tyg_val cond = load_local(ctx, matched, TYG_I8);
        tyg_if(ctx->p, cond);
        int saved = ctx->var_count;
        if (subj_name != NULL) {
            Type narrow_type = sv.type;
            tyg_val narrow_val = sv.val;
            if (cw->pattern_count == 1) {
                Type pt;
                resolve_type_expr(ctx, cw->patterns[0].expr, &pt, cw->patterns[0].expr->line);
                if (pt.kind == TY_MODULE) {
                    narrow_type = pt;
                    narrow_val = data;
                } else if (pt.kind == TY_TRAIT) {
                    narrow_type = pt;
                    narrow_val = sv.val;
                }
            }
            Var v;
            v.name = xstrdup(subj_name);
            v.type = narrow_type;
            v.has_local = false;
            v.local = -1;
            v.direct = narrow_val;
            ctx_push_var(ctx, v);
        }
        if (value_result) {
            CVal v = compile_block_value(ctx, &whens[i].body, have ? &result : expected, line);
            ctx->var_count = saved;
            case_store_value(ctx, tmp, &result, &have, expected, v, line);
        } else {
            compile_stmt_list(ctx, &whens[i].body);
            ctx->var_count = saved;
        }
    }
    if (has_else) {
        tyg_else(ctx->p);
        int saved = ctx->var_count;
        if (value_result) {
            CVal v = compile_block_value(ctx, else_body, have ? &result : expected, line);
            ctx->var_count = saved;
            case_store_value(ctx, tmp, &result, &have, expected, v, line);
        } else {
            compile_stmt_list(ctx, else_body);
            ctx->var_count = saved;
        }
    }
    for (int i = 0; i < when_count; i++) tyg_endif(ctx->p);
    bool exhaustive = impl_count > 0;
    for (int i = 0; i < impl_count; i++) {
        if (!covered[i]) { exhaustive = false; break; }
    }
    if (value_result && !has_else && !exhaustive) {
        fatal_line(line, "case expression requires an else branch unless trait cases are exhaustive");
    }
    if (!value_result) {
        bool all_branches_return = true;
        for (int i = 0; i < when_count; i++) {
            if (!block_always_returns(&whens[i].body)) { all_branches_return = false; break; }
        }
        bool else_returns = has_else && block_always_returns(else_body);
        if (all_branches_return && (else_returns || (!has_else && exhaustive))) {
            tyg_unreachable(ctx->p);
        }
    }
    free(covered);
    free(impls);
    if (value_result) {
        if (!have) fatal_line(line, "case expression has no value");
        return cval(load_local(ctx, tmp, scalar_for_type(result)), result);
    }
    return cval(0, ty_void());
}

static CVal compile_case_common(Ctx *ctx, Expr *subject, CaseWhen *whens, int when_count,
                                StmtList *else_body, bool has_else, bool value_result,
                                Type *expected, int line) {
    if (when_count == 0) fatal_line(line, "case needs at least one when branch");
    tyg_local tmp = 0;
    if (value_result) {
        tmp = new_local(ctx);
        store_local(ctx, tmp, TYG_I64, iconst(ctx, TYG_I64, 0));
    }
    Type result;
    memset(&result, 0, sizeof(result));
    bool have = false;

    if (subject != NULL) {
        CVal sv = compile_expr_raw(ctx, subject);
        if (sv.type.kind == TY_TRAIT) {
            return compile_case_trait(ctx, sv, subject, whens, when_count, else_body,
                                      has_else, value_result, expected, line);
        }
        if (sv.type.kind == TY_UNION) {
            int total = 0;
            for (int i = 0; i < when_count; i++) {
                if (whens[i].pattern_count == 0) fatal_line(line, "when needs at least one pattern");
                total += whens[i].pattern_count;
            }
            int64_t *values = xcalloc((size_t)total, sizeof(int64_t));
            int *cases = xcalloc((size_t)total, sizeof(int));
            Type *branch_types = xcalloc((size_t)when_count, sizeof(Type));
            AliasDecl *alias = program_find_alias(ctx->c->prog, sv.type.name);
            if (!alias) fatal_line(line, "unknown union alias '%s'", sv.type.name);
            int pos = 0;
            for (int i = 0; i < when_count; i++) {
                CaseWhen *cw = &whens[i];
                branch_types[i] = sv.type;
                for (int j = 0; j < cw->pattern_count; j++) {
                    Expr *pe = cw->patterns[j].expr;
                    if (pe->kind != EX_IDENT) {
                        fatal_line(pe->line, "union case pattern must be a module name");
                    }
                    Type mt = resolve_type(ctx->c, pe->u.ident.name, NULL, pe->line);
                    if (mt.kind != TY_MODULE) {
                        fatal_line(pe->line, "case when expects a module type, got %s", type_str(mt));
                    }
                    int tag = union_tag(ctx->c, alias, mt.name, pe->line);
                    for (int k = 0; k < pos; k++) {
                        if (values[k] == tag) {
                            fatal_line(pe->line, "duplicate case branch for '%s'", mt.name);
                        }
                    }
                    values[pos] = tag;
                    cases[pos] = i;
                    pos++;
                    if (cw->pattern_count == 1) branch_types[i] = mt;
                }
            }
            bool exhaustive = pos == alias->type_count;
            if (value_result && !has_else && !exhaustive) {
                fatal_line(line, "case expression requires an else branch unless union cases are exhaustive");
            }
            bool all_branches_return = true;
            for (int i = 0; i < when_count; i++) {
                if (!block_always_returns(&whens[i].body)) all_branches_return = false;
            }
            tyg_val tag_val = tyg_load(ctx->p, TYG_I32, tyg_at_val(sv.val, 0));
            tyg_switch(ctx->p, tag_val, pos, values, cases, when_count);
            const char *subj_name = subject->kind == EX_IDENT ? subject->u.ident.name : NULL;
            for (int i = 0; i < when_count; i++) {
                tyg_case(ctx->p, i);
                int saved = ctx->var_count;
                if (subj_name != NULL && whens[i].pattern_count == 1) {
                    tyg_val member_ptr = tyg_load(ctx->p, TYG_PTR, tyg_at_val(sv.val, 8));
                    Var v;
                    v.name = xstrdup(subj_name);
                    v.type = branch_types[i];
                    v.has_local = false;
                    v.local = -1;
                    v.direct = member_ptr;
                    ctx_push_var(ctx, v);
                }
                if (value_result) {
                    CVal v = compile_block_value(ctx, &whens[i].body,
                                                 have ? &result : expected, line);
                    ctx->var_count = saved;
                    case_store_value(ctx, tmp, &result, &have, expected, v, line);
                } else {
                    compile_stmt_list(ctx, &whens[i].body);
                    ctx->var_count = saved;
                }
            }
            tyg_default(ctx->p);
            if (has_else) {
                int saved = ctx->var_count;
                if (value_result) {
                    CVal v = compile_block_value(ctx, else_body, have ? &result : expected, line);
                    ctx->var_count = saved;
                    case_store_value(ctx, tmp, &result, &have, expected, v, line);
                } else {
                    compile_stmt_list(ctx, else_body);
                    ctx->var_count = saved;
                }
            }
            tyg_endswitch(ctx->p);
            if (!value_result) {
                bool else_returns = has_else && block_always_returns(else_body);
                if (all_branches_return && ((has_else && else_returns) || (!has_else && exhaustive))) {
                    tyg_unreachable(ctx->p);
                }
            }
            free(values);
            free(cases);
            free(branch_types);
            if (value_result) {
                if (!have) fatal_line(line, "case expression has no value");
                return cval(load_local(ctx, tmp, scalar_for_type(result)), result);
            }
            return cval(0, ty_void());
        }

        if (!case_value_type_supported(sv.type)) {
            fatal_line(line, "case subject type %s is not supported for value patterns", type_str(sv.type));
        }
        if (value_result && !has_else) {
            fatal_line(line, "case expression requires an else branch");
        }
        int scalar = scalar_for_type(sv.type);
        tyg_local subj_local = new_local(ctx);
        store_local(ctx, subj_local, scalar, sv.val);
        for (int i = 0; i < when_count; i++) {
            if (i > 0) tyg_else(ctx->p);
            tyg_val cond = emit_value_match_cond(ctx, subj_local, sv.type, &whens[i], line);
            tyg_if(ctx->p, cond);
            int saved = ctx->var_count;
            if (value_result) {
                CVal v = compile_block_value(ctx, &whens[i].body, have ? &result : expected, line);
                ctx->var_count = saved;
                case_store_value(ctx, tmp, &result, &have, expected, v, line);
            } else {
                compile_stmt_list(ctx, &whens[i].body);
                ctx->var_count = saved;
            }
        }
        if (has_else) {
            tyg_else(ctx->p);
            int saved = ctx->var_count;
            if (value_result) {
                CVal v = compile_block_value(ctx, else_body, have ? &result : expected, line);
                ctx->var_count = saved;
                case_store_value(ctx, tmp, &result, &have, expected, v, line);
            } else {
                compile_stmt_list(ctx, else_body);
                ctx->var_count = saved;
            }
        }
        for (int i = 0; i < when_count; i++) tyg_endif(ctx->p);
        if (!value_result) {
            bool all_return = has_else && block_always_returns(else_body);
            if (all_return) {
                for (int i = 0; i < when_count; i++) {
                    if (!block_always_returns(&whens[i].body)) { all_return = false; break; }
                }
            }
            if (all_return) tyg_unreachable(ctx->p);
            return cval(0, ty_void());
        }
        if (!have) fatal_line(line, "case expression has no value");
        return cval(load_local(ctx, tmp, scalar_for_type(result)), result);
    }

    /* Subjectless `case when condition` form. */
    if (value_result && !has_else) {
        fatal_line(line, "case expression requires an else branch");
    }
    for (int i = 0; i < when_count; i++) {
        if (i > 0) tyg_else(ctx->p);
        tyg_val cond = emit_cond_match_cond(ctx, &whens[i], line);
        tyg_if(ctx->p, cond);
        int saved = ctx->var_count;
        if (value_result) {
            CVal v = compile_block_value(ctx, &whens[i].body, have ? &result : expected, line);
            ctx->var_count = saved;
            case_store_value(ctx, tmp, &result, &have, expected, v, line);
        } else {
            compile_stmt_list(ctx, &whens[i].body);
            ctx->var_count = saved;
        }
    }
    if (has_else) {
        tyg_else(ctx->p);
        int saved = ctx->var_count;
        if (value_result) {
            CVal v = compile_block_value(ctx, else_body, have ? &result : expected, line);
            ctx->var_count = saved;
            case_store_value(ctx, tmp, &result, &have, expected, v, line);
        } else {
            compile_stmt_list(ctx, else_body);
            ctx->var_count = saved;
        }
    }
    for (int i = 0; i < when_count; i++) tyg_endif(ctx->p);
    if (!value_result) {
        bool all_return = has_else && block_always_returns(else_body);
        if (all_return) {
            for (int i = 0; i < when_count; i++) {
                if (!block_always_returns(&whens[i].body)) { all_return = false; break; }
            }
        }
        if (all_return) tyg_unreachable(ctx->p);
        return cval(0, ty_void());
    }
    if (!have) fatal_line(line, "case expression has no value");
    return cval(load_local(ctx, tmp, scalar_for_type(result)), result);
}

static void compile_case(Ctx *ctx, Stmt *s) {
    (void)compile_case_common(ctx, s->u.case_stmt.subject, s->u.case_stmt.whens,
                              s->u.case_stmt.when_count, &s->u.case_stmt.else_body,
                              s->u.case_stmt.has_else, false, NULL, s->line);
}

static CVal compile_case_value(Ctx *ctx, Expr *subject, CaseWhen *whens, int when_count,
                               StmtList *else_body, bool has_else, Type *expected, int line) {
    return compile_case_common(ctx, subject, whens, when_count, else_body, has_else,
                               true, expected, line);
}

static bool block_always_terminates(const StmtList *l);
static bool stmt_always_terminates(const Stmt *s) {
    switch (s->kind) {
        case ST_RETURN:
            return true;
        case ST_EXPR: {
            Expr *e = s->u.expr_stmt.expr;
            if (e->kind == EX_CALL &&
                (strcmp(e->u.call.name, "raise") == 0 || strcmp(e->u.call.name, "panic") == 0)) {
                return true;
            }
            return false;
        }
        case ST_IF: {
            if (!s->u.if_stmt.has_else) return false;
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                if (!block_always_terminates(&s->u.if_stmt.branches[i].body)) return false;
            }
            return block_always_terminates(&s->u.if_stmt.else_body);
        }
        case ST_CASE: {
            if (!s->u.case_stmt.has_else) return false;
            for (int i = 0; i < s->u.case_stmt.when_count; i++) {
                if (!block_always_terminates(&s->u.case_stmt.whens[i].body)) return false;
            }
            return block_always_terminates(&s->u.case_stmt.else_body);
        }
        case ST_TRY: {
            if (s->u.try_stmt.has_ensure &&
                block_always_terminates(&s->u.try_stmt.ensure_body)) return true;
            bool body_exits = block_always_terminates(&s->u.try_stmt.body);
            if (!s->u.try_stmt.has_rescue) return body_exits;
            return body_exits && block_always_terminates(&s->u.try_stmt.rescue_body);
        }
        default:
            return false;
    }
}

static bool block_always_terminates(const StmtList *l) {
    for (int i = 0; i < l->count; i++) {
        if (stmt_always_terminates(l->items[i])) return true;
    }
    return false;
}

static void compile_try_stmt(Ctx *ctx, Stmt *s) {
    StmtList *body = &s->u.try_stmt.body;
    StmtList *rescue_body = &s->u.try_stmt.rescue_body;
    StmtList *ensure_body = &s->u.try_stmt.ensure_body;
    bool has_rescue = s->u.try_stmt.has_rescue;
    bool has_ensure = s->u.try_stmt.has_ensure;
    tyg_val env = runtime_call(ctx, "stone_try_begin", NULL, 0);
    tyg_val code = call_setjmp(ctx, env);
    tyg_val normal = cmp(ctx, TYG_EQ, code, iconst(ctx, TYG_I32, 0));
    tyg_if(ctx->p, normal);
    TryFrame tf;
    memset(&tf, 0, sizeof(tf));
    tf.env = env;
    tf.has_handler = true;
    tf.ensure_body = has_ensure ? ensure_body : NULL;
    tf.loop_depth = ctx->loop_count;
    tf.prev = ctx->try_stack;
    ctx->try_stack = &tf;
    compile_stmt_list(ctx, body);
    ctx->try_stack = tf.prev;
    if (!tyg_block_terminated(ctx->p)) {
        emit_try_frame_cleanup(ctx, &tf);
    }
    tyg_else(ctx->p);
    if (!has_rescue) {
        if (has_ensure) {
            TryFrame clearf;
            memset(&clearf, 0, sizeof(clearf));
            clearf.clear_exception = true;
            clearf.loop_depth = ctx->loop_count;
            clearf.prev = ctx->try_stack;
            ctx->try_stack = &clearf;
            compile_stmt_list(ctx, ensure_body);
            ctx->try_stack = clearf.prev;
        }
        if (!tyg_block_terminated(ctx->p)) {
            runtime_call(ctx, "stone_exc_reraise", NULL, 0);
            tyg_trap(ctx->p);
        }
    } else {
        tyg_val env2 = runtime_call(ctx, "stone_try_begin", NULL, 0);
        tyg_val code2 = call_setjmp(ctx, env2);
        tyg_val normal2 = cmp(ctx, TYG_EQ, code2, iconst(ctx, TYG_I32, 0));
        tyg_if(ctx->p, normal2);
        tyg_val exc = runtime_call(ctx, "stone_exc_take", NULL, 0);
        int saved_vars = ctx->var_count;
        if (s->u.try_stmt.rescue_var != NULL) {
            ctx_declare_local(ctx, s->u.try_stmt.rescue_var, ty_string(), exc);
        }
        TryFrame tf2;
        memset(&tf2, 0, sizeof(tf2));
        tf2.env = env2;
        tf2.has_handler = true;
        tf2.pop_exception = true;
        tf2.ensure_body = has_ensure ? ensure_body : NULL;
        tf2.loop_depth = ctx->loop_count;
        tf2.prev = ctx->try_stack;
        ctx->try_stack = &tf2;
        compile_stmt_list(ctx, rescue_body);
        ctx->try_stack = tf2.prev;
        ctx->var_count = saved_vars;
        if (!tyg_block_terminated(ctx->p)) {
            emit_try_frame_cleanup(ctx, &tf2);
        }
        tyg_else(ctx->p);
        runtime_call(ctx, "stone_exc_pop", NULL, 0);
        if (has_ensure) {
            TryFrame clearf;
            memset(&clearf, 0, sizeof(clearf));
            clearf.clear_exception = true;
            clearf.loop_depth = ctx->loop_count;
            clearf.prev = ctx->try_stack;
            ctx->try_stack = &clearf;
            compile_stmt_list(ctx, ensure_body);
            ctx->try_stack = clearf.prev;
        }
        if (!tyg_block_terminated(ctx->p)) {
            runtime_call(ctx, "stone_exc_reraise", NULL, 0);
            tyg_trap(ctx->p);
        }
        tyg_endif(ctx->p);
    }
    tyg_endif(ctx->p);
    ctx->try_stack = tf.prev;
    if (!tyg_block_terminated(ctx->p) && stmt_always_terminates(s)) {
        tyg_trap(ctx->p);
    }
}

static void compile_stmt(Ctx *ctx, Stmt *s) {
    switch (s->kind) {
        case ST_EXPR: {
            CVal v = compile_expr_raw(ctx, s->u.expr_stmt.expr);
            (void)v;
            break;
        }
        case ST_ASSIGN:
            (void)compile_assign(ctx, s);
            break;
        case ST_RETURN:
            compile_return(ctx, s);
            break;
        case ST_IF:
            compile_if(ctx, s);
            break;
        case ST_WHILE:
            compile_while(ctx, s);
            break;
        case ST_DO_WHILE:
            compile_do_while(ctx, s);
            break;
        case ST_LOOP:
            compile_loop(ctx, s);
            break;
        case ST_FOR_RANGE:
            compile_for(ctx, s);
            break;
        case ST_ITER:
            compile_iter(ctx, s);
            break;
        case ST_CASE:
            compile_case(ctx, s);
            break;
        case ST_TRY:
            compile_try_stmt(ctx, s);
            break;
        case ST_BREAK:
            if (ctx->loop_count <= 0) fatal_line(s->line, "'break' outside a loop");
            emit_try_exit_loops(ctx, ctx->loop_count);
            if (!tyg_block_terminated(ctx->p)) tyg_break(ctx->p, 1);
            break;
        case ST_CONTINUE: {
            if (ctx->loop_count <= 0) fatal_line(s->line, "'continue' outside a loop");
            LoopFrame lf = ctx->loop_stack[ctx->loop_count - 1];
            emit_try_exit_loops(ctx, ctx->loop_count);
            if (!tyg_block_terminated(ctx->p)) {
                if (lf.is_for) {
                    emit_loop_step(ctx, &lf, 1);
                } else if (lf.is_do_while) {
                    emit_do_while_check(ctx, &lf, 1);
                }
                if (!tyg_block_terminated(ctx->p)) tyg_continue(ctx->p, 1);
            }
            break;
        }
        case ST_REDO:
            if (ctx->loop_count <= 0) fatal_line(s->line, "'redo' outside a loop");
            emit_try_exit_loops(ctx, ctx->loop_count);
            if (!tyg_block_terminated(ctx->p)) tyg_continue(ctx->p, 0);
            break;
    }
}

static CVal compile_block_body(Ctx *ctx, StmtList *body, Type *expected, int line) {
    if (body->count == 0) {
        if (expected != NULL && expected->kind != TY_VOID) {
            fatal_line(line, "block must produce a value of type %s", type_str(*expected));
        }
        return cval(0, ty_void());
    }
    Stmt *last = body->items[body->count - 1];
    bool value_last = last->kind == ST_EXPR || last->kind == ST_ASSIGN ||
                      (last->kind == ST_IF && last->u.if_stmt.has_else) ||
                      (last->kind == ST_CASE && last->u.case_stmt.has_else) ||
                      (expected != NULL && expected->kind != TY_VOID);
    if (!value_last) {
        compile_stmt_list(ctx, body);
        return cval(0, ty_void());
    }
    return compile_block_value(ctx, body, expected, line);
}

static void compile_stmt_list(Ctx *ctx, StmtList *list) {
    for (int i = 0; i < list->count; i++) {
        if (tyg_block_terminated(ctx->p)) break;
        compile_stmt(ctx, list->items[i]);
    }
}

/* ================================================================== */
/* Function specs and emission                                        */
/* ================================================================== */

static FuncSpec *find_spec(Compiler *c, const char *key) {
    for (int i = 0; i < c->spec_count; i++) {
        if (strcmp(c->specs[i]->key, key) == 0) return c->specs[i];
    }
    return NULL;
}

static FuncSpec *new_spec(Compiler *c, const char *key, DefDecl *decl, ModuleDecl *module,
                          FuncKind kind, Subst *subst, Type ret, Type *params, int param_count,
                          bool is_main, bool has_env) {
    FuncSpec *existing = find_spec(c, key);
    if (existing) return existing;
    FuncSpec *spec = xcalloc(1, sizeof(FuncSpec));
    spec->key = xstrdup(key);
    spec->decl = decl;
    spec->module = module;
    spec->kind = kind;
    if (subst) spec->subst = subst_copy(subst);
    spec->ret_type = ret;
    spec->param_count = param_count;
    if (param_count > 0) {
        spec->param_types = xcalloc((size_t)param_count, sizeof(Type));
        memcpy(spec->param_types, params, sizeof(Type) * (size_t)param_count);
    }
    spec->is_main = is_main;
    spec->has_env = has_env;

    char *safe_key = xasprintf("%s", key);
    for (char *p = safe_key; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (!(isalnum(ch) || ch == '_')) *p = '_';
    }
    unsigned sym_flags = TYG_SYM_FUNC;
    if (is_main) sym_flags |= TYG_SYM_GLOBAL;
    tyg_sym sym = tyg_symbol(c->m, safe_key, sym_flags);
    free(safe_key);
    if (sym == TYG_NO_SYM) tinygen_die(c, "function symbol");
    spec->sym = sym;

    int has_self = (kind == FK_METHOD || kind == FK_INIT) ? 1 : 0;
    const tyg_type **sig_params = xcalloc((size_t)(param_count + has_self + 2), sizeof(tyg_type *));
    int n = 0;
    if (has_self) sig_params[n++] = c->scalar[TYG_PTR];
    for (int i = 0; i < param_count; i++) sig_params[n++] = tyg_scalar_type(c, params[i]);
    if (has_env) sig_params[n++] = c->scalar[TYG_PTR];
    const tyg_type *ret_t = tyg_scalar_type(c, ret);
    tyg_sig *sig = tyg_sig_new(c->m, ret_t, sig_params, n, 0);
    free(sig_params);
    if (!sig) tinygen_die(c, "function signature");
    spec->sig = sig;
    spec->state = 1;

    if (c->spec_count == c->spec_cap) {
        c->spec_cap = c->spec_cap ? c->spec_cap * 2 : 16;
        c->specs = xrealloc(c->specs, sizeof(FuncSpec *) * (size_t)c->spec_cap);
    }
    c->specs[c->spec_count++] = spec;
    return spec;
}

static char *mangle_generic(DefDecl *f, Subst *subst) {
    StrBuf sb;
    sb_init(&sb);
    sb_puts(&sb, "stone_fn_");
    sb_puts(&sb, f->name);
    for (int i = 0; i < f->forall_count; i++) {
        bool found = false;
        Type t = subst_lookup(subst, f->forall[i], &found);
        if (!found) fatal_line(f->line, "cannot infer type variable '%s'", f->forall[i]);
        sb_puts(&sb, "__");
        sb_puts(&sb, f->forall[i]);
        sb_puts(&sb, "_");
        sb_puts(&sb, type_str(t));
    }
    return sb_take(&sb);
}

static FuncSpec *ensure_top_function(Ctx *ctx, DefDecl *f, Subst *subst) {
    bool generic = f->forall_count > 0;
    bool is_main = strcmp(f->name, "main") == 0 && !generic && !ctx->c->has_script_entry;
    char *key;
    if (is_main) {
        key = xstrdup("stone_main");
    } else if (generic) {
        char *base_key = mangle_generic(f, subst);
        key = method_spec_key_with_signature(base_key, f);
    } else {
        char *base_key = xasprintf("stone_fn_%s", f->name);
        key = method_spec_key_with_signature(base_key, f);
    }
    FuncSpec *existing = find_spec(ctx->c, key);
    if (existing) {
        free(key);
        return existing;
    }
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = NULL;
    Type ret = f->return_type ? resolve_type(ctx->c, f->return_type, subst, f->line) : ty_void();
    if (is_main) {
        if (f->param_count != 0) fatal_line(f->line, "main takes no parameters");
        if (ret.kind != TY_INT64) fatal_line(f->line, "main must return Int");
    }
    int pc = f->param_count;
    Type *params = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Type));
    for (int i = 0; i < pc; i++) {
        if (f->params[i].ivar) {
            fatal_line(f->line, "'@%s' parameter is only allowed in instance methods", f->params[i].name);
        }
        params[i] = resolve_type(ctx->c, f->params[i].type_name, subst, f->line);
        if (params[i].kind == TY_VOID) fatal_line(f->line, "parameter '%s' cannot be Void", f->params[i].name);
    }
    FuncSpec *spec = new_spec(ctx->c, key, f, NULL, FK_FUNCTION, subst, ret, params, pc, is_main, false);
    ctx->c->scope = saved_scope;
    free(params);
    free(key);
    return spec;
}

static char *mangle_generic_member(const char *prefix, ModuleDecl *m, DefDecl *d, Subst *subst) {
    StrBuf sb;
    sb_init(&sb);
    sb_puts(&sb, "stone_");
    sb_puts(&sb, m->name);
    sb_puts(&sb, prefix);
    sb_puts(&sb, d->name);
    for (int i = 0; i < d->forall_count; i++) {
        bool found = false;
        Type t = subst_lookup(subst, d->forall[i], &found);
        if (!found) fatal_line(d->line, "cannot infer type variable '%s'", d->forall[i]);
        sb_puts(&sb, "__");
        sb_puts(&sb, d->forall[i]);
        sb_puts(&sb, "_");
        sb_puts(&sb, type_str(t));
    }
    return sb_take(&sb);
}

static Subst module_subst_merge(Ctx *ctx, ModuleDecl *m, Subst *base) {
    Subst out;
    memset(&out, 0, sizeof(out));
    if (base != NULL) {
        for (int i = 0; i < base->count; i++) {
            subst_set(&out, base->items[i].var, base->items[i].type);
        }
    }
    if (m->type_param_count > 0 && m->type_arg_count > 0) {
        for (int i = 0; i < m->type_param_count && i < m->type_arg_count; i++) {
            Type t = resolve_type(ctx->c, m->type_args[i], base, m->line);
            subst_set(&out, m->type_params[i], t);
        }
    }
    return out;
}

static char *method_spec_key_with_signature(char *base, DefDecl *d) {
    StrBuf sb;
    sb_init(&sb);
    sb_puts(&sb, base);
    sb_puts(&sb, "__sig");
    for (int i = 0; i < d->param_count; i++) {
        Param *p = &d->params[i];
        sb_putc(&sb, '_');
        sb_putc(&sb, p->keyword ? 'k' : 'p');
        sb_puts(&sb, p->type_name ? p->type_name : "Void");
        if (p->keyword) {
            sb_putc(&sb, ':');
            sb_puts(&sb, p->name);
        }
    }
    free(base);
    return sb_take(&sb);
}

static FuncSpec *ensure_method_spec_subst(Ctx *ctx, ModuleDecl *m, MethodEntry *me, Subst *subst) {
    DefDecl *d = me->decl;
    if (d->is_abstract) {
        fatal_line(d->line, "cannot call abstract method '%s#%s' directly", m->name, d->name);
    }
    Subst local_subst = module_subst_merge(ctx, m, subst);
    if (me->owner != NULL && me->owner != m &&
        me->owner->type_param_count > 0 && me->owner->type_arg_count > 0) {
        for (int ti = 0; ti < me->owner->type_param_count && ti < me->owner->type_arg_count; ti++) {
            Type at = resolve_type(ctx->c, me->owner->type_args[ti], &local_subst, me->owner->line);
            subst_set(&local_subst, me->owner->type_params[ti], at);
        }
    }
    Subst *use_subst = &local_subst;
    char *base_key = d->forall_count > 0 ? mangle_generic_member("_", m, d, subst)
                                          : xasprintf("stone_%s_%s", m->name, d->name);
    char *key = method_spec_key_with_signature(base_key, d);
    FuncSpec *existing = find_spec(ctx->c, key);
    if (existing) {
        free(key);
        return existing;
    }
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = m->name;
    Type ret = d->return_type ? resolve_type(ctx->c, d->return_type, use_subst, d->line) : ty_void();
    FuncKind kind = strcmp(d->name, "initialize") == 0 ? FK_INIT : FK_METHOD;
    if (kind == FK_INIT && d->return_type != NULL) {
        fatal_line(d->line, "initialize must not declare a return type");
    }
    int pc = d->param_count;
    Type *params = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Type));
    for (int i = 0; i < pc; i++) {
        params[i] = resolve_type(ctx->c, d->params[i].type_name, use_subst, d->line);
        if (params[i].kind == TY_VOID) fatal_line(d->line, "parameter '%s' cannot be Void", d->params[i].name);
        if (d->params[i].ivar) {
            int fi = field_index(m, d->params[i].name);
            if (fi < 0) fatal_line(d->line, "module '%s' has no field '@%s'", m->name, d->params[i].name);
            Type ft = resolve_type(ctx->c, m->fields[fi].type_name, use_subst, d->line);
            if (!type_eq(ft, params[i])) {
                fatal_line(d->line, "parameter '@%s' type %s does not match field type %s",
                           d->params[i].name, type_str(params[i]), type_str(ft));
            }
        }
    }
    FuncSpec *spec = new_spec(ctx->c, key, d, m, kind, use_subst, ret, params, pc, false, false);
    ctx->c->scope = saved_scope;
    free(params);
    free(key);
    return spec;
}

static FuncSpec *ensure_type_method_spec_subst(Ctx *ctx, ModuleDecl *m, MethodEntry *te, Subst *subst) {
    DefDecl *d = te->decl;
    Subst local_subst = module_subst_merge(ctx, m, subst);
    Subst *use_subst = &local_subst;
    char *base_key = d->forall_count > 0 ? mangle_generic_member("_type_", m, d, subst)
                                          : xasprintf("stone_%s_type_%s", m->name, d->name);
    char *key = method_spec_key_with_signature(base_key, d);
    FuncSpec *existing = find_spec(ctx->c, key);
    if (existing) {
        free(key);
        return existing;
    }
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = m->name;
    Type ret = d->return_type ? resolve_type(ctx->c, d->return_type, use_subst, d->line) : ty_void();
    int pc = d->param_count;
    Type *params = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Type));
    for (int i = 0; i < pc; i++) {
        if (d->params[i].ivar) {
            fatal_line(d->line, "'@%s' parameter is only allowed in instance methods", d->params[i].name);
        }
        params[i] = resolve_type(ctx->c, d->params[i].type_name, use_subst, d->line);
        if (params[i].kind == TY_VOID) fatal_line(d->line, "parameter '%s' cannot be Void", d->params[i].name);
    }
    FuncSpec *spec = new_spec(ctx->c, key, d, m, FK_TYPE_METHOD, use_subst, ret, params, pc, false, false);
    ctx->c->scope = saved_scope;
    free(params);
    free(key);
    return spec;
}

static FuncSpec *ensure_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *me) {
    return ensure_method_spec_subst(ctx, m, me, NULL);
}

static FuncSpec *ensure_type_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *te) {
    return ensure_type_method_spec_subst(ctx, m, te, NULL);
}


/* ------------------------------------------------------------------ */
/* Method overloading                                                 */
/* ------------------------------------------------------------------ */

static bool overload_expr_is_int_literal(Expr *e) {
    return e != NULL && e->kind == EX_INT;
}

static bool overload_union_accepts(Ctx *ctx, const char *union_name, const char *module_name) {
    AliasDecl *a = program_find_alias(ctx->c->prog, union_name);
    if (a == NULL) return false;
    const char *saved_scope = ctx->c->scope;
    for (int i = 0; i < a->type_count; i++) {
        Type mt = resolve_type(ctx->c, a->types[i], NULL, a->line);
        if ((mt.kind == TY_MODULE || mt.kind == TY_TRAIT) && strcmp(mt.name, module_name) == 0) {
            ctx->c->scope = saved_scope;
            return true;
        }
    }
    ctx->c->scope = saved_scope;
    return false;
}

static Subst overload_method_subst(Ctx *ctx, ModuleDecl *m, MethodEntry *me) {
    Subst out = module_subst_merge(ctx, m, NULL);
    ModuleDecl *owner = me->owner != NULL ? me->owner : m;
    if (owner != m && owner->type_param_count > 0 && owner->type_arg_count > 0) {
        for (int ti = 0; ti < owner->type_param_count && ti < owner->type_arg_count; ti++) {
            Type at = resolve_type(ctx->c, owner->type_args[ti], &out, owner->line);
            subst_set(&out, owner->type_params[ti], at);
        }
    }
    return out;
}

static bool overload_method_param_type(Ctx *ctx, ModuleDecl *m, MethodEntry *me,
                                       int pi, Type *out_type) {
    DefDecl *d = me->decl;
    const char *tn = d->params[pi].type_name;
    for (int i = 0; i < d->forall_count; i++) {
        if (tn != NULL && strcmp(tn, d->forall[i]) == 0) return false;
    }
    Subst s = overload_method_subst(ctx, m, me);
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = m->name;
    *out_type = resolve_type(ctx->c, tn, &s, d->line);
    ctx->c->scope = saved_scope;
    free(s.items);
    return true;
}

static bool overload_method_return_type(Ctx *ctx, ModuleDecl *m, MethodEntry *me, Type *out_type) {
    DefDecl *d = me->decl;
    if (d->return_type == NULL) {
        *out_type = ty_void();
        return true;
    }
    for (int i = 0; i < d->forall_count; i++) {
        if (strcmp(d->return_type, d->forall[i]) == 0) return false;
    }
    Subst s = overload_method_subst(ctx, m, me);
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = m->name;
    *out_type = resolve_type(ctx->c, d->return_type, &s, d->line);
    ctx->c->scope = saved_scope;
    free(s.items);
    return true;
}

static ModuleDecl *overload_static_module(Ctx *ctx, Expr *obj) {
    if (obj == NULL) return NULL;
    if (obj->kind != EX_IDENT) return NULL;
    if (ctx_find_var(ctx, obj->u.ident.name) != NULL) return NULL;
    const char *scope = ctx->module ? ctx->module->name : ctx->c->scope;
    return find_module_scoped(ctx->c->prog, scope, obj->u.ident.name);
}

static MethodEntry *overload_unique_method(ModuleDecl *m, MethodEntry *entries, int count,
                                           const char *name) {
    (void)m;
    MethodEntry *found = NULL;
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) != 0) continue;
        if (found != NULL) return NULL;
        found = &entries[i];
    }
    return found;
}

static int overload_find_named_param(DefDecl *d, const char *name) {
    for (int i = 0; i < d->param_count; i++) {
        if (strcmp(d->params[i].name, name) == 0) return i;
    }
    return -1;
}

static bool infer_expr_type_depth(Ctx *ctx, Expr *e, Type *out, int depth);

static bool overload_arg_matches(Ctx *ctx, Expr *arg, Type pt, int depth, int *out_score) {
    Expr *actual = arg;
    if (actual->kind == EX_NAMED_ARG) actual = actual->u.named_arg.value;
    Type at;
    bool known = infer_expr_type_depth(ctx, actual, &at, depth + 1);
    if (!known) {
        if (actual->kind == EX_HASH_LIT && actual->u.hash_lit.count == 0) {
            if (pt.kind != TY_HASH) return false;
            *out_score = 2;
            return true;
        }
        if (actual->kind == EX_ARRAY_LIT && actual->u.array_lit.count == 0) {
            if (pt.kind != TY_ARRAY) return false;
            *out_score = 2;
            return true;
        }
        if (actual->kind == EX_IDENT && strcmp(actual->u.ident.name, "None") == 0) {
            if (pt.kind != TY_OPTION) return false;
            *out_score = 2;
            return true;
        }
        if (actual->kind == EX_CALL && strcmp(actual->u.call.name, "Some") == 0) {
            if (pt.kind != TY_OPTION) return false;
            *out_score = 2;
            return true;
        }
        if (actual->kind == EX_CALL &&
            (strcmp(actual->u.call.name, "Ok") == 0 || strcmp(actual->u.call.name, "Err") == 0)) {
            if (pt.kind != TY_RESULT) return false;
            *out_score = 2;
            return true;
        }
        /* Expected-type-dependent expression: leave it viable with low score. */
        *out_score = 0;
        return true;
    }
    if (type_eq(at, pt)) {
        *out_score = 4;
        return true;
    }
    if (overload_expr_is_int_literal(actual) &&
        (pt.kind == TY_INT64 || pt.kind == TY_INT32)) {
        *out_score = 3;
        return true;
    }
    if (actual->kind == EX_FLOAT && pt.kind == TY_FLOAT64) {
        *out_score = 3;
        return true;
    }
    if (actual->kind == EX_BOOL && pt.kind == TY_BOOL) {
        *out_score = 3;
        return true;
    }
    if (at.kind == TY_MODULE && pt.kind == TY_TRAIT) {
        ModuleDecl *am = program_find_module(ctx->c->prog, at.name);
        if (am == NULL) return false;
        resolve_module(ctx->c, am);
        if (!module_includes(ctx->c, am, pt.name, 0)) return false;
        *out_score = 1;
        return true;
    }
    if (at.kind == TY_MODULE && pt.kind == TY_UNION) {
        if (!overload_union_accepts(ctx, pt.name, at.name)) return false;
        *out_score = 1;
        return true;
    }
    if (actual->kind == EX_HASH_LIT && pt.kind == TY_HASH &&
        pt.args[0].kind == TY_STRING && pt.args[1].kind == TY_STRING) {
        *out_score = 1;
        return true;
    }
    return false;
}

static bool overload_function_param_type(Ctx *ctx, DefDecl *d, int pi, Type *out_type) {
    const char *tn = d->params[pi].type_name;
    for (int i = 0; i < d->forall_count; i++) {
        if (tn != NULL && strcmp(tn, d->forall[i]) == 0) return false;
    }
    const char *saved = ctx->c->scope;
    ctx->c->scope = NULL;
    *out_type = resolve_type(ctx->c, tn, NULL, d->line);
    ctx->c->scope = saved;
    return true;
}

static bool overload_function_return_type(Ctx *ctx, DefDecl *d, Type *out_type) {
    if (d->return_type == NULL) { *out_type = ty_void(); return true; }
    for (int i = 0; i < d->forall_count; i++) {
        if (strcmp(d->return_type, d->forall[i]) == 0) return false;
    }
    const char *saved = ctx->c->scope;
    ctx->c->scope = NULL;
    *out_type = resolve_type(ctx->c, d->return_type, NULL, d->line);
    ctx->c->scope = saved;
    return true;
}

static bool overload_score_function(Ctx *ctx, DefDecl *d, Expr **args, int argc,
                                    int depth, int *out_score) {
    int pc = d->param_count;
    bool *provided = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(bool));
    int *arg_param = xcalloc((size_t)(argc > 0 ? argc : 1), sizeof(int));
    for (int i = 0; i < argc; i++) arg_param[i] = -1;
    int next_pos = 0;
    bool ok = true;
    for (int a = 0; a < argc && ok; a++) {
        Expr *arg = args[a];
        if (arg->kind == EX_NAMED_ARG) {
            int pi = overload_find_named_param(d, arg->u.named_arg.name);
            if (pi < 0 || provided[pi]) { ok = false; break; }
            provided[pi] = true;
            arg_param[a] = pi;
        } else {
            while (next_pos < pc && (d->params[next_pos].keyword || provided[next_pos])) next_pos++;
            if (next_pos >= pc) { ok = false; break; }
            provided[next_pos] = true;
            arg_param[a] = next_pos;
            next_pos++;
        }
    }
    int missing = 0;
    if (ok) {
        for (int i = 0; i < pc; i++) {
            if (provided[i]) continue;
            if (d->params[i].default_expr == NULL) { ok = false; break; }
            missing++;
        }
    }
    int score = 0;
    for (int a = 0; a < argc && ok; a++) {
        int pi = arg_param[a];
        Type pt;
        int arg_score = 0;
        if (!overload_function_param_type(ctx, d, pi, &pt)) {
            arg_score = 0;
        } else if (!overload_arg_matches(ctx, args[a], pt, depth + 1, &arg_score)) {
            ok = false;
            break;
        }
        score += arg_score;
    }
    if (ok) score -= missing;
    free(provided);
    free(arg_param);
    if (ok) *out_score = score;
    return ok;
}

static DefDecl *resolve_function_entry_depth(Ctx *ctx, const char *name, Expr **args,
                                             int argc, int line, int depth) {
    Program *prog = ctx->c->prog;
    DefDecl *only = NULL;
    int matches = 0;
    for (int i = 0; i < prog->function_count; i++) {
        if (strcmp(prog->functions[i]->name, name) != 0) continue;
        only = prog->functions[i];
        matches++;
    }
    if (matches == 0) return NULL;
    if (matches == 1) return only;
    if (depth > 8) fatal_line(line, "ambiguous overload for function '%s'", name);
    DefDecl *best = NULL;
    int best_score = -1000000;
    bool ambiguous = false;
    for (int i = 0; i < prog->function_count; i++) {
        DefDecl *f = prog->functions[i];
        if (strcmp(f->name, name) != 0) continue;
        int score = 0;
        if (!overload_score_function(ctx, f, args, argc, depth + 1, &score)) continue;
        if (score > best_score) {
            best = f;
            best_score = score;
            ambiguous = false;
        } else if (score == best_score) {
            ambiguous = true;
        }
    }
    if (best == NULL) fatal_line(line, "no matching overload for function '%s'", name);
    if (ambiguous) fatal_line(line, "ambiguous overload for function '%s'", name);
    return best;
}

static DefDecl *resolve_function_entry(Ctx *ctx, const char *name, Expr **args,
                                       int argc, int line) {
    return resolve_function_entry_depth(ctx, name, args, argc, line, 0);
}

static bool function_has_zero_arg_overload(Program *prog, const char *name) {
    for (int i = 0; i < prog->function_count; i++) {
        DefDecl *f = prog->functions[i];
        if (strcmp(f->name, name) != 0) continue;
        if (f->param_count == 0) return true;
        bool all_default = true;
        for (int pi = 0; pi < f->param_count; pi++) {
            if (f->params[pi].default_expr == NULL) { all_default = false; break; }
        }
        if (all_default) return true;
    }
    return false;
}

static bool overload_score_candidate(Ctx *ctx, ModuleDecl *m, MethodEntry *me,
                                     Expr **args, int argc, int depth, int *out_score) {
    DefDecl *d = me->decl;
    int pc = d->param_count;
    bool *provided = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(bool));
    int *arg_param = xcalloc((size_t)(argc > 0 ? argc : 1), sizeof(int));
    for (int i = 0; i < argc; i++) arg_param[i] = -1;
    int next_pos = 0;
    bool ok = true;
    for (int a = 0; a < argc && ok; a++) {
        Expr *arg = args[a];
        if (arg->kind == EX_NAMED_ARG) {
            int pi = overload_find_named_param(d, arg->u.named_arg.name);
            if (pi < 0 || provided[pi]) { ok = false; break; }
            provided[pi] = true;
            arg_param[a] = pi;
        } else {
            while (next_pos < pc && (d->params[next_pos].keyword || provided[next_pos])) next_pos++;
            if (next_pos >= pc) { ok = false; break; }
            provided[next_pos] = true;
            arg_param[a] = next_pos;
            next_pos++;
        }
    }
    int missing = 0;
    if (ok) {
        for (int i = 0; i < pc; i++) {
            if (provided[i]) continue;
            if (d->params[i].default_expr == NULL) { ok = false; break; }
            missing++;
        }
    }
    int score = 0;
    for (int a = 0; a < argc && ok; a++) {
        int pi = arg_param[a];
        Type pt;
        int arg_score = 0;
        if (!overload_method_param_type(ctx, m, me, pi, &pt)) {
            /* Generic type variable: matches any argument. */
            arg_score = 0;
        } else if (!overload_arg_matches(ctx, args[a], pt, depth + 1, &arg_score)) {
            ok = false;
            break;
        }
        score += arg_score;
    }
    if (ok) score -= missing;
    free(provided);
    free(arg_param);
    if (ok) *out_score = score;
    return ok;
}

static MethodEntry *resolve_method_entry_depth(Ctx *ctx, ModuleDecl *m, MethodEntry *entries,
                                               int count, const char *name, Expr **args,
                                               int argc, int line, int depth) {
    MethodEntry *only = NULL;
    int matches = 0;
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) != 0) continue;
        only = &entries[i];
        matches++;
    }
    if (matches == 0) return NULL;
    if (matches == 1) return only;
    if (depth > 8) {
        fatal_line(line, "ambiguous overload for '%s#%s'", m->name, name);
    }
    MethodEntry *best = NULL;
    int best_score = -1000000;
    bool ambiguous = false;
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) != 0) continue;
        int score = 0;
        if (!overload_score_candidate(ctx, m, &entries[i], args, argc, depth + 1, &score)) continue;
        if (score > best_score) {
            best = &entries[i];
            best_score = score;
            ambiguous = false;
        } else if (score == best_score) {
            ambiguous = true;
        }
    }
    if (best == NULL) {
        fatal_line(line, "no matching overload for '%s#%s'", m->name, name);
    }
    if (ambiguous) {
        fatal_line(line, "ambiguous overload for '%s#%s'", m->name, name);
    }
    return best;
}

static MethodEntry *resolve_method_entry(Ctx *ctx, ModuleDecl *m, MethodEntry *entries,
                                         int count, const char *name, Expr **args,
                                         int argc, int line) {
    return resolve_method_entry_depth(ctx, m, entries, count, name, args, argc, line, 0);
}

static bool method_has_zero_arg_overload(ModuleDecl *m, MethodEntry *entries, int count,
                                         const char *name) {
    (void)m;
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) != 0) continue;
        DefDecl *d = entries[i].decl;
        if (d->param_count == 0) return true;
        bool all_default = true;
        for (int pi = 0; pi < d->param_count; pi++) {
            if (d->params[pi].default_expr == NULL) { all_default = false; break; }
        }
        if (all_default) return true;
    }
    return false;
}

static bool infer_stmt_list_value_type(Ctx *ctx, StmtList *list, Type *out, int depth) {
    if (list == NULL || list->count == 0 || depth > 8) return false;
    for (int i = list->count - 1; i >= 0; i--) {
        Stmt *st = list->items[i];
        if (st->kind == ST_RETURN) {
            if (!st->u.ret.has_value) { *out = ty_void(); return true; }
            return infer_expr_type_depth(ctx, st->u.ret.value, out, depth + 1);
        }
        if (st->kind == ST_EXPR) {
            return infer_expr_type_depth(ctx, st->u.expr_stmt.expr, out, depth + 1);
        }
        if (st->kind == ST_ASSIGN) {
            return infer_expr_type_depth(ctx, st->u.assign.value, out, depth + 1);
        }
        if (st->kind == ST_IF) {
            for (int b = 0; b < st->u.if_stmt.branch_count; b++) {
                if (infer_stmt_list_value_type(ctx, &st->u.if_stmt.branches[b].body, out, depth + 1)) {
                    return true;
                }
            }
            if (st->u.if_stmt.has_else) {
                return infer_stmt_list_value_type(ctx, &st->u.if_stmt.else_body, out, depth + 1);
            }
            return false;
        }
        return false;
    }
    return false;
}

static bool infer_expr_type_depth(Ctx *ctx, Expr *e, Type *out, int depth) {
    if (e == NULL || depth > 10) return false;
    switch (e->kind) {
        case EX_INT:
            *out = ty_int64();
            return true;
        case EX_FLOAT:
            *out = ty_float64();
            return true;
        case EX_BOOL:
            *out = ty_bool();
            return true;
        case EX_STRING:
            *out = ty_string();
            return true;
        case EX_SYMBOL:
            *out = ty_symbol();
            return true;
        case EX_SELF:
            if (ctx->module == NULL) return false;
            *out = module_is_trait(ctx->module) ? ty_trait(ctx->module->name) : ty_module(ctx->module->name);
            return true;
        case EX_FIELD: {
            if (ctx->module == NULL) return false;
            int fi = field_index(ctx->module, e->u.field.name);
            if (fi < 0) return false;
            *out = resolve_decl_type(ctx->c, ctx->module, ctx->module->fields[fi].type_name,
                                     NULL, e->line);
            return true;
        }
        case EX_IDENT: {
            Var *v = ctx_find_var(ctx, e->u.ident.name);
            if (v != NULL) { *out = v->type; return true; }
            if (strcmp(e->u.ident.name, "None") == 0) return false;
            if (function_has_zero_arg_overload(ctx->c->prog, e->u.ident.name)) {
                DefDecl *f = resolve_function_entry_depth(ctx, e->u.ident.name, NULL, 0,
                                                          e->line, depth + 1);
                if (f != NULL && f->forall_count == 0) {
                    return overload_function_return_type(ctx, f, out);
                }
            }
            if (ctx->has_self && ctx->module != NULL) {
                MethodEntry *me = overload_unique_method(ctx->module, ctx->module->resolved_methods,
                                                         ctx->module->resolved_method_count,
                                                         e->u.ident.name);
                if (me != NULL && (me->decl->param_count == 0 || def_params_all_optional(me->decl))) {
                    return overload_method_return_type(ctx, ctx->module, me, out);
                }
            }
            return false;
        }
        case EX_UNARY: {
            if (strcmp(e->u.unary.op, "!") == 0) { *out = ty_bool(); return true; }
            Type inner;
            if (!infer_expr_type_depth(ctx, e->u.unary.expr, &inner, depth + 1)) return false;
            if (!is_numeric(inner)) return false;
            *out = inner;
            return true;
        }
        case EX_BINARY: {
            const char *op = e->u.binary.op;
            if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0 ||
                strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "===") == 0 ||
                strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
                strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
                *out = ty_bool();
                return true;
            }
            if (strcmp(op, "<=>") == 0) { *out = ty_int64(); return true; }
            Type l, r;
            bool kl = infer_expr_type_depth(ctx, e->u.binary.left, &l, depth + 1);
            bool kr = infer_expr_type_depth(ctx, e->u.binary.right, &r, depth + 1);
            if (strcmp(op, "+") == 0 && kl && l.kind == TY_STRING) { *out = ty_string(); return true; }
            if (kl && kr && type_eq(l, r)) { *out = l; return true; }
            if (kl && is_numeric(l)) { *out = l; return true; }
            if (kr && is_numeric(r)) { *out = r; return true; }
            return false;
        }
        case EX_CALL: {
            const char *name = e->u.call.name;
            if (strcmp(name, "Ok") == 0 || strcmp(name, "Err") == 0 ||
                strcmp(name, "Some") == 0) return false;
            if (strcmp(name, "raise") == 0 || strcmp(name, "panic") == 0 ||
                strcmp(name, "puts") == 0) { *out = ty_void(); return true; }
            const char *qsep = NULL;
            for (const char *scan = name; (scan = strstr(scan, "::")) != NULL; scan += 2) qsep = scan;
            if (qsep != NULL) {
                char *modname = xstrndup(name, (size_t)(qsep - name));
                const char *fn = qsep + 2;
                ModuleDecl *qm = program_find_module(ctx->c->prog, modname);
                if (qm == NULL) {
                    const char *scope = ctx->module ? ctx->module->name : ctx->c->scope;
                    qm = find_module_scoped(ctx->c->prog, scope, modname);
                }
                free(modname);
                if (qm != NULL) {
                    resolve_module(ctx->c, qm);
                    if (strcmp(fn, "new") == 0) {
                        *out = module_is_trait(qm) ? ty_trait(qm->name) : ty_module(qm->name);
                        return true;
                    }
                    MethodEntry *te = overload_unique_method(qm, qm->resolved_type_methods,
                                                             qm->resolved_type_method_count, fn);
                    if (te != NULL) return overload_method_return_type(ctx, qm, te, out);
                }
                return false;
            }
            DefDecl *f = resolve_function_entry_depth(ctx, name, e->u.call.args,
                                                      e->u.call.argc, e->line, depth + 1);
            if (f != NULL && f->forall_count == 0) {
                return overload_function_return_type(ctx, f, out);
            }
            if (ctx->has_self && ctx->module != NULL) {
                MethodEntry *me = overload_unique_method(ctx->module, ctx->module->resolved_methods,
                                                         ctx->module->resolved_method_count, name);
                if (me != NULL) return overload_method_return_type(ctx, ctx->module, me, out);
            }
            return false;
        }
        case EX_MEMBER: {
            Expr *obj = e->u.member.obj;
            const char *name = e->u.member.name;
            if (obj->kind == EX_CALL && strcmp(obj->u.call.name, "Array") == 0 &&
                strcmp(name, "new") == 0 && ctx_find_var(ctx, "Array") == NULL) {
                if (obj->u.call.argc != 1) return false;
                Type elem;
                resolve_type_expr(ctx, obj->u.call.args[0], &elem, obj->line);
                *out = ty_array(elem);
                return true;
            }
            ModuleDecl *sm = overload_static_module(ctx, obj);
            if (sm != NULL) {
                resolve_module(ctx->c, sm);
                if (strcmp(name, "new") == 0) {
                    *out = module_is_trait(sm) ? ty_trait(sm->name) : ty_module(sm->name);
                    return true;
                }
                MethodEntry *te = overload_unique_method(sm, sm->resolved_type_methods,
                                                         sm->resolved_type_method_count, name);
                if (te != NULL) return overload_method_return_type(ctx, sm, te, out);
                return false;
            }
            Type base;
            if (!infer_expr_type_depth(ctx, obj, &base, depth + 1)) return false;
            if (base.kind == TY_STRING) {
                if (strcmp(name, "length") == 0 || strcmp(name, "size") == 0 ||
                    strcmp(name, "hash") == 0 || strcmp(name, "index_of") == 0 ||
                    strcmp(name, "to_i") == 0 || strcmp(name, "byte_at") == 0) {
                    *out = ty_int64();
                    return true;
                }
                if (strcmp(name, "contains") == 0 || strcmp(name, "starts_with") == 0 ||
                    strcmp(name, "ends_with") == 0 || strcmp(name, "blank?") == 0) {
                    *out = ty_bool();
                    return true;
                }
                if (strcmp(name, "substring") == 0 || strcmp(name, "strip") == 0 ||
                    strcmp(name, "collapse_ws") == 0 || strcmp(name, "downcase") == 0 ||
                    strcmp(name, "to_s") == 0 || strcmp(name, "to_string") == 0) {
                    *out = ty_string();
                    return true;
                }
                return false;
            }
            if (base.kind == TY_SYMBOL) {
                if (strcmp(name, "to_s") == 0 || strcmp(name, "to_string") == 0) {
                    *out = ty_string();
                    return true;
                }
                return false;
            }
            if (base.kind == TY_ARRAY || base.kind == TY_SLICE || base.kind == TY_HASH) {
                if (strcmp(name, "length") == 0 || strcmp(name, "size") == 0 ||
                    strcmp(name, "count") == 0) {
                    *out = ty_int64();
                    return true;
                }
                if (strcmp(name, "empty?") == 0) { *out = ty_bool(); return true; }
                if ((strcmp(name, "first") == 0 || strcmp(name, "last") == 0 ||
                     strcmp(name, "pop") == 0) &&
                    (base.kind == TY_ARRAY || base.kind == TY_SLICE)) {
                    *out = base.args[0];
                    return true;
                }
                return false;
            }
            if (base.kind == TY_MODULE) {
                ModuleDecl *m = program_find_module(ctx->c->prog, base.name);
                if (m == NULL) return false;
                if (e->u.member.argc == 0 && !e->u.member.parens) {
                    int fi = field_index(m, name);
                    if (fi >= 0) {
                        *out = resolve_decl_type(ctx->c, m, m->fields[fi].type_name, NULL, e->line);
                        return true;
                    }
                }
                MethodEntry *me = overload_unique_method(m, m->resolved_methods,
                                                         m->resolved_method_count, name);
                if (me != NULL) return overload_method_return_type(ctx, m, me, out);
            }
            return false;
        }
        case EX_ARRAY_LIT: {
            if (e->u.array_lit.count == 0) return false;
            Type elem;
            if (!infer_expr_type_depth(ctx, e->u.array_lit.items[0], &elem, depth + 1)) return false;
            *out = ty_array(elem);
            return true;
        }
        case EX_HASH_LIT: {
            if (e->u.hash_lit.count == 0) return false;
            Type kt, vt;
            if (!infer_expr_type_depth(ctx, e->u.hash_lit.keys[0], &kt, depth + 1)) return false;
            if (!infer_expr_type_depth(ctx, e->u.hash_lit.values[0], &vt, depth + 1)) return false;
            *out = ty_hash(kt, vt);
            return true;
        }
        case EX_INDEX: {
            Type base;
            if (!infer_expr_type_depth(ctx, e->u.index_expr.obj, &base, depth + 1)) return false;
            if (base.kind == TY_ARRAY || base.kind == TY_SLICE) { *out = base.args[0]; return true; }
            if (base.kind == TY_HASH) { *out = base.args[1]; return true; }
            if (base.kind == TY_STRING) { *out = ty_string(); return true; }
            return false;
        }
        case EX_TRY:
        case EX_NAMED_ARG: {
            Expr *inner = e->kind == EX_TRY ? e->u.try_expr.expr : e->u.named_arg.value;
            Type t;
            if (!infer_expr_type_depth(ctx, inner, &t, depth + 1)) return false;
            if (e->kind == EX_TRY) {
                if (t.kind != TY_RESULT && t.kind != TY_OPTION) return false;
                *out = t.args[0];
            } else {
                *out = t;
            }
            return true;
        }
        case EX_TERNARY: {
            Type a, b;
            if (infer_expr_type_depth(ctx, e->u.ternary.then_expr, &a, depth + 1)) {
                *out = a;
                return true;
            }
            if (infer_expr_type_depth(ctx, e->u.ternary.else_expr, &b, depth + 1)) {
                *out = b;
                return true;
            }
            return false;
        }
        case EX_IF: {
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                if (infer_stmt_list_value_type(ctx, &e->u.if_expr.branches[i].body, out, depth + 1)) {
                    return true;
                }
            }
            if (e->u.if_expr.has_else) {
                return infer_stmt_list_value_type(ctx, &e->u.if_expr.else_body, out, depth + 1);
            }
            return false;
        }
        case EX_CASE: {
            for (int i = 0; i < e->u.case_expr.when_count; i++) {
                if (infer_stmt_list_value_type(ctx, &e->u.case_expr.whens[i].body, out, depth + 1)) {
                    return true;
                }
            }
            if (e->u.case_expr.has_else) {
                return infer_stmt_list_value_type(ctx, &e->u.case_expr.else_body, out, depth + 1);
            }
            return false;
        }
        case EX_ASSIGN:
            return infer_expr_type_depth(ctx, e->u.assign_expr.value, out, depth + 1);
        default:
            return false;
    }
}

static FuncSpec *ensure_block_top_spec(Ctx *ctx, DefDecl *f, BlockSpec *block) {
    if (f->forall_count > 0) fatal_line(f->line, "generic functions with blocks are not supported");
    char *key = xasprintf("stone_blk_%d", ctx->c->anon_counter++);
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = NULL;
    Type ret = f->return_type ? resolve_type(ctx->c, f->return_type, NULL, f->line) : ty_void();
    int pc = f->param_count;
    Type *params = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Type));
    for (int i = 0; i < pc; i++) {
        if (f->params[i].ivar) {
            fatal_line(f->line, "'@%s' parameter is only allowed in instance methods", f->params[i].name);
        }
        params[i] = resolve_type(ctx->c, f->params[i].type_name, NULL, f->line);
        if (params[i].kind == TY_VOID) fatal_line(f->line, "parameter '%s' cannot be Void", f->params[i].name);
    }
    FuncSpec *spec = new_spec(ctx->c, key, f, NULL, FK_FUNCTION, NULL, ret, params, pc, false, true);
    spec->block = block;
    ctx->c->scope = saved_scope;
    free(params);
    free(key);
    return spec;
}

static FuncSpec *ensure_block_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *me,
                                          BlockSpec *block, bool init) {
    DefDecl *d = me->decl;
    if (d->forall_count > 0) fatal_line(d->line, "generic methods with blocks are not supported");
    char *key = xasprintf("stone_blk_%d", ctx->c->anon_counter++);
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = m->name;
    Type ret = d->return_type ? resolve_type(ctx->c, d->return_type, NULL, d->line) : ty_void();
    FuncKind kind = init ? FK_INIT : FK_METHOD;
    if (init && d->return_type != NULL) fatal_line(d->line, "initialize must not declare a return type");
    int pc = d->param_count;
    Type *params = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Type));
    for (int i = 0; i < pc; i++) {
        params[i] = resolve_type(ctx->c, d->params[i].type_name, NULL, d->line);
        if (params[i].kind == TY_VOID) fatal_line(d->line, "parameter '%s' cannot be Void", d->params[i].name);
        if (d->params[i].ivar) {
            int fi = field_index(m, d->params[i].name);
            if (fi < 0) fatal_line(d->line, "module '%s' has no field '@%s'", m->name, d->params[i].name);
            Type ft = resolve_type(ctx->c, m->fields[fi].type_name, NULL, d->line);
            if (!type_eq(ft, params[i])) {
                fatal_line(d->line, "parameter '@%s' type %s does not match field type %s",
                           d->params[i].name, type_str(params[i]), type_str(ft));
            }
        }
    }
    FuncSpec *spec = new_spec(ctx->c, key, d, m, kind, NULL, ret, params, pc, false, true);
    spec->block = block;
    ctx->c->scope = saved_scope;
    free(params);
    free(key);
    return spec;
}

static FuncSpec *ensure_block_type_method_spec(Ctx *ctx, ModuleDecl *m, MethodEntry *te,
                                               BlockSpec *block) {
    DefDecl *d = te->decl;
    if (d->forall_count > 0) fatal_line(d->line, "generic type methods with blocks are not supported");
    char *key = xasprintf("stone_blk_%d", ctx->c->anon_counter++);
    const char *saved_scope = ctx->c->scope;
    ctx->c->scope = m->name;
    Type ret = d->return_type ? resolve_type(ctx->c, d->return_type, NULL, d->line) : ty_void();
    int pc = d->param_count;
    Type *params = xcalloc((size_t)(pc > 0 ? pc : 1), sizeof(Type));
    for (int i = 0; i < pc; i++) {
        if (d->params[i].ivar) {
            fatal_line(d->line, "'@%s' parameter is only allowed in instance methods", d->params[i].name);
        }
        params[i] = resolve_type(ctx->c, d->params[i].type_name, NULL, d->line);
        if (params[i].kind == TY_VOID) fatal_line(d->line, "parameter '%s' cannot be Void", d->params[i].name);
    }
    FuncSpec *spec = new_spec(ctx->c, key, d, m, FK_TYPE_METHOD, NULL, ret, params, pc, false, true);
    spec->block = block;
    ctx->c->scope = saved_scope;
    free(params);
    free(key);
    return spec;
}

static void emit_function(Compiler *c, FuncSpec *spec) {
    if (spec->state == 3 || spec->state == 2) return;
    spec->state = 2;
    DefDecl *d = spec->decl;
    ModuleDecl *m = spec->module;
    const char *saved_scope = c->scope;
    c->scope = m ? m->name : NULL;
    if ((spec->kind == FK_PROC || spec->is_http_handler) && spec->block != NULL &&
        spec->block->caller_scope != NULL) {
        c->scope = spec->block->caller_scope;
    }
    tyg_proc *p = tyg_proc_begin(c->m, spec->sym, spec->sig);
    if (!p) tinygen_die(c, "proc begin");

    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.c = c;
    ctx.p = p;
    ctx.module = m;
    bool self_from_param = (spec->kind == FK_METHOD || spec->kind == FK_INIT);
    ctx.has_self = self_from_param;
    if (spec->is_http_handler && spec->block != NULL) {
        ctx.module = spec->block->caller_module;
        ctx.has_self = spec->block->caller_has_self;
    }
    ctx.is_script = (spec->kind == FK_SCRIPT);
    ctx.return_type = spec->ret_type;
    ctx.void_as_empty_string = spec->kind == FK_PROC && spec->ret_type.kind == TY_STRING;
    ctx.subst = subst_copy(&spec->subst);

    int pidx = 0;
    if (self_from_param) {
        ctx.self_local = new_local(&ctx);
        tyg_val self_param = tyg_param(p, pidx++);
        store_local(&ctx, ctx.self_local, TYG_PTR, self_param);
    }
    for (int i = 0; i < spec->param_count; i++) {
        Param *pd = &d->params[i];
        Type pt = spec->param_types[i];
        tyg_val pv = tyg_param(p, pidx++);
        tyg_local loc = new_local(&ctx);
        store_local(&ctx, loc, scalar_for_type(pt), pv);
        Var v;
        v.name = xstrdup(pd->name);
        v.type = pt;
        v.has_local = true;
        v.local = loc;
        v.direct = 0;
        ctx_push_var(&ctx, v);
        if (pd->ivar) {
            if (!self_from_param || m == NULL) {
                fatal_line(d->line, "'@%s' parameter is only allowed in instance methods", pd->name);
            }
            int fi = field_index(m, pd->name);
            if (fi < 0) fatal_line(d->line, "module '%s' has no field '@%s'", m->name, pd->name);
            tyg_val selfp = load_local(&ctx, ctx.self_local, TYG_PTR);
            store_field_to_ptr(&ctx, selfp, m, fi, cval(pv, pt));
        }
    }
    if (spec->has_env) {
        ctx.has_env = true;
        ctx.block_env = tyg_param(p, pidx++);
    }
    if (spec->is_http_handler && spec->block != NULL) {
        BlockSpec *b = spec->block;
        ctx.module = b->caller_module;
        ctx.has_self = b->caller_has_self;
        if (spec->has_http_env) {
            ctx.closure = b;
            ctx.block_env = tyg_load(p, TYG_PTR, tyg_at_sym(spec->http_env_sym, 0));
            if (ctx.has_self) {
                if (b->self_slot < 0) fatal_line(d->line, "internal: missing closure self slot");
                tyg_val selfv = tyg_load(p, TYG_PTR,
                                         tyg_at_val(ctx.block_env, (int64_t)b->self_slot * 8));
                ctx.self_local = new_local(&ctx);
                store_local(&ctx, ctx.self_local, TYG_PTR, selfv);
            }
            for (int i = 0; i < b->capture_count; i++) {
                if (ctx_find_var(&ctx, b->captures[i].name) != NULL) continue;
                Type ct = b->captures[i].type;
                tyg_val val = tyg_load(p, scalar_for_type(ct),
                                       tyg_at_val(ctx.block_env, (int64_t)i * 8));
                ctx_declare_local(&ctx, b->captures[i].name, ct, val);
            }
        }
        ctx.block = NULL;
    } else if (spec->kind == FK_PROC && spec->block != NULL) {
        BlockSpec *b = spec->block;
        ctx.closure = b;
        ctx.module = b->caller_module;
        ctx.has_self = b->caller_has_self;
        if (ctx.has_self) {
            if (b->self_slot < 0) fatal_line(d->line, "internal: missing closure self slot");
            tyg_val selfv = tyg_load(p, TYG_PTR,
                                     tyg_at_val(ctx.block_env, (int64_t)b->self_slot * 8));
            ctx.self_local = new_local(&ctx);
            store_local(&ctx, ctx.self_local, TYG_PTR, selfv);
        }
        for (int i = 0; i < b->capture_count; i++) {
            if (ctx_find_var(&ctx, b->captures[i].name) != NULL) continue;
            Type ct = b->captures[i].type;
            tyg_val val = tyg_load(p, scalar_for_type(ct),
                                   tyg_at_val(ctx.block_env, (int64_t)i * 8));
            ctx_declare_local(&ctx, b->captures[i].name, ct, val);
        }
        ctx.block = NULL;
    } else {
        ctx.block = spec->block;
    }
    if (spec->kind != FK_SCRIPT && spec->kind != FK_PROC && spec->block == NULL &&
        def_contains_yield(d)) {
        fatal_line(d->line, "function '%s' uses 'yield' but was called without a block", d->name);
    }

    emit_process_tick(&ctx);

    int n = d->body.count;
    bool last_value = false;
    if (spec->kind != FK_SCRIPT && spec->ret_type.kind != TY_VOID && n > 0) {
        Stmt *last = d->body.items[n - 1];
        if (last->kind == ST_EXPR || last->kind == ST_ASSIGN) {
            last_value = true;
        } else if (last->kind == ST_IF) {
            bool all_ret = last->u.if_stmt.has_else &&
                           block_always_returns(&last->u.if_stmt.else_body);
            if (all_ret) {
                for (int i = 0; i < last->u.if_stmt.branch_count; i++) {
                    if (!block_always_returns(&last->u.if_stmt.branches[i].body)) {
                        all_ret = false;
                        break;
                    }
                }
            }
            last_value = !all_ret;
        } else if (last->kind == ST_CASE) {
            bool all_ret = last->u.case_stmt.has_else &&
                           block_always_returns(&last->u.case_stmt.else_body);
            if (all_ret) {
                for (int i = 0; i < last->u.case_stmt.when_count; i++) {
                    if (!block_always_returns(&last->u.case_stmt.whens[i].body)) {
                        all_ret = false;
                        break;
                    }
                }
            }
            last_value = !all_ret;
        }
    }
    if (spec->kind == FK_SCRIPT) {
        compile_stmt_list(&ctx, &d->body);
        if (!tyg_block_terminated(p)) {
            tyg_ret(p, iconst(&ctx, TYG_I64, 0));
        }
    } else if (last_value) {
        CVal v;
        if (spec->kind == FK_PROC && spec->ret_type.kind == TY_STRING) {
            v = compile_block_value(&ctx, &d->body, NULL, d->line);
            if (v.type.kind == TY_VOID) {
                v = cval(runtime_call(&ctx, "stone_str_empty", NULL, 0), ty_string());
            } else {
                v = coerce_value(&ctx, v, spec->ret_type, d->line);
            }
        } else {
            v = compile_block_value(&ctx, &d->body, &spec->ret_type, d->line);
        }
        if (!tyg_block_terminated(p)) {
            persist_closure_captures(&ctx);
            tyg_ret(p, v.val);
        }
    } else {
        compile_stmt_list(&ctx, &d->body);
        if (!tyg_block_terminated(p)) {
            if (spec->ret_type.kind == TY_VOID) {
                persist_closure_captures(&ctx);
                tyg_ret_void(p);
            } else if (spec->kind == FK_PROC && spec->ret_type.kind == TY_STRING) {
                persist_closure_captures(&ctx);
                tyg_ret(p, runtime_call(&ctx, "stone_str_empty", NULL, 0));
            } else {
                fatal_line(d->line, "function '%s' may finish without returning %s", d->name, type_str(spec->ret_type));
            }
        }
    }

    if (tyg_proc_end(p) != 0) tinygen_die(c, "proc end");
    c->scope = saved_scope;
    spec->state = 3;
}

/* ================================================================== */
/* Driver                                                             */
/* ================================================================== */

/* ------------------------------------------------------------------ */
/* Generated controller-name dispatcher for Mountain::Routes          */
/* ------------------------------------------------------------------ */

typedef struct DispatchAction {
    const char *name;
    const char *return_type;
} DispatchAction;

static void dispatch_action_add(DispatchAction **items, int *count, int *cap,
                                const char *name, const char *return_type) {
    for (int i = 0; i < *count; i++) {
        if (strcmp((*items)[i].name, name) == 0) return;
    }
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *items = xrealloc(*items, sizeof(DispatchAction) * (size_t)*cap);
    }
    (*items)[(*count)++] = (DispatchAction){ name, return_type };
}

static char *dispatch_snake_segment(const char *s, size_t len) {
    StrBuf sb;
    sb_init(&sb);
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (isupper(ch) && sb.len > 0) {
            unsigned char prev = (unsigned char)s[i - 1];
            unsigned char next = (i + 1 < len) ? (unsigned char)s[i + 1] : 0;
            if (islower(prev) || isdigit(prev) || (isupper(prev) && next && islower(next))) {
                sb_putc(&sb, '_');
            }
        }
        sb_putc(&sb, (char)tolower(ch));
    }
    char *out = sb_take(&sb);
    return out ? out : xstrdup("");
}

static char *dispatch_controller_path(const char *module_name) {
    const char *suffix = "Controller";
    size_t slen = strlen(suffix);
    StrBuf out;
    sb_init(&out);
    const char *seg_start = module_name;
    for (const char *p = module_name;; p++) {
        if (p[0] == '\0' || (p[0] == ':' && p[1] == ':')) {
            bool is_last = (p[0] == '\0');
            size_t seg_len = (size_t)(p - seg_start);
            if (is_last && seg_len > slen && strcmp(p - slen, suffix) == 0) {
                seg_len -= slen;
            }
            if (seg_len > 0) {
                char *snake = dispatch_snake_segment(seg_start, seg_len);
                if (out.len > 0) sb_putc(&out, '/');
                sb_puts(&out, snake);
                free(snake);
            }
            if (is_last) break;
            seg_start = p + 2;
            p++;
        }
    }
    char *res = sb_take(&out);
    return res ? res : xstrdup("");
}

static void inject_controller_dispatcher(Compiler *c) {
    Program *prog = c->prog;
    if (program_find_module(prog, "Mountain::Context") == NULL) return;

    StrBuf sb;
    sb_init(&sb);
    int controller_index = 0;
    const char *std_actions[] = {"index", "show", "new", "create", "edit", "update", "destroy"};

    int before_count = prog->module_count;
    for (int mi = 0; mi < before_count; mi++) {
        ModuleDecl *m = prog->modules[mi];
        if (m->type_param_count > 0) continue;
        if (strcmp(m->name, "Mountain::ControllerBase") == 0 ||
            strcmp(m->name, "Mountain::Controller") == 0 ||
            strcmp(m->name, "Mountain::ResourceController") == 0) continue;
        if (!module_includes(c, m, "Mountain::ControllerBase", 0)) continue;

        DispatchAction *actions = NULL;
        int action_count = 0, action_cap = 0;
        for (int ai = 0; ai < 7; ai++) {
            MethodEntry *me = resolved_find(m->resolved_methods, m->resolved_method_count, std_actions[ai]);
            if (me != NULL && !me->decl->is_abstract && me->decl->param_count == 0) {
                dispatch_action_add(&actions, &action_count, &action_cap,
                                    std_actions[ai], me->decl->return_type);
            }
        }
        for (int ai = 0; ai < m->method_count; ai++) {
            DefDecl *d = m->methods[ai];
            if (d->is_abstract || d->visibility != 0 || d->param_count != 0 || d->forall_count > 0) continue;
            if (d->synthetic) continue;
            if (strcmp(d->name, "initialize") == 0 || strncmp(d->name, "__", 2) == 0) continue;
            if (strncmp(d->name, "view_action_", 12) == 0 || strcmp(d->name, "template_for") == 0) continue;
            dispatch_action_add(&actions, &action_count, &action_cap, d->name, d->return_type);
        }
        if (action_count == 0) {
            free(actions);
            continue;
        }

        char *logical = dispatch_controller_path(m->name);
        char *var = xasprintf("c%d", controller_index);
        controller_index++;
        orm_sb_putf(&sb, "    if name == ");
        orm_sb_quote(&sb, logical);
        orm_sb_putf(&sb, "\n      %s = %s.new(ctx)\n", var, m->name);
        for (int ai = 0; ai < action_count; ai++) {
            DispatchAction *act = &actions[ai];
            orm_sb_putf(&sb, "      if action == ");
            orm_sb_quote(&sb, act->name);
            orm_sb_putf(&sb, "\n");
            if (act->return_type == NULL) {
                orm_sb_putf(&sb, "        %s.render_action_with_view(", var);
                orm_sb_quote(&sb, act->name);
                orm_sb_putf(&sb, ", proc do\n          %s.%s\n        end)\n        return true\n      end\n",
                            var, act->name);
            } else if (strcmp(act->return_type, "String") == 0) {
                orm_sb_putf(&sb, "        body_%d = %s.%s()\n        if ctx.response.body == \"\" && body_%d != \"\"\n          ctx.write_format_body(ctx.format, body_%d)\n        end\n        return true\n      end\n",
                            ai, var, act->name, ai, ai);
            } else {
                orm_sb_putf(&sb, "        %s.%s()\n        return true\n      end\n", var, act->name);
            }
        }
        orm_sb_putf(&sb, "      return false\n    end\n");
        free(logical);
        free(var);
        free(actions);
    }

    StrBuf full;
    sb_init(&full);
    sb_puts(&full, "module Mountain::Routes::Dispatcher\n");
    sb_puts(&full, "  def self.dispatch(name : String, action : String, ctx : Mountain::Context) : Bool\n");
    if (controller_index == 0) {
        sb_puts(&full, "    false\n");
    } else {
        char *body = sb_take(&sb);
        sb_puts(&full, body);
        free(body);
        sb_puts(&full, "    false\n");
    }
    sb_puts(&full, "  end\nend\n");
    char *src = sb_take(&full);
    if (src != NULL) {
        ParsedUnit *unit = parse_source(src, "<router-dispatch>");
        free(src);
        if (unit != NULL) {
            for (int i = 0; i < unit->module_count; i++) {
                program_add_module(prog, unit->modules[i]);
            }
            ModuleDecl *gm = program_find_module(prog, "Mountain::Routes::Dispatcher");
            if (gm != NULL) resolve_module(c, gm);
        }
    }
    free(sb.data);
}

typedef struct MigrationCompileEntry {
    char *version;
    char *module_name;
} MigrationCompileEntry;

static int migration_entry_cmp(const void *a, const void *b) {
    const MigrationCompileEntry *ma = (const MigrationCompileEntry *)a;
    const MigrationCompileEntry *mb = (const MigrationCompileEntry *)b;
    return strcmp(ma->version, mb->version);
}

static void inject_migration_registry(Compiler *c) {
    if (program_find_module(c->prog, "Mountain::Migrator") == NULL) return;
    MigrationCompileEntry *entries = NULL;
    int count = 0;
    int cap = 0;
    for (int i = 0; i < c->prog->module_count; i++) {
        ModuleDecl *m = c->prog->modules[i];
        if (m->type_param_count > 0) continue;
        if (m->migration_version == NULL || m->migration_version[0] == '\0') continue;
        if (!module_includes(c, m, "Mountain::Migration", 0)) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 8;
            entries = xrealloc(entries, sizeof(MigrationCompileEntry) * (size_t)cap);
        }
        entries[count++] = (MigrationCompileEntry){ xstrdup(m->migration_version), xstrdup(m->name) };
    }
    if (count > 1) qsort(entries, (size_t)count, sizeof(MigrationCompileEntry), migration_entry_cmp);
    StrBuf src;
    sb_init(&src);
    sb_puts(&src, "module MountainMigrationRegistry\n");
    sb_puts(&src, "  def self.versions : Array(String)\n    [");
    for (int i = 0; i < count; i++) {
        if (i > 0) sb_puts(&src, ", ");
        orm_sb_quote(&src, entries[i].version);
    }
    sb_puts(&src, "]\n  end\n");
    sb_puts(&src, "  def self.migrate_all : Bool\n    Mountain::Migrator.ensure_table()\n");
    for (int i = 0; i < count; i++) {
        sb_puts(&src, "    if !Mountain::Migrator.applied?(");
        orm_sb_quote(&src, entries[i].version);
        sb_puts(&src, ")\n      Mountain::Migrator.up(");
        orm_sb_quote(&src, entries[i].version);
        sb_puts(&src, ", ");
        sb_puts(&src, entries[i].module_name);
        sb_puts(&src, ".new())\n    end\n");
    }
    sb_puts(&src, "    true\n  end\n");
    sb_puts(&src, "  def self.rollback(steps : Int = 1) : Bool\n    steps_left = steps\n");
    for (int i = count - 1; i >= 0; i--) {
        sb_puts(&src, "    if steps_left > 0 && Mountain::Migrator.applied?(");
        orm_sb_quote(&src, entries[i].version);
        sb_puts(&src, ")\n      Mountain::Migrator.down(");
        orm_sb_quote(&src, entries[i].version);
        sb_puts(&src, ", ");
        sb_puts(&src, entries[i].module_name);
        sb_puts(&src, ".new())\n      steps_left = steps_left - 1\n    end\n");
    }
    sb_puts(&src, "    true\n  end\n");
    sb_puts(&src, "  def self.status : Array(String)\n    out : Array(String) = []\n");
    for (int i = 0; i < count; i++) {
        sb_puts(&src, "    if Mountain::Migrator.applied?(");
        orm_sb_quote(&src, entries[i].version);
        sb_puts(&src, ")\n      out.push(");
        char *up = xasprintf("%s|up", entries[i].version);
        orm_sb_quote(&src, up);
        free(up);
        sb_puts(&src, ")\n    else\n      out.push(");
        char *down = xasprintf("%s|down", entries[i].version);
        orm_sb_quote(&src, down);
        free(down);
        sb_puts(&src, ")\n    end\n");
    }
    sb_puts(&src, "    out\n  end\n");
    sb_puts(&src, "  def self.pending : Array(String)\n    out : Array(String) = []\n");
    for (int i = 0; i < count; i++) {
        sb_puts(&src, "    if !Mountain::Migrator.applied?(");
        orm_sb_quote(&src, entries[i].version);
        sb_puts(&src, ")\n      out.push(");
        orm_sb_quote(&src, entries[i].version);
        sb_puts(&src, ")\n    end\n");
    }
    sb_puts(&src, "    out\n  end\nend\n");
    char *source = sb_take(&src);
    ParsedUnit *unit = parse_source(source, "<migration-registry>");
    free(source);
    if (unit != NULL) {
        for (int i = 0; i < unit->module_count; i++) {
            program_add_module(c->prog, unit->modules[i]);
        }
        ModuleDecl *gm = program_find_module(c->prog, "MountainMigrationRegistry");
        if (gm != NULL) resolve_module(c, gm);
    }
    for (int i = 0; i < count; i++) {
        free(entries[i].version);
        free(entries[i].module_name);
    }
    free(entries);
}

typedef struct TaskCompileEntry {
    char *name;
    char *description;
    char *module_name;
    char *method_name;
    int line;
} TaskCompileEntry;

static int task_entry_cmp(const void *a, const void *b) {
    const TaskCompileEntry *ta = (const TaskCompileEntry *)a;
    const TaskCompileEntry *tb = (const TaskCompileEntry *)b;
    return strcmp(ta->name, tb->name);
}

static void inject_task_runner(Compiler *c) {
    if (program_find_module(c->prog, "Mountain::Rake") == NULL) return;
    TaskCompileEntry *entries = NULL;
    int count = 0;
    int cap = 0;
    for (int i = 0; i < c->prog->module_count; i++) {
        ModuleDecl *m = c->prog->modules[i];
        if (m->type_param_count > 0) continue;
        for (int ti = 0; ti < m->task_count; ti++) {
            TaskDecl *td = &m->tasks[ti];
            for (int ei = 0; ei < count; ei++) {
                if (strcmp(entries[ei].name, td->name) == 0) {
                    fatal_line(td->line, "duplicate task '%s' (already defined at line %d)",
                               td->name, entries[ei].line);
                }
            }
            if (count == cap) {
                cap = cap ? cap * 2 : 8;
                entries = xrealloc(entries, sizeof(TaskCompileEntry) * (size_t)cap);
            }
            entries[count++] = (TaskCompileEntry){
                xstrdup(td->name),
                xstrdup(td->description ? td->description : ""),
                xstrdup(m->name),
                xstrdup(td->method->name),
                td->line
            };
        }
    }
    if (count > 1) qsort(entries, (size_t)count, sizeof(TaskCompileEntry), task_entry_cmp);
    StrBuf src;
    sb_init(&src);
    sb_puts(&src, "module MountainTaskRunner\n");
    sb_puts(&src, "  def self.names : Array(String)\n    [");
    for (int i = 0; i < count; i++) {
        if (i > 0) sb_puts(&src, ", ");
        orm_sb_quote(&src, entries[i].name);
    }
    sb_puts(&src, "]\n  end\n");
    sb_puts(&src, "  def self.descriptions : Array(String)\n    [");
    for (int i = 0; i < count; i++) {
        if (i > 0) sb_puts(&src, ", ");
        orm_sb_quote(&src, entries[i].description);
    }
    sb_puts(&src, "]\n  end\n");
    sb_puts(&src, "  def self.run(name : String) : Bool\n");
    for (int i = 0; i < count; i++) {
        sb_puts(&src, "    if name == ");
        orm_sb_quote(&src, entries[i].name);
        sb_puts(&src, "\n      ");
        sb_puts(&src, entries[i].module_name);
        sb_puts(&src, ".");
        sb_puts(&src, entries[i].method_name);
        sb_puts(&src, "()\n      return true\n    end\n");
    }
    sb_puts(&src, "    false\n  end\nend\n");
    char *source = sb_take(&src);
    ParsedUnit *unit = parse_source(source, "<task-runner>");
    free(source);
    if (unit != NULL) {
        for (int i = 0; i < unit->module_count; i++) {
            program_add_module(c->prog, unit->modules[i]);
        }
        ModuleDecl *gm = program_find_module(c->prog, "MountainTaskRunner");
        if (gm != NULL) resolve_module(c, gm);
    }
    for (int i = 0; i < count; i++) {
        free(entries[i].name);
        free(entries[i].description);
        free(entries[i].module_name);
        free(entries[i].method_name);
    }
    free(entries);
}

static void inject_schema_runner(Compiler *c) {
    if (program_find_module(c->prog, "Mountain::SchemaDumper") == NULL) return;
    ModuleDecl *schema = program_find_module(c->prog, "Schema");
    bool has_type_load = false;
    bool has_instance_load = false;
    if (schema != NULL) {
        for (int i = 0; i < schema->type_method_count; i++) {
            if (strcmp(schema->type_methods[i]->name, "load") == 0) has_type_load = true;
        }
        for (int i = 0; i < schema->method_count; i++) {
            if (strcmp(schema->methods[i]->name, "load") == 0) has_instance_load = true;
        }
    }
    StrBuf src;
    sb_init(&src);
    sb_puts(&src, "module MountainSchemaRunner\n  def self.run : Bool\n");
    if (schema != NULL && has_type_load) {
        sb_puts(&src, "    Schema.load()\n");
    } else if (schema != NULL && has_instance_load) {
        sb_puts(&src, "    Schema.new().load()\n");
    }
    sb_puts(&src, "    true\n  end\nend\n");
    char *source = sb_take(&src);
    ParsedUnit *unit = parse_source(source, "<schema-runner>");
    free(source);
    if (unit != NULL) {
        for (int i = 0; i < unit->module_count; i++) {
            program_add_module(c->prog, unit->modules[i]);
        }
        ModuleDecl *gm = program_find_module(c->prog, "MountainSchemaRunner");
        if (gm != NULL) resolve_module(c, gm);
    }
}

static void inject_seed_runner(Compiler *c) {
    if (program_find_module(c->prog, "Mountain::Seeds") == NULL) return;
    ModuleDecl *seeds = program_find_module(c->prog, "Seeds");
    bool has_type_run = false;
    bool has_instance_run = false;
    if (seeds != NULL) {
        for (int i = 0; i < seeds->type_method_count; i++) {
            if (strcmp(seeds->type_methods[i]->name, "run") == 0) has_type_run = true;
        }
        for (int i = 0; i < seeds->method_count; i++) {
            if (strcmp(seeds->methods[i]->name, "run") == 0) has_instance_run = true;
        }
    }
    StrBuf src;
    sb_init(&src);
    sb_puts(&src, "module MountainSeedRunner\n  def self.run : Bool\n");
    if (seeds != NULL && has_type_run) {
        sb_puts(&src, "    Seeds.run()\n");
    } else if (seeds != NULL && has_instance_run) {
        sb_puts(&src, "    Seeds.new().run()\n");
    }
    sb_puts(&src, "    true\n  end\nend\n");
    char *source = sb_take(&src);
    ParsedUnit *unit = parse_source(source, "<seed-runner>");
    free(source);
    if (unit != NULL) {
        for (int i = 0; i < unit->module_count; i++) {
            program_add_module(c->prog, unit->modules[i]);
        }
        ModuleDecl *gm = program_find_module(c->prog, "MountainSeedRunner");
        if (gm != NULL) resolve_module(c, gm);
    }
}

/* ------------------------------------------------------------------ */
/* Generated route path helpers for Mountain::Routes                  */
/* ------------------------------------------------------------------ */

typedef struct RouteHelperDecl {
    char *name;
    char *pattern;
    char **params;
    int param_count;
} RouteHelperDecl;

typedef struct RouteHelperList {
    RouteHelperDecl *items;
    int count;
    int cap;
} RouteHelperList;

static char *route_path_join(const char *prefix, const char *path) {
    StrBuf sb;
    sb_init(&sb);
    if (prefix != NULL && prefix[0] != '\0' && strcmp(prefix, "/") != 0) {
        const char *p = prefix;
        while (*p == '/') p++;
        size_t len = strlen(p);
        while (len > 0 && p[len - 1] == '/') len--;
        if (len > 0) {
            sb_putc(&sb, '/');
            sb_putn(&sb, p, len);
        }
    }
    if (path != NULL && path[0] != '\0') {
        const char *p = path;
        while (*p == '/') p++;
        size_t len = strlen(p);
        while (len > 0 && p[len - 1] == '/') len--;
        if (len > 0) {
            if (sb.len == 0) sb_putc(&sb, '/');
            else if (sb.data[sb.len - 1] != '/') sb_putc(&sb, '/');
            sb_putn(&sb, p, len);
        }
    }
    if (sb.len == 0) sb_putc(&sb, '/');
    char *out = sb_take(&sb);
    return out ? out : xstrdup("/");
}

static char *route_expr_lit(Expr *e) {
    if (e == NULL) return NULL;
    if (e->kind == EX_STRING && e->u.str_lit.count == 1 && e->u.str_lit.parts != NULL &&
        !e->u.str_lit.parts[0].is_expr) {
        return xstrdup(e->u.str_lit.parts[0].text ? e->u.str_lit.parts[0].text : "");
    }
    if (e->kind == EX_SYMBOL) return xstrdup(e->u.symbol.name ? e->u.symbol.name : "");
    return NULL;
}

static char *route_named_lit(Expr **args, int argc, const char *key) {
    if (args == NULL) return NULL;
    for (int i = 0; i < argc; i++) {
        if (args[i] != NULL && args[i]->kind == EX_NAMED_ARG &&
            args[i]->u.named_arg.name != NULL &&
            strcmp(args[i]->u.named_arg.name, key) == 0) {
            return route_expr_lit(args[i]->u.named_arg.value);
        }
    }
    return NULL;
}

static bool route_csv_has(const char *csv, const char *name) {
    if (csv == NULL || csv[0] == '\0') return false;
    const char *p = csv;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ',') p++;
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        if ((size_t)(end - start) == strlen(name) && strncmp(start, name, (size_t)(end - start)) == 0) return true;
    }
    return false;
}

static bool route_action_on(const char *only, const char *except, const char *name) {
    if (except != NULL && route_csv_has(except, name)) return false;
    if (only != NULL && only[0] != '\0') return route_csv_has(only, name);
    return true;
}

static char *route_singular_word(const char *word) {
    size_t len = strlen(word);
    if (len > 3 && strcmp(word + len - 3, "ies") == 0) {
        StrBuf sb;
        sb_init(&sb);
        sb_putn(&sb, word, len - 3);
        sb_putc(&sb, 'y');
        return sb_take(&sb);
    }
    if (len > 1 && word[len - 1] == 's' && word[len - 2] != 's') {
        return xstrndup(word, len - 1);
    }
    return xstrdup(word);
}

static char *route_sanitize_segment(const char *seg) {
    StrBuf sb;
    sb_init(&sb);
    for (const char *p = seg; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (islower(ch) || isdigit(ch) || ch == '_') sb_putc(&sb, (char)ch);
        else if (isupper(ch)) sb_putc(&sb, (char)tolower(ch));
        else if (ch == '-' || ch == '.' || ch == '/') sb_putc(&sb, '_');
    }
    char *out = sb_take(&sb);
    return out ? out : xstrdup("");
}

static char *route_singular_last_name(const char *name) {
    const char *us = strrchr(name, '_');
    if (us == NULL) return route_singular_word(name);
    char *prefix = xstrndup(name, (size_t)(us - name));
    char *last = route_singular_word(us + 1);
    char *out = xasprintf("%s_%s", prefix, last);
    free(prefix);
    free(last);
    return out;
}

static char *route_collection_name_from_path(const char *pattern) {
    StrBuf out;
    sb_init(&out);
    const char *p = pattern;
    while (*p == '/') p++;
    while (*p) {
        const char *start = p;
        while (*p && *p != '/') p++;
        size_t len = (size_t)(p - start);
        while (len > 0 && start[len - 1] == '/') len--;
        if (len > 0) {
            if (start[0] == ':') {
                if (out.len > 0) {
                    char *cur = sb_take(&out);
                    char *sing = route_singular_last_name(cur);
                    free(cur);
                    sb_init(&out);
                    sb_puts(&out, sing);
                    free(sing);
                }
            } else {
                char *seg = xstrndup(start, len);
                char *clean = route_sanitize_segment(seg);
                free(seg);
                if (out.len > 0) sb_putc(&out, '_');
                sb_puts(&out, clean);
                free(clean);
            }
        }
        while (*p == '/') p++;
    }
    char *res = sb_take(&out);
    if (res == NULL) res = xstrdup("");
    return res;
}

static void route_extract_params(const char *pattern, char ***out_params, int *out_count) {
    char **params = NULL;
    int count = 0, cap = 0;
    const char *p = pattern;
    while (*p) {
        if (*p == ':') {
            p++;
            const char *start = p;
            while (*p && *p != '/' && *p != '(' && *p != '*' && *p != '?' && *p != '.') p++;
            if (p > start) {
                if (count == cap) {
                    cap = cap ? cap * 2 : 4;
                    params = xrealloc(params, sizeof(char *) * (size_t)cap);
                }
                params[count++] = xstrndup(start, (size_t)(p - start));
            }
        } else {
            p++;
        }
    }
    *out_params = params;
    *out_count = count;
}

static void route_helpers_add(RouteHelperList *list, const char *name, const char *pattern) {
    if (name == NULL || name[0] == '\0' || pattern == NULL) return;
    for (int i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].name, name) == 0) return;
    }
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = xrealloc(list->items, sizeof(RouteHelperDecl) * (size_t)list->cap);
    }
    char **params = NULL;
    int param_count = 0;
    route_extract_params(pattern, &params, &param_count);
    list->items[list->count++] = (RouteHelperDecl){
        xstrdup(name), xstrdup(pattern), params, param_count
    };
}

static void route_scan_stmt_list_prefix(StmtList *list, const char *prefix, RouteHelperList *helpers);
static void route_scan_expr_prefix(Expr *e, const char *prefix, RouteHelperList *helpers);

static void route_scan_simple_route(RouteHelperList *helpers, const char *prefix,
    const char *method, Expr **args, int argc) {
    if (strcmp(method, "root") == 0) {
        char *full = route_path_join(prefix, "/");
        route_helpers_add(helpers, "root_path", full);
        free(full);
        return;
    }
    char *path = (argc > 0) ? route_expr_lit(args[0]) : NULL;
    if (path == NULL) return;
    char *full = route_path_join(prefix, path);
    free(path);
    char *as = route_named_lit(args, argc, "as");
    if (as != NULL && as[0] != '\0') {
        char *name = xasprintf("%s_path", as);
        route_helpers_add(helpers, name, full);
        free(name);
        free(as);
        free(full);
        return;
    }
    if (strchr(full, ':') == NULL && strchr(full, '*') == NULL) {
        char *base = route_collection_name_from_path(full);
        if (base[0] != '\0') {
            char *name = xasprintf("%s_path", base);
            route_helpers_add(helpers, name, full);
            free(name);
        }
        free(base);
    }
    free(full);
}

static void route_scan_route_call(const char *method, Expr **args, int argc,
    StmtList *body, bool has_body, const char *prefix, RouteHelperList *helpers) {
    if (strcmp(method, "scope") == 0) {
        char *path = NULL;
        if (argc > 0) path = route_expr_lit(args[0]);
        char *next = route_path_join(prefix, path ? path : "");
        free(path);
        if (has_body) route_scan_stmt_list_prefix(body, next, helpers);
        free(next);
        return;
    }
    if (strcmp(method, "namespace") == 0) {
        char *name = (argc > 0) ? route_expr_lit(args[0]) : NULL;
        char *path = route_named_lit(args, argc, "path");
        char *next = route_path_join(prefix, path != NULL && path[0] != '\0' ? path : (name ? name : ""));
        free(name);
        free(path);
        if (has_body) route_scan_stmt_list_prefix(body, next, helpers);
        free(next);
        return;
    }
    if (strcmp(method, "collection") == 0 || strcmp(method, "member") == 0) {
        if (has_body) route_scan_stmt_list_prefix(body, prefix, helpers);
        return;
    }
    if (strcmp(method, "resources") == 0 || strcmp(method, "resource") == 0) {
        bool singular = strcmp(method, "resource") == 0;
        char *name = (argc > 0) ? route_expr_lit(args[0]) : NULL;
        if (name == NULL || name[0] == '\0') {
            free(name);
            return;
        }
        char *path_override = route_named_lit(args, argc, "path");
        const char *tail = (path_override != NULL && path_override[0] != '\0') ? path_override : name;
        char *collection = route_path_join(prefix, tail);
        char *only = route_named_lit(args, argc, "only");
        char *except = route_named_lit(args, argc, "except");
        char *param = route_named_lit(args, argc, "param");
        if (param == NULL || param[0] == '\0') {
            free(param);
            param = xstrdup("id");
        }
        char *base = route_collection_name_from_path(collection);
        char *member_base = route_singular_last_name(base);
        if (singular) {
            if (route_action_on(only, except, "show") || route_action_on(only, except, "create") ||
                route_action_on(only, except, "update") || route_action_on(only, except, "destroy")) {
                char *hn = xasprintf("%s_path", base);
                route_helpers_add(helpers, hn, collection);
                free(hn);
            }
            if (route_action_on(only, except, "new")) {
                char *pth = route_path_join(collection, "/new");
                char *hn = xasprintf("new_%s_path", member_base);
                route_helpers_add(helpers, hn, pth);
                free(hn);
                free(pth);
            }
            if (route_action_on(only, except, "edit")) {
                char *pth = route_path_join(collection, "/edit");
                char *hn = xasprintf("edit_%s_path", base);
                route_helpers_add(helpers, hn, pth);
                free(hn);
                free(pth);
            }
        } else {
            if (route_action_on(only, except, "index") || route_action_on(only, except, "create")) {
                char *hn = xasprintf("%s_path", base);
                route_helpers_add(helpers, hn, collection);
                free(hn);
            }
            if (route_action_on(only, except, "new")) {
                char *pth = route_path_join(collection, "/new");
                char *hn = xasprintf("new_%s_path", member_base);
                route_helpers_add(helpers, hn, pth);
                free(hn);
                free(pth);
            }
            if (route_action_on(only, except, "edit")) {
                char *mp = xasprintf("/:%s/edit", param);
                char *pth = route_path_join(collection, mp);
                char *hn = xasprintf("edit_%s_path", member_base);
                route_helpers_add(helpers, hn, pth);
                free(hn);
                free(pth);
                free(mp);
            }
            if (route_action_on(only, except, "show") || route_action_on(only, except, "update") ||
                route_action_on(only, except, "destroy")) {
                char *mp = xasprintf("/:%s", param);
                char *pth = route_path_join(collection, mp);
                char *hn = xasprintf("%s_path", member_base);
                route_helpers_add(helpers, hn, pth);
                free(hn);
                free(pth);
                free(mp);
            }
        }
        if (has_body) {
            const char *name_tail = strrchr(name, '/');
            name_tail = name_tail ? name_tail + 1 : name;
            char *child_seg = xstrndup(name_tail, strlen(name_tail));
            char *child_sing = route_singular_word(child_seg);
            char *child_path = xasprintf("/:%s_id", child_sing);
            char *next = route_path_join(collection, child_path);
            route_scan_stmt_list_prefix(body, next, helpers);
            free(child_seg);
            free(child_sing);
            free(child_path);
            free(next);
        }
        free(name);
        free(path_override);
        free(only);
        free(except);
        free(param);
        free(base);
        free(member_base);
        free(collection);
        return;
    }
    /* HTTP verb routes */
    route_scan_simple_route(helpers, prefix, method, args, argc);
}

static void route_scan_expr_prefix(Expr *e, const char *prefix, RouteHelperList *helpers) {
    if (e == NULL) return;
    if (e->kind == EX_MEMBER) {
        const char *method = e->u.member.name;
        if (method != NULL) {
            route_scan_route_call(method, e->u.member.args, e->u.member.argc, NULL, false, prefix, helpers);
        }
        return;
    }
    if (e->kind == EX_BLOCK_CALL) {
        const char *method = e->u.block_call.method;
        if (method != NULL) {
            if (strcmp(method, "scope") == 0 || strcmp(method, "namespace") == 0 ||
                strcmp(method, "resources") == 0 || strcmp(method, "resource") == 0 ||
                strcmp(method, "collection") == 0 || strcmp(method, "member") == 0) {
                route_scan_route_call(method, e->u.block_call.args, e->u.block_call.argc,
                    &e->u.block_call.body, true, prefix, helpers);
                return;
            }
            route_scan_route_call(method, e->u.block_call.args, e->u.block_call.argc,
                &e->u.block_call.body, true, prefix, helpers);
        }
        route_scan_stmt_list_prefix(&e->u.block_call.body, prefix, helpers);
        return;
    }
    switch (e->kind) {
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) route_scan_stmt_list_prefix(&e->u.if_expr.branches[i].body, prefix, helpers);
            if (e->u.if_expr.has_else) route_scan_stmt_list_prefix(&e->u.if_expr.else_body, prefix, helpers);
            break;
        default: break;
    }
}

static void route_scan_stmt_prefix(Stmt *s, const char *prefix, RouteHelperList *helpers) {
    if (s == NULL) return;
    switch (s->kind) {
        case ST_EXPR:
            route_scan_expr_prefix(s->u.expr_stmt.expr, prefix, helpers);
            break;
        case ST_ASSIGN:
            route_scan_expr_prefix(s->u.assign.value, prefix, helpers);
            break;
        case ST_RETURN:
            if (s->u.ret.has_value) route_scan_expr_prefix(s->u.ret.value, prefix, helpers);
            break;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) route_scan_stmt_list_prefix(&s->u.if_stmt.branches[i].body, prefix, helpers);
            if (s->u.if_stmt.has_else) route_scan_stmt_list_prefix(&s->u.if_stmt.else_body, prefix, helpers);
            break;
        case ST_WHILE:
            route_scan_stmt_list_prefix(&s->u.while_stmt.body, prefix, helpers);
            break;
        case ST_DO_WHILE:
            route_scan_stmt_list_prefix(&s->u.do_while_stmt.body, prefix, helpers);
            break;
        case ST_LOOP:
            route_scan_stmt_list_prefix(&s->u.loop_stmt.body, prefix, helpers);
            break;
        case ST_FOR_RANGE:
            route_scan_stmt_list_prefix(&s->u.for_stmt.body, prefix, helpers);
            break;
        case ST_ITER:
            route_scan_stmt_list_prefix(&s->u.iter_stmt.body, prefix, helpers);
            break;
        case ST_CASE:
            for (int w = 0; w < s->u.case_stmt.when_count; w++) route_scan_stmt_list_prefix(&s->u.case_stmt.whens[w].body, prefix, helpers);
            if (s->u.case_stmt.has_else) route_scan_stmt_list_prefix(&s->u.case_stmt.else_body, prefix, helpers);
            break;
        case ST_TRY:
            route_scan_stmt_list_prefix(&s->u.try_stmt.body, prefix, helpers);
            route_scan_stmt_list_prefix(&s->u.try_stmt.rescue_body, prefix, helpers);
            route_scan_stmt_list_prefix(&s->u.try_stmt.ensure_body, prefix, helpers);
            break;
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            break;
    }
}

static void route_scan_stmt_list_prefix(StmtList *list, const char *prefix, RouteHelperList *helpers) {
    if (list == NULL) return;
    for (int i = 0; i < list->count; i++) route_scan_stmt_prefix(list->items[i], prefix, helpers);
}

/* Find route draw blocks anywhere in module/function bodies. */
static void route_find_draw_expr(Expr *e, RouteHelperList *helpers);
static void route_find_draw_stmt_list(StmtList *list, RouteHelperList *helpers);

static void route_find_draw_stmt(Stmt *s, RouteHelperList *helpers) {
    if (s == NULL) return;
    if (s->kind == ST_EXPR) {
        route_find_draw_expr(s->u.expr_stmt.expr, helpers);
        return;
    }
    if (s->kind == ST_ASSIGN) {
        route_find_draw_expr(s->u.assign.value, helpers);
        return;
    }
    if (s->kind == ST_IF) {
        for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
            route_find_draw_expr(s->u.if_stmt.branches[i].cond, helpers);
            route_find_draw_stmt_list(&s->u.if_stmt.branches[i].body, helpers);
        }
        if (s->u.if_stmt.has_else) route_find_draw_stmt_list(&s->u.if_stmt.else_body, helpers);
    } else if (s->kind == ST_WHILE) {
        route_find_draw_expr(s->u.while_stmt.cond, helpers);
        route_find_draw_stmt_list(&s->u.while_stmt.body, helpers);
    } else if (s->kind == ST_DO_WHILE) {
        route_find_draw_stmt_list(&s->u.do_while_stmt.body, helpers);
    } else if (s->kind == ST_LOOP) {
        route_find_draw_stmt_list(&s->u.loop_stmt.body, helpers);
    } else if (s->kind == ST_FOR_RANGE) {
        route_find_draw_stmt_list(&s->u.for_stmt.body, helpers);
    } else if (s->kind == ST_ITER) {
        route_find_draw_stmt_list(&s->u.iter_stmt.body, helpers);
    } else if (s->kind == ST_CASE) {
        for (int w = 0; w < s->u.case_stmt.when_count; w++) route_find_draw_stmt_list(&s->u.case_stmt.whens[w].body, helpers);
        if (s->u.case_stmt.has_else) route_find_draw_stmt_list(&s->u.case_stmt.else_body, helpers);
    } else if (s->kind == ST_TRY) {
        route_find_draw_stmt_list(&s->u.try_stmt.body, helpers);
        route_find_draw_stmt_list(&s->u.try_stmt.rescue_body, helpers);
        route_find_draw_stmt_list(&s->u.try_stmt.ensure_body, helpers);
    } else if (s->kind == ST_RETURN && s->u.ret.has_value) {
        route_find_draw_expr(s->u.ret.value, helpers);
    }
}

static void route_find_draw_stmt_list(StmtList *list, RouteHelperList *helpers) {
    if (list == NULL) return;
    for (int i = 0; i < list->count; i++) route_find_draw_stmt(list->items[i], helpers);
}

static bool route_is_draw_receiver(Expr *recv, const char *method) {
    if (recv == NULL) return false;
    if (strcmp(method, "draw_routes") == 0) return true;
    if (strcmp(method, "draw") != 0) return false;
    if (recv->kind == EX_MEMBER && recv->u.member.name != NULL &&
        strcmp(recv->u.member.name, "routes") == 0) return true;
    if (recv->kind == EX_IDENT && recv->u.ident.name != NULL) {
        const char *name = recv->u.ident.name;
        if (strcmp(name, "Mountain::Routes") == 0 || strcmp(name, "Routes") == 0 ||
            strcmp(name, "routes") == 0) return true;
    }
    return false;
}

static void route_find_draw_expr(Expr *e, RouteHelperList *helpers) {
    if (e == NULL) return;
    if (e->kind == EX_BLOCK_CALL) {
        if (e->u.block_call.method != NULL && route_is_draw_receiver(e->u.block_call.recv, e->u.block_call.method)) {
            route_scan_stmt_list_prefix(&e->u.block_call.body, "", helpers);
            return;
        }
        if (e->u.block_call.recv != NULL && e->u.block_call.recv->kind != EX_IDENT) route_find_draw_expr(e->u.block_call.recv, helpers);
        for (int i = 0; i < e->u.block_call.argc; i++) route_find_draw_expr(e->u.block_call.args[i], helpers);
        route_find_draw_stmt_list(&e->u.block_call.body, helpers);
        return;
    }
    if (e->kind == EX_CALL) {
        for (int i = 0; i < e->u.call.argc; i++) route_find_draw_expr(e->u.call.args[i], helpers);
        return;
    }
    if (e->kind == EX_MEMBER) {
        route_find_draw_expr(e->u.member.obj, helpers);
        for (int i = 0; i < e->u.member.argc; i++) route_find_draw_expr(e->u.member.args[i], helpers);
        return;
    }
    if (e->kind == EX_IF) {
        for (int i = 0; i < e->u.if_expr.branch_count; i++) route_find_draw_stmt_list(&e->u.if_expr.branches[i].body, helpers);
        if (e->u.if_expr.has_else) route_find_draw_stmt_list(&e->u.if_expr.else_body, helpers);
        return;
    }
    if (e->kind == EX_ASSIGN) {
        route_find_draw_expr(e->u.assign_expr.value, helpers);
    }
}

static void route_helper_emit_call(StrBuf *src, const char *name, const RouteHelperDecl *h) {
    sb_puts(src, "  def ");
    sb_puts(src, name);
    for (int i = 0; i < h->param_count; i++) {
        char *ident = route_sanitize_segment(h->params[i]);
        if (i == 0) sb_puts(src, "(");
        else sb_puts(src, ", ");
        sb_puts(src, ident);
        sb_puts(src, " : String");
        free(ident);
    }
    if (h->param_count > 0) sb_puts(src, ")");
    sb_puts(src, " : String\n    ");
    /* Build expression from pattern + params. */
    bool first_part = true;
    const char *p = h->pattern;
    const char *seg_start = p;
    while (*p) {
        if (*p == ':') {
            size_t lit_len = (size_t)(p - seg_start);
            if (lit_len > 0) {
                if (!first_part) sb_puts(src, " + ");
                sb_putc(src, '"');
                for (size_t i = 0; i < lit_len; i++) {
                    char c = seg_start[i];
                    if (c == '"' || c == '\\') sb_putc(src, '\\');
                    sb_putc(src, c);
                }
                sb_putc(src, '"');
                first_part = false;
            }
            p++;
            const char *start = p;
            while (*p && *p != '/' && *p != '(' && *p != '*' && *p != '?' && *p != '.') p++;
            char *raw = xstrndup(start, (size_t)(p - start));
            char *ident = route_sanitize_segment(raw);
            if (!first_part) sb_puts(src, " + ");
            sb_puts(src, ident);
            first_part = false;
            free(raw);
            free(ident);
            seg_start = p;
        } else {
            p++;
        }
    }
    if (*seg_start) {
        if (!first_part) sb_puts(src, " + ");
        sb_putc(src, '"');
        for (const char *q = seg_start; *q; q++) {
            if (*q == '"' || *q == '\\') sb_putc(src, '\\');
            sb_putc(src, *q);
        }
        sb_putc(src, '"');
        first_part = false;
    }
    if (first_part) sb_puts(src, "\"/\"");
    sb_puts(src, "\n  end\n");
}

static void inject_route_helpers(Compiler *c) {
    RouteHelperList helpers;
    memset(&helpers, 0, sizeof(helpers));
    Program *prog = c->prog;
    route_find_draw_stmt_list(&prog->script, &helpers);
    for (int mi = 0; mi < prog->module_count; mi++) {
        ModuleDecl *m = prog->modules[mi];
        route_find_draw_stmt_list(&m->body_stmts, &helpers);
        for (int i = 0; i < m->method_count; i++) {
            route_find_draw_stmt_list(&m->methods[i]->body, &helpers);
        }
        for (int i = 0; i < m->type_method_count; i++) {
            route_find_draw_stmt_list(&m->type_methods[i]->body, &helpers);
        }
    }
    StrBuf src;
    sb_init(&src);
    sb_puts(&src, "module Mountain::Routes::Helpers\n");
    for (int i = 0; i < helpers.count; i++) {
        route_helper_emit_call(&src, helpers.items[i].name, &helpers.items[i]);
    }
    sb_puts(&src, "end\n");
    char *source = sb_take(&src);
    ParsedUnit *unit = parse_source(source, "<route-helpers>");
    free(source);
    if (unit != NULL) {
        for (int i = 0; i < unit->module_count; i++) program_add_module(prog, unit->modules[i]);
        ModuleDecl *gm = program_find_module(prog, "Mountain::Routes::Helpers");
        if (gm != NULL) resolve_module(c, gm);
    }
    for (int i = 0; i < helpers.count; i++) {
        free(helpers.items[i].name);
        free(helpers.items[i].pattern);
        for (int j = 0; j < helpers.items[i].param_count; j++) free(helpers.items[i].params[j]);
        free(helpers.items[i].params);
    }
    free(helpers.items);
}


void compile_program(Program *prog, const char *out_path, bool emit_c, bool library_mode) {
    Compiler c;
    memset(&c, 0, sizeof(c));
    c.prog = prog;
    c.preemptive_processes = program_find_module(prog, "Std::Beam") != NULL;
    c.has_script_entry = prog->script.count > 0;

    tyg_target target = emit_c ? tyg_c_target() : tyg_host_target();
    target.output = emit_c ? TYG_OUTPUT_C : TYG_OUTPUT_OBJECT;
    c.m = tyg_module_new(target, "<stone>");
    if (!c.m) fatal("tinygen: cannot create module for host target");
    tyg_module_language(c.m, 0x0C);
    tyg_c_header(c.m, "#include \"runtime.h\"\n#include \"runtime_inline.h\"\n");

    int needed_scalars[] = { TYG_I8, TYG_I16, TYG_I32, TYG_I64, TYG_F32, TYG_F64, TYG_PTR };
    for (size_t si = 0; si < sizeof(needed_scalars) / sizeof(needed_scalars[0]); si++) {
        int sc = needed_scalars[si];
        c.scalar[sc] = tyg_type_scalar(c.m, (tyg_scalar)sc);
        if (!c.scalar[sc]) tinygen_die(&c, "scalar type");
    }
    c.void_type = tyg_type_void(c.m);
    if (!c.void_type) tinygen_die(&c, "void type");

    inject_route_helpers(&c);
    for (int i = 0; i < prog->module_count; i++) resolve_module(&c, prog->modules[i]);
    inject_controller_dispatcher(&c);
    inject_migration_registry(&c);
    inject_seed_runner(&c);
    inject_schema_runner(&c);
    inject_task_runner(&c);
    for (int i = 0; i < prog->extend_count; i++) {
        if (!program_find_module(prog, prog->extends[i])) {
            fatal("top-level extend refers to unknown module '%s'", prog->extends[i]);
        }
    }
    for (int i = 0; i < prog->alias_count; i++) {
        AliasDecl *a = prog->aliases[i];
        if (a->type_count > 1) {
            for (int j = 0; j < a->type_count; j++) {
                Type t = resolve_type(&c, a->types[j], NULL, a->line);
                if (t.kind != TY_MODULE) fatal_line(a->line, "union member '%s' must be a module", a->types[j]);
            }
        } else if (a->type_count == 1) {
            (void)resolve_type(&c, a->types[0], NULL, a->line);
        } else {
            fatal_line(a->line, "alias '%s' has no type", a->name);
        }
    }

    for (int i = 0; i < prog->function_count; i++) {
        for (int j = 0; j < i; j++) {
            if (strcmp(prog->functions[i]->name, prog->functions[j]->name) != 0) continue;
            if (defs_same_overload_signature(&c, NULL, prog->functions[i], NULL, prog->functions[j])) {
                fatal_line(prog->functions[i]->line, "duplicate function '%s'",
                           prog->functions[i]->name);
            }
        }
    }

    DefDecl *main_fn = program_find_function(prog, "main");

    Ctx bootstrap;
    memset(&bootstrap, 0, sizeof(bootstrap));
    bootstrap.c = &c;

    if (prog->script.count > 0) {
        /* Ruby/Crystal-style script entry point: top-level statements run and the
         * process exits 0. An explicit def main is then just an ordinary function. */
        DefDecl *script = xcalloc(1, sizeof(DefDecl));
        script->name = xstrdup("<script>");
        script->body = prog->script;
        script->line = prog->script.items[0]->line;
        (void)new_spec(&c, "stone_main", script, NULL, FK_SCRIPT, NULL, ty_int64(), NULL, 0, true, false);
    } else if (main_fn != NULL) {
        if (main_fn->forall_count > 0) fatal_line(main_fn->line, "main cannot be generic");
        (void)ensure_top_function(&bootstrap, main_fn, NULL);
    } else if (!library_mode) {
        fatal("program has no top-level statements and no 'def main'");
    }

    /* Type-check/emit every concrete top-level function and module method.
     * Generic functions are checked at each monomorphized call site. Stateless
     * modules may be mixins whose methods only make sense in including modules. */
    for (int i = 0; i < prog->function_count; i++) {
        DefDecl *f = prog->functions[i];
        if (f->forall_count == 0 && !def_contains_yield(f)) (void)ensure_top_function(&bootstrap, f, NULL);
    }
    for (int i = 0; i < prog->module_count; i++) {
        ModuleDecl *m = prog->modules[i];
        if (m->type_param_count > 0) continue;
        if (m->field_count > 0) {
            for (int j = 0; j < m->resolved_method_count; j++) {
                DefDecl *md = m->resolved_methods[j].decl;
                if (md->forall_count == 0 && !md->is_abstract && !def_contains_yield(md)) {
                    (void)ensure_method_spec(&bootstrap, m, &m->resolved_methods[j]);
                }
            }
        }
        for (int j = 0; j < m->resolved_type_method_count; j++) {
            DefDecl *md = m->resolved_type_methods[j].decl;
            if (md->forall_count == 0 && !md->is_abstract && !def_contains_yield(md)) {
                (void)ensure_type_method_spec(&bootstrap, m, &m->resolved_type_methods[j]);
            }
        }
    }

    for (int i = 0; i < c.spec_count; i++) {
        if (c.specs[i]->state == 1) emit_function(&c, c.specs[i]);
    }

    if (c.strlit_count > 0) {
        tyg_sym tbl = tyg_symbol(c.m, "stone_app_strlits", TYG_SYM_GLOBAL);
        if (tbl != TYG_NO_SYM && tyg_data_begin(c.m, tbl, TYG_SECTION_DATA, 8) == 0) {
            for (size_t si = 0; si < c.strlit_cap; si++) {
                if (c.strlits[si].text != NULL) tyg_data_ptr(c.m, c.strlits[si].lit, 0);
            }
            tyg_data_zero(c.m, 8);
            (void)tyg_data_end(c.m);
        }
    }

    if (tyg_module_write(c.m, out_path) != 0) tinygen_die(&c, "module write");
    tyg_module_free(c.m);
    c.m = NULL;
}
