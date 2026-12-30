#define _GNU_SOURCE

#include "stonec.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void print_finished(const char *label, double start, bool json_diag) {
    if (json_diag) return;
    double elapsed = monotonic_seconds() - start;
    fprintf(stderr, "Finished %s in %.2fs\n", label, elapsed);
}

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

static char *g_project_root = NULL;
static const char *g_override_path = NULL;
static const char *g_override_file = NULL;

static char *find_repo_root(void);

static char *try_stone_path(const char *base) {
    struct stat st;
    if (stat(base, &st) == 0 && S_ISREG(st.st_mode)) return xstrdup(base);
    if (!ends_with(base, ".stone")) {
        char *p = xasprintf("%s.stone", base);
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) return p;
        free(p);
    }
    return NULL;
}

static bool dir_has_chips(const char *dir) {
    char *m = xasprintf("%s/chips.yml", dir);
    bool ok = access(m, F_OK) == 0;
    free(m);
    if (!ok) {
        char *d = xasprintf("%s/chips", dir);
        ok = access(d, F_OK) == 0;
        free(d);
    }
    return ok;
}

static char *find_project_root_for(const char *input) {
    char resolved[PATH_MAX];
    const char *path = realpath(input, resolved) ? resolved : input;
    char *dir = path_dirname(path);
    char *cur = dir;
    for (;;) {
        if (dir_has_chips(cur)) {
            char *found = xstrdup(cur);
            free(dir);
            return found;
        }
        char *slash = strrchr(cur, '/');
        if (!slash || slash == cur) break;
        *slash = '\0';
    }
    free(dir);
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd))) return xstrdup(cwd);
    return xstrdup(".");
}

static char *resolve_std_require(const char *req) {
    if (strcmp(req, "spec") == 0) {
        char *root = find_repo_root();
        char *base = xasprintf("%s/std/spec", root);
        char *found = try_stone_path(base);
        if (!found) {
            struct stat st;
            if (stat(base, &st) == 0 && S_ISDIR(st.st_mode)) found = xstrdup(base);
        }
        free(base);
        free(root);
        return found;
    }
    if (strcmp(req, "std") != 0 && strncmp(req, "std/", 4) != 0) return NULL;
    char *root = find_repo_root();
    char *base = NULL;
    if (strcmp(req, "std") == 0) {
        base = xasprintf("%s/std/std", root);
    } else {
        base = xasprintf("%s/std/%s", root, req + 4);
    }
    char *found = try_stone_path(base);
    if (!found) {
        struct stat st;
        if (stat(base, &st) == 0 && S_ISDIR(st.st_mode)) found = xstrdup(base);
    }
    free(base);
    free(root);
    return found;
}

static char *resolve_chip_require(const char *req) {
    if (!g_project_root) return NULL;
    const char *slash = strchr(req, '/');
    if (slash != NULL) {
        char *chip = xstrndup(req, (size_t)(slash - req));
        const char *sub = slash + 1;
        char *bases[4];
        int nb = 0;
        bases[nb++] = xasprintf("%s/chips/%s/src/%s", g_project_root, chip, sub);
        bases[nb++] = xasprintf("%s/chips/%s/src/%s/%s", g_project_root, chip, chip, sub);
        bases[nb++] = xasprintf("%s/chips/%s/%s", g_project_root, chip, sub);
        char *found = NULL;
        for (int i = 0; i < nb && !found; i++) found = try_stone_path(bases[i]);
        for (int i = 0; i < nb; i++) free(bases[i]);
        free(chip);
        return found;
    }
    char *bases[6];
    int nb = 0;
    bases[nb++] = xasprintf("%s/chips/%s/src/%s", g_project_root, req, req);
    bases[nb++] = xasprintf("%s/chips/%s/src/lib", g_project_root, req);
    bases[nb++] = xasprintf("%s/chips/%s/%s", g_project_root, req, req);
    bases[nb++] = xasprintf("%s/chips/%s/lib", g_project_root, req);
    bases[nb++] = xasprintf("%s/chips/%s/src/main", g_project_root, req);
    bases[nb++] = xasprintf("%s/chips/%s/main", g_project_root, req);
    char *found = NULL;
    for (int i = 0; i < nb && !found; i++) found = try_stone_path(bases[i]);
    for (int i = 0; i < nb; i++) free(bases[i]);
    return found;
}

static void load_file(Program *prog, const char *path);

static int cmp_entry_names(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void load_directory_files(Program *prog, const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    char **names = NULL;
    int count = 0, cap = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            names = xrealloc(names, sizeof(char *) * (size_t)cap);
        }
        names[count++] = xstrdup(ent->d_name);
    }
    closedir(d);
    if (count > 1) qsort(names, (size_t)count, sizeof(char *), cmp_entry_names);
    for (int i = 0; i < count; i++) {
        char *full = xasprintf("%s/%s", dir, names[i]);
        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                load_directory_files(prog, full);
            } else if (S_ISREG(st.st_mode) && ends_with(full, ".stone")) {
                load_file(prog, full);
            }
        }
        free(full);
        free(names[i]);
    }
    free(names);
}

static bool try_load_directory(Program *prog, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    load_directory_files(prog, path);
    return true;
}

