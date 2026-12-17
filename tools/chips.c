#define _GNU_SOURCE

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHIPS_VERSION "0.1.0-dev"

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("chips: error: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

static void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n, sz);
    if (!p) die("out of memory");
    return p;
}

static char *xstrdup(const char *s) {
    char *p = strdup(s ? s : "");
    if (!p) die("out of memory");
    return p;
}

static char *xasprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *out = NULL;
    if (vasprintf(&out, fmt, ap) < 0) die("out of memory");
    va_end(ap);
    return out;
}

static char *read_file(const char *path, bool *ok) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (ok) *ok = false;
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); if (ok) *ok = false; return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); if (ok) *ok = false; return NULL; }
    rewind(f);
    char *buf = xcalloc((size_t)n + 1, 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    if (got != (size_t)n) { fclose(f); free(buf); if (ok) *ok = false; return NULL; }
    fclose(f);
    buf[n] = '\0';
    if (ok) *ok = true;
    return buf;
}

static bool write_file(const char *path, const char *data) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    size_t n = strlen(data);
    bool ok = fwrite(data, 1, n, f) == n;
    fclose(f);
    return ok;
}

static bool file_exists(const char *path) {
    return access(path, F_OK) == 0;
}

static void mkdir_ignore(const char *path) {
    if (mkdir(path, 0755) != 0 && errno != EEXIST) {
        die("cannot create directory '%s': %s", path, strerror(errno));
    }
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (errno == ENOENT) return;
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                char *child = xasprintf("%s/%s", path, ent->d_name);
                rm_rf(child);
                free(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static void strip_comment(char *s) {
    bool sq = false, dq = false;
    for (char *p = s; *p; p++) {
        if (*p == '\'' && !dq) sq = !sq;
        else if (*p == '"' && !sq) dq = !dq;
        else if (*p == '#' && !sq && !dq) {
            *p = '\0';
            return;
        }
    }
}

static char *unquote(char *s) {
    s = trim(s);
    size_t n = strlen(s);
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') || (s[0] == '\'' && s[n - 1] == '\''))) {
        s[n - 1] = '\0';
        return s + 1;
    }
    return s;
}

static int indent_of(const char *line) {
    int n = 0;
    for (const char *p = line; *p; p++) {
        if (*p == ' ') n++;
        else if (*p == '\t') n += 4;
        else break;
    }
    return n;
}

static bool split_kv(char *line, char **key, char **value) {
    bool sq = false, dq = false;
    for (char *p = line; *p; p++) {
        if (*p == '\'' && !dq) sq = !sq;
        else if (*p == '"' && !sq) dq = !dq;
        else if (*p == ':' && !sq && !dq) {
            *p = '\0';
            *key = unquote(trim(line));
            *value = unquote(trim(p + 1));
            return true;
        }
    }
    return false;
}

typedef struct DepSpec {
    char *name;
    char *github;
    char *git;
    char *version;
    char *branch;
    char *commit;
} DepSpec;

typedef struct Manifest {
    char *name;
    char *version;
    DepSpec *deps;
    int dep_count;
    int dep_cap;
} Manifest;

static void manifest_add_dep(Manifest *m, DepSpec d) {
    if (m->dep_count == m->dep_cap) {
        m->dep_cap = m->dep_cap ? m->dep_cap * 2 : 4;
        m->deps = realloc(m->deps, sizeof(DepSpec) * (size_t)m->dep_cap);
        if (!m->deps) die("out of memory");
    }
    m->deps[m->dep_count++] = d;
}

static char *dup_or_null(const char *s) {
    return (s && s[0]) ? xstrdup(s) : NULL;
}

