#include "stone_format.h"

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char *read_all(const char *path) {
    FILE *f = path ? fopen(path, "rb") : stdin;
    if (!f) {
        fprintf(stderr, "stonefmt: cannot read '%s': %s\n", path, strerror(errno));
        exit(2);
    }
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        fputs("stonefmt: out of memory\n", stderr);
        exit(2);
    }
    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap *= 2;
            buf = realloc(buf, cap);
            if (!buf) {
                fputs("stonefmt: out of memory\n", stderr);
                exit(2);
            }
        }
        size_t n = fread(buf + len, 1, 4096, f);
        len += n;
        if (n == 0) break;
    }
    if (path) fclose(f);
    buf[len] = '\0';
    return buf;
}

static bool write_all(const char *path, const char *data) {
    char tmp[4096];
    snprintf(tmp, sizeof(tmp), "%s.stonefmt_%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        fprintf(stderr, "stonefmt: cannot write '%s': %s\n", tmp, strerror(errno));
        return false;
    }
    size_t n = strlen(data);
    bool ok = fwrite(data, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        fprintf(stderr, "stonefmt: cannot replace '%s': %s\n", path, strerror(errno));
        unlink(tmp);
        return false;
    }
    return true;
}

static void usage(void) {
    fprintf(stderr, "usage: stonefmt [--check] [--lint] [-i|--in-place] [file]\n");
}

int main(int argc, char **argv) {
    bool check = false;
    bool lint = false;
    bool in_place = false;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0) check = true;
        else if (strcmp(argv[i], "--lint") == 0) lint = true;
        else if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--in-place") == 0) in_place = true;
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) { usage(); return 0; }
        else if (argv[i][0] == '-') {
            fprintf(stderr, "stonefmt: unknown option '%s'\n", argv[i]);
            usage();
            return 2;
        } else if (!path) path = argv[i];
        else {
            fprintf(stderr, "stonefmt: unexpected argument '%s'\n", argv[i]);
            usage();
            return 2;
        }
    }
    char *source = read_all(path);
    if (lint) {
        int count = 0;
        StoneLintDiag *diags = stone_lint_source(source, &count);
        for (int i = 0; i < count; i++) {
            printf("%s:%d:%d: %s: %s [%s]\n", path ? path : "<stdin>",
                   diags[i].line + 1, diags[i].col + 1,
                   diags[i].severity == 2 ? "warning" : "note",
                   diags[i].message, diags[i].code);
        }
        stone_lint_free(diags, count);
        free(source);
        return count > 0 ? 1 : 0;
    }
    char *formatted = stone_format_source(source);
    if (check) {
        bool same = strcmp(source, formatted) == 0;
        if (!same) fprintf(stderr, "%s: would reformat\n", path ? path : "<stdin>");
        free(source);
        free(formatted);
        return same ? 0 : 1;
    }
    if (in_place) {
        if (!path) {
            fprintf(stderr, "stonefmt: --in-place requires a file\n");
            free(source);
            free(formatted);
            return 2;
        }
        bool ok = write_all(path, formatted);
        free(source);
        free(formatted);
        return ok ? 0 : 1;
    }
    fputs(formatted, stdout);
    free(source);
    free(formatted);
    return 0;
}
