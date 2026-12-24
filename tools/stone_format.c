#define _GNU_SOURCE
#include "stone_format.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct SB {
    char *data;
    size_t len;
    size_t cap;
} SB;

static void sb_reserve(SB *b, size_t extra) {
    while (b->len + extra + 1 > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 256;
        b->data = realloc(b->data, b->cap);
        if (!b->data) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    }
}

static void sb_putc(SB *b, char c) {
    sb_reserve(b, 1);
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void sb_put(SB *b, const char *s, size_t n) {
    sb_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_puts(SB *b, const char *s) { sb_put(b, s, strlen(s)); }

static char *sb_take(SB *b) {
    if (!b->data) {
        b->data = calloc(1, 1);
        if (!b->data) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    }
    return b->data;
}

static char *xstrdup(const char *s) {
    char *p = strdup(s ? s : "");
    if (!p) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    return p;
}

typedef enum TokKind {
    TK_WORD,
    TK_NUMBER,
    TK_STRING,
    TK_COMMENT,
    TK_OP,
    TK_PUNCT,
    TK_NEWLINE
} TokKind;

typedef struct Tok {
    TokKind kind;
    char *text;
    int line;      /* 0-based */
    int col;       /* 0-based byte column */
    int end_col;   /* byte column after token on its last line */
} Tok;

typedef struct TokList {
    Tok *items;
    int count;
    int cap;
    bool bad;
} TokList;

static void tok_push(TokList *tl, Tok t) {
    if (tl->count == tl->cap) {
        tl->cap = tl->cap ? tl->cap * 2 : 128;
        tl->items = realloc(tl->items, sizeof(Tok) * (size_t)tl->cap);
        if (!tl->items) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    }
    tl->items[tl->count++] = t;
}

static void toks_free(TokList *tl) {
    for (int i = 0; i < tl->count; i++) free(tl->items[i].text);
    free(tl->items);
    memset(tl, 0, sizeof(*tl));
}

static const char *const PREFIX_KEYWORDS[] = {
    "return", "puts", "yield", "if", "unless", "while", "until", "when", "elsif",
    "else", "case", "in", "do", "then", "and", "or", "not", "rescue", "ensure",
    "begin", "module", "def", "for", "loop", "alias", "extend", "include", "require",
    "raise", "throw", NULL
};

static bool is_prefix_keyword(const char *s) {
    for (int i = 0; PREFIX_KEYWORDS[i]; i++) {
        if (strcmp(s, PREFIX_KEYWORDS[i]) == 0) return true;
    }
    return false;
}

static const char *const SPACE_BEFORE_PAREN_KEYWORDS[] = {
    "if", "unless", "while", "until", "return", "puts", "yield", "when", "elsif",
    "case", "in", "then", "and", "or", "not", "rescue", "ensure", "begin", "for", NULL
};

static bool is_space_before_paren_keyword(const char *s) {
    for (int i = 0; SPACE_BEFORE_PAREN_KEYWORDS[i]; i++) {
        if (strcmp(s, SPACE_BEFORE_PAREN_KEYWORDS[i]) == 0) return true;
    }
    return false;
}

static bool is_binary_op(const char *s) {
    static const char *const ops[] = {
        "==", "!=", "===", "<=>", "<=", ">=", "<<", ">>", "&&", "||",
        "+", "-", "*", "**", "/", "%", "&", "|", "^", "<", ">",
        "=", "+=", "-=", "*=", "**=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=",
        "&&=", "||=", "=>", NULL
    };
    for (int i = 0; ops[i]; i++) {
        if (strcmp(s, ops[i]) == 0) return true;
    }
    return false;
}

static bool ends_operand(const Tok *t) {
    if (!t) return false;
    if (t->kind == TK_NUMBER || t->kind == TK_STRING) return true;
    if (t->kind == TK_WORD) return !is_prefix_keyword(t->text);
    if (t->kind == TK_PUNCT && (strcmp(t->text, ")") == 0 || strcmp(t->text, "]") == 0)) return true;
    return false;
}

static bool token_is_unary(const Tok *cur, const Tok *prev) {
    if (!cur || cur->kind != TK_OP) return false;
    if (strcmp(cur->text, "!") == 0 || strcmp(cur->text, "~") == 0) return true;
    if (strcmp(cur->text, "-") == 0 || strcmp(cur->text, "+") == 0) {
        return !ends_operand(prev);
    }
    return false;
}

static void scan_percent_array(const char *s, size_t *pi, int *pline, int *pcol, bool *bad) {
    size_t i = *pi;
    int line = *pline;
    int col = *pcol;
    i += 3; /* %i[ or %w[ */
    col += 3;
    bool closed = false;
    while (s[i]) {
        char c = s[i];
        if (c == ']') {
            i++;
            col++;
            closed = true;
            break;
        }
        if (c == '\n') {
            line++;
            col = 0;
            i++;
            *bad = true;
            continue;
        }
        i++;
        col++;
    }
    if (!closed) *bad = true;
    *pi = i;
    *pline = line;
    *pcol = col;
}

static void scan_string(const char *s, size_t *pi, int *pline, int *pcol, bool *bad) {
    size_t i = *pi;
    int line = *pline;
    int col = *pcol;
    char quote = s[i];
    i++; /* opening quote */
    col++;
    bool closed = false;
    while (s[i]) {
        char c = s[i];
        if (c == '\\' && s[i + 1]) {
            if (s[i + 1] == '\n') {
                line++;
                col = 0;
            } else {
                col += 2;
            }
            i += 2;
        } else if (c == quote) {
            i++;
            col++;
            closed = true;
            break;
        } else if (quote == '"' && c == '#' && s[i + 1] == '{') {
            i += 2;
            col += 2;
            int depth = 1;
            while (s[i] && depth > 0) {
                if (s[i] == '"' || s[i] == '\'') {
                    scan_string(s, &i, &line, &col, bad);
                } else if (s[i] == '\\' && s[i + 1]) {
                    if (s[i + 1] == '\n') { line++; col = 0; }
                    else col += 2;
                    i += 2;
                } else if (s[i] == '{') {
                    depth++;
                    i++;
                    col++;
                } else if (s[i] == '}') {
                    depth--;
                    i++;
                    col++;
                } else if (s[i] == '\n') {
                    line++;
                    col = 0;
                    i++;
                } else {
                    i++;
                    col++;
                }
            }
            if (depth != 0) *bad = true;
        } else if (quote == '"' && c == '#' && s[i + 1] == '@' &&
                   (isalpha((unsigned char)s[i + 2]) || s[i + 2] == '_')) {
            i += 2;
            col += 2;
            while (isalnum((unsigned char)s[i]) || s[i] == '_') { i++; col++; }
        } else if (c == '\n') {
            line++;
            col = 0;
            i++;
        } else {
            i++;
            col++;
        }
    }
    if (!closed) *bad = true;
    *pi = i;
    *pline = line;
    *pcol = col;
}

static TokList tokenize(const char *src) {
    TokList tl;
    memset(&tl, 0, sizeof(tl));
    size_t slen = strlen(src);
    size_t i = 0;
    int line = 0, col = 0;
    bool block_pipe_open = false;
    while (src[i]) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '\r') {
            i++;
            col++;
            continue;
        }
        if (c == '\n') {
            Tok t = { TK_NEWLINE, xstrdup("\n"), line, col, col + 1 };
            tok_push(&tl, t);
            line++;
            col = 0;
            block_pipe_open = false;
            i++;
            continue;
        }
        if (c == '#') {
            size_t start = i;
            int start_col = col;
            while (src[i] && src[i] != '\n' && src[i] != '\r') { i++; col++; }
            char *txt = strndup(src + start, i - start);
            Tok t = { TK_COMMENT, txt, line, start_col, col };
            tok_push(&tl, t);
            continue;
        }
        if (c == '"' || c == '\'') {
            size_t start = i;
            int start_line = line, start_col = col;
            scan_string(src, &i, &line, &col, &tl.bad);
            char *txt = strndup(src + start, i - start);
            Tok t = { TK_STRING, txt, start_line, start_col, col };
            tok_push(&tl, t);
            continue;
        }
        if (c == '%' && (src[i + 1] == 'i' || src[i + 1] == 'w') && src[i + 2] == '[') {
            size_t start = i;
            int start_line = line, start_col = col;
            scan_percent_array(src, &i, &line, &col, &tl.bad);
            char *txt = strndup(src + start, i - start);
            Tok t = { TK_STRING, txt, start_line, start_col, col };
            tok_push(&tl, t);
            continue;
        }
        if (c == ':' && (isalpha((unsigned char)src[i + 1]) || src[i + 1] == '_') &&
            !(tl.count > 0 && tl.items[tl.count - 1].kind == TK_WORD &&
              tl.items[tl.count - 1].line == line &&
              tl.items[tl.count - 1].end_col == col)) {
            size_t start = i;
            int start_col = col;
            i++;
            col++;
            while (isalnum((unsigned char)src[i]) || src[i] == '_') { i++; col++; }
            if (src[i] == '?') { i++; col++; }
            char *txt = strndup(src + start, i - start);
            Tok t = { TK_STRING, txt, line, start_col, col };
            tok_push(&tl, t);
            continue;
        }
        if (isalpha(c) || c == '_') {
            size_t start = i;
            int start_col = col;
            while (isalnum((unsigned char)src[i]) || src[i] == '_') { i++; col++; }
            if (src[i] == '?') { i++; col++; }
            char *txt = strndup(src + start, i - start);
            Tok t = { TK_WORD, txt, line, start_col, col };
            tok_push(&tl, t);
            continue;
        }
        if (isdigit(c)) {
            size_t start = i;
            int start_col = col;
            while (isdigit((unsigned char)src[i]) || src[i] == '_') { i++; col++; }
            if (src[i] == '.' && isdigit((unsigned char)src[i + 1])) {
                i++; col++;
                while (isdigit((unsigned char)src[i]) || src[i] == '_') { i++; col++; }
            }
            char *txt = strndup(src + start, i - start);
            Tok t = { TK_NUMBER, txt, line, start_col, col };
            tok_push(&tl, t);
            continue;
        }
        if (i + 2 < slen && strncmp(src + i, "...", 3) == 0) {
            Tok t = { TK_PUNCT, xstrdup("..."), line, col, col + 3 };
            tok_push(&tl, t); i += 3; col += 3; continue;
        }
        if (i + 2 < slen) {
            const char *three = src + i;
            static const char *const three_ops[] = {
                "**=", "<=>", "===", "<<=", ">>=", "||=", "&&=", NULL
            };
            bool matched = false;
            for (int k = 0; three_ops[k]; k++) {
                if (strncmp(three, three_ops[k], 3) == 0) {
                    Tok t = { TK_OP, xstrdup(three_ops[k]), line, col, col + 3 };
                    tok_push(&tl, t); i += 3; col += 3; matched = true; break;
                }
            }
            if (matched) continue;
        }
        if (i + 1 < slen) {
            const char *two = src + i;
            if (strncmp(two, "..", 2) == 0 || strncmp(two, "::", 2) == 0) {
                Tok t = { TK_PUNCT, strndup(two, 2), line, col, col + 2 };
                tok_push(&tl, t); i += 2; col += 2; continue;
            }
            static const char *const two_ops[] = {
                "==", "!=", "<=", ">=", "<<", ">>", "&&", "||",
                "+=", "-=", "*=", "**", "/=", "%=", "&=", "|=", "^=",
                "=>", NULL
            };
            bool matched = false;
            for (int k = 0; two_ops[k]; k++) {
                if (strncmp(two, two_ops[k], 2) == 0) {
                    Tok t = { TK_OP, xstrdup(two_ops[k]), line, col, col + 2 };
                    tok_push(&tl, t); i += 2; col += 2; matched = true; break;
                }
            }
            if (matched) continue;
        }
        if (c == '|') {
            bool is_block_pipe = false;
            if (block_pipe_open) {
                block_pipe_open = false;
                is_block_pipe = true;
            } else if (tl.count > 0 && tl.items[tl.count - 1].kind == TK_WORD &&
                       strcmp(tl.items[tl.count - 1].text, "do") == 0 &&
                       tl.items[tl.count - 1].line == line) {
                block_pipe_open = true;
                is_block_pipe = true;
            }
            Tok t = { is_block_pipe ? TK_PUNCT : TK_OP, xstrdup("|"), line, col, col + 1 };
            tok_push(&tl, t);
            i++;
            col++;
            continue;
        }
        const char *ops = "+-*/%<>=!&^~";
        char buf[2] = { (char)c, '\0' };
        if (strchr(ops, (int)c)) {
            Tok t = { TK_OP, xstrdup(buf), line, col, col + 1 };
            tok_push(&tl, t);
        } else {
            Tok t = { TK_PUNCT, xstrdup(buf), line, col, col + 1 };
            tok_push(&tl, t);
        }
        i++;
        col++;
    }
    return tl;
}

