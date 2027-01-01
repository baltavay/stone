#ifndef STONEC_H
#define STONEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Utilities and fatal diagnostics                                    */
/* ------------------------------------------------------------------ */

void *xcalloc(size_t n, size_t size);
void *xrealloc(void *p, size_t size);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xasprintf(const char *fmt, ...);

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

void sb_init(StrBuf *sb);
void sb_putc(StrBuf *sb, char c);
void sb_putn(StrBuf *sb, const char *s, size_t n);
void sb_puts(StrBuf *sb, const char *s);
char *sb_take(StrBuf *sb);

extern char g_fatal_msg[2048];
_Noreturn void fatal(const char *fmt, ...);
_Noreturn void fatal_line(int line, const char *fmt, ...);
_Noreturn void fatal_at_line(int line, int col, int len, const char *fmt, ...);
int diagnostic_register_source(const char *path, const char *source);
void diagnostic_set_json(bool enabled);

/* ------------------------------------------------------------------ */
/* Lexer                                                              */
/* ------------------------------------------------------------------ */

typedef enum TokenKind {
    TK_EOF = 0,
    TK_NEWLINE,
    TK_IDENT,
    TK_INT,
    TK_FLOAT,
    TK_STRING,
    TK_LPAREN,
    TK_RPAREN,
    TK_LBRACKET,
    TK_RBRACKET,
    TK_LBRACE,
    TK_RBRACE,
    TK_FATARROW,
    TK_COMMA,
    TK_COLON,
    TK_COLONCOLON,
    TK_QUESTION,
    TK_DOT,
    TK_RANGE_INCL,
    TK_RANGE_EXCL,
    TK_AT,
    TK_EQUALS,
    TK_PIPE,
    TK_PLUS,
    TK_MINUS,
    TK_STAR,
    TK_STARSTAR,
    TK_SLASH,
    TK_PERCENT,
    TK_AMP,
    TK_CARET,
    TK_LSHIFT,
    TK_RSHIFT,
    TK_TILDE,
    TK_EQEQ,
    TK_EQEQEQ,
    TK_SPACESHIP,
    TK_NE,
    TK_LT,
    TK_LE,
    TK_GT,
    TK_GE,
    TK_ANDAND,
    TK_OROR,
    TK_OROR_ASSIGN,
    TK_ANDAND_ASSIGN,
    TK_BANG,
    TK_PLUSEQ,
    TK_MINUSEQ,
    TK_STAREQ,
    TK_STARSTAREQ,
    TK_SLASHEQ,
    TK_PERCENTEQ,
    TK_AMPEQ,
    TK_PIPEEQ,
    TK_CARETEQ,
    TK_LSHIFTEQ,
    TK_RSHIFTEQ
} TokenKind;

typedef struct RawStringPart {
    char *text;        /* literal text when !is_expr */
    char *expr_src;    /* expression source when is_expr */
    bool is_expr;
} RawStringPart;

typedef struct Token {
    TokenKind kind;
    char *text;
    int line;
    int col;
    RawStringPart *parts;
    int part_count;
} Token;

typedef struct TokenList {
    Token *items;
    int count;
    int cap;
} TokenList;

TokenList *lex_source(const char *source, int base_line);
const char *token_kind_name(TokenKind k);

/* ------------------------------------------------------------------ */
/* AST                                                                */
/* ------------------------------------------------------------------ */

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef struct StrLitPart {
    bool is_expr;
    char *text;
    Expr *expr;
} StrLitPart;

typedef struct StmtList {
    Stmt **items;
    int count;
    int cap;
} StmtList;

typedef struct IfBranch {
    Expr *cond;
    StmtList body;
} IfBranch;

typedef struct CasePattern {
    Expr *expr;
} CasePattern;

typedef struct CaseWhen {
    CasePattern *patterns;
    int pattern_count;
    int pattern_cap;
    StmtList body;
} CaseWhen;

typedef enum ExprKind {
    EX_INT,
    EX_FLOAT,
    EX_BOOL,
    EX_STRING,
    EX_SYMBOL,
    EX_IDENT,
    EX_SELF,
    EX_FIELD,
    EX_UNARY,
    EX_BINARY,
    EX_CALL,
    EX_MEMBER,
    EX_TERNARY,
    EX_IF,
    EX_CASE,
    EX_TRY,
    EX_BLOCK_CALL,
    EX_YIELD,
    EX_ARRAY_LIT,
    EX_HASH_LIT,
    EX_INDEX,
    EX_ASSIGN,
    EX_NAMED_ARG
} ExprKind;

