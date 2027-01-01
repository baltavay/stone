#include "stonec.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Parser {
    Token *tokens;
    int count;
    int pos;
    const char *file;
    bool no_do_block;
    bool no_bare_symbol;
} Parser;

static Token *cur(Parser *p) { return &p->tokens[p->pos]; }

static Token *peek(Parser *p, int off) {
    int idx = p->pos + off;
    if (idx >= p->count) idx = p->count - 1;
    if (idx < 0) idx = 0;
    return &p->tokens[idx];
}

static bool at_eof(Parser *p) { return cur(p)->kind == TK_EOF; }

static Token *advance(Parser *p) {
    Token *t = cur(p);
    if (p->pos < p->count - 1) p->pos++;
    return t;
}

static void skip_newlines(Parser *p) {
    while (cur(p)->kind == TK_NEWLINE) advance(p);
}

_Noreturn static void perr(Parser *p, const char *fmt, ...) {
    char buf[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    int len = (cur(p)->text && cur(p)->text[0]) ? (int)strlen(cur(p)->text) : 1;
    fatal_at_line(cur(p)->line, cur(p)->col > 0 ? cur(p)->col : 1, len, "%s", buf);
}

static bool is_kw(Parser *p, const char *word, int off) {
    Token *t = peek(p, off);
    return t->kind == TK_IDENT && strcmp(t->text, word) == 0;
}

static bool accept_kw(Parser *p, const char *word) {
    if (is_kw(p, word, 0)) {
        advance(p);
        return true;
    }
    return false;
}

static void expect_kw(Parser *p, const char *word) {
    if (!accept_kw(p, word)) {
        perr(p, "expected '%s', found %s '%s'", word, token_kind_name(cur(p)->kind), cur(p)->text);
    }
}

static Token *expect(Parser *p, TokenKind kind, const char *what) {
    if (cur(p)->kind != kind) {
        perr(p, "expected %s, found %s '%s'", what, token_kind_name(cur(p)->kind), cur(p)->text);
    }
    return advance(p);
}

static char *expect_qualified_name(Parser *p, const char *what) {
    Token *t = expect(p, TK_IDENT, what);
    if (cur(p)->kind != TK_COLONCOLON) return t->text;
    StrBuf sb;
    sb_init(&sb);
    sb_puts(&sb, t->text);
    while (cur(p)->kind == TK_COLONCOLON) {
        advance(p);
        sb_puts(&sb, "::");
        sb_puts(&sb, expect(p, TK_IDENT, "name after '::'")->text);
    }
    return sb_take(&sb);
}

static char *expect_type_name(Parser *p) {
    char *base = expect_qualified_name(p, "type name");
    if (cur(p)->kind != TK_LPAREN) return base;
    advance(p); /* '(' */
    StrBuf sb;
    sb_init(&sb);
    sb_puts(&sb, base);
    sb_putc(&sb, '(');
    for (;;) {
        skip_newlines(p);
        char *arg = expect_type_name(p);
        sb_puts(&sb, arg);
        skip_newlines(p);
        if (cur(p)->kind == TK_COMMA) {
            advance(p);
            sb_putc(&sb, ',');
            continue;
        }
        break;
    }
    expect(p, TK_RPAREN, "')' after generic type arguments");
    sb_putc(&sb, ')');
    return sb_take(&sb);
}

static Expr *new_expr(ExprKind kind, int line) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = kind;
    e->line = line;
    return e;
}

static Stmt *new_stmt(StmtKind kind, int line) {
    Stmt *s = xcalloc(1, sizeof(Stmt));
    s->kind = kind;
    s->line = line;
    return s;
}

void stmt_list_push(StmtList *list, Stmt *stmt) {
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 8;
        list->items = xrealloc(list->items, sizeof(Stmt *) * (size_t)list->cap);
    }
    list->items[list->count++] = stmt;
}

static void unit_add_require(ParsedUnit *u, char *s) {
    if (u->require_count == u->require_cap) {
        u->require_cap = u->require_cap ? u->require_cap * 2 : 4;
        u->requires = xrealloc(u->requires, sizeof(char *) * (size_t)u->require_cap);
    }
    u->requires[u->require_count++] = s;
}

static void unit_add_module(ParsedUnit *u, ModuleDecl *m) {
    if (u->module_count == u->module_cap) {
        u->module_cap = u->module_cap ? u->module_cap * 2 : 4;
        u->modules = xrealloc(u->modules, sizeof(ModuleDecl *) * (size_t)u->module_cap);
    }
    u->modules[u->module_count++] = m;
}

static void unit_add_function(ParsedUnit *u, DefDecl *f) {
    if (u->function_count == u->function_cap) {
        u->function_cap = u->function_cap ? u->function_cap * 2 : 4;
        u->functions = xrealloc(u->functions, sizeof(DefDecl *) * (size_t)u->function_cap);
    }
    u->functions[u->function_count++] = f;
}

static void unit_add_extend(ParsedUnit *u, const char *name) {
    if (u->extend_count == u->extend_cap) {
        u->extend_cap = u->extend_cap ? u->extend_cap * 2 : 4;
        u->extends = xrealloc(u->extends, sizeof(char *) * (size_t)u->extend_cap);
    }
    u->extends[u->extend_count++] = xstrdup(name);
}

static void unit_add_alias(ParsedUnit *u, AliasDecl *a) {
    if (u->alias_count == u->alias_cap) {
        u->alias_cap = u->alias_cap ? u->alias_cap * 2 : 4;
        u->aliases = xrealloc(u->aliases, sizeof(AliasDecl *) * (size_t)u->alias_cap);
    }
    u->aliases[u->alias_count++] = a;
}

static void module_add_field(ModuleDecl *m, FieldDecl f) {
    if (m->field_count == m->field_cap) {
        m->field_cap = m->field_cap ? m->field_cap * 2 : 4;
        m->fields = xrealloc(m->fields, sizeof(FieldDecl) * (size_t)m->field_cap);
    }
    m->fields[m->field_count++] = f;
}

static void module_add_string(char ***arr, int *count, int *cap, char *s) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = xrealloc(*arr, sizeof(char *) * (size_t)*cap);
    }
    (*arr)[(*count)++] = s;
}

static void module_add_method(DefDecl ***arr, int *count, int *cap, DefDecl *d) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *arr = xrealloc(*arr, sizeof(DefDecl *) * (size_t)*cap);
    }
    (*arr)[(*count)++] = d;
}

static Expr *parse_expression(Parser *p);
static Expr *parse_assignment_expr(Parser *p);
static Expr *parse_unary(Parser *p);
static Stmt *parse_stmt(Parser *p);
static Expr *parse_if_expr(Parser *p, bool is_unless);
static Expr *parse_case_expr(Parser *p);
static DefDecl *parse_def(Parser *p, bool inside_module);
static ModuleDecl *parse_module(Parser *p, const char *prefix, ParsedUnit *unit);
static StmtList parse_block(Parser *p, const char **stops, int stop_count);

static bool is_parser_keyword(const char *s);

static Expr *make_not(Expr *inner) {
    Expr *e = new_expr(EX_UNARY, inner->line);
    e->u.unary.op = xstrdup("!");
    e->u.unary.expr = inner;
    return e;
}

static bool can_start_bare_arg(Parser *p) {
    Token *t = cur(p);
    if (t->kind == TK_STRING || t->kind == TK_INT || t->kind == TK_FLOAT || t->kind == TK_AT) return true;
    if (t->kind == TK_COLON && !p->no_bare_symbol && peek(p, 1)->kind == TK_IDENT && peek(p, 1)->line == t->line) return true;
    return t->kind == TK_IDENT && !is_parser_keyword(t->text) && strcmp(t->text, "yield") != 0;
}

static Expr *parse_call_arg(Parser *p) {
    if (cur(p)->kind == TK_IDENT && peek(p, 1)->kind == TK_COLON) {
        Token *name = advance(p);
        advance(p);
        Expr *e = new_expr(EX_NAMED_ARG, name->line);
        if (strcmp(name->text, "if") == 0) {
            e->u.named_arg.name = "if_condition";
        } else if (strcmp(name->text, "unless") == 0) {
            e->u.named_arg.name = "unless_condition";
        } else {
            e->u.named_arg.name = name->text;
        }
        e->u.named_arg.value = parse_expression(p);
        return e;
    }
    return parse_expression(p);
}

static void parse_bare_args_into(Parser *p, Expr ***out_args, int *out_argc) {
    Expr **args = NULL;
    int argc = 0, cap = 0;
    for (;;) {
        if (argc == cap) {
            cap = cap ? cap * 2 : 4;
            args = xrealloc(args, sizeof(Expr *) * (size_t)cap);
        }
        args[argc++] = parse_call_arg(p);
        if (cur(p)->kind == TK_COMMA) {
            advance(p);
            skip_newlines(p);
            continue;
        }
        break;
    }
    *out_args = args;
    *out_argc = argc;
}

static bool is_parser_keyword(const char *s) {
    static const char *const kws[] = {
        "do", "if", "unless", "while", "until", "end", "else", "elsif", "when", "in",
        "then", "and", "or", "not", "case", "begin", "return", "break", "continue",
        "next", "redo", "module", "def", "require", "alias", "extend", "include",
        "for", "loop", "yield", "private", "public", "protected", "abstract",
        "rescue", "ensure", "raise", NULL
    };
    for (int i = 0; kws[i] != NULL; i++) {
        if (strcmp(s, kws[i]) == 0) return true;
    }
    return false;
}

static void schema_normalize_arg_values(Expr **args, int argc, const char *method);
static void callback_normalize_arg_values(Expr **args, int argc, const char *method);
static Expr *routes_string_expr(const char *text, int line);

