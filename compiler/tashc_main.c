#define _GNU_SOURCE

#include "tashc.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char *read_entire_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) fatal("cannot read '%s': %s", path, strerror(errno));
    if (fseek(f, 0, SEEK_END) != 0) fatal("cannot seek '%s'", path);
    long n = ftell(f);
    if (n < 0) fatal("cannot tell '%s'", path);
    rewind(f);
    char *buf = xcalloc((size_t)n + 1, 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    if (got != (size_t)n) fatal("cannot read '%s'", path);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static bool ends_with(const char *s, const char *suffix) {
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

static char *path_dirname(const char *path) {
    const char *slash = strrchr(path, '/');
    if (!slash) return xstrdup(".");
    if (slash == path) return xstrdup("/");
    return xstrndup(path, (size_t)(slash - path));
}

static void program_add_loaded(Program *p, const char *path) {
    if (p->loaded_count == p->loaded_cap) {
        p->loaded_cap = p->loaded_cap ? p->loaded_cap * 2 : 8;
        p->loaded_files = xrealloc(p->loaded_files, sizeof(char *) * (size_t)p->loaded_cap);
    }
    p->loaded_files[p->loaded_count++] = xstrdup(path);
}

static bool program_is_loaded(Program *p, const char *path) {
    for (int i = 0; i < p->loaded_count; i++) {
        if (strcmp(p->loaded_files[i], path) == 0) return true;
    }
    return false;
}

static void load_file(Program *prog, const char *path) {
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) fatal("cannot find file '%s': %s", path, strerror(errno));
    if (program_is_loaded(prog, resolved)) return;
    program_add_loaded(prog, resolved);

    char *source = read_entire_file(resolved);
    ParsedUnit *unit = parse_source(source, resolved);
    free(source);

    for (int i = 0; i < unit->module_count; i++) program_add_module(prog, unit->modules[i]);
    for (int i = 0; i < unit->function_count; i++) program_add_function(prog, unit->functions[i]);
    for (int i = 0; i < unit->alias_count; i++) program_add_alias(prog, unit->aliases[i]);

    char *dir = path_dirname(resolved);
    for (int i = 0; i < unit->require_count; i++) {
        const char *req = unit->requires[i];
        char *candidate;
        if (req[0] == '/') {
            candidate = xstrdup(req);
        } else {
            candidate = xasprintf("%s/%s", dir, req);
        }
        char *full = candidate;
        if (!ends_with(candidate, ".tash") && access(candidate, F_OK) != 0) {
            full = xasprintf("%s.tash", candidate);
        }
        load_file(prog, full);
        if (full != candidate) free(full);
        free(candidate);
    }
    for (int i = 0; i < unit->top_stmts.count; i++) {
        stmt_list_push(&prog->script, unit->top_stmts.items[i]);
    }
    free(dir);
}

static char *find_repo_root(void) {
    const char *env = getenv("TASH_ROOT");
    if (env && env[0]) return xstrdup(env);
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        char *dir = path_dirname(exe);
        if (ends_with(dir, "/build")) {
            dir[strlen(dir) - strlen("/build")] = '\0';
        }
        char *probe = xasprintf("%s/runtime/runtime.c", dir);
        bool ok = access(probe, F_OK) == 0;
        free(probe);
        if (ok) return dir;
        free(dir);
    }
    return xstrdup(".");
}

static int run_command(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) fatal("fork failed: %s", strerror(errno));
    if (pid == 0) {
        execvp(argv[0], argv);
        fprintf(stderr, "tashc: cannot run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) fatal("waitpid failed");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return -1;
    }
    return 0;
}

static void usage(void) {
    fprintf(stderr, "usage: tashc [build] [--release] [--emit-c] [-o output] input.tash\n");
}

int main(int argc, char **argv) {
    int argi = 1;
    if (argi < argc && strcmp(argv[argi], "build") == 0) argi++;
    const char *input = NULL;
    const char *output = NULL;
    bool release = false;
    bool emit_c = false;

    while (argi < argc) {
        const char *a = argv[argi++];
        if (strcmp(a, "-o") == 0) {
            if (argi >= argc) usage();
            output = argv[argi++];
        } else if (strcmp(a, "--release") == 0) {
            release = true;
        } else if (strcmp(a, "--emit-c") == 0) {
            emit_c = true;
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage();
            return 0;
        } else if (a[0] == '-') {
            fprintf(stderr, "tashc: unknown option '%s'\n", a);
            usage();
            return 2;
        } else if (input == NULL) {
            input = a;
        } else {
            fprintf(stderr, "tashc: unexpected argument '%s'\n", a);
            usage();
            return 2;
        }
    }
    if (!input) {
        usage();
        return 2;
    }
    if (!output) {
        output = emit_c ? (release ? "a.c" : "a.c") : "a.out";
    }

    Program prog;
    memset(&prog, 0, sizeof(prog));
    load_file(&prog, input);

    char *root = find_repo_root();
    if (emit_c) {
        compile_program(&prog, output, true);
        free(root);
        return 0;
    }

    bool use_c = release;
    if (use_c) {
        char c_path[PATH_MAX];
        snprintf(c_path, sizeof(c_path), "/tmp/tashc_%ld.c", (long)getpid());
        compile_program(&prog, c_path, true);
        char *runtime_c = xasprintf("%s/runtime/runtime.c", root);
        char *runtime_inc = xasprintf("%s/runtime", root);
        char *argv2[] = {
            "cc", "-O2", "-std=c11", "-I", runtime_inc, c_path, runtime_c,
            "-lgc", "-o", (char *)output, NULL
        };
        if (run_command(argv2) != 0) fatal("C compiler failed");
        unlink(c_path);
        free(runtime_c);
        free(runtime_inc);
    } else {
        char obj_path[PATH_MAX];
        snprintf(obj_path, sizeof(obj_path), "/tmp/tashc_%ld.o", (long)getpid());
        compile_program(&prog, obj_path, false);
        char *runtime_o = xasprintf("%s/build/runtime.o", root);
        if (access(runtime_o, F_OK) != 0) fatal("missing runtime object '%s' (run make first)", runtime_o);
        char *argv_cc[] = { "cc", obj_path, runtime_o, "-lgc", "-o", (char *)output, NULL };
        if (run_command(argv_cc) != 0) fatal("linker failed");
        unlink(obj_path);
        free(runtime_o);
    }
    free(root);
    return 0;
}