struct Expr {
    ExprKind kind;
    int line;
    union {
        struct { int64_t value; } int_lit;
        struct { double value; } float_lit;
        struct { bool value; } bool_lit;
        struct { StrLitPart *parts; int count; } str_lit;
        struct { char *name; } symbol;
        struct { char *name; } ident;
        struct { char *name; } field;
        struct { char *op; Expr *expr; } unary;
        struct { char *op; Expr *left; Expr *right; } binary;
        struct { char *name; Expr **args; int argc; } call;
        struct { Expr *obj; char *name; Expr **args; int argc; bool parens; } member;
        struct { Expr *cond; Expr *then_expr; Expr *else_expr; } ternary;
        struct {
            IfBranch *branches;
            int branch_count;
            int branch_cap;
            StmtList else_body;
            bool has_else;
        } if_expr;
        struct {
            Expr *subject;
            CaseWhen *whens;
            int when_count;
            int when_cap;
            StmtList else_body;
            bool has_else;
        } case_expr;
        struct { Expr *expr; } try_expr;
        struct { Expr *recv; char *method; Expr **args; int argc; char **params; int param_count; StmtList body; } block_call;
        struct { Expr **args; int argc; } yield_expr;
        struct { Expr **items; int count; } array_lit;
        struct { Expr **keys; Expr **values; int count; } hash_lit;
        struct { Expr *obj; Expr *index; Expr *slice_end; bool is_slice; bool inclusive; } index_expr;
        struct { Expr *target; char *op; Expr *value; } assign_expr;
        struct { char *name; Expr *value; } named_arg;
    } u;
};

typedef enum StmtKind {
    ST_EXPR,
    ST_ASSIGN,
    ST_RETURN,
    ST_IF,
    ST_WHILE,
    ST_DO_WHILE,
    ST_LOOP,
    ST_FOR_RANGE,
    ST_ITER,
    ST_CASE,
    ST_BREAK,
    ST_CONTINUE,
    ST_REDO,
    ST_TRY
} StmtKind;

struct Stmt {
    StmtKind kind;
    int line;
    union {
        struct { Expr *expr; } expr_stmt;
        struct { Expr *target; char *op; Expr *value; char *decl_type; } assign;
        struct { Expr *value; bool has_value; } ret;
        struct { IfBranch *branches; int branch_count; int branch_cap; StmtList else_body; bool has_else; } if_stmt;
        struct { Expr *cond; StmtList body; bool is_until; } while_stmt;
        struct { Expr *cond; StmtList body; bool is_until; } do_while_stmt;
        struct { StmtList body; } loop_stmt;
        struct { char *var; Expr *start; Expr *end; bool inclusive; StmtList body; } for_stmt;
        struct { Expr *recv; char *method; Expr **args; int argc; char *var; char *var2; StmtList body; } iter_stmt;
        struct { Expr *subject; CaseWhen *whens; int when_count; int when_cap; StmtList else_body; bool has_else; } case_stmt;
        struct { StmtList body; StmtList rescue_body; char *rescue_var; bool has_rescue; StmtList ensure_body; bool has_ensure; } try_stmt;
    } u;
};

void stmt_list_push(StmtList *list, Stmt *stmt);

typedef struct Param {
    char *name;
    char *type_name;
    bool ivar;
    bool optional;
    bool keyword;
    struct Expr *default_expr;
} Param;

typedef struct Constraint {
    char *tvar;
    char *mixin;
} Constraint;

typedef struct DefDecl {
    char *name;
    Param *params;
    int param_count;
    char *return_type; /* NULL means Void */
    StmtList body;
    bool is_type_method;
    bool is_abstract;
    int visibility; /* 0 public, 1 private, 2 protected */
    char **forall;
    int forall_count;
    Constraint *constraints;
    int constraint_count;
    int line;
    bool synthetic;
} DefDecl;

typedef struct FieldDecl {
    char *name;
    char *type_name;
    struct Expr *default_expr;
    int line;
} FieldDecl;

typedef struct TaskDecl {
    char *name;
    char *description;
    DefDecl *method;
    int line;
} TaskDecl;

typedef struct OrmAssociation {
    char *kind;        /* belongs_to, has_many, has_one */
    char *name;        /* association method name */
    char *class_name;  /* optional class_name override */
    char *foreign_key; /* optional foreign_key override */
    char *primary_key; /* optional primary_key override */
    char *through;     /* optional through association */
    char *source;      /* optional through source association */
    char *source_type; /* optional through source type */
    char *dependent;   /* optional destroy/delete/delete_all/nullify/restrict_* */
    char *as;          /* optional polymorphic as name */
    char *foreign_type;/* optional polymorphic foreign_type column */
    char *inverse_of;  /* accepted metadata */
    char *counter_cache; /* true or custom column */
    char *touch;       /* true or custom column */
    char *scope;       /* optional SQL condition */
    bool polymorphic;
    bool optional;
    bool validate;
    bool autosave;
    bool accepts_nested;
    bool nested_allow_destroy;
    char *nested_reject_if;
    int line;
} OrmAssociation;