/* Rails-style view path inference: a `.stone` file under a `views/`
 * directory becomes a Mountain request view module. For example:
 *   views/clients/index.stone               -> ClientsIndexView
 *   views/clients/memberships/index.stone   -> Clients::MembershipsIndexView
 * Its top-level statements become `def render : String`, and the module
 * includes `Mountain::RequestView` so the controller view injector picks it
 * up. Files that declare a module explicitly keep their existing meaning. */
static const char *path_after_views_dir(const char *path) {
    const char *p = path;
    const char *found = NULL;
    while ((p = strstr(p, "views/")) != NULL) {
        if (p == path || p[-1] == '/') found = p + 6;
        p += 6;
    }
    return found;
}

static char *pascal_segment(const char *s, size_t len) {
    StrBuf b;
    sb_init(&b);
    bool cap = true;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '_' || c == '-' || c == ' ') {
            cap = true;
            continue;
        }
        if (cap && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        sb_putc(&b, c);
        cap = false;
    }
    return sb_take(&b);
}

static char *view_module_name_for_path(const char *path) {
    const char *rel = path_after_views_dir(path);
    if (rel == NULL || !ends_with(rel, ".stone")) return NULL;
    size_t rel_len = strlen(rel) - 6;
    const char *starts[64];
    size_t lens[64];
    int count = 0;
    size_t i = 0;
    while (i < rel_len) {
        while (i < rel_len && rel[i] == '/') i++;
        if (i >= rel_len) break;
        size_t start = i;
        while (i < rel_len && rel[i] != '/') i++;
        if (count >= 64) return NULL;
        starts[count] = rel + start;
        lens[count] = i - start;
        count++;
    }
    if (count == 0) return NULL;
    int dir_count = count - 1;
    StrBuf out;
    sb_init(&out);
    for (int d = 0; d < dir_count; d++) {
        char *part = pascal_segment(starts[d], lens[d]);
        sb_puts(&out, part);
        free(part);
        if (d + 1 < dir_count) sb_puts(&out, "::");
    }
    char *action = pascal_segment(starts[count - 1], lens[count - 1]);
    sb_puts(&out, action);
    sb_puts(&out, "View");
    free(action);
    return sb_take(&out);
}

static Stmt *empty_string_stmt(void) {
    Expr *lit = xcalloc(1, sizeof(Expr));
    lit->kind = EX_STRING;
    lit->line = 1;
    Stmt *st = xcalloc(1, sizeof(Stmt));
    st->kind = ST_EXPR;
    st->line = 1;
    st->u.expr_stmt.expr = lit;
    return st;
}

static bool migration_module_has_include(ModuleDecl *m, const char *name) {
    for (int i = 0; i < m->include_count; i++) {
        if (strcmp(m->includes[i], name) == 0) return true;
    }
    return false;
}

static void migration_module_add_include(ModuleDecl *m, const char *name) {
    if (migration_module_has_include(m, name)) return;
    if (m->include_count == m->include_cap) {
        m->include_cap = m->include_cap ? m->include_cap * 2 : 2;
        m->includes = xrealloc(m->includes, sizeof(char *) * (size_t)m->include_cap);
    }
    m->includes[m->include_count++] = xstrdup(name);
}

static bool migration_module_has_lifecycle(ModuleDecl *m) {
    for (int i = 0; i < m->method_count; i++) {
        const char *name = m->methods[i]->name;
        if (strcmp(name, "change") == 0 || strcmp(name, "up") == 0 ||
            strcmp(name, "down") == 0) return true;
    }
    return false;
}

/* Rails migration file conventions:
 *   db/migrate/<timestamp>_<name>.stone
 * The leading digits are the migration version, so migration files only need
 * a module with `def change` (or up/down). Explicit `version "..."` still
 * overrides the filename version. */
static char *migration_version_from_path(const char *path) {
    const char *p = path;
    const char *found = NULL;
    while ((p = strstr(p, "db/migrate/")) != NULL) {
        found = p + 11;
        p += 11;
    }
    if (found == NULL) return NULL;
    const char *slash = strrchr(found, '/');
    const char *base = slash != NULL ? slash + 1 : found;
    size_t n = 0;
    while (base[n] >= '0' && base[n] <= '9') n++;
    if (n == 0) return NULL;
    if (base[n] != '_' && base[n] != '.') return NULL;
    return xstrndup(base, n);
}

static void apply_migration_file_metadata(ParsedUnit *unit, const char *path) {
    char *version = migration_version_from_path(path);
    for (int i = 0; i < unit->module_count; i++) {
        ModuleDecl *m = unit->modules[i];
        bool is_migration = migration_module_has_include(m, "Mountain::Migration");
        if (version != NULL && (is_migration || migration_module_has_lifecycle(m))) {
            if (m->migration_version == NULL || m->migration_version[0] == '\0') {
                m->migration_version = xstrdup(version);
            }
            migration_module_add_include(m, "Mountain::Migration");
        }
    }
    free(version);
}

static bool is_schema_file(const char *path) {
    return ends_with(path, "/db/schema.stone") || strcmp(path, "db/schema.stone") == 0;
}