static Expr *parse_ident_expr(Parser *p, Token *t) {
    if (strcmp(t->text, "true") == 0) {
        Expr *e = new_expr(EX_BOOL, t->line);
        e->u.bool_lit.value = true;
        return e;
    }
    if (strcmp(t->text, "false") == 0) {
        Expr *e = new_expr(EX_BOOL, t->line);
        e->u.bool_lit.value = false;
        return e;
    }
    if (strcmp(t->text, "self") == 0) {
        return new_expr(EX_SELF, t->line);
    }
    if (strcmp(t->text, "nil") == 0) {
        perr(p, "nil is not supported");
    }
    if (cur(p)->kind == TK_LPAREN) {
        Expr *e = new_expr(EX_CALL, t->line);
        e->u.call.name = t->text;
        int argc = 0, cap = 0;
        Expr **args = NULL;
        expect(p, TK_LPAREN, "'('");
        skip_newlines(p);
        if (cur(p)->kind != TK_RPAREN) {
            for (;;) {
                skip_newlines(p);
                if (argc == cap) {
                    cap = cap ? cap * 2 : 4;
                    args = xrealloc(args, sizeof(Expr *) * (size_t)cap);
                }
                args[argc++] = parse_call_arg(p);
                skip_newlines(p);
                if (cur(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                break;
            }
        }
        expect(p, TK_RPAREN, "')'");
        e->u.call.args = args;
        e->u.call.argc = argc;
        schema_normalize_arg_values(e->u.call.args, e->u.call.argc, t->text);
        callback_normalize_arg_values(e->u.call.args, e->u.call.argc, t->text);
        return e;
    }
    if (cur(p)->line == t->line && can_start_bare_arg(p)) {
        Expr *e = new_expr(EX_CALL, t->line);
        e->u.call.name = t->text;
        parse_bare_args_into(p, &e->u.call.args, &e->u.call.argc);
        schema_normalize_arg_values(e->u.call.args, e->u.call.argc, t->text);
        callback_normalize_arg_values(e->u.call.args, e->u.call.argc, t->text);
        return e;
    }
    Expr *e = new_expr(EX_IDENT, t->line);
    e->u.ident.name = t->text;
    return e;
}

static void parse_args_into(Parser *p, Expr ***out_args, int *out_argc) {
    Expr **args = NULL;
    int argc = 0, cap = 0;
    expect(p, TK_LPAREN, "'('");
    skip_newlines(p);
    if (cur(p)->kind != TK_RPAREN) {
        for (;;) {
            skip_newlines(p);
            if (argc == cap) {
                cap = cap ? cap * 2 : 4;
                args = xrealloc(args, sizeof(Expr *) * (size_t)cap);
            }
            args[argc++] = parse_call_arg(p);
            skip_newlines(p);
            if (cur(p)->kind == TK_COMMA) {
                advance(p);
                continue;
            }
            break;
        }
    }
    expect(p, TK_RPAREN, "')'");
    *out_args = args;
    *out_argc = argc;
}

static Expr *parse_string_token(Parser *p, Token *t) {
    Expr *e = new_expr(EX_STRING, t->line);
    StrLitPart *parts = xcalloc((size_t)(t->part_count > 0 ? t->part_count : 1), sizeof(StrLitPart));
    int count = 0;
    for (int i = 0; i < t->part_count; i++) {
        RawStringPart *rp = &t->parts[i];
        if (rp->is_expr) {
            TokenList *sub = lex_source(rp->expr_src, t->line);
            Parser sp;
            sp.tokens = sub->items;
            sp.count = sub->count;
            sp.pos = 0;
            sp.file = p->file;
            sp.no_do_block = false;
            sp.no_bare_symbol = false;
            skip_newlines(&sp);
            Expr *inner = parse_expression(&sp);
            skip_newlines(&sp);
            if (!at_eof(&sp)) {
                perr(&sp, "unexpected token in interpolation");
            }
            parts[count].is_expr = true;
            parts[count].expr = inner;
            count++;
        } else {
            parts[count].is_expr = false;
            parts[count].text = rp->text ? rp->text : xstrdup("");
            count++;
        }
    }
    e->u.str_lit.parts = parts;
    e->u.str_lit.count = count;
    return e;
}

static void parse_do_block_tail(Parser *p, char ***out_params, int *out_count, StmtList *out_body);
static bool is_iter_method_name(const char *name);

static Expr *parse_primary(Parser *p) {
    Token *t = cur(p);
    switch (t->kind) {
        case TK_INT: {
            advance(p);
            errno = 0;
            char *end = NULL;
            long long v = strtoll(t->text, &end, 10);
            if (errno != 0 || end == t->text || *end != '\0') perr(p, "invalid integer literal '%s'", t->text);
            Expr *e = new_expr(EX_INT, t->line);
            e->u.int_lit.value = (int64_t)v;
            return e;
        }
        case TK_FLOAT: {
            advance(p);
            errno = 0;
            char *end = NULL;
            double v = strtod(t->text, &end);
            if (errno != 0 || end == t->text || *end != '\0') perr(p, "invalid float literal '%s'", t->text);
            Expr *e = new_expr(EX_FLOAT, t->line);
            e->u.float_lit.value = v;
            return e;
        }
        case TK_STRING:
            advance(p);
            return parse_string_token(p, t);
        case TK_COLON: {
            Token *name = peek(p, 1);
            if (name->kind == TK_IDENT && name->line == t->line) {
                advance(p);
                advance(p);
                Expr *e = new_expr(EX_SYMBOL, t->line);
                e->u.symbol.name = name->text;
                return e;
            }
            perr(p, "unexpected ':' in expression");
            return NULL;
        }
        case TK_IDENT: {
            if (strcmp(t->text, "if") == 0) return parse_if_expr(p, false);
            if (strcmp(t->text, "unless") == 0) return parse_if_expr(p, true);
            if (strcmp(t->text, "case") == 0) return parse_case_expr(p);
            if (strcmp(t->text, "try") == 0) {
                advance(p);
                Expr *e = new_expr(EX_TRY, t->line);
                e->u.try_expr.expr = parse_unary(p);
                return e;
            }
            if (strcmp(t->text, "raise") == 0) {
                advance(p);
                Expr *e = new_expr(EX_CALL, t->line);
                e->u.call.name = "raise";
                if (cur(p)->kind == TK_LPAREN) {
                    parse_args_into(p, &e->u.call.args, &e->u.call.argc);
                } else if (cur(p)->line == t->line && can_start_bare_arg(p)) {
                    parse_bare_args_into(p, &e->u.call.args, &e->u.call.argc);
                } else {
                    e->u.call.args = NULL;
                    e->u.call.argc = 0;
                }
                return e;
            }
            if (strcmp(t->text, "yield") == 0) {
                advance(p);
                Expr *e = new_expr(EX_YIELD, t->line);
                if (cur(p)->kind == TK_LPAREN) {
                    parse_args_into(p, &e->u.yield_expr.args, &e->u.yield_expr.argc);
                } else if (cur(p)->line == t->line && can_start_bare_arg(p)) {
                    parse_bare_args_into(p, &e->u.yield_expr.args, &e->u.yield_expr.argc);
                } else {
                    e->u.yield_expr.args = NULL;
                    e->u.yield_expr.argc = 0;
                }
                return e;
            }
            advance(p);
            return parse_ident_expr(p, t);
        }
        case TK_AT: {
            advance(p);
            Token *name = expect(p, TK_IDENT, "field name after '@'");
            Expr *e = new_expr(EX_FIELD, t->line);
            e->u.field.name = name->text;
            return e;
        }
        case TK_LPAREN: {
            advance(p);
            skip_newlines(p);
            Expr *e = parse_expression(p);
            skip_newlines(p);
            expect(p, TK_RPAREN, "')'");
            return e;
        }
        case TK_PERCENT: {
            Token *kind = peek(p, 1);
            Token *open = peek(p, 2);
            if (kind->kind == TK_IDENT && kind->line == t->line &&
                kind->col == t->col + 1 &&
                (strcmp(kind->text, "i") == 0 || strcmp(kind->text, "w") == 0) &&
                open->kind == TK_LBRACKET) {
                bool make_symbols = strcmp(kind->text, "i") == 0;
                advance(p); /* % */
                advance(p); /* i / w */
                advance(p); /* [ */
                Expr *e = new_expr(EX_ARRAY_LIT, t->line);
                int count = 0, cap = 0;
                Expr **items = NULL;
                while (cur(p)->kind != TK_RBRACKET && cur(p)->kind != TK_EOF) {
                    if (cur(p)->kind == TK_NEWLINE || cur(p)->kind == TK_COMMA) {
                        advance(p);
                        continue;
                    }
                    Token *word = advance(p);
                    char *text = word->text ? xstrdup(word->text) : xstrdup("");
                    if (word->kind == TK_STRING && word->part_count == 1 &&
                        word->parts != NULL && !word->parts[0].is_expr) {
                        free(text);
                        text = xstrdup(word->parts[0].text ? word->parts[0].text : "");
                    }
                    if (count == cap) {
                        cap = cap ? cap * 2 : 4;
                        items = xrealloc(items, sizeof(Expr *) * (size_t)cap);
                    }
                    if (make_symbols) {
                        Expr *sym = new_expr(EX_SYMBOL, word->line);
                        sym->u.symbol.name = text;
                        items[count++] = sym;
                    } else {
                        items[count++] = routes_string_expr(text, word->line);
                        free(text);
                    }
                }
                expect(p, TK_RBRACKET, "']' after percent array literal");
                e->u.array_lit.items = items;
                e->u.array_lit.count = count;
                return e;
            }
            perr(p, "unexpected '%%' in expression");
            return NULL;
        }
        case TK_LBRACKET: {
            advance(p);
            Expr *e = new_expr(EX_ARRAY_LIT, t->line);
            skip_newlines(p);
            int count = 0, cap = 0;
            Expr **items = NULL;
            while (cur(p)->kind != TK_RBRACKET && cur(p)->kind != TK_EOF) {
                skip_newlines(p);
                if (count == cap) {
                    cap = cap ? cap * 2 : 4;
                    items = xrealloc(items, sizeof(Expr *) * (size_t)cap);
                }
                items[count++] = parse_expression(p);
                skip_newlines(p);
                if (cur(p)->kind == TK_COMMA) {
                    advance(p);
                    skip_newlines(p);
                    continue;
                }
                break;
            }
            expect(p, TK_RBRACKET, "']' after array literal");
            e->u.array_lit.items = items;
            e->u.array_lit.count = count;
            return e;
        }
        case TK_LBRACE: {
            advance(p);
            Expr *e = new_expr(EX_HASH_LIT, t->line);
            skip_newlines(p);
            int count = 0, cap = 0;
            Expr **keys = NULL, **values = NULL;
            while (cur(p)->kind != TK_RBRACE && cur(p)->kind != TK_EOF) {
                skip_newlines(p);
                if (count == cap) {
                    cap = cap ? cap * 2 : 4;
                    keys = xrealloc(keys, sizeof(Expr *) * (size_t)cap);
                    values = xrealloc(values, sizeof(Expr *) * (size_t)cap);
                }
                keys[count] = parse_expression(p);
                skip_newlines(p);
                expect(p, TK_FATARROW, "'=>' in hash literal");
                skip_newlines(p);
                values[count] = parse_expression(p);
                count++;
                skip_newlines(p);
                if (cur(p)->kind == TK_COMMA) {
                    advance(p);
                    skip_newlines(p);
                    continue;
                }
                break;
            }
            expect(p, TK_RBRACE, "'}' after hash literal");
            e->u.hash_lit.keys = keys;
            e->u.hash_lit.values = values;
            e->u.hash_lit.count = count;
            return e;
        }
        default:
            perr(p, "unexpected token %s '%s' in expression", token_kind_name(t->kind), t->text);
    }
}

static bool routes_dsl_method_name(const char *name) {
    static const char *const names[] = {
        "root", "get", "head", "post", "put", "patch", "delete",
        "options", "match", "any", "scope", "namespace", "resources",
        "resource", "collection", "member", NULL
    };
    for (int i = 0; names[i] != NULL; i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return false;
}

static char *routes_new_param_name(void) {
    static int counter = 0;
    counter++;
    return xasprintf("__routes_mapper_%d", counter);
}

static Expr *routes_ident_expr(const char *name, int line) {
    Expr *e = new_expr(EX_IDENT, line);
    e->u.ident.name = xstrdup(name);
    return e;
}

static void routes_append_block_param(Expr *block, const char *name) {
    int n = block->u.block_call.param_count;
    block->u.block_call.params = xrealloc(block->u.block_call.params,
                                          sizeof(char *) * (size_t)(n + 1));
    block->u.block_call.params[n] = xstrdup(name);
    block->u.block_call.param_count = n + 1;
}

static Expr *routes_string_expr(const char *text, int line) {
    Expr *e = new_expr(EX_STRING, line);
    e->u.str_lit.count = 1;
    e->u.str_lit.parts = xcalloc(1, sizeof(StrLitPart));
    e->u.str_lit.parts[0].is_expr = false;
    e->u.str_lit.parts[0].text = xstrdup(text ? text : "");
    return e;
}

static char *routes_literal_text(Expr *e) {
    if (e == NULL) return NULL;
    if (e->kind == EX_SYMBOL) return xstrdup(e->u.symbol.name);
    if (e->kind == EX_STRING && e->u.str_lit.count == 1 &&
        e->u.str_lit.parts != NULL && !e->u.str_lit.parts[0].is_expr) {
        return xstrdup(e->u.str_lit.parts[0].text ? e->u.str_lit.parts[0].text : "");
    }
    return NULL;
}

static char *routes_join_literal(Expr *e, const char *sep) {
    char *one = routes_literal_text(e);
    if (one != NULL) return one;
    if (e != NULL && e->kind == EX_ARRAY_LIT) {
        StrBuf sb;
        sb_init(&sb);
        for (int i = 0; i < e->u.array_lit.count; i++) {
            char *part = routes_join_literal(e->u.array_lit.items[i], sep);
            if (part == NULL) {
                free(sb.data);
                return NULL;
            }
            if (i > 0) sb_puts(&sb, sep);
            sb_puts(&sb, part);
            free(part);
        }
        char *out = sb_take(&sb);
        return out ? out : xstrdup("");
    }
    return NULL;
}

static bool schema_literal_call_name(const char *name) {
    static const char *const names[] = {
        "create_table", "drop_table", "rename_table", "add_column",
        "remove_column", "rename_column", "add_index", "remove_index",
        "add_reference", "remove_reference", "execute",
        "string", "text", "integer", "int", "bigint", "boolean", "float",
        "decimal", "datetime", "timestamp", "date", "time", "json", "jsonb",
        "binary", "references", "primary_key", "column", "column_raw",
        "foreign_key", "index", "generated_column", "check",
        "composite_primary_key", "change_column", "change_column_default",
        NULL
    };
    for (int i = 0; names[i] != NULL; i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return false;
}

static Expr *schema_convert_symbol_value(Expr *value, bool allow_array) {
    if (value == NULL) return value;
    if (value->kind == EX_SYMBOL) {
        return routes_string_expr(value->u.symbol.name, value->line);
    }
    if (allow_array && value->kind == EX_ARRAY_LIT) {
        char *joined = routes_join_literal(value, ",");
        if (joined != NULL) {
            Expr *out = routes_string_expr(joined, value->line);
            free(joined);
            return out;
        }
    }
    return value;
}

static bool callback_call_name(const char *name) {
    if (name == NULL) return false;
    if (strcmp(name, "allow_unauthenticated_access") == 0) return true;
    static const char *const names[] = {
        "before_action", "after_action", "around_action",
        "prepend_before_action", "append_before_action",
        "prepend_after_action", "append_after_action",
        "prepend_around_action", "append_around_action",
        "before_filter", "after_filter", "around_filter",
        "skip_before_action", "skip_after_action", "skip_around_action",
        "skip_action_callback", "skip_filter",
        NULL
    };
    for (int i = 0; names[i] != NULL; i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return false;
}

static Expr *callback_string_array(const char *text, int line) {
    Expr *arr = new_expr(EX_ARRAY_LIT, line);
    int count = 0, cap = 0;
    Expr **items = NULL;
    const char *p = text;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '\0') break;
        const char *start = p;
        while (*p != '\0' && *p != ',') p++;
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        if (count == cap) {
            cap = cap ? cap * 2 : 4;
            items = xrealloc(items, sizeof(Expr *) * (size_t)cap);
        }
        char *part = xstrndup(start, (size_t)(end - start));
        items[count++] = routes_string_expr(part, line);
        free(part);
    }
    arr->u.array_lit.items = items;
    arr->u.array_lit.count = count;
    return arr;
}

static Expr *callback_list_value(Expr *value) {
    if (value == NULL) return value;
    if (value->kind == EX_SYMBOL) {
        Expr *arr = new_expr(EX_ARRAY_LIT, value->line);
        arr->u.array_lit.count = 1;
        arr->u.array_lit.items = xcalloc(1, sizeof(Expr *));
        arr->u.array_lit.items[0] = routes_string_expr(value->u.symbol.name, value->line);
        return arr;
    }
    if (value->kind == EX_ARRAY_LIT) {
        for (int i = 0; i < value->u.array_lit.count; i++) {
            Expr *item = value->u.array_lit.items[i];
            if (item != NULL && item->kind == EX_SYMBOL) {
                value->u.array_lit.items[i] = routes_string_expr(item->u.symbol.name, item->line);
            }
        }
        return value;
    }
    if (value->kind == EX_STRING) {
        char *text = routes_literal_text(value);
        if (text != NULL) {
            Expr *arr = callback_string_array(text, value->line);
            free(text);
            return arr;
        }
    }
    return value;
}

static void callback_normalize_arg_values(Expr **args, int argc, const char *method) {
    if (args == NULL || !callback_call_name(method)) return;
    for (int i = 0; i < argc; i++) {
        Expr *arg = args[i];
        if (arg == NULL || arg->kind != EX_NAMED_ARG) continue;
        if (strcmp(arg->u.named_arg.name, "only") == 0 ||
            strcmp(arg->u.named_arg.name, "except") == 0) {
            arg->u.named_arg.value = callback_list_value(arg->u.named_arg.value);
        }
    }
}

static void schema_normalize_arg_values(Expr **args, int argc, const char *method) {
    if (args == NULL || method == NULL || !schema_literal_call_name(method)) return;
    bool allow_array = strcmp(method, "add_index") == 0 ||
                       strcmp(method, "remove_index") == 0;
    for (int i = 0; i < argc; i++) {
        Expr *arg = args[i];
        if (arg == NULL) continue;
        if (arg->kind == EX_SYMBOL || (allow_array && arg->kind == EX_ARRAY_LIT)) {
            args[i] = schema_convert_symbol_value(arg, allow_array);
        } else if (arg->kind == EX_NAMED_ARG) {
            Expr *value = arg->u.named_arg.value;
            const char *name = arg->u.named_arg.name;
            bool value_array = strcmp(name, "columns") == 0 ||
                               strcmp(name, "default") == 0;
            arg->u.named_arg.value = schema_convert_symbol_value(value, value_array);
        }
    }
}

static bool routes_string_option_name(const char *name) {
    static const char *const names[] = {
        "to", "controller", "action", "param", "path", "module", "as",
        "on", "shallow_path", "shallow_prefix", "format", NULL
    };
    for (int i = 0; names[i] != NULL; i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return false;
}

static void routes_normalize_args(Expr ***args_ptr, int *argc_ptr, const char *method) {
    Expr **args = *args_ptr;
    int argc = *argc_ptr;
    int pos_count = 0;
    while (pos_count < argc && args[pos_count]->kind != EX_NAMED_ARG) pos_count++;

    bool combine_pos = (strcmp(method, "resources") == 0 ||
                        strcmp(method, "resource") == 0 ||
                        strcmp(method, "scope") == 0) && pos_count > 1;
    if (combine_pos) {
        const char *sep = strcmp(method, "scope") == 0 ? "/" : ",";
        StrBuf sb;
        sb_init(&sb);
        bool ok = true;
        for (int i = 0; i < pos_count; i++) {
            char *part = routes_literal_text(args[i]);
            if (part == NULL) {
                ok = false;
                break;
            }
            if (i > 0) sb_puts(&sb, sep);
            sb_puts(&sb, part);
            free(part);
        }
        if (ok) {
            char *joined = sb_take(&sb);
            args[0] = routes_string_expr(joined ? joined : "", args[0]->line);
            free(joined);
            int new_argc = 1;
            for (int i = pos_count; i < argc; i++) {
                args[new_argc++] = args[i];
            }
            argc = new_argc;
            *argc_ptr = argc;
            pos_count = 1;
        } else {
            free(sb.data);
        }
    }

    for (int i = 0; i < pos_count; i++) {
        char *text = routes_literal_text(args[i]);
        if (text != NULL) {
            args[i] = routes_string_expr(text, args[i]->line);
            free(text);
        }
    }

    for (int i = 0; i < argc; i++) {
        if (args[i]->kind != EX_NAMED_ARG) continue;
        const char *name = args[i]->u.named_arg.name;
        Expr *value = args[i]->u.named_arg.value;
        if (strcmp(name, "only") == 0 || strcmp(name, "except") == 0) {
            char *text = routes_join_literal(value, ",");
            if (text != NULL) {
                args[i]->u.named_arg.value = routes_string_expr(text, value->line);
                free(text);
            }
        } else if (strcmp(name, "via") == 0) {
            char *text = routes_join_literal(value, " ");
            if (text != NULL) {
                args[i]->u.named_arg.value = routes_string_expr(text, value->line);
                free(text);
            }
        } else if (routes_string_option_name(name)) {
            char *text = routes_literal_text(value);
            if (text != NULL) {
                args[i]->u.named_arg.value = routes_string_expr(text, value->line);
                free(text);
            }
        }
    }
}

static void rewrite_routes_stmt_list(StmtList *list, const char *recv_name);
static void rewrite_routes_expr(Expr *e, const char *recv_name);

static void rewrite_routes_stmt(Stmt *s, const char *recv_name) {
    if (s == NULL) return;
    switch (s->kind) {
        case ST_EXPR:
            rewrite_routes_expr(s->u.expr_stmt.expr, recv_name);
            break;
        case ST_ASSIGN:
            rewrite_routes_expr(s->u.assign.target, recv_name);
            rewrite_routes_expr(s->u.assign.value, recv_name);
            break;
        case ST_RETURN:
            if (s->u.ret.has_value) rewrite_routes_expr(s->u.ret.value, recv_name);
            break;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                rewrite_routes_expr(s->u.if_stmt.branches[i].cond, recv_name);
                rewrite_routes_stmt_list(&s->u.if_stmt.branches[i].body, recv_name);
            }
            if (s->u.if_stmt.has_else) {
                rewrite_routes_stmt_list(&s->u.if_stmt.else_body, recv_name);
            }
            break;
        case ST_WHILE:
            rewrite_routes_expr(s->u.while_stmt.cond, recv_name);
            rewrite_routes_stmt_list(&s->u.while_stmt.body, recv_name);
            break;
        case ST_DO_WHILE:
            rewrite_routes_expr(s->u.do_while_stmt.cond, recv_name);
            rewrite_routes_stmt_list(&s->u.do_while_stmt.body, recv_name);
            break;
        case ST_LOOP:
            rewrite_routes_stmt_list(&s->u.loop_stmt.body, recv_name);
            break;
        case ST_FOR_RANGE:
            rewrite_routes_expr(s->u.for_stmt.start, recv_name);
            rewrite_routes_expr(s->u.for_stmt.end, recv_name);
            rewrite_routes_stmt_list(&s->u.for_stmt.body, recv_name);
            break;
        case ST_ITER:
            rewrite_routes_expr(s->u.iter_stmt.recv, recv_name);
            for (int i = 0; i < s->u.iter_stmt.argc; i++) {
                rewrite_routes_expr(s->u.iter_stmt.args[i], recv_name);
            }
            rewrite_routes_stmt_list(&s->u.iter_stmt.body, recv_name);
            break;
        case ST_CASE:
            rewrite_routes_expr(s->u.case_stmt.subject, recv_name);
            for (int w = 0; w < s->u.case_stmt.when_count; w++) {
                for (int p = 0; p < s->u.case_stmt.whens[w].pattern_count; p++) {
                    rewrite_routes_expr(s->u.case_stmt.whens[w].patterns[p].expr, recv_name);
                }
                rewrite_routes_stmt_list(&s->u.case_stmt.whens[w].body, recv_name);
            }
            if (s->u.case_stmt.has_else) {
                rewrite_routes_stmt_list(&s->u.case_stmt.else_body, recv_name);
            }
            break;
        case ST_TRY:
            rewrite_routes_stmt_list(&s->u.try_stmt.body, recv_name);
            rewrite_routes_stmt_list(&s->u.try_stmt.rescue_body, recv_name);
            rewrite_routes_stmt_list(&s->u.try_stmt.ensure_body, recv_name);
            break;
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            break;
    }
}

static void rewrite_routes_stmt_list(StmtList *list, const char *recv_name) {
    for (int i = 0; i < list->count; i++) {
        rewrite_routes_stmt(list->items[i], recv_name);
    }
}

static void rewrite_routes_expr(Expr *e, const char *recv_name) {
    if (e == NULL) return;
    switch (e->kind) {
        case EX_UNARY:
            rewrite_routes_expr(e->u.unary.expr, recv_name);
            break;
        case EX_BINARY:
            rewrite_routes_expr(e->u.binary.left, recv_name);
            rewrite_routes_expr(e->u.binary.right, recv_name);
            break;
        case EX_TERNARY:
            rewrite_routes_expr(e->u.ternary.cond, recv_name);
            rewrite_routes_expr(e->u.ternary.then_expr, recv_name);
            rewrite_routes_expr(e->u.ternary.else_expr, recv_name);
            break;
        case EX_TRY:
            rewrite_routes_expr(e->u.try_expr.expr, recv_name);
            break;
        case EX_NAMED_ARG:
            rewrite_routes_expr(e->u.named_arg.value, recv_name);
            break;
        case EX_CALL: {
            char *name = e->u.call.name;
            Expr **args = e->u.call.args;
            int argc = e->u.call.argc;
            for (int i = 0; i < argc; i++) rewrite_routes_expr(args[i], recv_name);
            if (routes_dsl_method_name(name)) {
                e->kind = EX_MEMBER;
                e->u.member.obj = routes_ident_expr(recv_name, e->line);
                e->u.member.name = name;
                e->u.member.args = args;
                e->u.member.argc = argc;
                e->u.member.parens = true;
                routes_normalize_args(&e->u.member.args, &e->u.member.argc, name);
            }
            break;
        }
        case EX_MEMBER:
            rewrite_routes_expr(e->u.member.obj, recv_name);
            for (int i = 0; i < e->u.member.argc; i++) {
                rewrite_routes_expr(e->u.member.args[i], recv_name);
            }
            if (routes_dsl_method_name(e->u.member.name)) {
                routes_normalize_args(&e->u.member.args, &e->u.member.argc, e->u.member.name);
            }
            break;
        case EX_BLOCK_CALL: {
            Expr *recv = e->u.block_call.recv;
            char *method = e->u.block_call.method;
            for (int i = 0; i < e->u.block_call.argc; i++) {
                rewrite_routes_expr(e->u.block_call.args[i], recv_name);
            }
            if (recv == NULL && routes_dsl_method_name(method) &&
                e->u.block_call.param_count == 0) {
                e->u.block_call.recv = routes_ident_expr(recv_name, e->line);
                char *inner = routes_new_param_name();
                routes_append_block_param(e, inner);
                rewrite_routes_stmt_list(&e->u.block_call.body, inner);
                free(inner);
            } else {
                if (recv != NULL) {
                    e->u.block_call.recv = recv;
                    rewrite_routes_expr(recv, recv_name);
                }
                rewrite_routes_stmt_list(&e->u.block_call.body, recv_name);
            }
            if (routes_dsl_method_name(method)) {
                routes_normalize_args(&e->u.block_call.args, &e->u.block_call.argc, method);
            }
            break;
        }
        case EX_YIELD:
            for (int i = 0; i < e->u.yield_expr.argc; i++) {
                rewrite_routes_expr(e->u.yield_expr.args[i], recv_name);
            }
            break;
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) {
                rewrite_routes_expr(e->u.array_lit.items[i], recv_name);
            }
            break;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                rewrite_routes_expr(e->u.hash_lit.keys[i], recv_name);
                rewrite_routes_expr(e->u.hash_lit.values[i], recv_name);
            }
            break;
        case EX_INDEX:
            rewrite_routes_expr(e->u.index_expr.obj, recv_name);
            rewrite_routes_expr(e->u.index_expr.index, recv_name);
            if (e->u.index_expr.slice_end != NULL) {
                rewrite_routes_expr(e->u.index_expr.slice_end, recv_name);
            }
            break;
        case EX_ASSIGN:
            rewrite_routes_expr(e->u.assign_expr.target, recv_name);
            rewrite_routes_expr(e->u.assign_expr.value, recv_name);
            break;
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                rewrite_routes_expr(e->u.if_expr.branches[i].cond, recv_name);
                rewrite_routes_stmt_list(&e->u.if_expr.branches[i].body, recv_name);
            }
            if (e->u.if_expr.has_else) {
                rewrite_routes_stmt_list(&e->u.if_expr.else_body, recv_name);
            }
            break;
        case EX_CASE:
            rewrite_routes_expr(e->u.case_expr.subject, recv_name);
            for (int w = 0; w < e->u.case_expr.when_count; w++) {
                for (int p = 0; p < e->u.case_expr.whens[w].pattern_count; p++) {
                    rewrite_routes_expr(e->u.case_expr.whens[w].patterns[p].expr, recv_name);
                }
                rewrite_routes_stmt_list(&e->u.case_expr.whens[w].body, recv_name);
            }
            if (e->u.case_expr.has_else) {
                rewrite_routes_stmt_list(&e->u.case_expr.else_body, recv_name);
            }
            break;
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_STRING:
        case EX_SYMBOL:
        case EX_IDENT:
        case EX_SELF:
        case EX_FIELD:
            break;
    }
}