typedef struct OrmAttachment {
    char *name;
    char *variant;
    int line;
} OrmAttachment;

typedef struct OrmColumnAlias {
    char *field_name;
    char *column_name;
    int line;
} OrmColumnAlias;

typedef struct OrmScope {
    char *name;
    char *conditions;
    char *order;
    int limit;
    int offset;
    int line;
} OrmScope;

typedef struct ModuleDecl {
    char *name;
    FieldDecl *fields;
    int field_count;
    int field_cap;
    char **includes;
    int include_count;
    int include_cap;
    char **extends;
    int extend_count;
    int extend_cap;
    DefDecl **methods;
    int method_count;
    int method_cap;
    DefDecl **type_methods;
    int type_method_count;
    int type_method_cap;
    char **type_params;
    char **type_param_defaults;
    char **type_param_constraints;
    int type_param_count;
    char **type_args;
    int type_arg_count;
    StmtList body_stmts;
    int line;

    /* Optional ActiveRecord-style model metadata (table / primary_key macros). */
    char *orm_table;
    char *orm_primary_key;
    char *orm_sti_column;
    char *orm_sti_type;
    bool orm_abstract;
    char *migration_version;
    struct OrmAssociation *orm_associations;
    int orm_association_count;
    int orm_association_cap;
    OrmColumnAlias *orm_column_aliases;
    int orm_column_alias_count;
    int orm_column_alias_cap;
    OrmAttachment *orm_attachments;
    int orm_attachment_count;
    int orm_attachment_cap;
    char **orm_virtual_fields;
    int orm_virtual_field_count;
    int orm_virtual_field_cap;
    OrmScope *orm_scopes;
    int orm_scope_count;
    int orm_scope_cap;
    TaskDecl *tasks;
    int task_count;
    int task_cap;

    /* filled by semantic resolution */
    int resolve_state;
    struct MethodEntry *resolved_methods;
    int resolved_method_count;
    struct MethodEntry *resolved_type_methods;
    int resolved_type_method_count;
    int struct_size;
    int type_id;
    bool included_as_mixin;
} ModuleDecl;

typedef struct MethodEntry {
    char *name;
    DefDecl *decl;
    ModuleDecl *owner;
} MethodEntry;

typedef struct AliasDecl {
    char *name;
    char **types;
    int type_count;
    int line;
} AliasDecl;

typedef struct SchemaColumn {
    char *name;
    char *type_name;
    int line;
    bool generated;
} SchemaColumn;

typedef struct SchemaTable {
    char *name;
    SchemaColumn *columns;
    int column_count;
    int column_cap;
} SchemaTable;

typedef struct Program {
    StmtList script; /* top-level executable statements (implicit entry point) */
    ModuleDecl **modules;
    int module_count;
    int module_cap;
    DefDecl **functions;
    int function_count;
    int function_cap;
    AliasDecl **aliases;
    int alias_count;
    int alias_cap;
    char **loaded_files;
    int loaded_count;
    int loaded_cap;
    char **extends;
    int extend_count;
    int extend_cap;
    SchemaTable *schema_tables;
    int schema_table_count;
    int schema_table_cap;
} Program;

typedef struct ParsedUnit {
    StmtList top_stmts;
    char **requires;
    int require_count;
    int require_cap;
    ModuleDecl **modules;
    int module_count;
    int module_cap;
    DefDecl **functions;
    int function_count;
    int function_cap;
    AliasDecl **aliases;
    int alias_count;
    int alias_cap;
    char **extends;
    int extend_count;
    int extend_cap;
} ParsedUnit;

void program_add_module(Program *p, ModuleDecl *m);
void program_add_function(Program *p, DefDecl *f);
void program_add_alias(Program *p, AliasDecl *a);
void program_add_extend(Program *p, const char *name);
ModuleDecl *program_find_module(const Program *p, const char *name);
DefDecl *program_find_function(const Program *p, const char *name);
AliasDecl *program_find_alias(const Program *p, const char *name);

ParsedUnit *parse_source(const char *source, const char *file);

/* ------------------------------------------------------------------ */
/* Compiler driver                                                    */
/* ------------------------------------------------------------------ */

/* Emits either a native object (emit_c == false) or C99 (emit_c == true)
 * for the program into out_path. Returns after writing the file. */
void compile_program(Program *prog, const char *out_path, bool emit_c, bool library_mode);

#endif