static Manifest *manifest_parse(const char *path) {
    bool ok = false;
    char *data = read_file(path, &ok);
    if (!ok) return NULL;
    Manifest *m = xcalloc(1, sizeof(Manifest));
    bool in_deps = false;
    int dep_indent = -1;
    DepSpec *cur = NULL;

    char *save = data;
    char *line;
    while ((line = strsep(&save, "\n")) != NULL) {
        size_t ln = strlen(line);
        while (ln > 0 && (line[ln - 1] == '\r' || line[ln - 1] == '\n')) line[--ln] = '\0';
        strip_comment(line);
        trim(line);
        if (line[0] == '\0') continue;
        int indent = indent_of(line);
        char *content = line;
        while (*content == ' ' || *content == '\t') content++;
        char *key = NULL, *value = NULL;
        if (!split_kv(content, &key, &value)) continue;

        if (indent == 0) {
            if (strcmp(key, "name") == 0) {
                m->name = dup_or_null(value);
                in_deps = false;
            } else if (strcmp(key, "version") == 0) {
                m->version = dup_or_null(value);
                in_deps = false;
            } else if (strcmp(key, "dependencies") == 0) {
                in_deps = true;
                dep_indent = -1;
                cur = NULL;
            } else {
                in_deps = false;
            }
            continue;
        }
        if (!in_deps) continue;
        if (dep_indent < 0) dep_indent = indent;
        if (indent == dep_indent) {
            if (value[0] != '\0') continue; /* inline maps are not supported */
            DepSpec d;
            memset(&d, 0, sizeof(d));
            d.name = xstrdup(key);
            manifest_add_dep(m, d);
            cur = &m->deps[m->dep_count - 1];
        } else if (indent > dep_indent && cur != NULL) {
            if (strcmp(key, "github") == 0) cur->github = xstrdup(value);
            else if (strcmp(key, "git") == 0) cur->git = xstrdup(value);
            else if (strcmp(key, "version") == 0) cur->version = xstrdup(value);
            else if (strcmp(key, "branch") == 0) cur->branch = xstrdup(value);
            else if (strcmp(key, "commit") == 0 || strcmp(key, "ref") == 0) cur->commit = xstrdup(value);
        }
    }
    return m;
}

typedef struct LockEntry {
    char *name;
    char *source;
    char *commit;
} LockEntry;

typedef struct Lock {
    LockEntry *entries;
    int count;
    int cap;
} Lock;

static LockEntry *lock_find(Lock *l, const char *name) {
    if (!l) return NULL;
    for (int i = 0; i < l->count; i++) {
        if (strcmp(l->entries[i].name, name) == 0) return &l->entries[i];
    }
    return NULL;
}

static void lock_set(Lock *l, const char *name, const char *source, const char *commit) {
    LockEntry *e = lock_find(l, name);
    if (e) {
        free(e->source);
        free(e->commit);
        e->source = xstrdup(source);
        e->commit = xstrdup(commit);
        return;
    }
    if (l->count == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->entries = realloc(l->entries, sizeof(LockEntry) * (size_t)l->cap);
        if (!l->entries) die("out of memory");
    }
    e = &l->entries[l->count++];
    e->name = xstrdup(name);
    e->source = xstrdup(source);
    e->commit = xstrdup(commit);
}

static Lock *lock_parse(const char *path) {
    bool ok = false;
    char *data = read_file(path, &ok);
    if (!ok) return NULL;
    Lock *l = xcalloc(1, sizeof(Lock));
    bool in_chips = false;
    LockEntry *cur = NULL;
    int entry_indent = -1;
    char *save = data;
    char *line;
    while ((line = strsep(&save, "\n")) != NULL) {
        size_t ln = strlen(line);
        while (ln > 0 && (line[ln - 1] == '\r' || line[ln - 1] == '\n')) line[--ln] = '\0';
        strip_comment(line);
        trim(line);
        if (line[0] == '\0') continue;
        int indent = indent_of(line);
        char *content = line;
        while (*content == ' ' || *content == '\t') content++;
        char *key = NULL, *value = NULL;
        if (!split_kv(content, &key, &value)) continue;
        if (indent == 0) {
            in_chips = (strcmp(key, "chips") == 0);
            cur = NULL;
            entry_indent = -1;
            continue;
        }
        if (!in_chips) continue;
        if (entry_indent < 0) entry_indent = indent;
        if (indent == entry_indent && value[0] == '\0') {
            lock_set(l, key, "", "");
            cur = &l->entries[l->count - 1];
        } else if (indent > entry_indent && cur != NULL) {
            if (strcmp(key, "source") == 0) {
                free(cur->source);
                cur->source = xstrdup(value);
            } else if (strcmp(key, "commit") == 0) {
                free(cur->commit);
                cur->commit = xstrdup(value);
            }
        }
    }
    return l;
}