static void append_normalized_comment(SB *out, const char *text) {
    size_t len = strlen(text);
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t' || text[len - 1] == '\r')) len--;
    if (len > 0 && text[0] == '#' && len > 1 && text[1] != ' ' && text[1] != '#' && text[1] != '!') {
        sb_putc(out, '#');
        sb_putc(out, ' ');
        sb_put(out, text + 1, len - 1);
    } else {
        sb_put(out, text, len);
    }
}

static bool need_space(const Tok *prev, const Tok *cur, bool prev_unary, bool cur_unary) {
    if (!prev) return false;
    if (cur->kind == TK_COMMENT) return true;
    if (prev->kind == TK_COMMENT) return false;
    const char *p = prev->text;
    const char *c = cur->text;
    if (cur->kind == TK_PUNCT) {
        if (strcmp(c, ",") == 0 || strcmp(c, ")") == 0 || strcmp(c, "]") == 0 ||
            strcmp(c, ".") == 0 || strcmp(c, "::") == 0 || strcmp(c, ";") == 0 ||
            strcmp(c, "..") == 0 || strcmp(c, "...") == 0) {
            return false;
        }
        if (strcmp(c, "(") == 0) {
            if (prev_unary) return false;
            if (prev->kind == TK_WORD && !is_space_before_paren_keyword(p)) return false;
            if (prev->kind == TK_PUNCT && (strcmp(p, "(") == 0 || strcmp(p, "@") == 0 ||
                                           strcmp(p, ".") == 0 || strcmp(p, "::") == 0)) return false;
            return true;
        }
        if (strcmp(c, ":") == 0 || strcmp(c, "?") == 0) return true;
        if (strcmp(c, "@") == 0) {
            if (prev_unary) return false;
            if (prev->kind == TK_PUNCT && (strcmp(p, "(") == 0 || strcmp(p, "@") == 0 ||
                                           strcmp(p, ".") == 0 || strcmp(p, "::") == 0 ||
                                           strcmp(p, "[") == 0)) return false;
            return true;
        }
        if (strcmp(c, "|") == 0) return true;
        if (strcmp(c, "[") == 0) {
            if (prev->kind == TK_WORD && !is_space_before_paren_keyword(p)) return false;
            if (prev->kind == TK_PUNCT && (strcmp(p, "@") == 0 || strcmp(p, "(") == 0 ||
                                           strcmp(p, "[") == 0)) return false;
            return true;
        }
    }
    if (prev->kind == TK_PUNCT) {
        if (strcmp(p, "(") == 0 || strcmp(p, "@") == 0 || strcmp(p, ".") == 0 ||
            strcmp(p, "::") == 0 || strcmp(p, "[") == 0) return false;
        if (strcmp(p, ",") == 0 || strcmp(p, ":") == 0 || strcmp(p, "?") == 0 ||
            strcmp(p, ";") == 0) return true;
        if (strcmp(p, ")") == 0 || strcmp(p, "]") == 0) return true;
        if (strcmp(p, "|") == 0) return true;
    }
    if (cur->kind == TK_OP) {
        if (cur_unary) {
            if (prev->kind == TK_WORD && !ends_operand(prev)) return true;
            if (prev->kind == TK_OP) return true;
            return false;
        }
        return true;
    }
    if (prev->kind == TK_OP) {
        if (prev_unary) return false;
        return true;
    }
    if (prev->kind == TK_WORD || prev->kind == TK_NUMBER || prev->kind == TK_STRING) {
        if (cur->kind == TK_WORD || cur->kind == TK_NUMBER || cur->kind == TK_STRING) return true;
    }
    return false;
}

static void render_tokens(SB *out, Tok **toks, int n, int indent) {
    for (int i = 0; i < indent * 2; i++) sb_putc(out, ' ');
    const Tok *prev = NULL;
    bool prev_unary = false;
    bool pipe_open = false;
    int paren_depth = 0;
    for (int i = 0; i < n; i++) {
        Tok *t = toks[i];
        if (t->kind == TK_COMMENT) {
            if (prev) sb_putc(out, ' ');
            append_normalized_comment(out, t->text);
            break;
        }
        if (t->kind == TK_PUNCT && strcmp(t->text, "|") == 0) {
            if (!pipe_open) {
                if (prev && prev->kind == TK_WORD && strcmp(prev->text, "do") == 0) {
                    sb_putc(out, ' ');
                    sb_putc(out, '|');
                    pipe_open = true;
                } else {
                    if (prev) sb_putc(out, ' ');
                    sb_putc(out, '|');
                }
            } else {
                sb_putc(out, '|');
                pipe_open = false;
            }
            prev = t;
            prev_unary = false;
            continue;
        }
        bool cur_unary = token_is_unary(t, prev);
        bool sp = false;
        if (prev) {
            if (prev->kind == TK_PUNCT && strcmp(prev->text, "|") == 0) {
                sp = !pipe_open;
            } else {
                sp = need_space(prev, t, prev_unary, cur_unary);
            }
        }
        if (t->kind == TK_PUNCT && strcmp(t->text, ":") == 0 &&
            prev && prev->kind == TK_WORD && prev->end_col == t->col) {
            sp = false;
        }
        if (sp) sb_putc(out, ' ');
        sb_puts(out, t->text);
        if (t->kind == TK_PUNCT && strcmp(t->text, "(") == 0) paren_depth++;
        else if (t->kind == TK_PUNCT && strcmp(t->text, ")") == 0 && paren_depth > 0) paren_depth--;
        prev = t;
        prev_unary = cur_unary;
    }
}

