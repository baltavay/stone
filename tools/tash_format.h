#ifndef TASH_FORMAT_H
#define TASH_FORMAT_H

#include <stddef.h>

typedef struct TashLintDiag {
    int line;       /* 0-based */
    int col;        /* 0-based byte column */
    int len;        /* bytes */
    int severity;   /* LSP severity: 2 warning */
    const char *code;
    char *message;
} TashLintDiag;

/* Returns a newly allocated formatted source string. Never returns NULL. */
char *tash_format_source(const char *source);

/* Returns a newly allocated array (or NULL when count == 0). */
TashLintDiag *tash_lint_source(const char *source, int *out_count);
void tash_lint_free(TashLintDiag *diags, int count);

#endif