static void lock_write(const char *path, Lock *l) {
    size_t cap = 256;
    size_t len = 0;
    char *buf = xcalloc(1, cap);
    #define APPEND(...) do { \
        char *_tmp = xasprintf(__VA_ARGS__); \
        size_t _n = strlen(_tmp); \
        while (len + _n + 1 > cap) { cap *= 2; buf = realloc(buf, cap); if (!buf) die("out of memory"); } \
        memcpy(buf + len, _tmp, _n + 1); len += _n; free(_tmp); \
    } while (0)
    APPEND("version: 1\nchips:\n");
    for (int i = 0; i < l->count; i++) {
        APPEND("  %s:\n    source: %s\n    commit: %s\n",
               l->entries[i].name, l->entries[i].source, l->entries[i].commit);
    }
    if (!write_file(path, buf)) die("cannot write '%s': %s", path, strerror(errno));
    free(buf);
    #undef APPEND
}

static int run_capture(char *const argv[], char *out, size_t out_cap) {
    int pipefd[2] = { -1, -1 };
    if (out != NULL) {
        if (pipe(pipefd) != 0) die("pipe failed: %s", strerror(errno));
    }
    pid_t pid = fork();
    if (pid < 0) die("fork failed: %s", strerror(errno));
    if (pid == 0) {
        if (out != NULL) {
            dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[0]);
            close(pipefd[1]);
            int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) {
                dup2(devnull, STDERR_FILENO);
                close(devnull);
            }
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (out != NULL) {
        close(pipefd[1]);
        size_t got = 0;
        if (out_cap > 0) out[0] = '\0';
        while (got + 1 < out_cap) {
            ssize_t n = read(pipefd[0], out + got, out_cap - 1 - got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        out[got] = '\0';
        close(pipefd[0]);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) die("waitpid failed: %s", strerror(errno));
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

static void trim_newline(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
    while (*s == ' ' || *s == '\t') memmove(s, s + 1, strlen(s));
}

static bool valid_name(const char *s) {
    if (!s || !s[0] || s[0] == '.') return false;
    for (const char *p = s; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '-' || *p == '.')) return false;
    }
    return true;
}

static char *dep_source(DepSpec *d) {
    if (d->github) return xasprintf("github:%s", d->github);
    if (d->git) return xasprintf("git:%s", d->git);
    die("dependency '%s' needs 'github:' or 'git:'", d->name);
    return NULL;
}

static char *dep_url(DepSpec *d) {
    if (d->github) {
        const char *g = d->github;
        if (strstr(g, "://") || strchr(g, ':') || g[0] == '/' || g[0] == '.') return xstrdup(g);
        char *trimmed = xstrdup(g);
        size_t n = strlen(trimmed);
        while (n > 0 && trimmed[n - 1] == '/') trimmed[--n] = '\0';
        char *url = xasprintf("https://github.com/%s.git", trimmed);
        free(trimmed);
        return url;
    }
    if (d->git) return xstrdup(d->git);
    die("dependency '%s' needs 'github:' or 'git:'", d->name);
    return NULL;
}

static int git_checkout(const char *dir, const char *ref) {
    char *argv[] = { "git", "-C", (char *)dir, "checkout", "--quiet", (char *)ref, NULL };
    char scratch[8];
    return run_capture(argv, scratch, sizeof(scratch));
}

static char *git_head(const char *dir) {
    char buf[128];
    char *argv[] = { "git", "-C", (char *)dir, "rev-parse", "HEAD", NULL };
    if (run_capture(argv, buf, sizeof(buf)) != 0) return NULL;
    trim_newline(buf);
    return buf[0] ? xstrdup(buf) : NULL;
}

typedef struct Seen {
    char *name;
    char *source;
} Seen;

typedef struct SeenList {
    Seen *items;
    int count;
    int cap;
} SeenList;

static Seen *seen_find(SeenList *s, const char *name) {
    for (int i = 0; i < s->count; i++) {
        if (strcmp(s->items[i].name, name) == 0) return &s->items[i];
    }
    return NULL;
}

static void seen_add(SeenList *s, const char *name, const char *source) {
    if (s->count == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 8;
        s->items = realloc(s->items, sizeof(Seen) * (size_t)s->cap);
        if (!s->items) die("out of memory");
    }
    s->items[s->count].name = xstrdup(name);
    s->items[s->count].source = xstrdup(source);
    s->count++;
}

static bool checkout_spec(const char *tmp, DepSpec *spec, const char *pinned) {
    if (pinned && pinned[0]) {
        if (git_checkout(tmp, pinned) != 0) die("cannot checkout locked commit %s for %s", pinned, spec->name);
        return true;
    }
    if (spec->commit && spec->commit[0]) {
        if (git_checkout(tmp, spec->commit) != 0) die("cannot checkout commit %s for %s", spec->commit, spec->name);
        return true;
    }
    if (spec->version && spec->version[0]) {
        if (git_checkout(tmp, spec->version) == 0) return true;
        char *v = xasprintf("v%s", spec->version);
        bool ok = git_checkout(tmp, v) == 0;
        free(v);
        if (!ok) die("cannot find version '%s' for %s", spec->version, spec->name);
        return true;
    }
    if (spec->branch && spec->branch[0]) {
        if (git_checkout(tmp, spec->branch) == 0) return true;
        char *remote = xasprintf("origin/%s", spec->branch);
        bool ok = git_checkout(tmp, remote) == 0;
        free(remote);
        if (!ok) die("cannot checkout branch '%s' for %s", spec->branch, spec->name);
        return true;
    }
    return true; /* default branch already checked out by clone */
}

static void install_dep(const char *root, DepSpec *spec, bool update, Lock *old_lock,
                        Lock *new_lock, SeenList *seen, int depth) {
    if (depth > 32) die("dependency cycle or nesting too deep at '%s'", spec->name);
    if (!valid_name(spec->name)) die("invalid dependency name '%s'", spec->name ? spec->name : "");
    char *source = dep_source(spec);
    Seen *prior = seen_find(seen, spec->name);
    if (prior) {
        if (strcmp(prior->source, source) != 0) {
            die("dependency '%s' requested from two different sources (%s and %s)",
                spec->name, prior->source, source);
        }
        free(source);
        return;
    }

    char *url = dep_url(spec);
    char *dest = xasprintf("%s/chips/%s", root, spec->name);
    char *pinned = NULL;
    if (!update && old_lock) {
        LockEntry *le = lock_find(old_lock, spec->name);
        if (le && le->source && strcmp(le->source, source) == 0 && le->commit && le->commit[0]) {
            pinned = xstrdup(le->commit);
        }
    }

    bool reused = false;
    if (pinned) {
        char *current = git_head(dest);
        if (current && strcmp(current, pinned) == 0) {
            reused = true;
            printf("Using %s %s\n", spec->name, pinned);
            lock_set(new_lock, spec->name, source, pinned);
        }
        free(current);
    }

    if (!reused) {
        char *tmp = xasprintf("%s/chips/.tmp-%ld-%s", root, (long)getpid(), spec->name);
        rm_rf(tmp);
        char *clone_argv[] = { "git", "clone", "--quiet", url, tmp, NULL };
        if (run_capture(clone_argv, NULL, 0) != 0) {
            die("cannot clone %s (%s)", url, spec->name);
        }
        checkout_spec(tmp, spec, pinned);
        char *commit = git_head(tmp);
        if (!commit) die("cannot resolve HEAD for %s", spec->name);
        rm_rf(dest);
        if (rename(tmp, dest) != 0) {
            die("cannot install %s to %s: %s", spec->name, dest, strerror(errno));
        }
        printf("Installed %s %s\n", spec->name, commit);
        lock_set(new_lock, spec->name, source, commit);
        free(commit);
        free(tmp);
    }

    seen_add(seen, spec->name, source);
    char *child_manifest_path = xasprintf("%s/chips.yml", dest);
    Manifest *child = manifest_parse(child_manifest_path);
    free(child_manifest_path);
    if (child) {
        for (int i = 0; i < child->dep_count; i++) {
            install_dep(root, &child->deps[i], update, old_lock, new_lock, seen, depth + 1);
        }
    }
    free(url);
    free(dest);
    free(source);
    free(pinned);
}

static char *find_project_root(void) {
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) die("getcwd failed: %s", strerror(errno));
    char *dir = xstrdup(cwd);
    for (;;) {
        char *probe = xasprintf("%s/chips.yml", dir);
        bool ok = file_exists(probe);
        free(probe);
        if (ok) return dir;
        char *slash = strrchr(dir, '/');
        if (!slash || slash == dir) break;
        *slash = '\0';
    }
    free(dir);
    return xstrdup(cwd);
}