static bool routes_draw_receiver(Expr *recv, const char *method) {
    if (recv == NULL) return false;
    if (strcmp(method, "draw_routes") == 0) return true;
    if (strcmp(method, "draw") != 0) return false;
    if (recv->kind == EX_MEMBER && recv->u.member.name != NULL &&
        strcmp(recv->u.member.name, "routes") == 0) return true;
    if (recv->kind == EX_IDENT && recv->u.ident.name != NULL) {
        const char *name = recv->u.ident.name;
        if (strcmp(name, "Mountain::Routes") == 0 ||
            strcmp(name, "Routes") == 0 ||
            strcmp(name, "routes") == 0) return true;
    }
    return false;
}

static bool schema_dsl_method_name(const char *name) {
    static const char *const names[] = {
        "create_table", "drop_table", "rename_table", "add_column",
        "remove_column", "rename_column", "add_index", "remove_index",
        "execute", NULL
    };
    for (int i = 0; names[i] != NULL; i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return false;
}

static char *schema_new_param_name(void) {
    static int counter = 0;
    counter++;
    return xasprintf("__schema_dsl_%d", counter);
}

static void rewrite_schema_expr(Expr *e, const char *dsl_name);
static void rewrite_schema_stmt_list(StmtList *list, const char *dsl_name);

static void rewrite_schema_stmt(Stmt *s, const char *dsl_name) {
    if (s == NULL) return;
    switch (s->kind) {
        case ST_EXPR:
            rewrite_schema_expr(s->u.expr_stmt.expr, dsl_name);
            break;
        case ST_ASSIGN:
            rewrite_schema_expr(s->u.assign.target, dsl_name);
            rewrite_schema_expr(s->u.assign.value, dsl_name);
            break;
        case ST_RETURN:
            if (s->u.ret.has_value) rewrite_schema_expr(s->u.ret.value, dsl_name);
            break;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                rewrite_schema_expr(s->u.if_stmt.branches[i].cond, dsl_name);
                rewrite_schema_stmt_list(&s->u.if_stmt.branches[i].body, dsl_name);
            }
            if (s->u.if_stmt.has_else) rewrite_schema_stmt_list(&s->u.if_stmt.else_body, dsl_name);
            break;
        case ST_WHILE:
            rewrite_schema_expr(s->u.while_stmt.cond, dsl_name);
            rewrite_schema_stmt_list(&s->u.while_stmt.body, dsl_name);
            break;
        case ST_DO_WHILE:
            rewrite_schema_expr(s->u.do_while_stmt.cond, dsl_name);
            rewrite_schema_stmt_list(&s->u.do_while_stmt.body, dsl_name);
            break;
        case ST_LOOP:
            rewrite_schema_stmt_list(&s->u.loop_stmt.body, dsl_name);
            break;
        case ST_FOR_RANGE:
            rewrite_schema_expr(s->u.for_stmt.start, dsl_name);
            rewrite_schema_expr(s->u.for_stmt.end, dsl_name);
            rewrite_schema_stmt_list(&s->u.for_stmt.body, dsl_name);
            break;
        case ST_ITER:
            rewrite_schema_expr(s->u.iter_stmt.recv, dsl_name);
            for (int i = 0; i < s->u.iter_stmt.argc; i++) {
                rewrite_schema_expr(s->u.iter_stmt.args[i], dsl_name);
            }
            rewrite_schema_stmt_list(&s->u.iter_stmt.body, dsl_name);
            break;
        case ST_CASE:
            rewrite_schema_expr(s->u.case_stmt.subject, dsl_name);
            for (int w = 0; w < s->u.case_stmt.when_count; w++) {
                for (int pidx = 0; pidx < s->u.case_stmt.whens[w].pattern_count; pidx++) {
                    rewrite_schema_expr(s->u.case_stmt.whens[w].patterns[pidx].expr, dsl_name);
                }
                rewrite_schema_stmt_list(&s->u.case_stmt.whens[w].body, dsl_name);
            }
            if (s->u.case_stmt.has_else) rewrite_schema_stmt_list(&s->u.case_stmt.else_body, dsl_name);
            break;
        case ST_TRY:
            rewrite_schema_stmt_list(&s->u.try_stmt.body, dsl_name);
            rewrite_schema_stmt_list(&s->u.try_stmt.rescue_body, dsl_name);
            rewrite_schema_stmt_list(&s->u.try_stmt.ensure_body, dsl_name);
            break;
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            break;
    }
}

static void rewrite_schema_stmt_list(StmtList *list, const char *dsl_name) {
    for (int i = 0; i < list->count; i++) {
        rewrite_schema_stmt(list->items[i], dsl_name);
    }
}

static void rewrite_schema_expr(Expr *e, const char *dsl_name) {
    if (e == NULL) return;
    switch (e->kind) {
        case EX_CALL: {
            char *name = e->u.call.name;
            Expr **args = e->u.call.args;
            int argc = e->u.call.argc;
            for (int i = 0; i < argc; i++) rewrite_schema_expr(args[i], dsl_name);
            if (schema_dsl_method_name(name)) {
                e->kind = EX_MEMBER;
                e->u.member.obj = routes_ident_expr(dsl_name, e->line);
                e->u.member.name = name;
                e->u.member.args = args;
                e->u.member.argc = argc;
                e->u.member.parens = true;
            }
            break;
        }
        case EX_MEMBER:
            rewrite_schema_expr(e->u.member.obj, dsl_name);
            for (int i = 0; i < e->u.member.argc; i++) {
                rewrite_schema_expr(e->u.member.args[i], dsl_name);
            }
            break;
        case EX_BLOCK_CALL: {
            if (e->u.block_call.recv == NULL && schema_dsl_method_name(e->u.block_call.method)) {
                e->u.block_call.recv = routes_ident_expr(dsl_name, e->line);
            } else if (e->u.block_call.recv != NULL) {
                rewrite_schema_expr(e->u.block_call.recv, dsl_name);
            }
            for (int i = 0; i < e->u.block_call.argc; i++) {
                rewrite_schema_expr(e->u.block_call.args[i], dsl_name);
            }
            rewrite_schema_stmt_list(&e->u.block_call.body, dsl_name);
            break;
        }
        case EX_BINARY:
            rewrite_schema_expr(e->u.binary.left, dsl_name);
            rewrite_schema_expr(e->u.binary.right, dsl_name);
            break;
        case EX_UNARY:
            rewrite_schema_expr(e->u.unary.expr, dsl_name);
            break;
        case EX_TERNARY:
            rewrite_schema_expr(e->u.ternary.cond, dsl_name);
            rewrite_schema_expr(e->u.ternary.then_expr, dsl_name);
            rewrite_schema_expr(e->u.ternary.else_expr, dsl_name);
            break;
        case EX_TRY:
            rewrite_schema_expr(e->u.try_expr.expr, dsl_name);
            break;
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) rewrite_schema_expr(e->u.array_lit.items[i], dsl_name);
            break;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                rewrite_schema_expr(e->u.hash_lit.keys[i], dsl_name);
                rewrite_schema_expr(e->u.hash_lit.values[i], dsl_name);
            }
            break;
        case EX_INDEX:
            rewrite_schema_expr(e->u.index_expr.obj, dsl_name);
            rewrite_schema_expr(e->u.index_expr.index, dsl_name);
            if (e->u.index_expr.slice_end != NULL) rewrite_schema_expr(e->u.index_expr.slice_end, dsl_name);
            break;
        case EX_YIELD:
            for (int i = 0; i < e->u.yield_expr.argc; i++) rewrite_schema_expr(e->u.yield_expr.args[i], dsl_name);
            break;
        case EX_ASSIGN:
            rewrite_schema_expr(e->u.assign_expr.target, dsl_name);
            rewrite_schema_expr(e->u.assign_expr.value, dsl_name);
            break;
        case EX_NAMED_ARG:
            rewrite_schema_expr(e->u.named_arg.value, dsl_name);
            break;
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                rewrite_schema_expr(e->u.if_expr.branches[i].cond, dsl_name);
                rewrite_schema_stmt_list(&e->u.if_expr.branches[i].body, dsl_name);
            }
            if (e->u.if_expr.has_else) rewrite_schema_stmt_list(&e->u.if_expr.else_body, dsl_name);
            break;
        case EX_CASE:
            rewrite_schema_expr(e->u.case_expr.subject, dsl_name);
            for (int w = 0; w < e->u.case_expr.when_count; w++) {
                for (int pidx = 0; pidx < e->u.case_expr.whens[w].pattern_count; pidx++) {
                    rewrite_schema_expr(e->u.case_expr.whens[w].patterns[pidx].expr, dsl_name);
                }
                rewrite_schema_stmt_list(&e->u.case_expr.whens[w].body, dsl_name);
            }
            if (e->u.case_expr.has_else) rewrite_schema_stmt_list(&e->u.case_expr.else_body, dsl_name);
            break;
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_STRING:
        case EX_SYMBOL:
        case EX_IDENT:
        case EX_SELF:
        case EX_FIELD:
            break;
    }
}

static Expr *maybe_rewrite_schema_block(Expr *b) {
    if (b == NULL || b->kind != EX_BLOCK_CALL) return b;
    if (strcmp(b->u.block_call.method, "define") != 0) return b;
    if (b->u.block_call.param_count != 0) return b;
    Expr *recv = b->u.block_call.recv;
    bool schema_recv = false;
    if (recv != NULL && recv->kind == EX_IDENT && recv->u.ident.name != NULL) {
        const char *name = recv->u.ident.name;
        if (strcmp(name, "Mountain::Schema") == 0 || strcmp(name, "Schema") == 0) {
            schema_recv = true;
        }
    }
    if (!schema_recv) return b;
    char *name = schema_new_param_name();
    routes_append_block_param(b, name);
    rewrite_schema_stmt_list(&b->u.block_call.body, name);
    free(name);
    return b;
}

static Expr *maybe_rewrite_routes_block(Expr *b) {
    if (b == NULL || b->kind != EX_BLOCK_CALL) return b;
    if (!routes_draw_receiver(b->u.block_call.recv, b->u.block_call.method)) return b;
    if (b->u.block_call.param_count != 0) return b;
    char *name = routes_new_param_name();
    routes_append_block_param(b, name);
    rewrite_routes_stmt_list(&b->u.block_call.body, name);
    free(name);
    return b;
}