static char *schema_literal_string(Expr *e) {
    if (e == NULL) return NULL;
    if (e->kind == EX_STRING && e->u.str_lit.count == 1 &&
        e->u.str_lit.parts != NULL && !e->u.str_lit.parts[0].is_expr) {
        return xstrdup(e->u.str_lit.parts[0].text ? e->u.str_lit.parts[0].text : "");
    }
    if (e->kind == EX_SYMBOL) return xstrdup(e->u.symbol.name ? e->u.symbol.name : "");
    return NULL;
}

static const char *schema_map_sql_type(const char *raw) {
    if (raw == NULL) return "String";
    while (*raw == ' ' || *raw == '\t') raw++;
    if (strncmp(raw, "int", 3) == 0 || strncmp(raw, "INT", 3) == 0) return "Int";
    if (strncmp(raw, "bool", 4) == 0 || strncmp(raw, "BOOL", 4) == 0) return "Bool";
    if (strncmp(raw, "float", 5) == 0 || strncmp(raw, "FLOAT", 5) == 0 ||
        strncmp(raw, "real", 4) == 0 || strncmp(raw, "REAL", 4) == 0 ||
        strncmp(raw, "double", 6) == 0 || strncmp(raw, "DOUBLE", 6) == 0 ||
        strncmp(raw, "decimal", 7) == 0 || strncmp(raw, "DECIMAL", 7) == 0 ||
        strncmp(raw, "numeric", 7) == 0 || strncmp(raw, "NUMERIC", 7) == 0) return "Float";
    return "String";
}

static const char *schema_column_type_name(const char *method) {
    if (strcmp(method, "integer") == 0 || strcmp(method, "int") == 0 ||
        strcmp(method, "bigint") == 0) return "Int";
    if (strcmp(method, "boolean") == 0) return "Bool";
    if (strcmp(method, "float") == 0 || strcmp(method, "decimal") == 0) return "Float";
    if (strcmp(method, "string") == 0 || strcmp(method, "text") == 0 ||
        strcmp(method, "datetime") == 0 || strcmp(method, "timestamp") == 0 ||
        strcmp(method, "date") == 0 || strcmp(method, "time") == 0 ||
        strcmp(method, "json") == 0 || strcmp(method, "jsonb") == 0 ||
        strcmp(method, "binary") == 0) return "String";
    return NULL;
}

static Expr *schema_positional_arg(Expr **args, int argc, int pos) {
    int seen = 0;
    for (int i = 0; i < argc; i++) {
        if (args[i] == NULL || args[i]->kind == EX_NAMED_ARG) continue;
        if (seen == pos) return args[i];
        seen++;
    }
    return NULL;
}

static Expr *schema_named_arg(Expr **args, int argc, const char *name) {
    for (int i = 0; i < argc; i++) {
        if (args[i] != NULL && args[i]->kind == EX_NAMED_ARG &&
            strcmp(args[i]->u.named_arg.name, name) == 0) {
            return args[i]->u.named_arg.value;
        }
    }
    return NULL;
}

static bool schema_named_false(Expr **args, int argc, const char *name) {
    Expr *v = schema_named_arg(args, argc, name);
    return v != NULL && v->kind == EX_BOOL && !v->u.bool_lit.value;
}

static SchemaTable *schema_new_table(Program *prog, const char *name) {
    if (prog->schema_table_count == prog->schema_table_cap) {
        prog->schema_table_cap = prog->schema_table_cap ? prog->schema_table_cap * 2 : 8;
        prog->schema_tables = xrealloc(prog->schema_tables,
            sizeof(SchemaTable) * (size_t)prog->schema_table_cap);
    }
    SchemaTable *t = &prog->schema_tables[prog->schema_table_count++];
    memset(t, 0, sizeof(*t));
    t->name = xstrdup(name);
    return t;
}

static void schema_table_add_column(SchemaTable *t, const char *name,
    const char *type_name, int line) {
    if (name == NULL || name[0] == '\0') return;
    for (int i = 0; i < t->column_count; i++) {
        if (strcmp(t->columns[i].name, name) == 0) return;
    }
    if (t->column_count == t->column_cap) {
        t->column_cap = t->column_cap ? t->column_cap * 2 : 8;
        t->columns = xrealloc(t->columns,
            sizeof(SchemaColumn) * (size_t)t->column_cap);
    }
    t->columns[t->column_count++] = (SchemaColumn){
        xstrdup(name), xstrdup(type_name ? type_name : "String"), line, false
    };
}

static void schema_table_mark_generated(SchemaTable *t, const char *name) {
    if (t == NULL || name == NULL) return;
    for (int i = 0; i < t->column_count; i++) {
        if (strcmp(t->columns[i].name, name) == 0) {
            t->columns[i].generated = true;
            return;
        }
    }
}