static int next_level_for_line(Tok **toks, int n, int level, int *display_out) {
    const char *first_word = NULL;
    for (int i = 0; i < n; i++) {
        if (toks[i]->kind == TK_WORD) { first_word = toks[i]->text; break; }
        if (toks[i]->kind != TK_COMMENT) break;
    }
    bool starts_closer = first_word && strcmp(first_word, "end") == 0;
    bool starts_branch = first_word && (strcmp(first_word, "else") == 0 ||
                                        strcmp(first_word, "elsif") == 0 ||
                                        strcmp(first_word, "when") == 0 ||
                                        strcmp(first_word, "rescue") == 0 ||
                                        strcmp(first_word, "ensure") == 0);
    int display = level;
    if ((starts_closer || starts_branch) && display > 0) display--;
    *display_out = display;

    int opens = 0, ends = 0;
    bool first_is_loop = first_word && (strcmp(first_word, "while") == 0 ||
                         strcmp(first_word, "until") == 0 || strcmp(first_word, "for") == 0 ||
                         strcmp(first_word, "loop") == 0);
    for (int i = 0; i < n; i++) {
        Tok *t = toks[i];
        if (t->kind != TK_WORD) continue;
        const char *w = t->text;
        bool prev_eq_or_paren = false;
        if (i > 0) {
            Tok *pt = toks[i - 1];
            if (pt->kind == TK_OP && strcmp(pt->text, "=") == 0) prev_eq_or_paren = true;
            if (pt->kind == TK_PUNCT && strcmp(pt->text, "(") == 0) prev_eq_or_paren = true;
        }
        if (strcmp(w, "end") == 0) {
            ends++;
        } else if (strcmp(w, "module") == 0) {
            opens++;
        } else if (strcmp(w, "def") == 0) {
            bool is_abstract = false;
            for (int k = i - 1; k >= 0; k--) {
                if (toks[k]->kind != TK_WORD) continue;
                const char *pw = toks[k]->text;
                if (strcmp(pw, "private") == 0 || strcmp(pw, "public") == 0 ||
                    strcmp(pw, "protected") == 0) continue;
                if (strcmp(pw, "abstract") == 0) is_abstract = true;
                break;
            }
            if (!is_abstract) opens++;
        } else if (strcmp(w, "if") == 0 || strcmp(w, "unless") == 0 ||
                   strcmp(w, "while") == 0 || strcmp(w, "until") == 0 ||
                   strcmp(w, "for") == 0 || strcmp(w, "case") == 0 ||
                   strcmp(w, "begin") == 0 || strcmp(w, "loop") == 0) {
            if (i == 0 || prev_eq_or_paren ||
                (strcmp(w, "begin") == 0 && prev_eq_or_paren)) {
                opens++;
            }
        } else if (strcmp(w, "do") == 0) {
            if (!first_is_loop) opens++;
        }
    }
    if (starts_closer) {
        if (ends > 0) ends--;
    }
    int next = display + opens - ends;
    if (starts_branch) next++;
    if (next < 0) next = 0;
    return next;
}

static bool line_is_blank(const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r') return false;
    }
    return true;
}

static size_t line_indent_width(const char *s, size_t len) {
    size_t i = 0, w = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) {
        w += s[i] == '\t' ? 4 : 1;
        i++;
    }
    return w;
}

static bool line_is_comment_only(const char *s, size_t len) {
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    return i < len && s[i] == '#';
}

static bool word_equals(const char *s, size_t len, const char *w) {
    return strlen(w) == len && strncmp(s, w, len) == 0;
}

/* Returns the first word span after leading indentation (start and byte length). */
static bool line_first_word(const char *s, size_t len, size_t *out_start, size_t *out_len) {
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i >= len || s[i] == '#') return false;
    size_t start = i;
    while (i < len && (isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '?' || s[i] == '!')) i++;
    if (i == start) return false;
    *out_start = start;
    *out_len = i - start;
    return true;
}

/* Early return/raise/loop-control statement that ends a path through a block. */
static bool line_is_guard_clause(const char *s, size_t len) {
    size_t start = 0, wl = 0;
    if (!line_first_word(s, len, &start, &wl)) return false;
    static const char *const guards[] = {
        "return", "raise", "panic", "break", "continue", "next", "redo", NULL
    };
    for (int i = 0; guards[i]; i++) {
        if (word_equals(s + start, wl, guards[i])) return true;
    }
    return false;
}

/* Closing/branch keywords that legitimately follow a guard clause without a blank line. */
static bool line_closes_or_branches(const char *s, size_t len) {
    size_t start = 0, wl = 0;
    if (!line_first_word(s, len, &start, &wl)) return false;
    static const char *const closers[] = {
        "end", "else", "elsif", "when", "rescue", "ensure", NULL
    };
    for (int i = 0; closers[i]; i++) {
        if (word_equals(s + start, wl, closers[i])) return true;
    }
    return false;
}

/* Lines that may repeat consecutively for structural reasons. */
static bool line_is_repeat_safe(const char *s, size_t len) {
    size_t a = 0, b = len;
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
    if (a >= b || s[a] == '#') return true;
    size_t fw_start = 0, fw_len = 0;
    if (line_first_word(s, len, &fw_start, &fw_len) &&
        word_equals(s + fw_start, fw_len, "yield")) {
        return true;
    }
    if (strstr(s, "\"<") != NULL) return true;
    if (line_closes_or_branches(s, len)) return true;
    bool punctuation_only = true;
    for (size_t i = a; i < b; i++) {
        char c = s[i];
        if (c != ']' && c != '}' && c != ')' && c != ',' && c != ';') {
            punctuation_only = false;
            break;
        }
    }
    return punctuation_only;
}

/* Returns true when a guard clause at lines[i] must be followed by a blank line
 * before lines[i + 1]. */
static bool line_needs_blank_after(const char *s, size_t len,
                                   const char *next, size_t next_len) {
    if (!line_is_guard_clause(s, len)) return false;
    if (line_is_blank(next, next_len)) return false;
    if (line_indent_width(s, len) != line_indent_width(next, next_len)) return false;
    if (line_closes_or_branches(next, next_len)) return false;
    return true;
}

/* A declaration block starts with module / def / abstract def / visibility def. */
static bool line_is_declaration(const char *s, size_t len) {
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    bool saw_prefix = false;
    while (i < len) {
        size_t start = i;
        while (i < len && (isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '?' || s[i] == '!')) i++;
        if (i == start) return false;
        size_t wl = i - start;
        const char *w = s + start;
        if (word_equals(w, wl, "module") || word_equals(w, wl, "def")) {
            if (i < len && s[i] != ' ' && s[i] != '\t') return false;
            if (word_equals(w, wl, "module") && saw_prefix) return false;
            return true;
        }
        if (word_equals(w, wl, "private") || word_equals(w, wl, "public") ||
            word_equals(w, wl, "protected") || word_equals(w, wl, "abstract")) {
            saw_prefix = true;
            while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
            continue;
        }
        return false;
    }
    return false;
}

static char **split_source_lines(const char *src, size_t **lens_out, int *count_out) {
    int cap = 8, n = 0;
    char **lines = malloc(sizeof(char *) * (size_t)cap);
    size_t *lens = malloc(sizeof(size_t) * (size_t)cap);
    if (!lines || !lens) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    const char *p = src;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0 && p[len - 1] == '\r') len--;
        if (n == cap) {
            cap *= 2;
            lines = realloc(lines, sizeof(char *) * (size_t)cap);
            lens = realloc(lens, sizeof(size_t) * (size_t)cap);
            if (!lines || !lens) { fputs("stone_format: out of memory\n", stderr); exit(1); }
        }
        lines[n] = strndup(p, len);
        lens[n] = len;
        n++;
        if (!nl) break;
        p = nl + 1;
    }
    if (n == 0) { free(lines); free(lens); lines = NULL; lens = NULL; }
    *lens_out = lens;
    *count_out = n;
    return lines;
}

static void free_source_lines(char **lines, int n) {
    for (int i = 0; i < n; i++) free(lines[i]);
    free(lines);
}

static char *apply_blank_lines(const char *text) {
    size_t *lens = NULL;
    int n = 0;
    char **lines = split_source_lines(text, &lens, &n);
    if (n == 0 || !lines) return xstrdup(text);
    bool *insert = calloc((size_t)n, sizeof(bool));
    if (!insert) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    for (int i = 0; i < n; i++) {
        if (line_is_declaration(lines[i], lens[i])) {
            size_t indent = line_indent_width(lines[i], lens[i]);
            int j = i;
            while (j > 0 && line_is_comment_only(lines[j - 1], lens[j - 1]) &&
                   line_indent_width(lines[j - 1], lens[j - 1]) == indent) {
                j--;
            }
            if (j > 0 && !line_is_blank(lines[j - 1], lens[j - 1])) insert[j] = true;
        }
        if (i + 1 < n && line_needs_blank_after(lines[i], lens[i], lines[i + 1], lens[i + 1])) {
            insert[i + 1] = true;
        }
    }
    SB out;
    memset(&out, 0, sizeof(out));
    for (int i = 0; i < n; i++) {
        if (insert[i]) sb_putc(&out, '\n');
        sb_puts(&out, lines[i]);
        sb_putc(&out, '\n');
    }
    free(insert);
    free_source_lines(lines, n);
    free(lens);
    return sb_take(&out);
}

char *stone_format_source(const char *source) {
    if (!source) return xstrdup("");
    TokList tl = tokenize(source);
    if (tl.bad) {
        toks_free(&tl);
        return xstrdup(source);
    }
    SB out;
    memset(&out, 0, sizeof(out));
    int level = 0;
    bool have_output = false;
    bool blank_pending = false;
    Tok **line = NULL;
    int line_count = 0, line_cap = 0;

    for (int i = 0; i <= tl.count; i++) {
        bool flush = (i == tl.count) || tl.items[i].kind == TK_NEWLINE;
        if (!flush) {
            if (line_count == line_cap) {
                line_cap = line_cap ? line_cap * 2 : 32;
                line = realloc(line, sizeof(Tok *) * (size_t)line_cap);
                if (!line) { fputs("stone_format: out of memory\n", stderr); exit(1); }
            }
            line[line_count++] = &tl.items[i];
            continue;
        }
        if (line_count == 0) {
            blank_pending = true;
        } else {
            if (have_output && blank_pending) sb_putc(&out, '\n');
            blank_pending = false;
            int display = level;
            int next = next_level_for_line(line, line_count, level, &display);
            render_tokens(&out, line, line_count, display);
            sb_putc(&out, '\n');
            have_output = true;
            level = next;
        }
        line_count = 0;
    }
    free(line);
    toks_free(&tl);
    char *base = sb_take(&out);
    char *result = apply_blank_lines(base);
    free(base);
    return result;
}