static Expr *attach_block(Parser *p, Expr *e) {
    if (p->no_do_block || !is_kw(p, "do", 0)) return e;
    Expr *b = new_expr(EX_BLOCK_CALL, e->line);
    if (e->kind == EX_MEMBER) {
        if (is_iter_method_name(e->u.member.name)) return e;
        b->u.block_call.recv = e->u.member.obj;
        b->u.block_call.method = e->u.member.name;
        b->u.block_call.args = e->u.member.args;
        b->u.block_call.argc = e->u.member.argc;
    } else if (e->kind == EX_CALL) {
        b->u.block_call.recv = NULL;
        b->u.block_call.method = e->u.call.name;
        b->u.block_call.args = e->u.call.args;
        b->u.block_call.argc = e->u.call.argc;
    } else if (e->kind == EX_IDENT) {
        b->u.block_call.recv = NULL;
        b->u.block_call.method = e->u.ident.name;
        b->u.block_call.args = NULL;
        b->u.block_call.argc = 0;
    } else {
        return e;
    }
    parse_do_block_tail(p, &b->u.block_call.params, &b->u.block_call.param_count,
                        &b->u.block_call.body);
    schema_normalize_arg_values(b->u.block_call.args, b->u.block_call.argc,
                                b->u.block_call.method);
    callback_normalize_arg_values(b->u.block_call.args, b->u.block_call.argc,
                                  b->u.block_call.method);
    b = maybe_rewrite_routes_block(b);
    b = maybe_rewrite_schema_block(b);
    return b;
}

static Expr *parse_postfix(Parser *p) {
    Expr *e = parse_primary(p);
    for (;;) {
        if (cur(p)->kind == TK_COLONCOLON) {
            advance(p);
            Token *name = expect(p, TK_IDENT, "name after '::'");
            if (e->kind != EX_IDENT) perr(p, "'::' namespace access requires an identifier");
            char *qualified = xasprintf("%s::%s", e->u.ident.name, name->text);
            if (cur(p)->kind == TK_LPAREN ||
                (cur(p)->line == name->line && can_start_bare_arg(p))) {
                Expr *call = new_expr(EX_CALL, e->line);
                call->u.call.name = qualified;
                if (cur(p)->kind == TK_LPAREN) {
                    parse_args_into(p, &call->u.call.args, &call->u.call.argc);
                } else {
                    parse_bare_args_into(p, &call->u.call.args, &call->u.call.argc);
                }
                schema_normalize_arg_values(call->u.call.args, call->u.call.argc, qualified);
                callback_normalize_arg_values(call->u.call.args, call->u.call.argc, qualified);
                e = call;
                continue;
            }
            e->u.ident.name = qualified;
            continue;
        }
        if (cur(p)->kind == TK_LBRACKET) {
            int line = cur(p)->line;
            advance(p);
            skip_newlines(p);
            Expr *first = parse_expression(p);
            skip_newlines(p);
            Expr *idx = new_expr(EX_INDEX, line);
            idx->u.index_expr.obj = e;
            idx->u.index_expr.index = first;
            if (cur(p)->kind == TK_RANGE_INCL || cur(p)->kind == TK_RANGE_EXCL) {
                idx->u.index_expr.inclusive = cur(p)->kind == TK_RANGE_INCL;
                advance(p);
                skip_newlines(p);
                idx->u.index_expr.slice_end = parse_expression(p);
                idx->u.index_expr.is_slice = true;
                skip_newlines(p);
            }
            expect(p, TK_RBRACKET, "']' after index");
            e = idx;
            continue;
        }
        if (cur(p)->kind != TK_DOT) break;
        int line = cur(p)->line;
        advance(p);
        Token *name = expect(p, TK_IDENT, "member name after '.'");
        Expr *m = new_expr(EX_MEMBER, line);
        m->u.member.obj = e;
        m->u.member.name = name->text;
        if (cur(p)->kind == TK_LPAREN) {
            parse_args_into(p, &m->u.member.args, &m->u.member.argc);
            m->u.member.parens = true;
        } else if (cur(p)->line == name->line && can_start_bare_arg(p)) {
            parse_bare_args_into(p, &m->u.member.args, &m->u.member.argc);
            m->u.member.parens = true;
        } else {
            m->u.member.args = NULL;
            m->u.member.argc = 0;
            m->u.member.parens = false;
        }
        schema_normalize_arg_values(m->u.member.args, m->u.member.argc, name->text);
        callback_normalize_arg_values(m->u.member.args, m->u.member.argc, name->text);
        e = m;
    }
    return attach_block(p, e);
}

static Expr *parse_unary(Parser *p) {
    if (cur(p)->kind == TK_MINUS || cur(p)->kind == TK_BANG || cur(p)->kind == TK_TILDE ||
        cur(p)->kind == TK_PLUS) {
        Token *t = advance(p);
        Expr *e = new_expr(EX_UNARY, t->line);
        e->u.unary.op = xstrdup(t->kind == TK_MINUS ? "-" : t->kind == TK_TILDE ? "~" : t->kind == TK_PLUS ? "+" : "!");
        e->u.unary.expr = parse_unary(p);
        return e;
    }
    return parse_postfix(p);
}

static bool is_iter_method_name(const char *name) {
    return strcmp(name, "times") == 0 || strcmp(name, "upto") == 0 ||
           strcmp(name, "downto") == 0 || strcmp(name, "step") == 0 ||
           strcmp(name, "each") == 0;
}

static void parse_do_block_tail(Parser *p, char ***out_params, int *out_count, StmtList *out_body) {
    expect_kw(p, "do");
    char **params = NULL;
    int param_count = 0;
    int param_cap = 0;
    if (cur(p)->kind == TK_PIPE) {
        advance(p);
        for (;;) {
            char *name = expect(p, TK_IDENT, "block parameter")->text;
            if (param_count == param_cap) {
                param_cap = param_cap ? param_cap * 2 : 2;
                params = xrealloc(params, sizeof(char *) * (size_t)param_cap);
            }
            params[param_count++] = name;
            if (cur(p)->kind == TK_COMMA) {
                advance(p);
                continue;
            }
            break;
        }
        expect(p, TK_PIPE, "'|' after block parameters");
    }
    skip_newlines(p);
    const char *stops[] = {"end"};
    *out_body = parse_block(p, stops, 1);
    expect_kw(p, "end");
    *out_params = params;
    *out_count = param_count;
}

static int precedence(TokenKind k) {
    switch (k) {
        case TK_OROR: return 1;
        case TK_ANDAND: return 2;
        case TK_EQEQ:
        case TK_EQEQEQ:
        case TK_NE:
        case TK_LT:
        case TK_LE:
        case TK_GT:
        case TK_GE:
        case TK_SPACESHIP: return 3;
        case TK_PIPE:
        case TK_CARET: return 4;
        case TK_AMP: return 5;
        case TK_LSHIFT:
        case TK_RSHIFT: return 6;
        case TK_PLUS:
        case TK_MINUS: return 7;
        case TK_STAR:
        case TK_SLASH:
        case TK_PERCENT: return 8;
        case TK_STARSTAR: return 9;
        default: return 0;
    }
}

static const char *binop_text(TokenKind k) {
    switch (k) {
        case TK_OROR: return "||";
        case TK_ANDAND: return "&&";
        case TK_EQEQ: return "==";
        case TK_EQEQEQ: return "===";
        case TK_SPACESHIP: return "<=>";
        case TK_NE: return "!=";
        case TK_LT: return "<";
        case TK_LE: return "<=";
        case TK_GT: return ">";
        case TK_GE: return ">=";
        case TK_PLUS: return "+";
        case TK_MINUS: return "-";
        case TK_STAR: return "*";
        case TK_STARSTAR: return "**";
        case TK_SLASH: return "/";
        case TK_PERCENT: return "%";
        case TK_AMP: return "&";
        case TK_CARET: return "^";
        case TK_LSHIFT: return "<<";
        case TK_RSHIFT: return ">>";
        case TK_PIPE: return "|";
        default: return "";
    }
}

static Expr *parse_binary(Parser *p, int min_prec) {
    Expr *left = parse_unary(p);
    for (;;) {
        int prec = precedence(cur(p)->kind);
        if (prec == 0 || prec < min_prec) break;
        Token *op = advance(p);
        int next_min = (op->kind == TK_STARSTAR) ? prec : prec + 1;
        Expr *right = parse_binary(p, next_min);
        Expr *e = new_expr(EX_BINARY, op->line);
        e->u.binary.op = xstrdup(binop_text(op->kind));
        e->u.binary.left = left;
        e->u.binary.right = right;
        left = e;
    }
    return left;
}

static Expr *parse_expression(Parser *p) {
    Expr *cond = parse_binary(p, 0);
    if (cur(p)->kind == TK_QUESTION) {
        int line = cur(p)->line;
        advance(p);
        bool saved_no_bare_symbol = p->no_bare_symbol;
        p->no_bare_symbol = true;
        Expr *then_e = parse_expression(p);
        p->no_bare_symbol = saved_no_bare_symbol;
        expect(p, TK_COLON, "':' in conditional expression");
        Expr *else_e = parse_expression(p);
        Expr *e = new_expr(EX_TERNARY, line);
        e->u.ternary.cond = cond;
        e->u.ternary.then_expr = then_e;
        e->u.ternary.else_expr = else_e;
        return e;
    }
    return cond;
}

static StmtList parse_block(Parser *p, const char **stops, int stop_count) {
    StmtList list;
    memset(&list, 0, sizeof(list));
    skip_newlines(p);
    while (!at_eof(p)) {
        bool stop = false;
        if (cur(p)->kind == TK_IDENT) {
            for (int i = 0; i < stop_count; i++) {
                if (strcmp(cur(p)->text, stops[i]) == 0) {
                    stop = true;
                    break;
                }
            }
        }
        if (stop) break;
        stmt_list_push(&list, parse_stmt(p));
        skip_newlines(p);
    }
    return list;
}

static void if_add_branch(IfBranch **branches, int *count, int *cap, IfBranch b) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 2;
        *branches = xrealloc(*branches, sizeof(IfBranch) * (size_t)*cap);
    }
    (*branches)[(*count)++] = b;
}

static void parse_if_parts(Parser *p, bool is_unless, IfBranch **out_branches,
                           int *out_count, int *out_cap, StmtList *out_else, bool *out_has_else) {
    int cap = 0;
    IfBranch *branches = NULL;
    int count = 0;
    const char *stops[] = {"elsif", "else", "end"};

    advance(p); /* if / unless */
    if (is_unless) {
        Expr *cond = parse_expression(p);
        skip_newlines(p);
        StmtList body = parse_block(p, stops, 3);
        IfBranch b;
        b.cond = make_not(cond);
        b.body = body;
        if_add_branch(&branches, &count, &cap, b);
        if (is_kw(p, "elsif", 0)) perr(p, "'unless' does not support 'elsif'");
    } else {
        for (;;) {
            Expr *cond = parse_expression(p);
            skip_newlines(p);
            StmtList body = parse_block(p, stops, 3);
            IfBranch b;
            b.cond = cond;
            b.body = body;
            if_add_branch(&branches, &count, &cap, b);
            if (accept_kw(p, "elsif")) continue;
            break;
        }
    }

    if (accept_kw(p, "else")) {
        const char *send[] = {"end"};
        skip_newlines(p);
        *out_else = parse_block(p, send, 1);
        *out_has_else = true;
    } else {
        memset(out_else, 0, sizeof(*out_else));
        *out_has_else = false;
    }
    expect_kw(p, "end");
    *out_branches = branches;
    *out_count = count;
    *out_cap = cap;
}

static Stmt *parse_if_stmt(Parser *p, bool is_unless) {
    int line = cur(p)->line;
    IfBranch *branches = NULL;
    int count = 0, cap = 0;
    StmtList else_body;
    bool has_else = false;
    parse_if_parts(p, is_unless, &branches, &count, &cap, &else_body, &has_else);
    Stmt *s = new_stmt(ST_IF, line);
    s->u.if_stmt.branches = branches;
    s->u.if_stmt.branch_count = count;
    s->u.if_stmt.branch_cap = cap;
    s->u.if_stmt.else_body = else_body;
    s->u.if_stmt.has_else = has_else;
    return s;
}

static Expr *parse_if_expr(Parser *p, bool is_unless) {
    int line = cur(p)->line;
    IfBranch *branches = NULL;
    int count = 0, cap = 0;
    StmtList else_body;
    bool has_else = false;
    parse_if_parts(p, is_unless, &branches, &count, &cap, &else_body, &has_else);
    Expr *e = new_expr(EX_IF, line);
    e->u.if_expr.branches = branches;
    e->u.if_expr.branch_count = count;
    e->u.if_expr.branch_cap = cap;
    e->u.if_expr.else_body = else_body;
    e->u.if_expr.has_else = has_else;
    return e;
}

static Stmt *parse_while(Parser *p) {
    int line = cur(p)->line;
    expect_kw(p, "while");
    bool saved = p->no_do_block;
    p->no_do_block = true;
    Expr *cond = parse_expression(p);
    p->no_do_block = saved;
    accept_kw(p, "do");
    skip_newlines(p);
    const char *stops[] = {"end"};
    StmtList body = parse_block(p, stops, 1);
    expect_kw(p, "end");
    Stmt *s = new_stmt(ST_WHILE, line);
    s->u.while_stmt.cond = cond;
    s->u.while_stmt.body = body;
    s->u.while_stmt.is_until = false;
    return s;
}

static Stmt *parse_until(Parser *p) {
    int line = cur(p)->line;
    expect_kw(p, "until");
    bool saved = p->no_do_block;
    p->no_do_block = true;
    Expr *cond = parse_expression(p);
    p->no_do_block = saved;
    accept_kw(p, "do");
    skip_newlines(p);
    const char *stops[] = {"end"};
    StmtList body = parse_block(p, stops, 1);
    expect_kw(p, "end");
    Stmt *s = new_stmt(ST_WHILE, line);
    s->u.while_stmt.cond = cond;
    s->u.while_stmt.body = body;
    s->u.while_stmt.is_until = true;
    return s;
}

static Stmt *parse_loop(Parser *p) {
    int line = cur(p)->line;
    expect_kw(p, "loop");
    accept_kw(p, "do");
    skip_newlines(p);
    const char *stops[] = {"end"};
    StmtList body = parse_block(p, stops, 1);
    expect_kw(p, "end");
    Stmt *s = new_stmt(ST_LOOP, line);
    s->u.loop_stmt.body = body;
    return s;
}

static Stmt *parse_for(Parser *p) {
    int line = cur(p)->line;
    expect_kw(p, "for");
    char *var = expect(p, TK_IDENT, "loop variable")->text;
    expect_kw(p, "in");
    bool paren = cur(p)->kind == TK_LPAREN;
    if (paren) advance(p);
    bool saved = p->no_do_block;
    p->no_do_block = true;
    Expr *start = parse_expression(p);
    bool inclusive;
    if (cur(p)->kind == TK_RANGE_INCL || cur(p)->kind == TK_RANGE_EXCL) {
        inclusive = cur(p)->kind == TK_RANGE_INCL;
        advance(p);
    } else {
        perr(p, "expected '..' or '...' in for range");
    }
    Expr *end = parse_expression(p);
    if (paren) expect(p, TK_RPAREN, "')' after for range");
    p->no_do_block = saved;
    accept_kw(p, "do");
    skip_newlines(p);
    const char *stops[] = {"end"};
    StmtList body = parse_block(p, stops, 1);
    expect_kw(p, "end");
    Stmt *s = new_stmt(ST_FOR_RANGE, line);
    s->u.for_stmt.var = var;
    s->u.for_stmt.start = start;
    s->u.for_stmt.end = end;
    s->u.for_stmt.inclusive = inclusive;
    s->u.for_stmt.body = body;
    return s;
}

static void case_add_pattern(CaseWhen *cw, Expr *e) {
    if (cw->pattern_count == cw->pattern_cap) {
        cw->pattern_cap = cw->pattern_cap ? cw->pattern_cap * 2 : 2;
        cw->patterns = xrealloc(cw->patterns, sizeof(CasePattern) * (size_t)cw->pattern_cap);
    }
    cw->patterns[cw->pattern_count++].expr = e;
}

static void parse_case_parts(Parser *p, Expr **out_subject, CaseWhen **out_whens,
                             int *out_count, int *out_cap, StmtList *out_else, bool *out_has_else) {
    expect_kw(p, "case");
    Expr *subject = NULL;
    if (!(cur(p)->kind == TK_NEWLINE || is_kw(p, "when", 0) || is_kw(p, "else", 0) ||
          is_kw(p, "end", 0))) {
        subject = parse_expression(p);
    }
    skip_newlines(p);

    CaseWhen *whens = NULL;
    int count = 0, cap = 0;
    const char *stops[] = {"when", "else", "end"};
    while (accept_kw(p, "when")) {
        CaseWhen cw;
        memset(&cw, 0, sizeof(cw));
        for (;;) {
            Expr *pat = parse_expression(p);
            case_add_pattern(&cw, pat);
            if (cur(p)->kind == TK_COMMA) {
                advance(p);
                continue;
            }
            break;
        }
        skip_newlines(p);
        cw.body = parse_block(p, stops, 3);
        if (count == cap) {
            cap = cap ? cap * 2 : 2;
            whens = xrealloc(whens, sizeof(CaseWhen) * (size_t)cap);
        }
        whens[count++] = cw;
    }
    if (accept_kw(p, "else")) {
        const char *send[] = {"end"};
        skip_newlines(p);
        *out_else = parse_block(p, send, 1);
        *out_has_else = true;
    } else {
        memset(out_else, 0, sizeof(*out_else));
        *out_has_else = false;
    }
    expect_kw(p, "end");
    *out_subject = subject;
    *out_whens = whens;
    *out_count = count;
    *out_cap = cap;
}

