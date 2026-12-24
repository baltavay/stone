#include "stonec.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static void tl_push(TokenList *tl, Token t) {
    if (tl->count == tl->cap) {
        tl->cap = tl->cap ? tl->cap * 2 : 64;
        tl->items = xrealloc(tl->items, sizeof(Token) * (size_t)tl->cap);
    }
    tl->items[tl->count++] = t;
}

static void parts_push(RawStringPart **parts, int *count, int *cap, RawStringPart p) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *parts = xrealloc(*parts, sizeof(RawStringPart) * (size_t)*cap);
    }
    (*parts)[(*count)++] = p;
}

const char *token_kind_name(TokenKind k) {
    switch (k) {
        case TK_EOF: return "EOF";
        case TK_NEWLINE: return "newline";
        case TK_IDENT: return "identifier";
        case TK_INT: return "integer";
        case TK_FLOAT: return "float";
        case TK_STRING: return "string";
        case TK_LPAREN: return "(";
        case TK_RPAREN: return ")";
        case TK_LBRACKET: return "[";
        case TK_RBRACKET: return "]";
        case TK_LBRACE: return "{";
        case TK_RBRACE: return "}";
        case TK_FATARROW: return "=>";
        case TK_COMMA: return ",";
        case TK_COLON: return ":";
        case TK_COLONCOLON: return "::";
        case TK_QUESTION: return "?";
        case TK_DOT: return ".";
        case TK_RANGE_INCL: return "..";
        case TK_RANGE_EXCL: return "...";
        case TK_AT: return "@";
        case TK_EQUALS: return "=";
        case TK_PIPE: return "|";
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
        case TK_TILDE: return "~";
        case TK_EQEQ: return "==";
        case TK_EQEQEQ: return "===";
        case TK_SPACESHIP: return "<=>";
        case TK_NE: return "!=";
        case TK_LT: return "<";
        case TK_LE: return "<=";
        case TK_GT: return ">";
        case TK_GE: return ">=";
        case TK_ANDAND: return "&&";
        case TK_OROR: return "||";
        case TK_OROR_ASSIGN: return "||=";
        case TK_ANDAND_ASSIGN: return "&&=";
        case TK_BANG: return "!";
        case TK_PLUSEQ: return "+=";
        case TK_MINUSEQ: return "-=";
        case TK_STAREQ: return "*=";
        case TK_STARSTAREQ: return "**=";
        case TK_SLASHEQ: return "/=";
        case TK_PERCENTEQ: return "%=";
        case TK_AMPEQ: return "&=";
        case TK_PIPEEQ: return "|=";
        case TK_CARETEQ: return "^=";
        case TK_LSHIFTEQ: return "<<=";
        case TK_RSHIFTEQ: return ">>=";
    }
    return "?";
}

static int lexer_col_at(const char *src, size_t pos) {
    size_t p = pos;
    while (p > 0 && src[p - 1] != '\n') p--;
    return (int)(pos - p) + 1;
}

TokenList *lex_source(const char *src, int base_line) {
    TokenList *tl = xcalloc(1, sizeof(TokenList));
    size_t n = strlen(src);
    size_t i = 0;
    int line = base_line;
    TokenKind last_kind = TK_NEWLINE;

#define EMIT(k, txt) do { \
        Token _t; _t.kind = (k); _t.text = (txt); _t.line = line; \
        _t.col = lexer_col_at(src, i); \
        _t.parts = NULL; _t.part_count = 0; \
        tl_push(tl, _t); last_kind = (k); \
    } while (0)