static void schema_collect_table(Program *prog, Expr *block) {
    if (block == NULL || block->kind != EX_BLOCK_CALL) return;
    if (block->u.block_call.method == NULL ||
        strcmp(block->u.block_call.method, "create_table") != 0) return;
    Expr *name_expr = schema_positional_arg(block->u.block_call.args,
                                            block->u.block_call.argc, 0);
    char *table_name = schema_literal_string(name_expr);
    if (table_name == NULL || table_name[0] == '\0') {
        free(table_name);
        return;
    }
    for (int ti = 0; ti < prog->schema_table_count; ti++) {
        if (strcmp(prog->schema_tables[ti].name, table_name) == 0) {
            fatal_line(block->line,
                "duplicate schema table '%s'; regenerate db/schema.stone", table_name);
        }
    }
    SchemaTable *t = schema_new_table(prog, table_name);
    free(table_name);
    bool wants_id = !schema_named_false(block->u.block_call.args,
                                        block->u.block_call.argc, "id");
    const char *pk_name = "id";
    Expr *pk_expr = schema_named_arg(block->u.block_call.args,
                                     block->u.block_call.argc, "primary_key");
    char *pk_literal = schema_literal_string(pk_expr);
    if (pk_literal != NULL && pk_literal[0] != '\0') pk_name = pk_literal;
    if (wants_id) schema_table_add_column(t, pk_name, "Int", block->line);
    free(pk_literal);
    const char *param = NULL;
    if (block->u.block_call.param_count > 0) param = block->u.block_call.params[0];
    StmtList *body = &block->u.block_call.body;
    for (int i = 0; i < body->count; i++) {
        Stmt *s = body->items[i];
        if (s == NULL || s->kind != ST_EXPR) continue;
        Expr *e = s->u.expr_stmt.expr;
        if (e == NULL || e->kind != EX_MEMBER) continue;
        if (param != NULL && e->u.member.obj != NULL &&
            e->u.member.obj->kind == EX_IDENT &&
            strcmp(e->u.member.obj->u.ident.name, param) != 0) continue;
        const char *method = e->u.member.name;
        if (strcmp(method, "timestamps") == 0) {
            schema_table_add_column(t, "created_at", "String", e->line);
            schema_table_add_column(t, "updated_at", "String", e->line);
            continue;
        }
        Expr *col_expr = schema_positional_arg(e->u.member.args, e->u.member.argc, 0);
        char *col = schema_literal_string(col_expr);
        if (col == NULL) continue;
        if (strcmp(method, "references") == 0 || strcmp(method, "belongs_to") == 0) {
            char *fk = xasprintf("%s_id", col);
            schema_table_add_column(t, fk, "Int", e->line);
            free(fk);
            Expr *poly = schema_named_arg(e->u.member.args, e->u.member.argc, "polymorphic");
            if (poly != NULL && ((poly->kind == EX_BOOL && poly->u.bool_lit.value) ||
                                 poly->kind == EX_STRING)) {
                char *ft = xasprintf("%s_type", col);
                schema_table_add_column(t, ft, "String", e->line);
                free(ft);
            }
            free(col);
            continue;
        }
        if (strcmp(method, "index") == 0 || strcmp(method, "foreign_key") == 0 ||
            strcmp(method, "check") == 0 || strcmp(method, "composite_primary_key") == 0) {
            free(col);
            continue;
        }
        const char *ty = schema_column_type_name(method);
        if (strcmp(method, "generated_column") == 0) {
            Expr *type_expr = schema_positional_arg(e->u.member.args, e->u.member.argc, 1);
            char *raw = schema_literal_string(type_expr);
            ty = schema_map_sql_type(raw);
            free(raw);
            if (ty != NULL) {
                schema_table_add_column(t, col, ty, e->line);
                schema_table_mark_generated(t, col);
            }
            free(col);
            continue;
        }
        if (strcmp(method, "column") == 0 || strcmp(method, "column_raw") == 0) {
            Expr *type_expr = schema_positional_arg(e->u.member.args, e->u.member.argc, 1);
            char *raw = schema_literal_string(type_expr);
            ty = schema_map_sql_type(raw);
            free(raw);
        } else if (strcmp(method, "primary_key") == 0 && ty == NULL) {
            Expr *type_expr = schema_positional_arg(e->u.member.args, e->u.member.argc, 1);
            char *raw = schema_literal_string(type_expr);
            ty = raw != NULL ? schema_map_sql_type(raw) : "Int";
            free(raw);
        }
        if (ty != NULL) schema_table_add_column(t, col, ty, e->line);
        free(col);
    }
}

static void schema_collect_expr(Program *prog, Expr *e);
static void schema_collect_stmt_list(Program *prog, StmtList *list);