static Stmt *parse_case(Parser *p) {
    int line = cur(p)->line;
    Expr *subject = NULL;
    CaseWhen *whens = NULL;
    int count = 0, cap = 0;
    StmtList else_body;
    bool has_else = false;
    parse_case_parts(p, &subject, &whens, &count, &cap, &else_body, &has_else);
    Stmt *s = new_stmt(ST_CASE, line);
    s->u.case_stmt.subject = subject;
    s->u.case_stmt.whens = whens;
    s->u.case_stmt.when_count = count;
    s->u.case_stmt.when_cap = cap;
    s->u.case_stmt.else_body = else_body;
    s->u.case_stmt.has_else = has_else;
    return s;
}

static Expr *parse_case_expr(Parser *p) {
    int line = cur(p)->line;
    Expr *subject = NULL;
    CaseWhen *whens = NULL;
    int count = 0, cap = 0;
    StmtList else_body;
    bool has_else = false;
    parse_case_parts(p, &subject, &whens, &count, &cap, &else_body, &has_else);
    Expr *e = new_expr(EX_CASE, line);
    e->u.case_expr.subject = subject;
    e->u.case_expr.whens = whens;
    e->u.case_expr.when_count = count;
    e->u.case_expr.when_cap = cap;
    e->u.case_expr.else_body = else_body;
    e->u.case_expr.has_else = has_else;
    return e;
}

static Stmt *parse_begin_loop(Parser *p) {
    int line = cur(p)->line;
    expect_kw(p, "begin");
    skip_newlines(p);
    const char *stops[] = {"rescue", "ensure", "end"};
    StmtList body = parse_block(p, stops, 3);
    bool has_rescue = false;
    bool has_ensure = false;
    char *rescue_var = NULL;
    StmtList rescue_body;
    memset(&rescue_body, 0, sizeof(rescue_body));
    StmtList ensure_body;
    memset(&ensure_body, 0, sizeof(ensure_body));
    if (accept_kw(p, "rescue")) {
        has_rescue = true;
        skip_newlines(p);
        if (cur(p)->kind == TK_FATARROW) {
            advance(p);
            rescue_var = expect(p, TK_IDENT, "rescue variable")->text;
            skip_newlines(p);
        }
        const char *rstops[] = {"ensure", "end"};
        rescue_body = parse_block(p, rstops, 2);
    }
    if (accept_kw(p, "ensure")) {
        has_ensure = true;
        skip_newlines(p);
        const char *estops[] = {"end"};
        ensure_body = parse_block(p, estops, 1);
    }
    expect_kw(p, "end");
    if (has_rescue || has_ensure) {
        Stmt *s = new_stmt(ST_TRY, line);
        s->u.try_stmt.body = body;
        s->u.try_stmt.rescue_body = rescue_body;
        s->u.try_stmt.rescue_var = rescue_var;
        s->u.try_stmt.has_rescue = has_rescue;
        s->u.try_stmt.ensure_body = ensure_body;
        s->u.try_stmt.has_ensure = has_ensure;
        return s;
    }
    bool is_until;
    if (accept_kw(p, "while")) {
        is_until = false;
    } else if (accept_kw(p, "until")) {
        is_until = true;
    } else {
        perr(p, "expected 'while' or 'until' after 'begin ... end'");
    }
    Expr *cond = parse_expression(p);
    Stmt *s = new_stmt(ST_DO_WHILE, line);
    s->u.do_while_stmt.cond = cond;
    s->u.do_while_stmt.body = body;
    s->u.do_while_stmt.is_until = is_until;
    return s;
}

static bool looks_like_typed_local(Parser *p) {
    if (cur(p)->kind != TK_IDENT || peek(p, 1)->kind != TK_COLON) return false;
    int depth = 0;
    for (int i = p->pos + 2; i < p->count; i++) {
        TokenKind k = p->tokens[i].kind;
        if (k == TK_LPAREN || k == TK_LBRACKET || k == TK_LBRACE) {
            depth++;
        } else if (k == TK_RPAREN || k == TK_RBRACKET || k == TK_RBRACE) {
            if (depth > 0) depth--;
        } else if (depth == 0) {
            if (k == TK_NEWLINE || k == TK_EOF || k == TK_COMMA) return false;
            if (k == TK_EQUALS) return true;
        }
    }
    return false;
}

static Expr *parse_assignment_expr(Parser *p) {
    Expr *lhs = parse_expression(p);
    const char *op = NULL;
    switch (cur(p)->kind) {
        case TK_EQUALS: op = "="; break;
        case TK_PLUSEQ: op = "+="; break;
        case TK_MINUSEQ: op = "-="; break;
        case TK_STAREQ: op = "*="; break;
        case TK_SLASHEQ: op = "/="; break;
        case TK_PERCENTEQ: op = "%="; break;
        case TK_STARSTAREQ: op = "**="; break;
        case TK_AMPEQ: op = "&="; break;
        case TK_PIPEEQ: op = "|="; break;
        case TK_CARETEQ: op = "^="; break;
        case TK_LSHIFTEQ: op = "<<="; break;
        case TK_RSHIFTEQ: op = ">>="; break;
        case TK_OROR_ASSIGN: op = "||="; break;
        case TK_ANDAND_ASSIGN: op = "&&="; break;
        default: break;
    }
    if (op == NULL) return lhs;
    int line = cur(p)->line;
    advance(p);
    if (lhs->kind != EX_IDENT && lhs->kind != EX_FIELD && lhs->kind != EX_MEMBER &&
        lhs->kind != EX_INDEX) {
        perr(p, "invalid assignment target");
    }
    Expr *rhs = parse_assignment_expr(p);
    Expr *e = new_expr(EX_ASSIGN, line);
    e->u.assign_expr.target = lhs;
    e->u.assign_expr.op = xstrdup(op);
    e->u.assign_expr.value = rhs;
    return e;
}

static Stmt *parse_assign_or_expr(Parser *p) {
    int line = cur(p)->line;
    if (looks_like_typed_local(p)) {
        char *name = advance(p)->text;
        advance(p); /* : */
        char *type_name = expect_type_name(p);
        expect(p, TK_EQUALS, "'=' in typed local declaration");
        Expr *value = parse_assignment_expr(p);
        Expr *target = new_expr(EX_IDENT, line);
        target->u.ident.name = name;
        Stmt *s = new_stmt(ST_ASSIGN, line);
        s->u.assign.target = target;
        s->u.assign.op = xstrdup("=");
        s->u.assign.value = value;
        s->u.assign.decl_type = type_name;
        return s;
    }
    Expr *lhs = parse_expression(p);
    if (is_kw(p, "do", 0)) {
        if (lhs->kind != EX_MEMBER || !is_iter_method_name(lhs->u.member.name)) {
            perr(p, "unsupported 'do' block");
        }
        char **params = NULL;
        int param_count = 0;
        StmtList body;
        parse_do_block_tail(p, &params, &param_count, &body);
        if (param_count > 2) perr(p, "iteration block accepts at most two parameters");
        Stmt *s = new_stmt(ST_ITER, line);
        s->u.iter_stmt.recv = lhs->u.member.obj;
        s->u.iter_stmt.method = lhs->u.member.name;
        s->u.iter_stmt.args = lhs->u.member.args;
        s->u.iter_stmt.argc = lhs->u.member.argc;
        s->u.iter_stmt.var = param_count >= 1 ? params[0] : NULL;
        s->u.iter_stmt.var2 = param_count == 2 ? params[1] : NULL;
        s->u.iter_stmt.body = body;
        free(params);
        return s;
    }
    const char *op = NULL;
    switch (cur(p)->kind) {
        case TK_EQUALS: op = "="; break;
        case TK_PLUSEQ: op = "+="; break;
        case TK_MINUSEQ: op = "-="; break;
        case TK_STAREQ: op = "*="; break;
        case TK_SLASHEQ: op = "/="; break;
        case TK_PERCENTEQ: op = "%="; break;
        case TK_STARSTAREQ: op = "**="; break;
        case TK_AMPEQ: op = "&="; break;
        case TK_PIPEEQ: op = "|="; break;
        case TK_CARETEQ: op = "^="; break;
        case TK_LSHIFTEQ: op = "<<="; break;
        case TK_RSHIFTEQ: op = ">>="; break;
        case TK_OROR_ASSIGN: op = "||="; break;
        case TK_ANDAND_ASSIGN: op = "&&="; break;
        default: break;
    }
    if (op != NULL) {
        advance(p);
        Expr *rhs = parse_assignment_expr(p);
        if (lhs->kind != EX_IDENT && lhs->kind != EX_FIELD && lhs->kind != EX_MEMBER &&
            lhs->kind != EX_INDEX) {
            perr(p, "invalid assignment target");
        }
        Stmt *s = new_stmt(ST_ASSIGN, line);
        s->u.assign.target = lhs;
        s->u.assign.op = xstrdup(op);
        s->u.assign.value = rhs;
        s->u.assign.decl_type = NULL;
        return s;
    }
    Stmt *s = new_stmt(ST_EXPR, line);
    s->u.expr_stmt.expr = lhs;
    return s;
}

static Stmt *parse_stmt_atom(Parser *p) {
    int line = cur(p)->line;
    if (is_kw(p, "if", 0)) return parse_if_stmt(p, false);
    if (is_kw(p, "unless", 0)) return parse_if_stmt(p, true);
    if (is_kw(p, "while", 0)) return parse_while(p);
    if (is_kw(p, "until", 0)) return parse_until(p);
    if (is_kw(p, "loop", 0)) return parse_loop(p);
    if (is_kw(p, "for", 0)) return parse_for(p);
    if (is_kw(p, "begin", 0)) return parse_begin_loop(p);
    if (is_kw(p, "case", 0)) return parse_case(p);
    if (is_kw(p, "return", 0)) {
        advance(p);
        Stmt *s = new_stmt(ST_RETURN, line);
        Token *n = cur(p);
        bool has = !(n->kind == TK_NEWLINE || n->kind == TK_EOF);
        if (n->kind == TK_IDENT &&
            (strcmp(n->text, "end") == 0 || strcmp(n->text, "else") == 0 ||
             strcmp(n->text, "elsif") == 0 || strcmp(n->text, "when") == 0 ||
             strcmp(n->text, "if") == 0 || strcmp(n->text, "unless") == 0 ||
             strcmp(n->text, "while") == 0 || strcmp(n->text, "until") == 0)) {
            has = false;
        }
        if (has) {
            s->u.ret.value = parse_expression(p);
            s->u.ret.has_value = true;
        } else {
            s->u.ret.has_value = false;
        }
        return s;
    }
    if (is_kw(p, "break", 0)) {
        advance(p);
        return new_stmt(ST_BREAK, line);
    }
    if (is_kw(p, "continue", 0) || is_kw(p, "next", 0)) {
        advance(p);
        return new_stmt(ST_CONTINUE, line);
    }
    if (is_kw(p, "redo", 0)) {
        advance(p);
        return new_stmt(ST_REDO, line);
    }
    if (is_kw(p, "puts", 0) && peek(p, 1)->kind != TK_LPAREN &&
        peek(p, 1)->kind != TK_NEWLINE && peek(p, 1)->kind != TK_EOF) {
        advance(p);
        Expr *arg = parse_expression(p);
        Expr *call = new_expr(EX_CALL, line);
        call->u.call.name = xstrdup("puts");
        call->u.call.args = xcalloc(1, sizeof(Expr *));
        call->u.call.args[0] = arg;
        call->u.call.argc = 1;
        Stmt *s = new_stmt(ST_EXPR, line);
        s->u.expr_stmt.expr = call;
        return s;
    }
    return parse_assign_or_expr(p);
}

static Stmt *parse_stmt(Parser *p) {
    Stmt *s = parse_stmt_atom(p);
    while (is_kw(p, "if", 0) || is_kw(p, "unless", 0) ||
           is_kw(p, "while", 0) || is_kw(p, "until", 0)) {
        int line = cur(p)->line;
        bool is_loop = is_kw(p, "while", 0) || is_kw(p, "until", 0);
        bool negate = is_kw(p, "unless", 0) || is_kw(p, "until", 0);
        advance(p);
        Expr *cond = parse_expression(p);
        if (negate) cond = make_not(cond);
        if (is_loop) {
            Stmt *w = new_stmt(ST_WHILE, line);
            w->u.while_stmt.cond = cond;
            w->u.while_stmt.is_until = false;
            stmt_list_push(&w->u.while_stmt.body, s);
            s = w;
        } else {
            Stmt *w = new_stmt(ST_IF, line);
            w->u.if_stmt.branch_cap = 1;
            w->u.if_stmt.branches = xcalloc(1, sizeof(IfBranch));
            w->u.if_stmt.branches[0].cond = cond;
            stmt_list_push(&w->u.if_stmt.branches[0].body, s);
            w->u.if_stmt.branch_count = 1;
            w->u.if_stmt.has_else = false;
            s = w;
        }
    }
    return s;
}

