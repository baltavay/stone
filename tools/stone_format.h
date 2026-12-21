#ifndef STONE_FORMAT_H
#define STONE_FORMAT_H

#include <stddef.h>

typedef struct StoneLintDiag {
    int line;       /* 0-based */
    int col;        /* 0-based byte column */
    int len;        /* bytes */
    int severity;   /* LSP severity: 2 warning */
    const char *code;
    char *message;
} StoneLintDiag;

/* Returns a newly allocated formatted source string. Never returns NULL. */
char *stone_format_source(const char *source);

/* Returns a newly allocated array (or NULL when count == 0). */
StoneLintDiag *stone_lint_source(const char *source, int *out_count);
void stone_lint_free(StoneLintDiag *diags, int count);

#endif