static void schema_collect_stmt(Program *prog, Stmt *s) {
    if (s == NULL) return;
    switch (s->kind) {
        case ST_EXPR: schema_collect_expr(prog, s->u.expr_stmt.expr); break;
        case ST_ASSIGN:
            schema_collect_expr(prog, s->u.assign.value);
            break;
        case ST_RETURN:
            if (s->u.ret.has_value) schema_collect_expr(prog, s->u.ret.value);
            break;
        case ST_IF:
            for (int i = 0; i < s->u.if_stmt.branch_count; i++) {
                schema_collect_expr(prog, s->u.if_stmt.branches[i].cond);
                schema_collect_stmt_list(prog, &s->u.if_stmt.branches[i].body);
            }
            if (s->u.if_stmt.has_else) schema_collect_stmt_list(prog, &s->u.if_stmt.else_body);
            break;
        case ST_WHILE:
            schema_collect_stmt_list(prog, &s->u.while_stmt.body);
            break;
        case ST_DO_WHILE:
            schema_collect_stmt_list(prog, &s->u.do_while_stmt.body);
            break;
        case ST_LOOP:
            schema_collect_stmt_list(prog, &s->u.loop_stmt.body);
            break;
        case ST_FOR_RANGE:
            schema_collect_stmt_list(prog, &s->u.for_stmt.body);
            break;
        case ST_ITER:
            schema_collect_stmt_list(prog, &s->u.iter_stmt.body);
            break;
        case ST_CASE:
            for (int i = 0; i < s->u.case_stmt.when_count; i++) {
                schema_collect_stmt_list(prog, &s->u.case_stmt.whens[i].body);
            }
            if (s->u.case_stmt.has_else) schema_collect_stmt_list(prog, &s->u.case_stmt.else_body);
            break;
        case ST_TRY:
            schema_collect_stmt_list(prog, &s->u.try_stmt.body);
            schema_collect_stmt_list(prog, &s->u.try_stmt.rescue_body);
            schema_collect_stmt_list(prog, &s->u.try_stmt.ensure_body);
            break;
        default:
            break;
    }
}

static void schema_collect_stmt_list(Program *prog, StmtList *list) {
    if (list == NULL) return;
    for (int i = 0; i < list->count; i++) schema_collect_stmt(prog, list->items[i]);
}

static void schema_collect_expr(Program *prog, Expr *e) {
    if (e == NULL) return;
    if (e->kind == EX_BLOCK_CALL) {
        if (e->u.block_call.method != NULL &&
            strcmp(e->u.block_call.method, "create_table") == 0) {
            schema_collect_table(prog, e);
            return;
        }
        schema_collect_stmt_list(prog, &e->u.block_call.body);
        return;
    }
    switch (e->kind) {
        case EX_CALL:
            for (int i = 0; i < e->u.call.argc; i++) schema_collect_expr(prog, e->u.call.args[i]);
            break;
        case EX_MEMBER:
            schema_collect_expr(prog, e->u.member.obj);
            for (int i = 0; i < e->u.member.argc; i++) schema_collect_expr(prog, e->u.member.args[i]);
            break;
        case EX_BINARY:
            schema_collect_expr(prog, e->u.binary.left);
            schema_collect_expr(prog, e->u.binary.right);
            break;
        default:
            break;
    }
}

static void schema_collect_unit(Program *prog, ParsedUnit *unit) {
    if (unit == NULL) return;
    schema_collect_stmt_list(prog, &unit->top_stmts);
}

static ModuleDecl *wrap_schema_unit(ParsedUnit *unit, const char *path) {
    if (!is_schema_file(path)) return NULL;
    if (unit->module_count > 0 || unit->function_count > 0 ||
        unit->alias_count > 0 || unit->extend_count > 0) return NULL;
    if (unit->top_stmts.count == 0) return NULL;
    ModuleDecl *m = xcalloc(1, sizeof(ModuleDecl));
    m->name = xstrdup("Schema");
    m->line = 1;
    DefDecl *load = xcalloc(1, sizeof(DefDecl));
    load->name = xstrdup("load");
    load->return_type = xstrdup("Bool");
    load->is_type_method = true;
    load->line = 1;
    load->body = unit->top_stmts;
    if (load->body.count > 0) {
        Stmt *last = load->body.items[load->body.count - 1];
        if (last->kind == ST_EXPR) {
            Expr *expr = last->u.expr_stmt.expr;
            last->kind = ST_RETURN;
            last->u.ret.has_value = true;
            last->u.ret.value = expr;
        }
    }
    unit->top_stmts.items = NULL;
    unit->top_stmts.count = 0;
    unit->top_stmts.cap = 0;
    m->methods = xcalloc(1, sizeof(DefDecl *));
    m->methods[0] = load;
    m->method_count = 1;
    m->method_cap = 1;
    return m;
}

static ModuleDecl *wrap_view_unit(ParsedUnit *unit, const char *path) {
    if (unit->module_count > 0 || unit->function_count > 0 ||
        unit->alias_count > 0 || unit->extend_count > 0) return NULL;
    char *name = view_module_name_for_path(path);
    if (name == NULL) return NULL;
    ModuleDecl *m = xcalloc(1, sizeof(ModuleDecl));
    m->name = name;
    m->line = 1;
    m->includes = xcalloc(1, sizeof(char *));
    m->includes[0] = xstrdup("Mountain::RequestView");
    m->include_count = 1;
    m->include_cap = 1;
    DefDecl *render = xcalloc(1, sizeof(DefDecl));
    render->name = xstrdup("render");
    render->return_type = xstrdup("String");
    render->line = 1;
    render->body = unit->top_stmts;
    unit->top_stmts.items = NULL;
    unit->top_stmts.count = 0;
    unit->top_stmts.cap = 0;
    if (render->body.count == 0) stmt_list_push(&render->body, empty_string_stmt());
    m->methods = xcalloc(1, sizeof(DefDecl *));
    m->methods[0] = render;
    m->method_count = 1;
    m->method_cap = 1;
    return m;
}