static DefDecl *parse_def(Parser *p, bool inside_module) {
    int line = cur(p)->line;
    int visibility = -1;
    bool is_abstract = false;
    for (;;) {
        if (is_kw(p, "private", 0)) { visibility = 1; advance(p); continue; }
        if (is_kw(p, "protected", 0)) { visibility = 2; advance(p); continue; }
        if (is_kw(p, "public", 0)) { visibility = 0; advance(p); continue; }
        if (is_kw(p, "abstract", 0)) { is_abstract = true; advance(p); continue; }
        break;
    }
    if (is_abstract && !inside_module) {
        perr(p, "'abstract def' is only allowed inside a module");
    }
    expect_kw(p, "def");
    bool is_type_method = false;
    char *name = NULL;
    if (inside_module && is_kw(p, "self", 0) && peek(p, 1)->kind == TK_DOT) {
        advance(p);
        advance(p);
        is_type_method = true;
        name = expect(p, TK_IDENT, "method name")->text;
    } else {
        name = expect(p, TK_IDENT, "function name")->text;
    }
    DefDecl *d = xcalloc(1, sizeof(DefDecl));
    d->name = name;
    d->is_type_method = is_type_method;
    d->is_abstract = is_abstract;
    d->visibility = visibility;
    d->line = line;

    int pcap = 0;
    if (cur(p)->kind == TK_LPAREN) {
        advance(p);
        skip_newlines(p);
        if (cur(p)->kind != TK_RPAREN) {
            bool keyword_only = false;
            for (;;) {
                skip_newlines(p);
                if (cur(p)->kind == TK_STAR) {
                    advance(p);
                    keyword_only = true;
                    skip_newlines(p);
                    if (cur(p)->kind == TK_COMMA) {
                        advance(p);
                        continue;
                    }
                    if (cur(p)->kind == TK_RPAREN) break;
                }
                bool ivar = false;
                int ivar_line = cur(p)->line;
                int ivar_col = cur(p)->col;
                if (cur(p)->kind == TK_AT) {
                    ivar = true;
                    advance(p);
                }
                char *pname = expect(p, TK_IDENT, "parameter name")->text;
                if (ivar && (!inside_module || is_type_method)) {
                    fatal_at_line(ivar_line, ivar_col > 0 ? ivar_col : 1, 1,
                                  "'@%s' parameter is only allowed in instance methods", pname);
                }
                expect(p, TK_COLON, "':' and type after parameter name");
                char *ptype = expect_type_name(p);
                Expr *pdefault = NULL;
                if (cur(p)->kind == TK_EQUALS) {
                    advance(p);
                    skip_newlines(p);
                    pdefault = parse_expression(p);
                }
                if (d->param_count == pcap) {
                    pcap = pcap ? pcap * 2 : 4;
                    d->params = xrealloc(d->params, sizeof(Param) * (size_t)pcap);
                }
                Param param = { pname, ptype, ivar, pdefault != NULL, keyword_only, pdefault };
                d->params[d->param_count++] = param;
                skip_newlines(p);
                if (cur(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                break;
            }
        }
        expect(p, TK_RPAREN, "')' after parameters");
    }

    if (cur(p)->kind == TK_COLON) {
        advance(p);
        d->return_type = expect_type_name(p);
    } else {
        d->return_type = NULL;
    }

    if (accept_kw(p, "forall")) {
        int cap = 0;
        for (;;) {
            char *tv = expect(p, TK_IDENT, "type variable")->text;
            if (d->forall_count == cap) {
                cap = cap ? cap * 2 : 2;
                d->forall = xrealloc(d->forall, sizeof(char *) * (size_t)cap);
            }
            d->forall[d->forall_count++] = tv;
            if (cur(p)->kind == TK_COMMA) {
                advance(p);
                continue;
            }
            break;
        }
        if (accept_kw(p, "where")) {
            int ccap = 0;
            for (;;) {
                char *tv = expect(p, TK_IDENT, "type variable in where")->text;
                expect_kw(p, "includes");
                char *mixin = expect_qualified_name(p, "module name in constraint");
                if (d->constraint_count == ccap) {
                    ccap = ccap ? ccap * 2 : 2;
                    d->constraints = xrealloc(d->constraints, sizeof(Constraint) * (size_t)ccap);
                }
                d->constraints[d->constraint_count++] = (Constraint){ tv, mixin };
                if (cur(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                break;
            }
        }
    }

    if (is_abstract) {
        if (is_type_method) {
            perr(p, "abstract type methods are not supported");
        }
        if (cur(p)->kind != TK_NEWLINE && cur(p)->kind != TK_EOF) {
            perr(p, "abstract method declaration cannot have a body");
        }
        return d;
    }
    skip_newlines(p);
    const char *stops[] = {"end"};
    d->body = parse_block(p, stops, 1);
    expect_kw(p, "end");
    return d;
}

static bool is_controller_callback_name(const char *name) {
    static const char *const names[] = {
        "before_action", "after_action", "prepend_before_action", "append_before_action",
        "before_filter", "after_filter", "prepend_after_action", "append_after_action", NULL
    };
    for (int i = 0; names[i] != NULL; i++) if (strcmp(name, names[i]) == 0) return true;
    return false;
}

static bool is_model_callback_name(const char *name) {
    static const char *const names[] = {
        "before_validation", "after_validation", "before_save", "after_save",
        "before_create", "after_create", "before_update", "after_update",
        "before_destroy", "after_destroy", "after_commit", "after_rollback", NULL
    };
    for (int i = 0; names[i] != NULL; i++) if (strcmp(name, names[i]) == 0) return true;
    return false;
}

static bool is_skip_callback_name(const char *name) {
    static const char *const names[] = {
        "skip_before_action", "skip_after_action", "skip_around_action",
        "skip_action_callback", "skip_filter",
        "skip_before_callback", "skip_after_callback", "skip_around_callback",
        "skip_before_save", "skip_after_save", "skip_before_create", "skip_after_create",
        "skip_before_update", "skip_after_update", "skip_before_destroy", "skip_after_destroy",
        "skip_before_validation", "skip_after_validation", "skip_after_commit", "skip_after_rollback",
        NULL
    };
    for (int i = 0; names[i] != NULL; i++) if (strcmp(name, names[i]) == 0) return true;
    return false;
}

static Expr *make_string_lit(const char *text, int line) {
    Expr *e = new_expr(EX_STRING, line);
    e->u.str_lit.count = 1;
    e->u.str_lit.parts = xcalloc(1, sizeof(StrLitPart));
    e->u.str_lit.parts[0].is_expr = false;
    e->u.str_lit.parts[0].text = xstrdup(text);
    return e;
}

static Expr *make_named_arg(const char *name, Expr *value, int line) {
    Expr *e = new_expr(EX_NAMED_ARG, line);
    e->u.named_arg.name = xstrdup(name);
    e->u.named_arg.value = value;
    return e;
}

static Expr *make_callback_proc(const char *method_name, bool with_ctx, int line) {
    Expr *proc = new_expr(EX_BLOCK_CALL, line);
    proc->u.block_call.recv = NULL;
    proc->u.block_call.method = xstrdup("proc");
    proc->u.block_call.args = NULL;
    proc->u.block_call.argc = 0;
    if (with_ctx) {
        proc->u.block_call.params = xcalloc(1, sizeof(char *));
        proc->u.block_call.params[0] = xstrdup("ctx");
        proc->u.block_call.param_count = 1;
    } else {
        proc->u.block_call.params = NULL;
        proc->u.block_call.param_count = 0;
    }
    Expr *call = new_expr(EX_CALL, line);
    call->u.call.name = xstrdup(method_name);
    call->u.call.args = NULL;
    call->u.call.argc = 0;
    Stmt *st = new_stmt(ST_EXPR, line);
    st->u.expr_stmt.expr = call;
    stmt_list_push(&proc->u.block_call.body, st);
    return proc;
}

static void rewrite_module_dsl_stmt(Stmt *s) {
    if (s == NULL || s->kind != ST_EXPR) return;
    Expr *e = s->u.expr_stmt.expr;
    if (e == NULL) return;
    if (e->kind == EX_IDENT && strcmp(e->u.ident.name, "allow_unauthenticated_access") == 0) {
        Expr *call = new_expr(EX_CALL, e->line);
        call->u.call.name = xstrdup("skip_before_action");
        call->u.call.argc = 1;
        call->u.call.args = xcalloc(1, sizeof(Expr *));
        call->u.call.args[0] = make_string_lit("require_authentication", e->line);
        s->u.expr_stmt.expr = call;
        return;
    }
    if (e->kind != EX_CALL) return;
    const char *name = e->u.call.name;
    if (strcmp(name, "allow_unauthenticated_access") == 0) {
        int new_argc = e->u.call.argc + 1;
        Expr **new_args = xcalloc((size_t)new_argc, sizeof(Expr *));
        new_args[0] = make_string_lit("require_authentication", e->line);
        for (int i = 0; i < e->u.call.argc; i++) {
            new_args[i + 1] = e->u.call.args[i];
        }
        e->u.call.name = xstrdup("skip_before_action");
        e->u.call.args = new_args;
        e->u.call.argc = new_argc;
        return;
    }
    if (e->u.call.argc < 1 || e->u.call.args[0]->kind != EX_SYMBOL) return;
    const char *method_name = e->u.call.args[0]->u.symbol.name;
    if (is_skip_callback_name(name)) {
        e->u.call.args[0] = make_string_lit(method_name, e->line);
        return;
    }
    bool controller = is_controller_callback_name(name);
    bool model = is_model_callback_name(name);
    if (!controller && !model) return;
    bool has_handler = false;
    bool has_name = false;
    for (int i = 1; i < e->u.call.argc; i++) {
        Expr *a = e->u.call.args[i];
        if (a->kind == EX_NAMED_ARG) {
            if (strcmp(a->u.named_arg.name, "handler") == 0) has_handler = true;
            if (strcmp(a->u.named_arg.name, "name") == 0) has_name = true;
        }
    }
    if (has_handler) return;
    int new_argc = e->u.call.argc - 1 + (has_name ? 0 : 1) + 1;
    Expr **new_args = xcalloc((size_t)new_argc, sizeof(Expr *));
    int k = 0;
    for (int i = 1; i < e->u.call.argc; i++) new_args[k++] = e->u.call.args[i];
    if (!has_name) new_args[k++] = make_named_arg("name", make_string_lit(method_name, e->line), e->line);
    new_args[k++] = make_named_arg("handler", make_callback_proc(method_name, controller, e->line), e->line);
    e->u.call.args = new_args;
    e->u.call.argc = k;
}

static bool is_orm_metadata_macro(Token *t) {
    return t->kind == TK_IDENT &&
        (strcmp(t->text, "table") == 0 ||
         strcmp(t->text, "table_name") == 0 ||
         strcmp(t->text, "primary_key") == 0 ||
         strcmp(t->text, "sti_column") == 0 ||
         strcmp(t->text, "sti_type") == 0);
}

static char *parse_orm_name_literal(Parser *p) {
    if (cur(p)->kind == TK_STRING && peek(p, 1)->kind != TK_STRING) {
        Token *t = cur(p);
        if (t->part_count != 1 || t->parts == NULL || t->parts[0].is_expr) {
            perr(p, "ORM table/primary_key macro expects a literal string or symbol");
        }
        advance(p);
        return xstrdup(t->parts[0].text ? t->parts[0].text : "");
    }
    if (cur(p)->kind == TK_COLON && peek(p, 1)->kind == TK_IDENT &&
        peek(p, 1)->line == cur(p)->line) {
        advance(p);
        Token *name = advance(p);
        return xstrdup(name->text);
    }
    perr(p, "ORM table/primary_key macro expects a literal string or symbol");
    return NULL;
}

static char *parse_task_literal(Parser *p) {
    if (cur(p)->kind == TK_STRING && peek(p, 1)->kind != TK_STRING) {
        Token *t = cur(p);
        if (t->part_count != 1 || t->parts == NULL || t->parts[0].is_expr) {
            perr(p, "task expects a literal string or symbol");
        }
        advance(p);
        return xstrdup(t->parts[0].text ? t->parts[0].text : "");
    }
    if (cur(p)->kind == TK_COLON && peek(p, 1)->kind == TK_IDENT &&
        peek(p, 1)->line == cur(p)->line) {
        advance(p);
        Token *name = advance(p);
        return xstrdup(name->text);
    }
    perr(p, "task expects a literal string or symbol");
    return NULL;
}

static void module_add_task(ModuleDecl *m, TaskDecl t) {
    if (m->task_count == m->task_cap) {
        m->task_cap = m->task_cap ? m->task_cap * 2 : 4;
        m->tasks = xrealloc(m->tasks, sizeof(TaskDecl) * (size_t)m->task_cap);
    }
    m->tasks[m->task_count++] = t;
}

static char *task_method_name(const char *name) {
    StrBuf sb;
    sb_init(&sb);
    sb_puts(&sb, "__mountain_task_");
    for (const char *p = name ? name : ""; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
            sb_putc(&sb, (char)ch);
        } else {
            sb_putc(&sb, '_');
        }
    }
    char *out = sb_take(&sb);
    return out ? out : xstrdup("__mountain_task");
}

static void parse_task_macro(Parser *p, ModuleDecl *m) {
    int line = cur(p)->line;
    advance(p); /* task */
    char *name = parse_task_literal(p);
    char *desc = xstrdup("");
    if (cur(p)->kind == TK_COMMA) {
        advance(p);
        skip_newlines(p);
        desc = parse_task_literal(p);
    }
    for (int i = 0; i < m->task_count; i++) {
        if (strcmp(m->tasks[i].name, name) == 0) {
            fatal_line(line, "duplicate task '%s' in module '%s'", name, m->name);
        }
    }
    if (!is_kw(p, "do", 0)) {
        perr(p, "task '%s' requires a do ... end block", name);
    }
    char **params = NULL;
    int pcount = 0;
    StmtList body;
    parse_do_block_tail(p, &params, &pcount, &body);
    if (pcount > 0) {
        fatal_line(line, "task block '%s' does not accept parameters", name);
    }
    DefDecl *d = xcalloc(1, sizeof(DefDecl));
    d->name = task_method_name(name);
    d->is_type_method = true;
    d->visibility = 0;
    d->return_type = NULL;
    d->body = body;
    d->line = line;
    d->synthetic = true;
    module_add_method(&m->type_methods, &m->type_method_count, &m->type_method_cap, d);
    module_add_task(m, (TaskDecl){ name, desc, d, line });
}

static bool is_orm_association_macro(Token *t) {
    return t->kind == TK_IDENT &&
        (strcmp(t->text, "belongs_to") == 0 ||
         strcmp(t->text, "has_many") == 0 ||
         strcmp(t->text, "has_one") == 0);
}

static void module_add_orm_association(ModuleDecl *m, OrmAssociation assoc) {
    if (m->orm_association_count == m->orm_association_cap) {
        m->orm_association_cap = m->orm_association_cap ? m->orm_association_cap * 2 : 4;
        m->orm_associations = xrealloc(m->orm_associations,
                                       sizeof(OrmAssociation) * (size_t)m->orm_association_cap);
    }
    m->orm_associations[m->orm_association_count++] = assoc;
}

static void module_add_orm_column_alias(ModuleDecl *m, OrmColumnAlias alias) {
    if (m->orm_column_alias_count == m->orm_column_alias_cap) {
        m->orm_column_alias_cap = m->orm_column_alias_cap ? m->orm_column_alias_cap * 2 : 4;
        m->orm_column_aliases = xrealloc(m->orm_column_aliases,
                                         sizeof(OrmColumnAlias) * (size_t)m->orm_column_alias_cap);
    }
    m->orm_column_aliases[m->orm_column_alias_count++] = alias;
}

static void module_add_orm_attachment(ModuleDecl *m, char *name, char *variant, int line) {
    for (int i = 0; i < m->orm_attachment_count; i++) {
        if (strcmp(m->orm_attachments[i].name, name) == 0) {
            m->orm_attachments[i].variant = variant;
            m->orm_attachments[i].line = line;
            return;
        }
    }
    if (m->orm_attachment_count == m->orm_attachment_cap) {
        m->orm_attachment_cap = m->orm_attachment_cap ? m->orm_attachment_cap * 2 : 4;
        m->orm_attachments = xrealloc(m->orm_attachments,
                                      sizeof(OrmAttachment) * (size_t)m->orm_attachment_cap);
    }
    m->orm_attachments[m->orm_attachment_count++] = (OrmAttachment){ name, variant, line };
}

static char *parse_orm_option_value(Parser *p);

static void parse_orm_attachments(Parser *p, ModuleDecl *m) {
    int line = cur(p)->line;
    advance(p); /* has_one_attached */
    bool paren = false;
    if (cur(p)->kind == TK_LPAREN) {
        paren = true;
        advance(p);
        skip_newlines(p);
    }
    char *names[128];
    int name_count = 0;
    char *variant = xstrdup("");
    for (;;) {
        if (paren) skip_newlines(p);
        if (paren && cur(p)->kind == TK_RPAREN) {
            advance(p);
            break;
        }
        if (!paren && (cur(p)->kind == TK_NEWLINE || cur(p)->kind == TK_EOF)) break;
        if (cur(p)->kind == TK_COMMA) {
            advance(p);
            continue;
        }
        if (cur(p)->kind == TK_IDENT && peek(p, 1)->kind == TK_COLON) {
            Token *opt = advance(p);
            advance(p);
            skip_newlines(p);
            char *value = parse_orm_option_value(p);
            if (strcmp(opt->text, "variant") == 0) {
                variant = value;
            } else {
                perr(p, "unknown has_one_attached option '%s'", opt->text);
            }
            continue;
        }
        if (name_count >= 128) {
            perr(p, "too many attachments in has_one_attached");
        }
        names[name_count++] = parse_orm_name_literal(p);
    }
    for (int i = 0; i < name_count; i++) {
        module_add_orm_attachment(m, names[i], xstrdup(variant), line);
    }
    free(variant);
}

static void parse_orm_accepts_nested(Parser *p, ModuleDecl *m) {
    int line = cur(p)->line;
    advance(p); /* accepts_nested_attributes_for */
    bool paren = false;
    if (cur(p)->kind == TK_LPAREN) {
        paren = true;
        advance(p);
        skip_newlines(p);
    }
    char *names[128];
    int name_count = 0;
    bool allow_destroy = false;
    char *reject_if = xstrdup("all_blank");
    for (;;) {
        if (paren) skip_newlines(p);
        if (paren && cur(p)->kind == TK_RPAREN) {
            advance(p);
            break;
        }
        if (!paren && (cur(p)->kind == TK_NEWLINE || cur(p)->kind == TK_EOF)) break;
        if (cur(p)->kind == TK_COMMA) {
            advance(p);
            continue;
        }
        if (cur(p)->kind == TK_IDENT && peek(p, 1)->kind == TK_COLON) {
            Token *opt = advance(p);
            advance(p);
            skip_newlines(p);
            char *value = parse_orm_option_value(p);
            if (strcmp(opt->text, "allow_destroy") == 0) {
                allow_destroy = strcmp(value, "true") == 0;
            } else if (strcmp(opt->text, "reject_if") == 0) {
                reject_if = value;
            } else {
                perr(p, "unknown accepts_nested_attributes_for option '%s'", opt->text);
            }
            continue;
        }
        if (name_count >= 128) {
            perr(p, "too many associations in accepts_nested_attributes_for");
        }
        names[name_count++] = parse_orm_name_literal(p);
    }
    for (int i = 0; i < name_count; i++) {
        OrmAssociation *assoc = NULL;
        for (int j = 0; j < m->orm_association_count; j++) {
            if (strcmp(m->orm_associations[j].name, names[i]) == 0) {
                assoc = &m->orm_associations[j];
                break;
            }
        }
        if (assoc == NULL) {
            fatal_line(line, "accepts_nested_attributes_for references unknown association '%s' on '%s'",
                       names[i], m->name);
        }
        assoc->accepts_nested = true;
        assoc->nested_allow_destroy = allow_destroy;
        assoc->nested_reject_if = reject_if;
    }
}

static void module_add_orm_virtual_field(ModuleDecl *m, char *field, int line) {
    (void)line;
    if (m->orm_virtual_field_count == m->orm_virtual_field_cap) {
        m->orm_virtual_field_cap = m->orm_virtual_field_cap ? m->orm_virtual_field_cap * 2 : 4;
        m->orm_virtual_fields = xrealloc(m->orm_virtual_fields,
                                         sizeof(char *) * (size_t)m->orm_virtual_field_cap);
    }
    m->orm_virtual_fields[m->orm_virtual_field_count++] = field;
}

static void parse_orm_alias_attribute(Parser *p, ModuleDecl *m) {
    int line = cur(p)->line;
    advance(p);
    bool paren = false;
    if (cur(p)->kind == TK_LPAREN) {
        paren = true;
        advance(p);
        skip_newlines(p);
    }
    char *field_name = parse_orm_name_literal(p);
    if (paren) skip_newlines(p);
    expect(p, TK_COMMA, "',' in alias_attribute");
    if (paren) skip_newlines(p);
    char *column_name = parse_orm_name_literal(p);
    if (paren) {
        skip_newlines(p);
        expect(p, TK_RPAREN, "')' after alias_attribute");
    }
    module_add_orm_column_alias(m, (OrmColumnAlias){ field_name, column_name, line });
}

static void parse_orm_virtual(Parser *p, ModuleDecl *m) {
    int line = cur(p)->line;
    advance(p);
    bool paren = false;
    if (cur(p)->kind == TK_LPAREN) {
        paren = true;
        advance(p);
        skip_newlines(p);
    }
    for (;;) {
        char *name = parse_orm_name_literal(p);
        module_add_orm_virtual_field(m, name, line);
        if (cur(p)->kind != TK_COMMA) break;
        advance(p);
        if (paren) skip_newlines(p);
    }
    if (paren) {
        skip_newlines(p);
        expect(p, TK_RPAREN, "')' after virtual");
    }
}

static char *parse_orm_option_value(Parser *p) {
    if (cur(p)->kind == TK_STRING || cur(p)->kind == TK_COLON || cur(p)->kind == TK_INT) {
        if (cur(p)->kind == TK_INT) {
            return xstrdup(advance(p)->text);
        }
        return parse_orm_name_literal(p);
    }
    if (cur(p)->kind == TK_IDENT) {
        Token *t = advance(p);
        if (strcmp(t->text, "true") == 0 || strcmp(t->text, "false") == 0) {
            return xstrdup(t->text);
        }
        return xstrdup(t->text);
    }
    perr(p, "expected ORM option value");
    return NULL;
}

static void parse_orm_association(Parser *p, ModuleDecl *m) {
    int line = cur(p)->line;
    char *kind = advance(p)->text;
    bool paren = false;
    if (cur(p)->kind == TK_LPAREN) {
        paren = true;
        advance(p);
        skip_newlines(p);
    }
    char *name = parse_orm_name_literal(p);
    OrmAssociation a;
    memset(&a, 0, sizeof(a));
    a.kind = kind;
    a.name = name;
    a.class_name = xstrdup("");
    a.foreign_key = xstrdup("");
    a.primary_key = xstrdup("");
    a.through = xstrdup("");
    a.source = xstrdup("");
    a.source_type = xstrdup("");
    a.dependent = xstrdup("");
    a.as = xstrdup("");
    a.foreign_type = xstrdup("");
    a.inverse_of = xstrdup("");
    a.counter_cache = xstrdup("");
    a.touch = xstrdup("");
    a.scope = xstrdup("");
    a.nested_reject_if = xstrdup("all_blank");
    a.line = line;
    for (;;) {
        if (paren) skip_newlines(p);
        if (paren && cur(p)->kind == TK_RPAREN) {
            advance(p);
            break;
        }
        if (!paren && (cur(p)->kind == TK_NEWLINE || cur(p)->kind == TK_EOF)) break;
        if (cur(p)->kind == TK_COMMA) {
            advance(p);
            if (paren) skip_newlines(p);
            continue;
        }
        if (cur(p)->kind == TK_IDENT && peek(p, 1)->kind == TK_COLON) {
            Token *opt = advance(p);
            advance(p);
            skip_newlines(p);
            char *value = parse_orm_option_value(p);
            const char *oname = opt->text;
            if (strcmp(oname, "class_name") == 0) {
                a.class_name = value;
            } else if (strcmp(oname, "foreign_key") == 0) {
                a.foreign_key = value;
            } else if (strcmp(oname, "primary_key") == 0) {
                a.primary_key = value;
            } else if (strcmp(oname, "through") == 0) {
                a.through = value;
            } else if (strcmp(oname, "source") == 0) {
                a.source = value;
            } else if (strcmp(oname, "source_type") == 0) {
                a.source_type = value;
            } else if (strcmp(oname, "dependent") == 0) {
                a.dependent = value;
            } else if (strcmp(oname, "as") == 0) {
                a.as = value;
            } else if (strcmp(oname, "foreign_type") == 0) {
                a.foreign_type = value;
            } else if (strcmp(oname, "inverse_of") == 0) {
                a.inverse_of = value;
            } else if (strcmp(oname, "counter_cache") == 0) {
                a.counter_cache = value;
            } else if (strcmp(oname, "touch") == 0) {
                a.touch = value;
            } else if (strcmp(oname, "scope") == 0) {
                a.scope = value;
            } else if (strcmp(oname, "polymorphic") == 0) {
                a.polymorphic = strcmp(value, "true") == 0;
            } else if (strcmp(oname, "optional") == 0) {
                a.optional = strcmp(value, "true") == 0;
            } else if (strcmp(oname, "required") == 0) {
                a.optional = strcmp(value, "true") == 0 ? false : true;
            } else if (strcmp(oname, "validate") == 0) {
                a.validate = strcmp(value, "true") == 0;
            } else if (strcmp(oname, "autosave") == 0) {
                a.autosave = strcmp(value, "true") == 0;
            } else {
                perr(p, "unknown ORM association option '%s'", oname);
            }
            continue;
        }
        perr(p, "expected ORM association option or end of association");
    }
    module_add_orm_association(m, a);
}

static void module_add_orm_scope(ModuleDecl *m, OrmScope scope) {
    if (m->orm_scope_count == m->orm_scope_cap) {
        m->orm_scope_cap = m->orm_scope_cap ? m->orm_scope_cap * 2 : 4;
        m->orm_scopes = xrealloc(m->orm_scopes,
                                 sizeof(OrmScope) * (size_t)m->orm_scope_cap);
    }
    m->orm_scopes[m->orm_scope_count++] = scope;
}

static bool orm_scope_rewrite_method(const char *name) {
    static const char *const names[] = {
        "where", "where_attributes", "all", "first", "last", "count",
        "exists?", "exists_where?", "find", "find_by", NULL
    };
    for (int i = 0; names[i] != NULL; i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return false;
}

static void orm_scope_rewrite_stmt_list(StmtList *list, const char *model_name);
static void orm_scope_rewrite_expr(Expr *e, const char *model_name);

static void orm_scope_rewrite_stmt(Stmt *s, const char *model_name) {
    if (s == NULL) return;
    switch (s->kind) {
        case ST_EXPR:
            orm_scope_rewrite_expr(s->u.expr_stmt.expr, model_name);
            break;
        case ST_ASSIGN:
            orm_scope_rewrite_expr(s->u.assign.target, model_name);
            orm_scope_rewrite_expr(s->u.assign.value, model_name);
            break;
        case ST_RETURN:
            if (s->u.ret.has_value) orm_scope_rewrite_expr(s->u.ret.value, model_name);
            break;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                orm_scope_rewrite_expr(s->u.if_stmt.branches[i].cond, model_name);
                orm_scope_rewrite_stmt_list(&s->u.if_stmt.branches[i].body, model_name);
            }
            if (s->u.if_stmt.has_else) orm_scope_rewrite_stmt_list(&s->u.if_stmt.else_body, model_name);
            break;
        case ST_WHILE:
            orm_scope_rewrite_expr(s->u.while_stmt.cond, model_name);
            orm_scope_rewrite_stmt_list(&s->u.while_stmt.body, model_name);
            break;
        case ST_DO_WHILE:
            orm_scope_rewrite_expr(s->u.do_while_stmt.cond, model_name);
            orm_scope_rewrite_stmt_list(&s->u.do_while_stmt.body, model_name);
            break;
        case ST_LOOP:
            orm_scope_rewrite_stmt_list(&s->u.loop_stmt.body, model_name);
            break;
        case ST_FOR_RANGE:
            orm_scope_rewrite_expr(s->u.for_stmt.start, model_name);
            orm_scope_rewrite_expr(s->u.for_stmt.end, model_name);
            orm_scope_rewrite_stmt_list(&s->u.for_stmt.body, model_name);
            break;
        case ST_ITER:
            orm_scope_rewrite_expr(s->u.iter_stmt.recv, model_name);
            for (int i = 0; i < s->u.iter_stmt.argc; i++) {
                orm_scope_rewrite_expr(s->u.iter_stmt.args[i], model_name);
            }
            orm_scope_rewrite_stmt_list(&s->u.iter_stmt.body, model_name);
            break;
        case ST_CASE:
            orm_scope_rewrite_expr(s->u.case_stmt.subject, model_name);
            for (int w = 0; w < s->u.case_stmt.when_count; w++) {
                for (int pidx = 0; pidx < s->u.case_stmt.whens[w].pattern_count; pidx++) {
                    orm_scope_rewrite_expr(s->u.case_stmt.whens[w].patterns[pidx].expr, model_name);
                }
                orm_scope_rewrite_stmt_list(&s->u.case_stmt.whens[w].body, model_name);
            }
            if (s->u.case_stmt.has_else) orm_scope_rewrite_stmt_list(&s->u.case_stmt.else_body, model_name);
            break;
        case ST_TRY:
            orm_scope_rewrite_stmt_list(&s->u.try_stmt.body, model_name);
            orm_scope_rewrite_stmt_list(&s->u.try_stmt.rescue_body, model_name);
            orm_scope_rewrite_stmt_list(&s->u.try_stmt.ensure_body, model_name);
            break;
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_REDO:
            break;
    }
}

static void orm_scope_rewrite_stmt_list(StmtList *list, const char *model_name) {
    for (int i = 0; i < list->count; i++) {
        orm_scope_rewrite_stmt(list->items[i], model_name);
    }
}

static void orm_scope_rewrite_expr(Expr *e, const char *model_name) {
    if (e == NULL) return;
    switch (e->kind) {
        case EX_UNARY:
            orm_scope_rewrite_expr(e->u.unary.expr, model_name);
            break;
        case EX_BINARY:
            orm_scope_rewrite_expr(e->u.binary.left, model_name);
            orm_scope_rewrite_expr(e->u.binary.right, model_name);
            break;
        case EX_TERNARY:
            orm_scope_rewrite_expr(e->u.ternary.cond, model_name);
            orm_scope_rewrite_expr(e->u.ternary.then_expr, model_name);
            orm_scope_rewrite_expr(e->u.ternary.else_expr, model_name);
            break;
        case EX_TRY:
            orm_scope_rewrite_expr(e->u.try_expr.expr, model_name);
            break;
        case EX_NAMED_ARG:
            orm_scope_rewrite_expr(e->u.named_arg.value, model_name);
            break;
        case EX_CALL: {
            char *name = e->u.call.name;
            Expr **args = e->u.call.args;
            int argc = e->u.call.argc;
            for (int i = 0; i < argc; i++) orm_scope_rewrite_expr(args[i], model_name);
            if (orm_scope_rewrite_method(name)) {
                e->kind = EX_MEMBER;
                e->u.member.obj = routes_ident_expr(model_name, e->line);
                e->u.member.name = name;
                e->u.member.args = args;
                e->u.member.argc = argc;
                e->u.member.parens = true;
            }
            break;
        }
        case EX_MEMBER:
            orm_scope_rewrite_expr(e->u.member.obj, model_name);
            for (int i = 0; i < e->u.member.argc; i++) {
                orm_scope_rewrite_expr(e->u.member.args[i], model_name);
            }
            break;
        case EX_BLOCK_CALL: {
            if (e->u.block_call.recv != NULL) {
                orm_scope_rewrite_expr(e->u.block_call.recv, model_name);
            }
            for (int i = 0; i < e->u.block_call.argc; i++) {
                orm_scope_rewrite_expr(e->u.block_call.args[i], model_name);
            }
            orm_scope_rewrite_stmt_list(&e->u.block_call.body, model_name);
            break;
        }
        case EX_YIELD:
            for (int i = 0; i < e->u.yield_expr.argc; i++) {
                orm_scope_rewrite_expr(e->u.yield_expr.args[i], model_name);
            }
            break;
        case EX_ARRAY_LIT:
            for (int i = 0; i < e->u.array_lit.count; i++) {
                orm_scope_rewrite_expr(e->u.array_lit.items[i], model_name);
            }
            break;
        case EX_HASH_LIT:
            for (int i = 0; i < e->u.hash_lit.count; i++) {
                orm_scope_rewrite_expr(e->u.hash_lit.keys[i], model_name);
                orm_scope_rewrite_expr(e->u.hash_lit.values[i], model_name);
            }
            break;
        case EX_INDEX:
            orm_scope_rewrite_expr(e->u.index_expr.obj, model_name);
            orm_scope_rewrite_expr(e->u.index_expr.index, model_name);
            if (e->u.index_expr.slice_end != NULL) {
                orm_scope_rewrite_expr(e->u.index_expr.slice_end, model_name);
            }
            break;
        case EX_ASSIGN:
            orm_scope_rewrite_expr(e->u.assign_expr.target, model_name);
            orm_scope_rewrite_expr(e->u.assign_expr.value, model_name);
            break;
        case EX_IF:
            for (int i = 0; i < e->u.if_expr.branch_count; i++) {
                orm_scope_rewrite_expr(e->u.if_expr.branches[i].cond, model_name);
                orm_scope_rewrite_stmt_list(&e->u.if_expr.branches[i].body, model_name);
            }
            if (e->u.if_expr.has_else) orm_scope_rewrite_stmt_list(&e->u.if_expr.else_body, model_name);
            break;
        case EX_CASE:
            orm_scope_rewrite_expr(e->u.case_expr.subject, model_name);
            for (int w = 0; w < e->u.case_expr.when_count; w++) {
                for (int pidx = 0; pidx < e->u.case_expr.whens[w].pattern_count; pidx++) {
                    orm_scope_rewrite_expr(e->u.case_expr.whens[w].patterns[pidx].expr, model_name);
                }
                orm_scope_rewrite_stmt_list(&e->u.case_expr.whens[w].body, model_name);
            }
            if (e->u.case_expr.has_else) orm_scope_rewrite_stmt_list(&e->u.case_expr.else_body, model_name);
            break;
        case EX_INT:
        case EX_FLOAT:
        case EX_BOOL:
        case EX_STRING:
        case EX_SYMBOL:
        case EX_IDENT:
        case EX_SELF:
        case EX_FIELD:
            break;
    }
}

static char *orm_scope_literal_string(Expr *e) {
    if (e == NULL) return NULL;
    if (e->kind == EX_SYMBOL) return xstrdup(e->u.symbol.name);
    if (e->kind == EX_STRING && e->u.str_lit.count == 1 &&
        e->u.str_lit.parts != NULL && !e->u.str_lit.parts[0].is_expr) {
        return xstrdup(e->u.str_lit.parts[0].text ? e->u.str_lit.parts[0].text : "");
    }
    return NULL;
}

static bool orm_scope_literal_int(Expr *e, int *out) {
    if (e == NULL || e->kind != EX_INT) return false;
    *out = (int)e->u.int_lit.value;
    return true;
}

static void orm_scope_merge_condition(char **dst, const char *cond) {
    if (cond == NULL || cond[0] == '\0') return;
    if (*dst == NULL || (*dst)[0] == '\0') {
        *dst = xstrdup(cond);
    } else {
        char *old = *dst;
        *dst = xasprintf("(%s) and (%s)", old, cond);
        free(old);
    }
}

static bool orm_scope_extract_chain(Expr *e, const char *model_name,
    char **conditions, char **order, int *limit, int *offset) {
    if (e == NULL) return false;
    if (e->kind == EX_IDENT) {
        return strcmp(e->u.ident.name, model_name) == 0;
    }
    if (e->kind != EX_MEMBER) return false;
    Expr *obj = e->u.member.obj;
    const char *name = e->u.member.name;
    if (!orm_scope_extract_chain(obj, model_name, conditions, order, limit, offset)) {
        return false;
    }
    if (strcmp(name, "where") == 0) {
        if (e->u.member.argc < 1) return false;
        char *cond = orm_scope_literal_string(e->u.member.args[0]);
        if (cond == NULL) return false;
        orm_scope_merge_condition(conditions, cond);
        free(cond);
        if (e->u.member.argc >= 2) {
            char *ord = orm_scope_literal_string(e->u.member.args[1]);
            if (ord == NULL) return false;
            if (ord[0] != '\0') {
                free(*order);
                *order = ord;
            } else {
                free(ord);
            }
        }
        if (e->u.member.argc >= 3) {
            if (!orm_scope_literal_int(e->u.member.args[2], limit)) return false;
        }
        if (e->u.member.argc >= 4) {
            if (!orm_scope_literal_int(e->u.member.args[3], offset)) return false;
        }
        if (e->u.member.argc > 4) return false;
    } else if (strcmp(name, "order") == 0) {
        if (e->u.member.argc != 1) return false;
        char *ord = orm_scope_literal_string(e->u.member.args[0]);
        if (ord == NULL) return false;
        free(*order);
        *order = ord;
    } else if (strcmp(name, "limit") == 0) {
        if (e->u.member.argc != 1) return false;
        if (!orm_scope_literal_int(e->u.member.args[0], limit)) return false;
    } else if (strcmp(name, "offset") == 0) {
        if (e->u.member.argc != 1) return false;
        if (!orm_scope_literal_int(e->u.member.args[0], offset)) return false;
    } else {
        return false;
    }
    return true;
}

static void parse_orm_scope(Parser *p, ModuleDecl *m) {
    int line = cur(p)->line;
    advance(p); /* scope */
    bool paren = false;
    if (cur(p)->kind == TK_LPAREN) {
        paren = true;
        advance(p);
        skip_newlines(p);
    }
    char *name = parse_orm_name_literal(p);
    if (paren) skip_newlines(p);
    if (!paren && is_kw(p, "do", 0)) {
        advance(p);
        const char *stops[] = {"end"};
        StmtList body = parse_block(p, stops, 1);
        expect_kw(p, "end");
        orm_scope_rewrite_stmt_list(&body, m->name);
        if (body.count == 0) {
            fatal_line(line, "scope '%s' block must return a relation", name);
        }
        Stmt *last = body.items[body.count - 1];
        Expr *expr = NULL;
        if (last->kind == ST_EXPR) {
            expr = last->u.expr_stmt.expr;
        } else if (last->kind == ST_RETURN && last->u.ret.has_value) {
            expr = last->u.ret.value;
        } else {
            fatal_line(line, "scope '%s' block must end with a relation expression", name);
        }
        char *conditions = xstrdup("");
        char *order = xstrdup("");
        int limit = 0;
        int offset = 0;
        if (!orm_scope_extract_chain(expr, m->name, &conditions, &order, &limit, &offset)) {
            fatal_line(line, "scope '%s' block supports literal where/order/limit/offset chains", name);
        }
        module_add_orm_scope(m, (OrmScope){ name, conditions, order, limit, offset, line });
        return;
    }
    if (paren) {
        if (cur(p)->kind == TK_RPAREN) {
            advance(p);
        }
    }
    char *conditions = xstrdup("");
    char *order = xstrdup("");
    int limit = 0;
    int offset = 0;
    bool saw_option = false;
    while (true) {
        if (paren) skip_newlines(p);
        if (cur(p)->kind == TK_COMMA) {
            advance(p);
            if (paren) skip_newlines(p);
            if (cur(p)->kind == TK_IDENT && peek(p, 1)->kind == TK_COLON) {
                Token *opt = advance(p);
                advance(p);
                skip_newlines(p);
                char *value = parse_orm_option_value(p);
                saw_option = true;
                if (strcmp(opt->text, "where") == 0 || strcmp(opt->text, "conditions") == 0) {
                    conditions = value;
                } else if (strcmp(opt->text, "order") == 0) {
                    order = value;
                } else if (strcmp(opt->text, "limit") == 0) {
                    limit = atoi(value);
                } else if (strcmp(opt->text, "offset") == 0) {
                    offset = atoi(value);
                } else {
                    perr(p, "unknown ORM scope option '%s'", opt->text);
                }
            } else {
                char *value = parse_orm_option_value(p);
                if (conditions == NULL || strcmp(conditions, "") == 0) {
                    conditions = value;
                } else if (order == NULL || strcmp(order, "") == 0) {
                    order = value;
                } else {
                    perr(p, "too many positional values for ORM scope");
                }
            }
            continue;
        }
        break;
    }
    if (paren) {
        if (cur(p)->kind == TK_RPAREN) advance(p);
        else perr(p, "expected ')' after scope");
    }
    if (is_kw(p, "do", 0)) {
        advance(p);
        const char *stops[] = {"end"};
        StmtList body = parse_block(p, stops, 1);
        expect_kw(p, "end");
        /* Option syntax plus block is not supported; build a relation call. */
        (void)body;
    }
    (void)saw_option;
    module_add_orm_scope(m, (OrmScope){ name, conditions, order, limit, offset, line });
}

static bool module_field_decl(Parser *p) {
    if (cur(p)->kind != TK_IDENT || peek(p, 1)->kind != TK_COLON) return false;
    Token *t = peek(p, 2);
    if (t->kind != TK_IDENT) return false;
    if (t->text[0] >= 'A' && t->text[0] <= 'Z') return true;
    static const char *const prims[] = {"int", "string", "bool", "float", "void", "any", "symbol", "json", NULL};
    for (int i = 0; prims[i] != NULL; i++) {
        if (strcmp(t->text, prims[i]) == 0) return true;
    }
    return false;
}

static ModuleDecl *parse_module(Parser *p, const char *prefix, ParsedUnit *unit) {
    int line = cur(p)->line;
    expect_kw(p, "module");
    char *rel_name = expect_qualified_name(p, "module name");
    char *name = (prefix != NULL && prefix[0] != '\0')
                 ? xasprintf("%s::%s", prefix, rel_name)
                 : rel_name;
    ModuleDecl *m = xcalloc(1, sizeof(ModuleDecl));
    m->name = name;
    m->line = line;
    if (cur(p)->kind == TK_LPAREN) {
        advance(p);
        int cap = 0;
        skip_newlines(p);
        if (cur(p)->kind != TK_RPAREN) {
            for (;;) {
                char *tp = expect(p, TK_IDENT, "module type parameter")->text;
                if (m->type_param_count == cap) {
                    cap = cap ? cap * 2 : 2;
                    m->type_params = xrealloc(m->type_params, sizeof(char *) * (size_t)cap);
                    m->type_param_defaults = xrealloc(m->type_param_defaults, sizeof(char *) * (size_t)cap);
                    m->type_param_constraints = xrealloc(m->type_param_constraints, sizeof(char *) * (size_t)cap);
                }
                int tp_index = m->type_param_count;
                m->type_params[m->type_param_count++] = tp;
                m->type_param_defaults[tp_index] = NULL;
                m->type_param_constraints[tp_index] = NULL;
                skip_newlines(p);
                if (accept_kw(p, "includes")) {
                    m->type_param_constraints[tp_index] = expect_qualified_name(p, "module name in constraint");
                }
                skip_newlines(p);
                if (cur(p)->kind == TK_EQUALS) {
                    advance(p);
                    skip_newlines(p);
                    m->type_param_defaults[tp_index] = expect_type_name(p);
                }
                skip_newlines(p);
                if (cur(p)->kind == TK_COMMA) {
                    advance(p);
                    skip_newlines(p);
                    continue;
                }
                break;
            }
        }
        expect(p, TK_RPAREN, "')' after module type parameters");
    }
    unit_add_module(unit, m);
    skip_newlines(p);
    int default_visibility = 0;
    while (!is_kw(p, "end", 0) && !at_eof(p)) {
        if ((is_kw(p, "private", 0) || is_kw(p, "public", 0) || is_kw(p, "protected", 0)) &&
            (peek(p, 1)->kind == TK_NEWLINE || peek(p, 1)->kind == TK_EOF)) {
            default_visibility = is_kw(p, "private", 0) ? 1 :
                                 is_kw(p, "protected", 0) ? 2 : 0;
            advance(p);
            skip_newlines(p);
            continue;
        }
        if (is_kw(p, "module", 0)) {
            (void)parse_module(p, name, unit);
            skip_newlines(p);
        } else if (is_kw(p, "include", 0)) {
            advance(p);
            module_add_string(&m->includes, &m->include_count, &m->include_cap,
                              expect_type_name(p));
            while (cur(p)->kind == TK_COMMA) {
                advance(p);
                module_add_string(&m->includes, &m->include_count, &m->include_cap,
                                  expect_type_name(p));
            }
            skip_newlines(p);
        } else if (is_kw(p, "extend", 0)) {
            advance(p);
            module_add_string(&m->extends, &m->extend_count, &m->extend_cap,
                              expect_type_name(p));
            while (cur(p)->kind == TK_COMMA) {
                advance(p);
                module_add_string(&m->extends, &m->extend_count, &m->extend_cap,
                                  expect_type_name(p));
            }
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT && strcmp(cur(p)->text, "abstract") == 0 &&
                   peek(p, 1)->kind == TK_IDENT && peek(p, 1)->line == cur(p)->line &&
                   (strcmp(peek(p, 1)->text, "true") == 0 ||
                    strcmp(peek(p, 1)->text, "false") == 0)) {
            advance(p);
            m->orm_abstract = strcmp(advance(p)->text, "true") == 0;
            skip_newlines(p);
        } else if (is_kw(p, "def", 0) || is_kw(p, "private", 0) ||
                   is_kw(p, "public", 0) || is_kw(p, "protected", 0) ||
                   is_kw(p, "abstract", 0)) {
            DefDecl *d = parse_def(p, true);
            if (d->visibility < 0) d->visibility = default_visibility;
            if (d->is_type_method) {
                module_add_method(&m->type_methods, &m->type_method_count, &m->type_method_cap, d);
            } else {
                module_add_method(&m->methods, &m->method_count, &m->method_cap, d);
            }
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "has_secure_password") == 0 &&
                   (peek(p, 1)->kind == TK_NEWLINE || peek(p, 1)->kind == TK_EOF ||
                    (peek(p, 1)->kind == TK_LPAREN && peek(p, 2)->kind == TK_RPAREN))) {
            advance(p);
            if (cur(p)->kind == TK_LPAREN) {
                advance(p);
                expect(p, TK_RPAREN, "')' after has_secure_password(");
            }
            module_add_string(&m->includes, &m->include_count, &m->include_cap,
                              "Mountain::HasSecurePassword");
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "task") == 0 &&
                   (peek(p, 1)->kind == TK_STRING ||
                    (peek(p, 1)->kind == TK_COLON && peek(p, 2)->kind == TK_IDENT))) {
            parse_task_macro(p, m);
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "alias_attribute") == 0 &&
                   (peek(p, 1)->kind == TK_COLON || peek(p, 1)->kind == TK_LPAREN ||
                    peek(p, 1)->kind == TK_STRING)) {
            parse_orm_alias_attribute(p, m);
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "virtual") == 0 &&
                   (peek(p, 1)->kind == TK_COLON || peek(p, 1)->kind == TK_LPAREN ||
                    peek(p, 1)->kind == TK_STRING)) {
            parse_orm_virtual(p, m);
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "has_one_attached") == 0 &&
                   (peek(p, 1)->kind == TK_COLON || peek(p, 1)->kind == TK_STRING ||
                    peek(p, 1)->kind == TK_LPAREN)) {
            parse_orm_attachments(p, m);
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "accepts_nested_attributes_for") == 0 &&
                   (peek(p, 1)->kind == TK_COLON || peek(p, 1)->kind == TK_STRING ||
                    peek(p, 1)->kind == TK_LPAREN)) {
            parse_orm_accepts_nested(p, m);
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "scope") == 0 &&
                   (peek(p, 1)->kind == TK_COLON || peek(p, 1)->kind == TK_STRING ||
                    peek(p, 1)->kind == TK_LPAREN)) {
            parse_orm_scope(p, m);
            skip_newlines(p);
        } else if (cur(p)->kind == TK_IDENT &&
                   strcmp(cur(p)->text, "version") == 0 &&
                   (peek(p, 1)->kind == TK_STRING ||
                    (peek(p, 1)->kind == TK_COLON && peek(p, 2)->kind == TK_IDENT))) {
            advance(p);
            m->migration_version = parse_orm_name_literal(p);
            skip_newlines(p);
        } else if (!module_field_decl(p) && is_orm_metadata_macro(cur(p)) &&
                   peek(p, 1)->line == cur(p)->line &&
                   (peek(p, 1)->kind == TK_STRING ||
                    (peek(p, 1)->kind == TK_COLON && peek(p, 2)->kind == TK_IDENT))) {
            bool is_primary_key = strcmp(cur(p)->text, "primary_key") == 0;
            bool is_sti_column = strcmp(cur(p)->text, "sti_column") == 0;
            bool is_sti_type = strcmp(cur(p)->text, "sti_type") == 0;
            advance(p);
            char *value = parse_orm_name_literal(p);
            if (is_primary_key) {
                m->orm_primary_key = value;
            } else if (is_sti_column) {
                m->orm_sti_column = value;
            } else if (is_sti_type) {
                m->orm_sti_type = value;
            } else {
                m->orm_table = value;
            }
            skip_newlines(p);
        } else if (is_orm_association_macro(cur(p)) &&
                   peek(p, 1)->line == cur(p)->line &&
                   (peek(p, 1)->kind == TK_COLON || peek(p, 1)->kind == TK_STRING ||
                    peek(p, 1)->kind == TK_LPAREN)) {
            parse_orm_association(p, m);
            skip_newlines(p);
        } else if (module_field_decl(p)) {
            int fline = cur(p)->line;
            char *fname = advance(p)->text;
            for (int fi = 0; fi < m->field_count; fi++) {
                if (strcmp(m->fields[fi].name, fname) == 0) {
                    fatal_line(fline, "duplicate field '%s' in module '%s'", fname, name);
                }
            }
            advance(p); /* : */
            char *ftype = expect_type_name(p);
            Expr *fdefault = NULL;
            if (cur(p)->kind == TK_EQUALS) {
                advance(p);
                skip_newlines(p);
                fdefault = parse_expression(p);
            }
            module_add_field(m, (FieldDecl){ fname, ftype, fdefault, fline });
            skip_newlines(p);
        } else {
            Stmt *s = parse_stmt(p);
            rewrite_module_dsl_stmt(s);
            stmt_list_push(&m->body_stmts, s);
            skip_newlines(p);
        }
    }
    expect_kw(p, "end");
    return m;
}