/* ------------------------------------------------------------------ */
/* Linter                                                              */
/* ------------------------------------------------------------------ */

typedef struct DiagVec {
    StoneLintDiag *items;
    int count;
    int cap;
} DiagVec;

static void diag_push(DiagVec *v, int line, int col, int len, const char *code, const char *msg) {
    if (v->count == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 16;
        v->items = realloc(v->items, sizeof(StoneLintDiag) * (size_t)v->cap);
        if (!v->items) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    }
    StoneLintDiag d;
    d.line = line;
    d.col = col;
    d.len = len;
    d.severity = 2;
    d.code = code;
    d.message = xstrdup(msg);
    v->items[v->count++] = d;
}

static int diag_cmp(const void *a, const void *b) {
    const StoneLintDiag *da = a;
    const StoneLintDiag *db = b;
    if (da->line != db->line) return da->line - db->line;
    if (da->col != db->col) return da->col - db->col;
    return strcmp(da->code, db->code);
}

static bool is_snake_case_name(const char *s) {
    size_t n = strlen(s);
    if (n > 0 && (s[n - 1] == '?' || s[n - 1] == '!')) n--;
    if (n == 0) return true;
    if (!(islower((unsigned char)s[0]) || s[0] == '_')) return false;
    for (size_t i = 1; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(islower(c) || isdigit(c) || c == '_')) return false;
    }
    return true;
}

static bool is_camel_case_segment(const char *s) {
    if (!s || !*s) return true;
    if (!isupper((unsigned char)s[0])) return false;
    for (size_t i = 1; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '_')) return false;
    }
    return true;
}

static bool is_space_after_keyword(const char *s) {
    static const char *const kws[] = {
        "if", "unless", "while", "until", "return", "puts", "yield", "when", "elsif",
        "case", "in", "rescue", "ensure", "then", "for", "include", "extend", "alias",
        "require", "module", NULL
    };
    for (int i = 0; kws[i]; i++) {
        if (strcmp(s, kws[i]) == 0) return true;
    }
    return false;
}

static bool is_condition_op(const char *s) {
    static const char *const ops[] = {
        "==", "!=", "===", "<=>", "<=", ">=", "<", ">", "&&", "||", "!", NULL
    };
    for (int i = 0; ops[i]; i++) {
        if (strcmp(s, ops[i]) == 0) return true;
    }
    return false;
}

static bool is_assignment_op(const char *s) {
    static const char *const ops[] = {
        "=", "+=", "-=", "*=", "**=", "/=", "%=", "&=", "|=", "^=",
        "<<=", ">>=", "&&=", "||=", NULL
    };
    for (int i = 0; ops[i]; i++) {
        if (strcmp(s, ops[i]) == 0) return true;
    }
    return false;
}

static bool comparison_after_keyword(const TokList *tl, int kw_index, int *var_index) {
    int line = tl->items[kw_index].line;
    int a = kw_index + 1, op = kw_index + 2, lit = kw_index + 3, after = kw_index + 4;
    if (lit >= tl->count) return false;
    if (tl->items[a].line != line || tl->items[a].kind != TK_WORD) return false;
    if (tl->items[op].line != line || tl->items[op].kind != TK_OP ||
        strcmp(tl->items[op].text, "==") != 0) return false;
    if (tl->items[lit].line != line) return false;
    if (!(tl->items[lit].kind == TK_STRING || tl->items[lit].kind == TK_NUMBER ||
          tl->items[lit].kind == TK_WORD)) return false;
    if (after < tl->count && tl->items[after].line == line &&
        tl->items[after].kind != TK_NEWLINE && tl->items[after].kind != TK_COMMENT) {
        return false;
    }
    if (var_index) *var_index = a;
    return true;
}

static int source_line_trimmed_chars(const char *source, int target_line) {
    int line = 0;
    const char *p = source;
    while (*p && line < target_line) {
        if (*p == '\n') line++;
        p++;
    }
    if (line < target_line) return 0;
    const char *e = p;
    while (*e && *e != '\n') e++;
    while (p < e && (*p == ' ' || *p == '\t')) p++;
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    int count = 0;
    for (const char *q = p; q < e; q++) {
        if ((((unsigned char)*q) & 0xC0) != 0x80) count++;
    }
    return count;
}

static bool condition_starts_negated(const TokList *tl, int kw_index) {
    int j = kw_index + 1;
    if (j >= tl->count) return false;
    int line = tl->items[kw_index].line;
    if (tl->items[j].line != line) return false;
    if (tl->items[j].kind == TK_PUNCT && strcmp(tl->items[j].text, "(") == 0) {
        j++;
        if (j >= tl->count || tl->items[j].line != line) return false;
    }
    return tl->items[j].kind == TK_OP && strcmp(tl->items[j].text, "!") == 0;
}

static bool is_identical_operand_op(const char *s) {
    static const char *const ops[] = {
        "==", "!=", "===", "<=>", "<=", ">=", "<<", ">>", "<", ">", "&&", "||",
        "+", "-", "*", "**", "/", "%", "&", "|", "^", NULL
    };
    for (int i = 0; ops[i]; i++) {
        if (strcmp(s, ops[i]) == 0) return true;
    }
    return false;
}

typedef enum MetricBlockKind {
    MB_MODULE,
    MB_DEF,
    MB_IF,
    MB_UNLESS,
    MB_WHILE,
    MB_UNTIL,
    MB_FOR,
    MB_CASE,
    MB_BEGIN,
    MB_LOOP,
    MB_DO
} MetricBlockKind;

typedef struct MetricFrame {
    MetricBlockKind kind;
    int line;
    int col;
    int name_len;
    int param_count;
    int code_lines;
    int complexity;
    int body_lines;
    bool has_branch;
    bool negated;
    bool expression;
    bool cmp_warned;
    char *cmp_var;
    int cmp_line;
    int cmp_col;
    int cmp_len;
    int body_line;
    int assigns;
    int conditions;
    int branches;
    int module_children;
    const char **locals;
    int local_count;
    int local_cap;
} MetricFrame;

static MetricFrame *active_def_frame(MetricFrame *frames, int count) {
    for (int i = count - 1; i >= 0; i--) {
        if (frames[i].kind == MB_DEF) return &frames[i];
    }
    return NULL;
}

static void push_metric_frame(MetricFrame **frames, int *count, int *cap, MetricFrame f) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 16;
        *frames = realloc(*frames, sizeof(MetricFrame) * (size_t)*cap);
        if (!*frames) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    }
    (*frames)[(*count)++] = f;
}

static void metric_add_local(MetricFrame *f, const char *name) {
    for (int i = 0; i < f->local_count; i++) {
        if (strcmp(f->locals[i], name) == 0) return;
    }
    if (f->local_count == f->local_cap) {
        f->local_cap = f->local_cap ? f->local_cap * 2 : 8;
        f->locals = realloc(f->locals, sizeof(const char *) * (size_t)f->local_cap);
        if (!f->locals) { fputs("stone_format: out of memory\n", stderr); exit(1); }
    }
    f->locals[f->local_count++] = name;
}

static bool metric_has_local(const MetricFrame *f, const char *name) {
    for (int i = 0; i < f->local_count; i++) {
        if (strcmp(f->locals[i], name) == 0) return true;
    }
    return false;
}

static void metric_free_frame(MetricFrame *f) {
    free(f->locals);
    free(f->cmp_var);
    f->cmp_var = NULL;
    f->locals = NULL;
    f->local_count = 0;
}

static int line_code_chars(const char *line, size_t len) {
    int count = 0;
    bool in_str = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)line[i];
        if (in_str) {
            if (c == '\\' && i + 1 < len) {
                i++;
                continue;
            }
            if (c == '"') {
                in_str = false;
                count++;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
            count++;
            continue;
        }
        if ((c & 0xC0) != 0x80) count++;
    }
    return count;
}

static bool linter_in_type_method_at(const TokList *tl, int idx) {
    int def_i = -1;
    for (int k = idx - 1; k >= 0; k--) {
        if (tl->items[k].kind == TK_WORD && strcmp(tl->items[k].text, "def") == 0) {
            def_i = k;
            break;
        }
    }
    if (def_i < 0) return false;
    if (!(def_i + 2 < tl->count &&
          tl->items[def_i + 1].kind == TK_WORD &&
          strcmp(tl->items[def_i + 1].text, "self") == 0 &&
          tl->items[def_i + 2].kind == TK_PUNCT &&
          strcmp(tl->items[def_i + 2].text, ".") == 0)) {
        return false;
    }
    int def_col = tl->items[def_i].col;
    for (int k = def_i + 1; k < idx; k++) {
        if (tl->items[k].kind == TK_WORD && strcmp(tl->items[k].text, "end") == 0 &&
            tl->items[k].col <= def_col) {
            return false;
        }
    }
    return true;
}

static size_t line_rtrim_len(const char *s, size_t len) {
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r')) len--;
    return len;
}