static void load_file(Program *prog, const char *path) {
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) {
        if (g_override_path != NULL && g_override_file != NULL &&
            strcmp(path, g_override_path) == 0) {
            snprintf(resolved, sizeof(resolved), "%s", path);
        } else {
            fatal("cannot find file '%s': %s", path, strerror(errno));
        }
    }
    if (program_is_loaded(prog, resolved)) return;
    program_add_loaded(prog, resolved);

    const char *source_path = resolved;
    if (g_override_path != NULL && g_override_file != NULL) {
        char override_resolved[PATH_MAX];
        const char *orp = realpath(g_override_path, override_resolved) ? override_resolved : g_override_path;
        if (strcmp(resolved, orp) == 0) source_path = g_override_file;
    }
    char *source = read_entire_file(source_path);
    ParsedUnit *unit = parse_source(source, resolved);
    free(source);

    apply_migration_file_metadata(unit, resolved);
    ModuleDecl *auto_view = wrap_view_unit(unit, resolved);
    if (auto_view != NULL) program_add_module(prog, auto_view);
    if (is_schema_file(resolved)) schema_collect_unit(prog, unit);
    ModuleDecl *auto_schema = wrap_schema_unit(unit, resolved);
    if (auto_schema != NULL) program_add_module(prog, auto_schema);
    for (int i = 0; i < unit->module_count; i++) program_add_module(prog, unit->modules[i]);
    for (int i = 0; i < unit->function_count; i++) program_add_function(prog, unit->functions[i]);
    for (int i = 0; i < unit->alias_count; i++) program_add_alias(prog, unit->aliases[i]);
    for (int i = 0; i < unit->extend_count; i++) program_add_extend(prog, unit->extends[i]);

    char *dir = path_dirname(resolved);
    for (int i = 0; i < unit->require_count; i++) {
        const char *req = unit->requires[i];
        char *full = NULL;
        if (req[0] == '/') {
            if (!try_load_directory(prog, req)) {
                full = try_stone_path(req);
                if (!full) full = xstrdup(req);
                load_file(prog, full);
                free(full);
            }
        } else {
            char *candidate = xasprintf("%s/%s", dir, req);
            if (!try_load_directory(prog, candidate)) {
                full = try_stone_path(candidate);
                free(candidate);
                if (!full) full = resolve_std_require(req);
                if (!full && req[0] != '.') full = resolve_chip_require(req);
                if (!full) fatal("cannot find required file, chip, or std module '%s' (required from '%s')", req, resolved);
                if (!try_load_directory(prog, full)) load_file(prog, full);
                free(full);
            } else {
                free(candidate);
            }
        }
    }
    for (int i = 0; i < unit->top_stmts.count; i++) {
        stmt_list_push(&prog->script, unit->top_stmts.items[i]);
    }
    free(dir);
}

static char *find_repo_root(void) {
    const char *env = getenv("STONE_ROOT");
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
        fprintf(stderr, "stonec: cannot run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) fatal("waitpid failed");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return -1;
    }
    return 0;
}

typedef struct {
    char **items;
    int count;
    int cap;
} SpecPathList;

static void spec_path_add(SpecPathList *list, const char *path) {
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = xrealloc(list->items, sizeof(char *) * (size_t)list->cap);
    }
    list->items[list->count++] = xstrdup(path);
}

static void spec_collect_dir(SpecPathList *list, const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    char **names = NULL;
    int count = 0, cap = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            names = xrealloc(names, sizeof(char *) * (size_t)cap);
        }
        names[count++] = xstrdup(ent->d_name);
    }
    closedir(d);
    if (count > 1) qsort(names, (size_t)count, sizeof(char *), cmp_entry_names);
    for (int i = 0; i < count; i++) {
        char *full = xasprintf("%s/%s", dir, names[i]);
        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                spec_collect_dir(list, full);
            } else if (S_ISREG(st.st_mode) && ends_with(full, "_spec.stone")) {
                spec_path_add(list, full);
            }
        }
        free(full);
        free(names[i]);
    }
    free(names);
}