static AliasDecl *parse_alias(Parser *p) {
    int line = cur(p)->line;
    expect_kw(p, "alias");
    char *name = expect_qualified_name(p, "alias name");
    expect(p, TK_EQUALS, "'=' in alias");
    AliasDecl *a = xcalloc(1, sizeof(AliasDecl));
    a->name = name;
    a->line = line;
    int cap = 0;
    for (;;) {
        char *tn = expect_type_name(p);
        if (a->type_count == cap) {
            cap = cap ? cap * 2 : 2;
            a->types = xrealloc(a->types, sizeof(char *) * (size_t)cap);
        }
        a->types[a->type_count++] = tn;
        if (cur(p)->kind == TK_PIPE) {
            advance(p);
            continue;
        }
        break;
    }
    return a;
}

ParsedUnit *parse_source(const char *source, const char *file) {
    int base_line = diagnostic_register_source(file, source);
    TokenList *tl = lex_source(source, base_line);
    Parser p;
    p.tokens = tl->items;
    p.count = tl->count;
    p.pos = 0;
    p.file = file;
    p.no_do_block = false;
    p.no_bare_symbol = false;
    ParsedUnit *unit = xcalloc(1, sizeof(ParsedUnit));
    skip_newlines(&p);
    while (!at_eof(&p)) {
        if (is_kw(&p, "require", 0)) {
            advance(&p);
            Token *st = expect(&p, TK_STRING, "string path after require");
            if (st->part_count != 1 || st->parts[0].is_expr) {
                perr(&p, "require needs a plain string literal");
            }
            unit_add_require(unit, xstrdup(st->parts[0].text ? st->parts[0].text : ""));
            skip_newlines(&p);
        } else if (is_kw(&p, "module", 0)) {
            (void)parse_module(&p, NULL, unit);
            skip_newlines(&p);
        } else if (is_kw(&p, "extend", 0)) {
            advance(&p);
            for (;;) {
                unit_add_extend(unit, expect_qualified_name(&p, "module name after extend"));
                if (cur(&p)->kind == TK_COMMA) { advance(&p); continue; }
                break;
            }
            skip_newlines(&p);
        } else if (is_kw(&p, "alias", 0)) {
            unit_add_alias(unit, parse_alias(&p));
            skip_newlines(&p);
        } else if (is_kw(&p, "def", 0)) {
            unit_add_function(unit, parse_def(&p, false));
            skip_newlines(&p);
        } else if (cur(&p)->kind == TK_IDENT &&
                   strcmp(cur(&p)->text, "task") == 0 &&
                   (peek(&p, 1)->kind == TK_STRING ||
                    (peek(&p, 1)->kind == TK_COLON && peek(&p, 2)->kind == TK_IDENT))) {
            ModuleDecl *tm = NULL;
            for (int mi = 0; mi < unit->module_count; mi++) {
                if (strcmp(unit->modules[mi]->name, "Tasks") == 0) {
                    tm = unit->modules[mi];
                    break;
                }
            }
            if (tm == NULL) {
                tm = xcalloc(1, sizeof(ModuleDecl));
                tm->name = xstrdup("Tasks");
                tm->line = cur(&p)->line;
                unit_add_module(unit, tm);
            }
            parse_task_macro(&p, tm);
            skip_newlines(&p);
        } else {
            stmt_list_push(&unit->top_stmts, parse_stmt(&p));
            skip_newlines(&p);
        }
    }
    return unit;
}