static bool lint_rule_disabled(const char *source, const char *rule) {
    if (!source || !rule) return false;
    const char *p = source;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        const char *q = p;
        while (q < p + len && (*q == ' ' || *q == '\t')) q++;
        if (q < p + len && *q == '#') {
            const char *marker = strstr(q, "stonefmt: disable");
            if (marker && marker < p + len) {
                const char *hit = strstr(marker, rule);
                if ((hit && hit < p + len) || strstr(marker, "all")) return true;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return false;
}

static void lint_source_lines(DiagVec *v, const char *source) {
    size_t *lens = NULL;
    int n = 0;
    char **lines = split_source_lines(source, &lens, &n);
    if (n == 0 || !lines) return;
    for (int i = 0; i < n; i++) {
        if (line_is_declaration(lines[i], lens[i])) {
            size_t indent = line_indent_width(lines[i], lens[i]);
            int j = i;
            while (j > 0 && line_is_comment_only(lines[j - 1], lens[j - 1]) &&
                   line_indent_width(lines[j - 1], lens[j - 1]) == indent) {
                j--;
            }
            if (j > 0 && !line_is_blank(lines[j - 1], lens[j - 1])) {
                diag_push(v, i, (int)indent, 1, "Layout/EmptyLineBetweenDefs",
                          "add an empty line between methods or modules");
            }
        }
        if (i > 0 && !line_is_repeat_safe(lines[i], lens[i]) &&
            !line_is_repeat_safe(lines[i - 1], lens[i - 1])) {
            size_t cur_len = line_rtrim_len(lines[i], lens[i]);
            size_t prev_len = line_rtrim_len(lines[i - 1], lens[i - 1]);
            if (cur_len > 0 && cur_len == prev_len &&
                memcmp(lines[i], lines[i - 1], cur_len) == 0) {
                bool already_reported = false;
                if (i >= 2 && !line_is_repeat_safe(lines[i - 2], lens[i - 2])) {
                    size_t prev2_len = line_rtrim_len(lines[i - 2], lens[i - 2]);
                    already_reported = prev2_len == prev_len &&
                        memcmp(lines[i - 2], lines[i - 1], prev2_len) == 0;
                }
                if (!already_reported) {
                    size_t indent = line_indent_width(lines[i], lens[i]);
                    diag_push(v, i, (int)indent, (int)(cur_len - indent),
                              "Lint/ConsecutiveDuplicateLines",
                              "duplicate consecutive line");
                }
            }
        }
        if (i + 1 < n &&
            line_needs_blank_after(lines[i], lens[i], lines[i + 1], lens[i + 1])) {
            size_t indent = line_indent_width(lines[i], lens[i]);
            diag_push(v, i, (int)indent, 1, "Layout/EmptyLineAfterGuardClause",
                      "add an empty line after a guard clause");
        }
    }
    free_source_lines(lines, n);
    free(lens);
}

StoneLintDiag *stone_lint_source(const char *source, int *out_count) {
    DiagVec v;
    memset(&v, 0, sizeof(v));
    const char *metrics_env = getenv("STONE_LINT_METRICS");
    bool metrics_enabled = metrics_env != NULL && metrics_env[0] != '\0' && strcmp(metrics_env, "0") != 0;
    if (!source) { if (out_count) *out_count = 0; return NULL; }
    int blank_run = 0;
    int last_nonblank = -1;
    bool has_nonblank = false;
    bool prev_continues = false;
    int line_no = 0;
    const char *p = source;
    while (*p || line_no == 0) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        bool has_cr = len > 0 && p[len - 1] == '\r';
        size_t content_len = has_cr ? len - 1 : len;
        char *line = strndup(p, content_len);
        if (has_cr) diag_push(&v, line_no, (int)(content_len > 0 ? content_len - 1 : 0), 1,
                              "Layout/EndOfLine", "CRLF line endings are not allowed");
        size_t trail = content_len;
        while (trail > 0 && (line[trail - 1] == ' ' || line[trail - 1] == '\t')) trail--;
        if (trail < content_len) {
            diag_push(&v, line_no, (int)trail, (int)(content_len - trail),
                      "Layout/TrailingWhitespace", "trailing whitespace");
        }
        size_t lead = 0;
        while (lead < content_len && (line[lead] == ' ' || line[lead] == '\t')) {
            if (line[lead] == '\t') {
                diag_push(&v, line_no, 0, (int)(lead + 1), "Layout/Tab", "tab used in indentation");
                break;
            }
            lead++;
        }
        if (lead > 0 && line[0] == ' ' && (lead % 2) != 0 && !prev_continues) {
            diag_push(&v, line_no, 0, (int)lead, "Layout/IndentationWidth",
                      "indentation width is not a multiple of 2 spaces");
        }
        /* Record whether this line leaves an expression open (e.g. trailing
         * comma in a multiline call/definition), so the next line's
         * continuation indentation is not reported as a block indentation
         * error. */
        prev_continues = false;
        for (size_t i = content_len; i > 0; i--) {
            char ch = line[i - 1];
            if (ch == ' ' || ch == '\t' || ch == '\r') continue;
            if (ch == ',' || ch == '(' || ch == '[' || ch == '{' ||
                ch == '+' || ch == '-' || ch == '*' || ch == '/' ||
                ch == '=' || ch == '>' || ch == '<' || ch == '&' ||
                ch == '|' || ch == '.') {
                prev_continues = true;
            }
            break;
        }
        bool blank = true;
        for (size_t i = 0; i < content_len; i++) {
            if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r') { blank = false; break; }
        }
        if (blank) {
            blank_run++;
            if (blank_run > 1) {
                diag_push(&v, line_no, 0, 1, "Layout/EmptyLines", "extra blank line");
            }
        } else {
            blank_run = 0;
            has_nonblank = true;
            last_nonblank = line_no;
        }
        bool has_string_literal = memchr(line, '"', content_len) != NULL || memchr(line, '\'', content_len) != NULL;
        if (!has_string_literal) {
            int code_chars = line_code_chars(line, content_len);
            if (code_chars > 120) {
                char msg[160];
                snprintf(msg, sizeof(msg),
                         "line is too long (%d > 120 characters)", code_chars);
                diag_push(&v, line_no, 0, (int)content_len, "Layout/LineLength", msg);
            }
        }
        free(line);
        line_no++;
        if (!nl) break;
        p = nl + 1;
        if (*p == '\0') break;
    }
    if (has_nonblank && last_nonblank + 1 < line_no) {
        diag_push(&v, last_nonblank + 1, 0, 1, "Layout/TrailingEmptyLines",
                  "trailing blank line");
    }
    size_t n = strlen(source);
    if (n > 0 && source[n - 1] != '\n') {
        const char *last = strrchr(source, '\n');
        int last_line = 0;
        for (const char *q = source; q < source + n; q++) if (*q == '\n') last_line++;
        int col = last ? (int)((source + n) - (last + 1)) : (int)n;
        diag_push(&v, last_line, col, 1, "Layout/EndOfFileNewline",
                  "missing newline at end of file");
    }

    lint_source_lines(&v, source);
    TokList tl = tokenize(source);
    const Tok *prev = NULL;
    bool pipe_open = false;
    for (int i = 0; i < tl.count; i++) {
        Tok *t = &tl.items[i];
        if (t->kind == TK_NEWLINE) {
            prev = NULL;
            pipe_open = false;
            continue;
        }
        if (t->kind == TK_COMMENT) {
            if (prev && prev->line == t->line && prev->end_col == t->col) {
                diag_push(&v, t->line, t->col, 1, "Layout/SpaceBeforeComment",
                          "space missing before comment");
            }
            if (t->text[0] == '#' && t->text[1] != '\0' && t->text[1] != ' ' &&
                t->text[1] != '#' && t->text[1] != '!') {
                diag_push(&v, t->line, t->col + 1, 1, "Layout/LeadingCommentSpace",
                          "missing space after #");
            }
            size_t k = 1;
            while (t->text[k] == ' ' || t->text[k] == '\t') k++;
            if (t->text[k] == '\0') {
                diag_push(&v, t->line, t->col, 1, "Layout/EmptyComment", "empty comment");
            }
            prev = NULL;
            pipe_open = false;
            continue;
        }
        if (t->kind == TK_PUNCT && strcmp(t->text, ";") == 0) {
            diag_push(&v, t->line, t->col, 1, "Style/Semicolon",
                      "avoid semicolons; use one statement per line");
        }
        if (prev && prev->line == t->line) {
            int gap = t->col - prev->end_col;
            if (t->kind != TK_COMMENT && gap > 1) {
                char msg[64];
                snprintf(msg, sizeof(msg), "unnecessary spacing detected (%d spaces)", gap);
                diag_push(&v, t->line, prev->end_col, gap - 1, "Layout/ExtraSpacing", msg);
            }
            if (t->kind == TK_PUNCT && strcmp(t->text, ",") == 0 && gap > 0) {
                diag_push(&v, t->line, prev->end_col, gap, "Layout/SpaceBeforeComma",
                          "space before comma detected");
            }
            if (prev->kind == TK_PUNCT && strcmp(prev->text, ":") == 0 && gap == 0) {
                diag_push(&v, t->line, t->col, 1, "Layout/SpaceAfterColon",
                          "space missing after colon");
            }
            bool keyword_is_name = false;
            if (i >= 2) {
                const Tok *p1 = &tl.items[i - 1];
                const Tok *p2 = &tl.items[i - 2];
                (void)p1;
                if (p2->kind == TK_WORD && strcmp(p2->text, "def") == 0) keyword_is_name = true;
                if (p2->kind == TK_PUNCT && (strcmp(p2->text, ".") == 0 || strcmp(p2->text, "::") == 0)) {
                    keyword_is_name = true;
                }
            }
            if (!keyword_is_name && prev->kind == TK_WORD && is_space_after_keyword(prev->text) && gap == 0) {
                char msg[96];
                snprintf(msg, sizeof(msg), "space missing after keyword '%s'", prev->text);
                diag_push(&v, t->line, prev->col, (int)strlen(prev->text),
                          "Layout/SpaceAfterKeyword", msg);
            }
            if (t->kind == TK_PUNCT && strcmp(t->text, ")") == 0 && gap > 0) {
                diag_push(&v, t->line, prev->end_col, gap, "Layout/SpaceInsideParens",
                          "space inside parentheses detected");
            }
        }
        if (t->kind == TK_PUNCT && strcmp(t->text, "(") == 0 && i + 1 < tl.count &&
            tl.items[i + 1].line == t->line && tl.items[i + 1].kind != TK_COMMENT &&
            tl.items[i + 1].col > t->end_col) {
            diag_push(&v, t->line, t->end_col, tl.items[i + 1].col - t->end_col,
                      "Layout/SpaceInsideParens", "space inside parentheses detected");
        }
        if (t->kind == TK_PUNCT && strcmp(t->text, "|") == 0) {
            if (!pipe_open) {
                if (prev && prev->kind == TK_WORD && strcmp(prev->text, "do") == 0 &&
                    prev->line == t->line) {
                    if (prev->end_col == t->col) {
                        diag_push(&v, t->line, t->col, 1, "Layout/SpaceAroundBlockParameters",
                                  "space missing before block parameters");
                    }
                    pipe_open = true;
                    if (i + 1 < tl.count && tl.items[i + 1].line == t->line &&
                        tl.items[i + 1].kind != TK_COMMENT &&
                        tl.items[i + 1].col > t->end_col) {
                        diag_push(&v, t->line, t->end_col,
                                  tl.items[i + 1].col - t->end_col,
                                  "Layout/SpaceAroundBlockParameters",
                                  "space inside block parameter pipes detected");
                    }
                }
            } else {
                if (prev && prev->line == t->line && prev->end_col < t->col) {
                    diag_push(&v, t->line, prev->end_col, t->col - prev->end_col,
                              "Layout/SpaceAroundBlockParameters",
                              "space inside block parameter pipes detected");
                }
                pipe_open = false;
            }
        }
        bool unary = token_is_unary(t, prev);
        bool keyword_star = t->kind == TK_OP && strcmp(t->text, "*") == 0 &&
            i + 1 < tl.count && tl.items[i + 1].kind == TK_PUNCT &&
            (strcmp(tl.items[i + 1].text, ",") == 0 || strcmp(tl.items[i + 1].text, ")") == 0) &&
            (prev == NULL || (prev->kind == TK_PUNCT &&
             (strcmp(prev->text, ",") == 0 || strcmp(prev->text, "(") == 0)));
        if (t->kind == TK_PUNCT && strcmp(t->text, ",") == 0) {
            if (i + 1 < tl.count && tl.items[i + 1].line == t->line &&
                tl.items[i + 1].kind != TK_COMMENT &&
                tl.items[i + 1].kind != TK_NEWLINE &&
                !(tl.items[i + 1].kind == TK_PUNCT && strcmp(tl.items[i + 1].text, ")") == 0) &&
                tl.items[i + 1].col == t->end_col) {
                diag_push(&v, t->line, t->col, 1, "Layout/SpaceAfterComma",
                          "space missing after comma");
            }
        }
        if (t->kind == TK_OP && is_binary_op(t->text) && !unary && !keyword_star) {
            if (prev && prev->line == t->line && prev->end_col < t->col &&
                prev->kind != TK_COMMENT) {
                /* Whitespace existed on the same line. */
            } else if (prev && prev->line == t->line && prev->end_col == t->col) {
                char msg[96];
                snprintf(msg, sizeof(msg), "space missing before operator '%s'", t->text);
                diag_push(&v, t->line, t->col, (int)strlen(t->text),
                          "Layout/SpaceAroundOperators", msg);
            }
            if (i + 1 < tl.count && tl.items[i + 1].line == t->line &&
                tl.items[i + 1].kind != TK_COMMENT &&
                tl.items[i + 1].kind != TK_NEWLINE &&
                tl.items[i + 1].col == t->end_col) {
                char msg[96];
                snprintf(msg, sizeof(msg), "space missing after operator '%s'", t->text);
                diag_push(&v, t->line, t->col, (int)strlen(t->text),
                          "Layout/SpaceAroundOperators", msg);
            }
        }
        prev = t;
    }

    for (int i = 0; i < tl.count; i++) {
        Tok *t = &tl.items[i];
        if (t->kind == TK_NUMBER) {
            const char *s = t->text;
            int digits = 0;
            bool has_dot = strchr(s, '.') != NULL;
            bool has_us = strchr(s, '_') != NULL;
            for (const char *q = s; *q; q++) if (isdigit((unsigned char)*q)) digits++;
            if (!has_dot && !has_us && digits >= 5) {
                diag_push(&v, t->line, t->col, (int)strlen(t->text), "Style/NumericLiterals",
                          "use underscores in long numbers");
            }
            continue;
        }
        if (t->kind == TK_OP) {
            if (is_identical_operand_op(t->text) && i > 0 && i + 1 < tl.count) {
                Tok *a = &tl.items[i - 1];
                Tok *b = &tl.items[i + 1];
                bool operand_a = a->kind == TK_WORD || a->kind == TK_NUMBER || a->kind == TK_STRING;
                bool operand_b = b->kind == TK_WORD || b->kind == TK_NUMBER || b->kind == TK_STRING;
                bool left_standalone = !(i >= 2 && tl.items[i - 2].kind == TK_OP);
                bool right_standalone = !(i + 2 < tl.count && tl.items[i + 2].kind == TK_OP &&
                                          tl.items[i + 2].line == t->line);
                if (a->line == t->line && b->line == t->line && operand_a && operand_b &&
                    left_standalone && right_standalone &&
                    strcmp(a->text, b->text) == 0) {
                    diag_push(&v, t->line, t->col, (int)strlen(t->text),
                              "Lint/BinaryOperatorWithIdenticalOperands",
                              "binary operator has identical operands");
                }
            }
            continue;
        }
        if (t->kind != TK_WORD) continue;
        const char *w = t->text;
        if (strcmp(w, "def") == 0) {
            int j = i + 1;
            if (j + 1 < tl.count && tl.items[j].kind == TK_WORD &&
                strcmp(tl.items[j].text, "self") == 0 &&
                tl.items[j + 1].line == t->line && tl.items[j + 1].kind == TK_PUNCT &&
                strcmp(tl.items[j + 1].text, ".") == 0) {
                j += 2;
            }
            if (j < tl.count && tl.items[j].kind == TK_WORD && tl.items[j].line == t->line) {
                Tok *name = &tl.items[j];
                if (!is_snake_case_name(name->text)) {
                    diag_push(&v, name->line, name->col, (int)strlen(name->text),
                              "Naming/MethodName", "method name should be snake_case");
                }
                int k = j + 1;
                if (k + 1 < tl.count && tl.items[k].line == t->line &&
                    tl.items[k].kind == TK_PUNCT && strcmp(tl.items[k].text, "(") == 0 &&
                    tl.items[k + 1].line == t->line && tl.items[k + 1].kind == TK_PUNCT &&
                    strcmp(tl.items[k + 1].text, ")") == 0) {
                    diag_push(&v, tl.items[k].line, tl.items[k].col, 2,
                              "Style/DefWithParentheses",
                              "omit parentheses when there are no arguments");
                }
            }
        } else if (strcmp(w, "module") == 0) {
            int j = i + 1;
            while (j < tl.count && tl.items[j].line == t->line) {
                if (tl.items[j].kind == TK_WORD) {
                    Tok *seg = &tl.items[j];
                    if (!is_camel_case_segment(seg->text)) {
                        diag_push(&v, seg->line, seg->col, (int)strlen(seg->text),
                                  "Naming/ClassAndModuleCamelCase",
                                  "module name should be CamelCase");
                    }
                    j++;
                    if (j < tl.count && tl.items[j].line == t->line &&
                        tl.items[j].kind == TK_PUNCT && strcmp(tl.items[j].text, "::") == 0) {
                        j++;
                        continue;
                    }
                    break;
                }
                break;
            }
        } else if (strcmp(w, "self") == 0) {
            bool def_self = i > 0 && tl.items[i - 1].kind == TK_WORD &&
                            strcmp(tl.items[i - 1].text, "def") == 0;
            bool type_method = linter_in_type_method_at(&tl, i);
            if (!def_self && !type_method && i + 2 < tl.count && tl.items[i + 1].line == t->line &&
                tl.items[i + 1].kind == TK_PUNCT && strcmp(tl.items[i + 1].text, ".") == 0 &&
                tl.items[i + 2].line == t->line && tl.items[i + 2].kind == TK_WORD) {
                diag_push(&v, t->line, t->col, 4, "Style/RedundantSelf",
                          "redundant self receiver");
            }
        }
        if (i + 2 < tl.count &&
            tl.items[i + 1].kind == TK_PUNCT && strcmp(tl.items[i + 1].text, "(") == 0 &&
            tl.items[i + 2].kind == TK_PUNCT && strcmp(tl.items[i + 2].text, ")") == 0 &&
            tl.items[i + 1].line == t->line && tl.items[i + 2].line == t->line) {
            bool is_def_name = false;
            if (i > 0 && tl.items[i - 1].kind == TK_WORD &&
                strcmp(tl.items[i - 1].text, "def") == 0) {
                is_def_name = true;
            } else if (i > 2 && tl.items[i - 1].kind == TK_PUNCT &&
                       strcmp(tl.items[i - 1].text, ".") == 0 &&
                       tl.items[i - 2].kind == TK_WORD &&
                       strcmp(tl.items[i - 2].text, "self") == 0 &&
                       tl.items[i - 3].kind == TK_WORD &&
                       strcmp(tl.items[i - 3].text, "def") == 0) {
                is_def_name = true;
            }
            if (!is_def_name) {
                diag_push(&v, tl.items[i + 1].line, tl.items[i + 1].col, 2,
                          "Style/MethodCallWithoutArgsParentheses",
                          "omit parentheses when calling a method with no arguments");
            }
        }
        if (strcmp(w, "if") == 0 || strcmp(w, "unless") == 0 ||
            strcmp(w, "while") == 0 || strcmp(w, "until") == 0) {
            int j = i + 1;
            if (j < tl.count && tl.items[j].line == t->line) {
                Tok *cond = &tl.items[j];
                bool literal = cond->kind == TK_NUMBER || cond->kind == TK_STRING ||
                               (cond->kind == TK_WORD && (strcmp(cond->text, "true") == 0 ||
                                                          strcmp(cond->text, "false") == 0));
                if (literal) {
                    diag_push(&v, cond->line, cond->col, (int)strlen(cond->text),
                              "Lint/LiteralAsCondition", "literal used as condition");
                }
            }
        }
        if (i + 1 < tl.count && tl.items[i + 1].line == t->line &&
            tl.items[i + 1].kind == TK_OP && strcmp(tl.items[i + 1].text, "=") == 0) {
            bool member_or_typed = i > 0 &&
                ((tl.items[i - 1].kind == TK_PUNCT &&
                  (strcmp(tl.items[i - 1].text, ".") == 0 ||
                   strcmp(tl.items[i - 1].text, "@") == 0 ||
                   strcmp(tl.items[i - 1].text, ":") == 0 ||
                   strcmp(tl.items[i - 1].text, "::") == 0)) ||
                 (tl.items[i - 1].kind == TK_WORD &&
                  strcmp(tl.items[i - 1].text, "alias") == 0));
            if (!member_or_typed && !is_snake_case_name(w)) {
                diag_push(&v, t->line, t->col, (int)strlen(w), "Naming/VariableName",
                          "local variable name should be snake_case");
            }
            if (!member_or_typed && i + 2 < tl.count && tl.items[i + 2].line == t->line &&
                tl.items[i + 2].kind == TK_WORD && strcmp(tl.items[i + 2].text, w) == 0) {
                bool end_of_stmt = true;
                if (i + 3 < tl.count) {
                    Tok *after = &tl.items[i + 3];
                    end_of_stmt = after->kind == TK_NEWLINE || after->kind == TK_COMMENT ||
                                  (after->kind == TK_PUNCT && strcmp(after->text, ";") == 0);
                }
                if (end_of_stmt) {
                    diag_push(&v, t->line, t->col, (int)strlen(w), "Lint/SelfAssignment",
                              "self-assignment detected");
                }
            }
        }
    }

    MetricFrame *frames = NULL;
    int frame_count = 0, frame_cap = 0;
    int top_module_count = 0;
    bool one_module_disabled = lint_rule_disabled(source, "Style/OneModulePerFile");
    int idx = 0;
    while (idx < tl.count) {
        int start = idx;
        while (idx < tl.count && tl.items[idx].kind != TK_NEWLINE) idx++;
        int end = idx;
        if (idx < tl.count) idx++;
        bool has_code = false;
        for (int k = start; k < end; k++) {
            if (tl.items[k].kind != TK_COMMENT && tl.items[k].kind != TK_NEWLINE) {
                has_code = true;
                break;
            }
        }
        int firstw = -1;
        for (int k = start; k < end; k++) {
            if (tl.items[k].kind == TK_COMMENT) break;
            if (tl.items[k].kind == TK_WORD) { firstw = k; break; }
        }
        const char *fw = firstw >= 0 ? tl.items[firstw].text : NULL;
        bool starts_end = fw && strcmp(fw, "end") == 0;
        bool first_is_loop = fw && (strcmp(fw, "while") == 0 || strcmp(fw, "until") == 0 ||
                                    strcmp(fw, "for") == 0 || strcmp(fw, "loop") == 0);
        if (starts_end) {
            if (frame_count > 0) {
                MetricFrame *top = &frames[frame_count - 1];
                if (top->kind == MB_DEF) {
                    if (metrics_enabled && top->code_lines > 10) {
                        char msg[96];
                        snprintf(msg, sizeof(msg), "method has too many lines (%d/10)", top->code_lines);
                        diag_push(&v, top->line, top->col, top->name_len > 0 ? top->name_len : 3,
                                  "Metrics/MethodLength", msg);
                    }
                    if (metrics_enabled && top->complexity > 7) {
                        char msg[96];
                        snprintf(msg, sizeof(msg), "cyclomatic complexity is too high (%d/7)",
                                 top->complexity);
                        diag_push(&v, top->line, top->col, top->name_len > 0 ? top->name_len : 3,
                                  "Metrics/CyclomaticComplexity", msg);
                    }
                    if (metrics_enabled && top->param_count > 5) {
                        char msg[96];
                        snprintf(msg, sizeof(msg), "method has too many parameters (%d/5)",
                                 top->param_count);
                        diag_push(&v, top->line, top->col, top->name_len > 0 ? top->name_len : 3,
                                  "Metrics/ParameterLists", msg);
                    }
                    long sq = (long)top->assigns * top->assigns +
                              (long)top->branches * top->branches +
                              (long)top->conditions * top->conditions;
                    int abc = 0;
                    while ((long)(abc + 1) * (abc + 1) <= sq) abc++;
                    if (metrics_enabled && abc > 17) {
                        char msg[160];
                        snprintf(msg, sizeof(msg),
                                 "Assignment Branch Condition size is too high (%d/17; a=%d, b=%d, c=%d)",
                                 abc, top->assigns, top->branches, top->conditions);
                        diag_push(&v, top->line, top->col, top->name_len > 0 ? top->name_len : 3,
                                  "Metrics/AbcSize", msg);
                    }
                    metric_free_frame(top);
                    frame_count--;
                } else {
                    MetricFrame *ad = active_def_frame(frames, frame_count);
                    if (ad && has_code) ad->code_lines++;
                    if ((top->kind == MB_IF || top->kind == MB_UNLESS) &&
                        top->negated && !top->has_branch) {
                        char msg[96];
                        snprintf(msg, sizeof(msg), "use `%s` instead of `%s !`",
                                 top->kind == MB_IF ? "unless" : "if",
                                 top->kind == MB_IF ? "if" : "unless");
                        diag_push(&v, top->line, top->col,
                                  top->name_len > 0 ? top->name_len : 2,
                                  "Style/NegatedIf", msg);
                    }
                    if ((top->kind == MB_IF || top->kind == MB_UNLESS) &&
                        !top->expression && !top->has_branch && top->body_lines == 1 &&
                        top->body_line >= 0) {
                        int cond_line = source_line_trimmed_chars(source, top->line);
                        int body_len = source_line_trimmed_chars(source, top->body_line);
                        int kw_len = top->kind == MB_IF ? 2 : 6;
                        int sep_len = top->kind == MB_IF ? 4 : 8;
                        int cond_len = cond_line > kw_len + 1 ? cond_line - kw_len - 1 : 0;
                        int modifier_len = top->col + body_len + sep_len + cond_len;
                        if (modifier_len <= 120) {
                            char msg[128];
                            snprintf(msg, sizeof(msg),
                                     "favor modifier `%s` usage when having a single-line body",
                                     top->kind == MB_IF ? "if" : "unless");
                            diag_push(&v, top->line, top->col,
                                      top->name_len > 0 ? top->name_len : 2,
                                      "Style/IfUnlessModifier", msg);
                        }
                    }
                    metric_free_frame(top);
                    frame_count--;
                }
            }
            continue;
        }
        if (!has_code) continue;
        MetricFrame *ad = active_def_frame(frames, frame_count);
        if (ad) ad->code_lines++;
        for (int fi = 0; fi < frame_count; fi++) {
            frames[fi].body_lines++;
            if ((frames[fi].kind == MB_IF || frames[fi].kind == MB_UNLESS) &&
                frames[fi].body_lines == 1) {
                frames[fi].body_line = tl.items[start].line;
            }
        }
        if (fw && frame_count > 0 && frames[frame_count - 1].kind == MB_IF &&
            (strcmp(fw, "else") == 0 || strcmp(fw, "elsif") == 0)) {
            frames[frame_count - 1].has_branch = true;
        }
        if (fw && strcmp(fw, "else") == 0 && frame_count > 0 &&
            frames[frame_count - 1].kind == MB_UNLESS) {
            frames[frame_count - 1].has_branch = true;
            diag_push(&v, tl.items[firstw].line, tl.items[firstw].col, 4,
                      "Style/UnlessElse", "do not use `else` with `unless`");
        }
        int code_toks = 0;
        Tok *only_tok = NULL;
        for (int k = start; k < end; k++) {
            if (tl.items[k].kind != TK_COMMENT && tl.items[k].kind != TK_NEWLINE) {
                code_toks++;
                if (code_toks == 1) only_tok = &tl.items[k];
            }
        }
        if (code_toks == 1 && only_tok != NULL) {
            bool void_expr = only_tok->kind == TK_NUMBER || only_tok->kind == TK_STRING ||
                             (only_tok->kind == TK_WORD &&
                              (strcmp(only_tok->text, "true") == 0 ||
                               strcmp(only_tok->text, "false") == 0 ||
                               strcmp(only_tok->text, "self") == 0 ||
                               (ad && metric_has_local(ad, only_tok->text))));
            if (void_expr) {
                int nx = end;
                while (nx < tl.count && (tl.items[nx].kind == TK_NEWLINE ||
                                         tl.items[nx].kind == TK_COMMENT)) nx++;
                bool is_last = nx >= tl.count ||
                               (tl.items[nx].kind == TK_WORD &&
                                (strcmp(tl.items[nx].text, "end") == 0 ||
                                 strcmp(tl.items[nx].text, "else") == 0 ||
                                 strcmp(tl.items[nx].text, "elsif") == 0 ||
                                 strcmp(tl.items[nx].text, "when") == 0 ||
                                 strcmp(tl.items[nx].text, "rescue") == 0 ||
                                 strcmp(tl.items[nx].text, "ensure") == 0));
                if (!is_last) {
                    diag_push(&v, only_tok->line, only_tok->col, (int)strlen(only_tok->text),
                              "Lint/Void", "expression value in void context");
                }
            }
        }
        for (int k = start; k < end; k++) {
            Tok *t = &tl.items[k];
            if (t->kind == TK_COMMENT) break;
            MetricFrame *cur_def = active_def_frame(frames, frame_count);
            if (t->kind == TK_OP) {
                if (cur_def) {
                    if (is_condition_op(t->text)) cur_def->conditions++;
                    if (is_assignment_op(t->text)) cur_def->assigns++;
                }
                if (strcmp(t->text, "&&") == 0 || strcmp(t->text, "||") == 0) {
                    if (cur_def) cur_def->complexity++;
                }
                continue;
            }
            if (t->kind != TK_WORD) continue;
            const char *w = t->text;
            bool first = (k == firstw);
            if (strcmp(w, "elsif") == 0 && frame_count > 0 &&
                frames[frame_count - 1].kind == MB_IF) {
                MetricFrame *iff = &frames[frame_count - 1];
                int vi = -1;
                if (iff->cmp_var != NULL && !iff->cmp_warned &&
                    comparison_after_keyword(&tl, k, &vi) &&
                    strcmp(tl.items[vi].text, iff->cmp_var) == 0) {
                    char msg[160];
                    snprintf(msg, sizeof(msg),
                             "use `case` instead of multiple `if` comparisons on `%s`", iff->cmp_var);
                    diag_push(&v, iff->cmp_line, iff->cmp_col, iff->cmp_len,
                              "Style/CaseLikeIf", msg);
                    iff->cmp_warned = true;
                }
            }
            if (cur_def && k + 1 < end && tl.items[k + 1].kind == TK_OP &&
                is_assignment_op(tl.items[k + 1].text)) {
                metric_add_local(cur_def, w);
            }
            bool prev_expr = false;
            for (int q = k - 1; q >= start; q--) {
                if (tl.items[q].kind == TK_COMMENT) break;
                prev_expr = (tl.items[q].kind == TK_OP && is_assignment_op(tl.items[q].text)) ||
                            (tl.items[q].kind == TK_PUNCT && strcmp(tl.items[q].text, "(") == 0);
                break;
            }
            bool is_branch = strcmp(w, "if") == 0 || strcmp(w, "unless") == 0 ||
                             strcmp(w, "while") == 0 || strcmp(w, "until") == 0 ||
                             strcmp(w, "for") == 0 || strcmp(w, "when") == 0 ||
                             strcmp(w, "elsif") == 0 || strcmp(w, "rescue") == 0;
            if (is_branch && cur_def) {
                cur_def->complexity++;
                cur_def->branches++;
                if (strcmp(w, "elsif") == 0 || strcmp(w, "when") == 0 ||
                    strcmp(w, "rescue") == 0) {
                    cur_def->conditions++;
                }
            }
            if (strcmp(w, "module") == 0 && first) {
                if (!one_module_disabled) {
                    MetricFrame *parent_module = NULL;
                    for (int pi = frame_count - 1; pi >= 0; pi--) {
                        if (frames[pi].kind == MB_MODULE) {
                            parent_module = &frames[pi];
                            break;
                        }
                    }
                    if (parent_module) {
                        if (parent_module->module_children >= 1) {
                            diag_push(&v, t->line, t->col, (int)strlen(w), "Style/OneModulePerFile",
                                      "only one nested module is allowed inside a module");
                        }
                        parent_module->module_children++;
                    } else {
                        if (top_module_count >= 1) {
                            diag_push(&v, t->line, t->col, (int)strlen(w), "Style/OneModulePerFile",
                                      "only one top-level module is allowed per file");
                        }
                        top_module_count++;
                    }
                }
                MetricFrame f;
                memset(&f, 0, sizeof(f));
                f.kind = MB_MODULE;
                push_metric_frame(&frames, &frame_count, &frame_cap, f);
            } else if (strcmp(w, "def") == 0 && first) {
                int j = k + 1;
                if (j + 1 < end && tl.items[j].kind == TK_WORD &&
                    strcmp(tl.items[j].text, "self") == 0 &&
                    tl.items[j + 1].kind == TK_PUNCT && strcmp(tl.items[j + 1].text, ".") == 0) {
                    j += 2;
                }
                int name_col = t->col;
                int name_len = (int)strlen(t->text);
                if (j < end && tl.items[j].kind == TK_WORD) {
                    name_col = tl.items[j].col;
                    name_len = (int)strlen(tl.items[j].text);
                    j++;
                }
                MetricFrame f;
                memset(&f, 0, sizeof(f));
                f.kind = MB_DEF;
                f.line = t->line;
                f.col = name_col;
                f.name_len = name_len;
                f.complexity = 1;
                if (j < end && tl.items[j].kind == TK_PUNCT &&
                    strcmp(tl.items[j].text, "(") == 0) {
                    int depth = 0, commas = 0;
                    bool any = false, expect_name = true;
                    for (int q = j; q < end; q++) {
                        Tok *qt = &tl.items[q];
                        if (qt->kind == TK_COMMENT) break;
                        if (qt->kind == TK_PUNCT && strcmp(qt->text, "(") == 0) {
                            depth++;
                            continue;
                        }
                        if (qt->kind == TK_PUNCT && strcmp(qt->text, ")") == 0) {
                            depth--;
                            if (depth == 0) break;
                            continue;
                        }
                        if (depth != 1) continue;
                        if (qt->kind == TK_PUNCT && strcmp(qt->text, ",") == 0) {
                            commas++;
                            expect_name = true;
                            continue;
                        }
                        if (qt->kind == TK_PUNCT && strcmp(qt->text, "@") == 0) continue;
                        if (expect_name && qt->kind == TK_WORD) {
                            any = true;
                            metric_add_local(&f, qt->text);
                            expect_name = false;
                        }
                    }
                    f.param_count = any ? commas + 1 : 0;
                }
                push_metric_frame(&frames, &frame_count, &frame_cap, f);
            } else if (strcmp(w, "if") == 0 && (first || prev_expr)) {
                MetricFrame f;
                memset(&f, 0, sizeof(f));
                f.kind = MB_IF;
                f.line = t->line;
                f.col = t->col;
                f.name_len = (int)strlen(w);
                f.negated = condition_starts_negated(&tl, k);
                f.expression = prev_expr;
                f.body_line = -1;
                int vi = -1;
                if (comparison_after_keyword(&tl, k, &vi)) {
                    f.cmp_var = xstrdup(tl.items[vi].text);
                    f.cmp_line = tl.items[k].line;
                    f.cmp_col = tl.items[vi].col;
                    f.cmp_len = (int)strlen(tl.items[vi].text);
                }
                push_metric_frame(&frames, &frame_count, &frame_cap, f);
            } else if (strcmp(w, "unless") == 0 && (first || prev_expr)) {
                MetricFrame f;
                memset(&f, 0, sizeof(f));
                f.kind = MB_UNLESS;
                f.line = t->line;
                f.col = t->col;
                f.name_len = (int)strlen(w);
                f.negated = condition_starts_negated(&tl, k);
                f.expression = prev_expr;
                f.body_line = -1;
                push_metric_frame(&frames, &frame_count, &frame_cap, f);
            } else if (strcmp(w, "case") == 0 && (first || prev_expr)) {
                MetricFrame f;
                memset(&f, 0, sizeof(f));
                f.kind = MB_CASE;
                push_metric_frame(&frames, &frame_count, &frame_cap, f);
            } else if ((strcmp(w, "while") == 0 || strcmp(w, "until") == 0 ||
                        strcmp(w, "for") == 0 || strcmp(w, "loop") == 0 ||
                        strcmp(w, "begin") == 0) && first) {
                MetricFrame f;
                memset(&f, 0, sizeof(f));
                f.kind = strcmp(w, "while") == 0 ? MB_WHILE :
                         strcmp(w, "until") == 0 ? MB_UNTIL :
                         strcmp(w, "for") == 0 ? MB_FOR :
                         strcmp(w, "loop") == 0 ? MB_LOOP : MB_BEGIN;
                push_metric_frame(&frames, &frame_count, &frame_cap, f);
            } else if (strcmp(w, "do") == 0 && !first_is_loop) {
                MetricFrame f;
                memset(&f, 0, sizeof(f));
                f.kind = MB_DO;
                push_metric_frame(&frames, &frame_count, &frame_cap, f);
            }
        }
    }
    for (int fi = 0; fi < frame_count; fi++) metric_free_frame(&frames[fi]);
    free(frames);
    toks_free(&tl);

    if (v.count > 1) qsort(v.items, (size_t)v.count, sizeof(StoneLintDiag), diag_cmp);
    if (out_count) *out_count = v.count;
    if (v.count == 0) { free(v.items); return NULL; }
    return v.items;
}

void stone_lint_free(StoneLintDiag *diags, int count) {
    if (!diags) return;
    for (int i = 0; i < count; i++) free(diags[i].message);
    free(diags);
}