static int run_command_status(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) fatal("fork failed: %s", strerror(errno));
    if (pid == 0) {
        execvp(argv[0], argv);
        fprintf(stderr, "stonec: cannot run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) fatal("waitpid failed");
    if (!WIFEXITED(status)) return 1;
    return WEXITSTATUS(status);
}

static int run_spec_command(int argc, char **argv) {
    bool release = false;
    bool verbose = false;
    bool fail_fast = false;
    const char *filter = NULL;
    SpecPathList paths;
    memset(&paths, 0, sizeof(paths));
    int argi = 2;
    while (argi < argc) {
        const char *a = argv[argi++];
        if (strcmp(a, "--release") == 0) {
            release = true;
        } else if (strcmp(a, "--verbose") == 0 || strcmp(a, "-v") == 0) {
            verbose = true;
        } else if (strcmp(a, "--fail-fast") == 0) {
            fail_fast = true;
        } else if (strcmp(a, "-e") == 0 || strcmp(a, "--example") == 0) {
            if (argi >= argc) fatal("%s requires a pattern", a);
            filter = argv[argi++];
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            fprintf(stderr, "usage: stonec spec [--release] [--verbose] [--fail-fast] [-e pattern] [spec files or directories...]\n");
            return 0;
        } else if (a[0] == '-') {
            fprintf(stderr, "stonec spec: unknown option '%s'\n", a);
            return 2;
        } else {
            spec_path_add(&paths, a);
        }
    }
    if (paths.count == 0) {
        struct stat st;
        if (stat("spec", &st) != 0 || !S_ISDIR(st.st_mode)) {
            fatal("no spec files found (expected spec/**/*_spec.stone)");
        }
        spec_collect_dir(&paths, "spec");
    } else {
        SpecPathList expanded;
        memset(&expanded, 0, sizeof(expanded));
        for (int i = 0; i < paths.count; i++) {
            struct stat st;
            if (stat(paths.items[i], &st) != 0) {
                fatal("cannot find spec path '%s': %s", paths.items[i], strerror(errno));
            }
            if (S_ISDIR(st.st_mode)) {
                spec_collect_dir(&expanded, paths.items[i]);
            } else {
                spec_path_add(&expanded, paths.items[i]);
            }
        }
        for (int i = 0; i < paths.count; i++) free(paths.items[i]);
        free(paths.items);
        paths = expanded;
    }
    if (paths.count == 0) {
        fatal("no spec files found");
    }
    if (paths.count > 1) qsort(paths.items, (size_t)paths.count, sizeof(char *), cmp_entry_names);

    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), ".");
    setenv("STONE_SPEC_ROOT", cwd, 1);
    setenv("STONE_SPEC_VERBOSE", verbose ? "1" : "0", 1);
    setenv("STONE_SPEC_FAIL_FAST", fail_fast ? "1" : "0", 1);
    setenv("STONE_SPEC_FILTER", filter != NULL ? filter : "", 1);

    Program prog;
    memset(&prog, 0, sizeof(prog));
    char *probe = xasprintf("%s/x", cwd);
    g_project_root = find_project_root_for(probe);
    free(probe);
    char *spec_std = resolve_std_require("spec");
    if (!spec_std) fatal("cannot locate std/spec");
    load_file(&prog, spec_std);
    free(spec_std);
    for (int i = 0; i < paths.count; i++) {
        load_file(&prog, paths.items[i]);
    }
    free(g_project_root);
    g_project_root = NULL;

    char output[PATH_MAX];
    snprintf(output, sizeof(output), "/tmp/stone_spec_%ld", (long)getpid());
    char *root = find_repo_root();
    if (release) {
        char c_path[PATH_MAX];
        snprintf(c_path, sizeof(c_path), "/tmp/stone_spec_%ld.c", (long)getpid());
        compile_program(&prog, c_path, true, false);
        char *runtime_c = xasprintf("%s/runtime/runtime.c", root);
        char *std_runtime_c = xasprintf("%s/runtime/std_runtime.c", root);
        char *process_runtime_c = xasprintf("%s/runtime/process_runtime.c", root);
        char *runtime_inc = xasprintf("%s/runtime", root);
        char *cc_args[] = {
            "cc", "-O2", "-std=c11", "-pthread", "-I", runtime_inc, c_path, runtime_c, std_runtime_c, process_runtime_c,
            "-lgc", "-lsqlite3", "-lz", "-lm", "-lcrypt", "-lcrypto", "-lnghttp2", "-o", output, NULL
        };
        if (run_command(cc_args) != 0) fatal("C compiler failed");
        unlink(c_path);
        free(runtime_c);
        free(std_runtime_c);
        free(process_runtime_c);
        free(runtime_inc);
    } else {
        char obj_path[PATH_MAX];
        snprintf(obj_path, sizeof(obj_path), "/tmp/stone_spec_%ld.o", (long)getpid());
        compile_program(&prog, obj_path, false, false);
        char *runtime_o = xasprintf("%s/build/runtime.o", root);
        char *std_runtime_o = xasprintf("%s/build/std_runtime.o", root);
        char *process_runtime_o = xasprintf("%s/build/process_runtime.o", root);
        if (access(runtime_o, F_OK) != 0) fatal("missing runtime object '%s' (run make first)", runtime_o);
        if (access(std_runtime_o, F_OK) != 0) fatal("missing runtime object '%s' (run make first)", std_runtime_o);
        if (access(process_runtime_o, F_OK) != 0) fatal("missing runtime object '%s' (run make first)", process_runtime_o);
        char *link_args[] = { "cc", "-pthread", obj_path, runtime_o, std_runtime_o, process_runtime_o,
            "-lgc", "-lsqlite3", "-lz", "-lm", "-lcrypt", "-lcrypto", "-lnghttp2", "-o", output, NULL };
        if (run_command(link_args) != 0) fatal("linker failed");
        unlink(obj_path);
        free(runtime_o);
        free(std_runtime_o);
        free(process_runtime_o);
    }
    free(root);
    char *run_args[] = { output, NULL };
    int status = run_command_status(run_args);
    unlink(output);
    for (int i = 0; i < paths.count; i++) free(paths.items[i]);
    free(paths.items);
    return status;
}