static void usage(void) {
    fprintf(stderr,
            "usage: chips <command> [options]\n"
            "commands:\n"
            "  init       create a chips.yml in the current directory\n"
            "  install    install dependencies from chips.yml into chips/ (respects chips.lock)\n"
            "  update     re-resolve and install dependencies, ignoring locked commits\n"
            "  list       show installed chips from chips.lock\n"
            "  version    show version\n");
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        usage();
        return argc < 2 ? 2 : 0;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        puts(CHIPS_VERSION);
        return 0;
    }
    if (strcmp(cmd, "init") == 0) {
        char *root = find_project_root();
        char *manifest_path = xasprintf("%s/chips.yml", root);
        if (file_exists(manifest_path)) die("chips.yml already exists");
        char *base = xstrdup(root);
        char *slash = strrchr(base, '/');
        const char *name = slash ? slash + 1 : base;
        char *content = xasprintf("name: %s\nversion: 0.1.0\ndependencies:\n", name);
        if (!write_file(manifest_path, content)) die("cannot write chips.yml");
        printf("Created %s\n", manifest_path);
        free(content);
        free(base);
        free(manifest_path);
        free(root);
        return 0;
    }

    char *root = find_project_root();
    if (strcmp(cmd, "list") == 0) {
        char *lock_path = xasprintf("%s/chips.lock", root);
        Lock *l = lock_parse(lock_path);
        if (!l) {
            printf("no chips installed (missing chips.lock)\n");
        } else {
            for (int i = 0; i < l->count; i++) {
                printf("%s %s %s\n", l->entries[i].name, l->entries[i].commit, l->entries[i].source);
            }
        }
        free(lock_path);
        free(root);
        return 0;
    }

    bool is_install = strcmp(cmd, "install") == 0;
    bool is_update = strcmp(cmd, "update") == 0;
    if (!is_install && !is_update) {
        fprintf(stderr, "chips: unknown command '%s'\n", cmd);
        usage();
        free(root);
        return 2;
    }

    char *manifest_path = xasprintf("%s/chips.yml", root);
    Manifest *m = manifest_parse(manifest_path);
    if (!m) die("cannot read '%s' (run `chips init`?)", manifest_path);
    char *chips_dir = xasprintf("%s/chips", root);
    mkdir_ignore(chips_dir);
    char *lock_path = xasprintf("%s/chips.lock", root);
    Lock *old_lock = is_install ? lock_parse(lock_path) : NULL;
    Lock new_lock;
    memset(&new_lock, 0, sizeof(new_lock));
    SeenList seen;
    memset(&seen, 0, sizeof(seen));

    for (int i = 0; i < m->dep_count; i++) {
        install_dep(root, &m->deps[i], is_update, old_lock, &new_lock, &seen, 0);
    }
    lock_write(lock_path, &new_lock);
    printf("Locked %d chip%s in %s\n", new_lock.count, new_lock.count == 1 ? "" : "s", lock_path);

    free(manifest_path);
    free(chips_dir);
    free(lock_path);
    free(root);
    return 0;
}