#define EMIT_NL() do { \
        if (last_kind != TK_NEWLINE && tl->count > 0) { EMIT(TK_NEWLINE, "\n"); } \
    } while (0)

    while (i < n) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '\r') {
            i++;
        } else if (c == '\n') {
            EMIT_NL();
            line++;
            i++;
        } else if (c == ';') {
            EMIT_NL();
            i++;
        } else if (c == '#') {
            while (i < n && src[i] != '\n') i++;
        } else if (c == '\'') {
            int start_line = line;
            int start_col = lexer_col_at(src, i);
            i++;
            StrBuf buf;
            sb_init(&buf);
            bool closed = false;
            while (i < n) {
                char ch = src[i];
                if (ch == '\'') {
                    i++;
                    closed = true;
                    break;
                } else if (ch == '\\' && i + 1 < n && (src[i + 1] == '\\' || src[i + 1] == '\'')) {
                    sb_putc(&buf, src[i + 1]);
                    i += 2;
                } else {
                    if (ch == '\n') line++;
                    sb_putc(&buf, ch);
                    i++;
                }
            }
            if (!closed) {
                fatal_line(start_line, "unterminated string literal");
            }
            RawStringPart *parts = NULL;
            int part_count = 0, part_cap = 0;
            parts_push(&parts, &part_count, &part_cap,
                       (RawStringPart){ sb_take(&buf), NULL, false });
            Token t;
            t.kind = TK_STRING;
            t.text = xstrdup("'...'");
            t.line = start_line;
            t.col = start_col;
            t.parts = parts;
            t.part_count = part_count;
            tl_push(tl, t);
            last_kind = TK_STRING;
        } else if (c == '"') {
            int start_line = line;
            int start_col = lexer_col_at(src, i);
            i++;
            StrBuf buf;
            sb_init(&buf);
            RawStringPart *parts = NULL;
            int part_count = 0, part_cap = 0;
            bool closed = false;
            while (i < n) {
                char ch = src[i];
                if (ch == '"') {
                    i++;
                    parts_push(&parts, &part_count, &part_cap,
                               (RawStringPart){ sb_take(&buf), NULL, false });
                    closed = true;
                    break;
                } else if (ch == '\\') {
                    i++;
                    if (i >= n) fatal_line(line, "unterminated escape in string");
                    char e = src[i++];
                    switch (e) {
                        case 'n': sb_putc(&buf, '\n'); break;
                        case 't': sb_putc(&buf, '\t'); break;
                        case 'r': sb_putc(&buf, '\r'); break;
                        case '"': sb_putc(&buf, '"'); break;
                        case '\'': sb_putc(&buf, '\''); break;
                        case '\\': sb_putc(&buf, '\\'); break;
                        case '#': sb_putc(&buf, '#'); break;
                        default: sb_putc(&buf, e); break;
                    }
                } else if (ch == '#' && i + 2 < n && src[i + 1] == '@' &&
                           (isalpha((unsigned char)src[i + 2]) || src[i + 2] == '_')) {
                    if (buf.len > 0) {
                        parts_push(&parts, &part_count, &part_cap,
                                   (RawStringPart){ sb_take(&buf), NULL, false });
                    }
                    size_t start = i + 1;
                    i += 2;
                    while (i < n && (isalnum((unsigned char)src[i]) || src[i] == '_')) i++;
                    char *expr_src = xstrndup(src + start, i - start);
                    parts_push(&parts, &part_count, &part_cap,
                               (RawStringPart){ NULL, expr_src, true });
                } else if (ch == '#' && i + 1 < n && src[i + 1] == '{') {
                    if (buf.len > 0) {
                        parts_push(&parts, &part_count, &part_cap,
                                   (RawStringPart){ sb_take(&buf), NULL, false });
                    }
                    i += 2;
                    size_t start = i;
                    int depth = 1;
                    char in_quote = '\0';
                    while (i < n && depth > 0) {
                        char q = src[i];
                        if (in_quote != '\0') {
                            if (q == '\\') {
                                i += 2;
                                continue;
                            } else if (q == in_quote) {
                                in_quote = '\0';
                            }
                        } else {
                            if (q == '"' || q == '\'') {
                                in_quote = q;
                            } else if (q == '{') {
                                depth++;
                            } else if (q == '}') {
                                depth--;
                                if (depth == 0) break;
                            }
                        }
                        if (q == '\n') line++;
                        i++;
                    }
                    if (depth != 0) fatal_line(start_line, "unterminated interpolation");
                    char *expr_src = xstrndup(src + start, i - start);
                    parts_push(&parts, &part_count, &part_cap,
                               (RawStringPart){ NULL, expr_src, true });
                    i++; /* closing } */
                } else {
                    if (ch == '\n') line++;
                    sb_putc(&buf, ch);
                    i++;
                }
            }
            if (!closed) {
                fatal_line(start_line, "unterminated string literal");
            }
            Token t;
            t.kind = TK_STRING;
            t.text = xstrdup("\"...\"");
            t.line = start_line;
            t.col = start_col;
            t.parts = parts;
            t.part_count = part_count;
            tl_push(tl, t);
            last_kind = TK_STRING;
        } else if (isalpha(c) || c == '_') {
            size_t start = i;
            int start_col = lexer_col_at(src, i);
            while (i < n && (isalnum((unsigned char)src[i]) || src[i] == '_')) i++;
            if (i < n && src[i] == '?') i++;
            Token t;
            t.kind = TK_IDENT;
            t.text = xstrndup(src + start, i - start);
            t.line = line;
            t.col = start_col;
            t.parts = NULL;
            t.part_count = 0;
            tl_push(tl, t);
            last_kind = TK_IDENT;
        } else if (isdigit(c)) {
            size_t start = i;
            int start_col = lexer_col_at(src, i);
            bool is_float = false;
            while (i < n) {
                char ch = src[i];
                if (isdigit((unsigned char)ch) || ch == '_') {
                    i++;
                } else if (ch == '.' && i + 1 < n && isdigit((unsigned char)src[i + 1])) {
                    is_float = true;
                    i++;
                } else {
                    break;
                }
            }
            StrBuf b;
            sb_init(&b);
            for (size_t k = start; k < i; k++) {
                if (src[k] != '_') sb_putc(&b, src[k]);
            }
            char *num = sb_take(&b);
            Token t;
            t.kind = is_float ? TK_FLOAT : TK_INT;
            t.text = num;
            t.line = line;
            t.col = start_col;
            t.parts = NULL;
            t.part_count = 0;
            tl_push(tl, t);
            last_kind = t.kind;
        } else if (c == '@') { EMIT(TK_AT, "@"); i++; }
        else if (c == '(') { EMIT(TK_LPAREN, "("); i++; }
        else if (c == ')') { EMIT(TK_RPAREN, ")"); i++; }
        else if (c == '[') { EMIT(TK_LBRACKET, "["); i++; }
        else if (c == ']') { EMIT(TK_RBRACKET, "]"); i++; }
        else if (c == '{') { EMIT(TK_LBRACE, "{"); i++; }
        else if (c == '}') { EMIT(TK_RBRACE, "}"); i++; }
        else if (c == ',') { EMIT(TK_COMMA, ","); i++; }
        else if (c == ':') {
            if (i + 1 < n && src[i + 1] == ':') { EMIT(TK_COLONCOLON, "::"); i += 2; }
            else { EMIT(TK_COLON, ":"); i++; }
        }
        else if (c == '?') { EMIT(TK_QUESTION, "?"); i++; }
        else if (c == '.') {
            if (i + 2 < n && src[i + 1] == '.' && src[i + 2] == '.') {
                EMIT(TK_RANGE_EXCL, "...");
                i += 3;
            } else if (i + 1 < n && src[i + 1] == '.') {
                EMIT(TK_RANGE_INCL, "..");
                i += 2;
            } else {
                EMIT(TK_DOT, ".");
                i++;
            }
        }
        else if (c == '+') {
            if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_PLUSEQ, "+="); i += 2; }
            else { EMIT(TK_PLUS, "+"); i++; }
        } else if (c == '-') {
            if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_MINUSEQ, "-="); i += 2; }
            else { EMIT(TK_MINUS, "-"); i++; }
        } else if (c == '*') {
            if (i + 2 < n && src[i + 1] == '*' && src[i + 2] == '=') { EMIT(TK_STARSTAREQ, "**="); i += 3; }
            else if (i + 1 < n && src[i + 1] == '*') { EMIT(TK_STARSTAR, "**"); i += 2; }
            else if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_STAREQ, "*="); i += 2; }
            else { EMIT(TK_STAR, "*"); i++; }
        } else if (c == '/') {
            if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_SLASHEQ, "/="); i += 2; }
            else { EMIT(TK_SLASH, "/"); i++; }
        } else if (c == '%') {
            if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_PERCENTEQ, "%="); i += 2; }
            else { EMIT(TK_PERCENT, "%"); i++; }
        } else if (c == '=') {
            if (i + 2 < n && src[i + 1] == '=' && src[i + 2] == '=') { EMIT(TK_EQEQEQ, "==="); i += 3; }
            else if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_EQEQ, "=="); i += 2; }
            else if (i + 1 < n && src[i + 1] == '>') { EMIT(TK_FATARROW, "=>"); i += 2; }
            else { EMIT(TK_EQUALS, "="); i++; }
        } else if (c == '!') {
            if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_NE, "!="); i += 2; }
            else { EMIT(TK_BANG, "!"); i++; }
        } else if (c == '<') {
            if (i + 2 < n && src[i + 1] == '=' && src[i + 2] == '>') { EMIT(TK_SPACESHIP, "<=>"); i += 3; }
            else if (i + 2 < n && src[i + 1] == '<' && src[i + 2] == '=') { EMIT(TK_LSHIFTEQ, "<<="); i += 3; }
            else if (i + 1 < n && src[i + 1] == '<') { EMIT(TK_LSHIFT, "<<"); i += 2; }
            else if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_LE, "<="); i += 2; }
            else { EMIT(TK_LT, "<"); i++; }
        } else if (c == '>') {
            if (i + 2 < n && src[i + 1] == '>' && src[i + 2] == '=') { EMIT(TK_RSHIFTEQ, ">>="); i += 3; }
            else if (i + 1 < n && src[i + 1] == '>') { EMIT(TK_RSHIFT, ">>"); i += 2; }
            else if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_GE, ">="); i += 2; }
            else { EMIT(TK_GT, ">"); i++; }
        } else if (c == '&') {
            if (i + 2 < n && src[i + 1] == '&' && src[i + 2] == '=') { EMIT(TK_ANDAND_ASSIGN, "&&="); i += 3; }
            else if (i + 1 < n && src[i + 1] == '&') { EMIT(TK_ANDAND, "&&"); i += 2; }
            else if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_AMPEQ, "&="); i += 2; }
            else { EMIT(TK_AMP, "&"); i++; }
        } else if (c == '|') {
            if (i + 2 < n && src[i + 1] == '|' && src[i + 2] == '=') { EMIT(TK_OROR_ASSIGN, "||="); i += 3; }
            else if (i + 1 < n && src[i + 1] == '|') { EMIT(TK_OROR, "||"); i += 2; }
            else if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_PIPEEQ, "|="); i += 2; }
            else { EMIT(TK_PIPE, "|"); i++; }
        } else if (c == '^') {
            if (i + 1 < n && src[i + 1] == '=') { EMIT(TK_CARETEQ, "^="); i += 2; }
            else { EMIT(TK_CARET, "^"); i++; }
        } else if (c == '~') {
            EMIT(TK_TILDE, "~"); i++;
        } else {
            fatal_line(line, "unexpected character '%c'", (char)c);
        }
    }
    EMIT_NL();
    Token eof;
    eof.kind = TK_EOF;
    eof.text = xstrdup("");
    eof.line = line;
    eof.col = lexer_col_at(src, i);
    eof.parts = NULL;
    eof.part_count = 0;
    tl_push(tl, eof);
#undef EMIT
#undef EMIT_NL
    return tl;
}