static void usage(void) {
    fprintf(stderr, "usage: stonec [build] [--check] [--library] [--json-diagnostics] [--release] [--emit-c] [--override path source] [-o output] input.stone\n");
    fprintf(stderr, "       stonec spec [--release] [--verbose] [--fail-fast] [-e pattern] [spec files or directories...]\n");
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "spec") == 0) {
        return run_spec_command(argc, argv);
    }
    int argi = 1;
    if (argi < argc && strcmp(argv[argi], "build") == 0) argi++;
    const char *input = NULL;
    const char *output = NULL;
    bool release = false;
    bool emit_c = false;
    bool check_only = false;
    bool json_diag = false;
    bool library_mode = false;

    while (argi < argc) {
        const char *a = argv[argi++];
        if (strcmp(a, "-o") == 0) {
            if (argi >= argc) usage();
            output = argv[argi++];
        } else if (strcmp(a, "--release") == 0) {
            release = true;
        } else if (strcmp(a, "--emit-c") == 0) {
            emit_c = true;
        } else if (strcmp(a, "--check") == 0) {
            check_only = true;
        } else if (strcmp(a, "--json-diagnostics") == 0) {
            json_diag = true;
        } else if (strcmp(a, "--library") == 0) {
            library_mode = true;
        } else if (strcmp(a, "--override") == 0) {
            if (argi + 1 >= argc) usage();
            g_override_path = argv[argi++];
            g_override_file = argv[argi++];
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage();
            return 0;
        } else if (a[0] == '-') {
            fprintf(stderr, "stonec: unknown option '%s'\n", a);
            usage();
            return 2;
        } else if (input == NULL) {
            input = a;
        } else {
            fprintf(stderr, "stonec: unexpected argument '%s'\n", a);
            usage();
            return 2;
        }
    }
    if (!input) {
        usage();
        return 2;
    }
    double compile_start = monotonic_seconds();
    if (!output) {
        output = emit_c ? (release ? "a.c" : "a.c") : "a.out";
    }

    diagnostic_set_json(json_diag);
    Program prog;
    memset(&prog, 0, sizeof(prog));
    g_project_root = find_project_root_for(input);
    load_file(&prog, input);
    free(g_project_root);
    g_project_root = NULL;

    if (check_only) {
        char tmp_obj[PATH_MAX];
        snprintf(tmp_obj, sizeof(tmp_obj), "/tmp/stonec_check_%ld.o", (long)getpid());
        compile_program(&prog, tmp_obj, false, library_mode);
        unlink(tmp_obj);
        print_finished("check", compile_start, json_diag);
        return 0;
    }

    char *root = find_repo_root();
    if (emit_c) {
        compile_program(&prog, output, true, library_mode);
        free(root);
        print_finished("C emit", compile_start, json_diag);
        return 0;
    }

    bool use_c = release;
    if (use_c) {
        char c_path[PATH_MAX];
        snprintf(c_path, sizeof(c_path), "/tmp/stonec_%ld.c", (long)getpid());
        compile_program(&prog, c_path, true, library_mode);
        char *runtime_c = xasprintf("%s/runtime/runtime.c", root);
        char *std_runtime_c = xasprintf("%s/runtime/std_runtime.c", root);
        char *process_runtime_c = xasprintf("%s/runtime/process_runtime.c", root);
        char *runtime_inc = xasprintf("%s/runtime", root);
        char *argv2[] = {
            "cc", "-O2", "-std=c11", "-pthread", "-I", runtime_inc, c_path, runtime_c, std_runtime_c, process_runtime_c,
            "-lgc", "-lsqlite3", "-lz", "-lm", "-lcrypt", "-lcrypto", "-lnghttp2", "-o", (char *)output, NULL
        };
        if (run_command(argv2) != 0) fatal("C compiler failed");
        unlink(c_path);
        free(runtime_c);
        free(std_runtime_c);
        free(process_runtime_c);
        free(runtime_inc);
    } else {
        char obj_path[PATH_MAX];
        snprintf(obj_path, sizeof(obj_path), "/tmp/stonec_%ld.o", (long)getpid());
        compile_program(&prog, obj_path, false, library_mode);
        char *runtime_o = xasprintf("%s/build/runtime.o", root);
        char *std_runtime_o = xasprintf("%s/build/std_runtime.o", root);
        char *process_runtime_o = xasprintf("%s/build/process_runtime.o", root);
        if (access(runtime_o, F_OK) != 0) fatal("missing runtime object '%s' (run make first)", runtime_o);
        if (access(std_runtime_o, F_OK) != 0) fatal("missing runtime object '%s' (run make first)", std_runtime_o);
        if (access(process_runtime_o, F_OK) != 0) fatal("missing runtime object '%s' (run make first)", process_runtime_o);
        char *argv_cc[] = { "cc", "-pthread", obj_path, runtime_o, std_runtime_o, process_runtime_o, "-lgc", "-lsqlite3", "-lz", "-lm", "-lcrypt", "-lcrypto", "-lnghttp2", "-o", (char *)output, NULL };
        if (run_command(argv_cc) != 0) fatal("linker failed");
        unlink(obj_path);
        free(runtime_o);
        free(std_runtime_o);
        free(process_runtime_o);
    }
    free(root);
    print_finished(release ? "release build [optimized]" : "native build", compile_start, json_diag);
    return 0;
}
