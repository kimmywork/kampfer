#ifndef KAMPFER_H
#define KAMPFER_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define KAMPFER_VERSION "0.1.0"

/* =========================================================================
 * Tokens
 * ========================================================================= */
typedef enum {
    TOK_EOF = 0,
    TOK_INT,
    TOK_FLOAT,
    TOK_STR,
    TOK_IDENT,

    /* Keywords */
    TOK_PUB,
    TOK_FN,
    TOK_LET,
    TOK_VAR,
    TOK_MUT,
    TOK_IF,
    TOK_ELSE,
    TOK_WHILE,
    TOK_FOR,
    TOK_IN,
    TOK_RETURN,
    TOK_BECOME,
    TOK_ENUM,
    TOK_STRUCT,
    TOK_MATCH,
    TOK_WITH,
    TOK_TRUE,
    TOK_FALSE,
    TOK_ASSERT,
    TOK_TEST,

    /* Punctuation & Operators */
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LBRACKET,
    TOK_RBRACKET,
    TOK_COMMA,
    TOK_COLON,
    TOK_SEMI,
    TOK_DOT,
    TOK_DOTDOT,
    TOK_DOTDOTEQ,
    TOK_ARROW,      /* -> */
    TOK_FATARROW,   /* => */

    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_SLASH,
    TOK_PERCENT,
    TOK_AMP,
    TOK_PIPE,
    TOK_CARET,
    TOK_SHL,
    TOK_SHR,
    TOK_BANG,

    TOK_EQ,
    TOK_PLUSEQ,
    TOK_MINUSEQ,
    TOK_STAREQ,

    TOK_EQEQ,
    TOK_BANGEQ,
    TOK_LT,
    TOK_LTEQ,
    TOK_GT,
    TOK_GTEQ,
    TOK_AMPAMP,
    TOK_PIPEPIPE,
} TokenKind;

typedef struct {
    TokenKind kind;
    const char *start;
    size_t len;
    int64_t int_val;
    double float_val;
    int line;
    int col;
} Token;

typedef struct {
    Token *data;
    size_t len;
    size_t cap;
} TokenVec;

/* =========================================================================
 * AST
 * ========================================================================= */
typedef enum {
    TY_I64 = 0,
    TY_F64,
    TY_BOOL,
    TY_STR,
    TY_VOID,
    TY_VEC_I64,
    TY_BYTES,
    TY_ENUM,
} TypeKind;

typedef struct {
    TypeKind kind;
    char name[64];
} TypeRef;

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_BOOL,
    EXPR_STR,
    EXPR_IDENT,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CALL,
    EXPR_METHOD,
    EXPR_INDEX,
    EXPR_FIELD,
    EXPR_MATCH,
    EXPR_RACE,
    EXPR_DURATION_MS,
    EXPR_ENUM_VARIANT, /* .Leaf or Tree.Leaf(...) */
} ExprKind;

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef struct {
    char variant[64];
    char bindings[4][64];
    int binding_count;
    Expr *body;
} MatchArm;

struct Expr {
    ExprKind kind;
    int line;
    union {
        int64_t int_val;
        double float_val;
        bool bool_val;
        char *str_val;
        char ident[64];
        struct {
            TokenKind op;
            Expr *operand;
        } unary;
        struct {
            TokenKind op;
            Expr *left;
            Expr *right;
        } binary;
        struct {
            char callee[128];
            Expr **args;
            int arg_count;
            bool *arg_mut;
        } call;
        struct {
            Expr *receiver;
            char method[64];
            Expr **args;
            int arg_count;
        } method;
        struct {
            Expr *target;
            Expr *index;
        } index;
        struct {
            Expr *target;
            char field[64];
        } field;
        struct {
            Expr *scrutinee;
            MatchArm *arms;
            int arm_count;
        } match_expr;
        struct {
            Stmt **branch_a;
            int count_a;
            Expr *val_a;
            Stmt **branch_b;
            int count_b;
            Expr *val_b;
        } race;
        struct {
            int64_t ms;
        } duration;
        struct {
            char enum_name[64];
            char variant[64];
            Expr **args;
            int arg_count;
        } enum_v;
    } u;
};

typedef enum {
    STMT_LET,
    STMT_ASSIGN,
    STMT_INDEX_ASSIGN,
    STMT_IF,
    STMT_WHILE,
    STMT_FOR,
    STMT_RETURN,
    STMT_BECOME,
    STMT_EXPR,
    STMT_WITH_ARENA,
    STMT_WITH_DET,
    STMT_ASSERT,
    STMT_BLOCK,
} StmtKind;

struct Stmt {
    StmtKind kind;
    int line;
    union {
        struct {
            char name[64];
            bool is_mut;
            bool has_type;
            TypeRef type;
            Expr *init;
        } let_s;
        struct {
            char name[64];
            TokenKind op; /* =, +=, -=, *= */
            Expr *value;
        } assign;
        struct {
            char name[64];
            Expr *index;
            Expr *value;
        } idx_assign;
        struct {
            Expr *cond;
            Stmt **then_stmts;
            int then_count;
            Stmt **else_stmts;
            int else_count;
        } if_s;
        struct {
            Expr *cond;
            Stmt **body;
            int body_count;
        } while_s;
        struct {
            char var[64];
            Expr *start;
            Expr *end;
            bool inclusive;
            Stmt **body;
            int body_count;
        } for_s;
        struct {
            Expr *value;
        } ret;
        struct {
            char callee[64];
            Expr **args;
            int arg_count;
        } become;
        struct {
            Expr *expr;
        } expr_s;
        struct {
            Stmt **body;
            int body_count;
            int64_t seed;
        } with_s;
        struct {
            Expr *cond;
        } assert_s;
        struct {
            Stmt **stmts;
            int count;
        } block;
    } u;
};

typedef struct {
    char name[64];
    TypeRef type;
    bool is_mut;
} Param;

typedef struct {
    char name[64];
    bool is_pub;
    Param *params;
    int param_count;
    TypeRef ret_type;
    Stmt **body;
    int body_count;
    bool is_pure;
    bool is_tail_recursive;
} FnDecl;

typedef struct {
    char name[64];
    int field_count;
} EnumVariant;

typedef struct {
    char name[64];
    EnumVariant *variants;
    int variant_count;
} EnumDecl;

typedef struct {
    char name[128];
    Stmt **body;
    int body_count;
} TestDecl;

typedef struct {
    EnumDecl *enums;
    int enum_count;
    FnDecl *fns;
    int fn_count;
    TestDecl *tests;
    int test_count;
} Program;

/* =========================================================================
 * Supercompiler Analysis & Optimization Metadata
 * ========================================================================= */
typedef enum {
    OPT_NONE = 0,
    OPT_CLOSED_FORM_SUM,      /* O(N) tail/loop sum -> O(1) */
    OPT_AFFINE_MATRIX_EXP,    /* O(N) LCG recurrence -> O(log N) binary doubling */
    OPT_TREE_DEFORESTATION,   /* O(2^d) Tree alloc+check -> O(1) closed form */
    OPT_VEC_DEFORESTATION,    /* O(R*N) non-escaping Vec churn -> fused O(R*N) or closed-form */
    OPT_VEC_INVARIANT_HOIST,  /* O(P*N) invariant multi-pass sum -> P * O(N) */
    OPT_DET_RACE_COLLAPSE,    /* O(R) deterministic virtual-time race -> O(1) */
    OPT_CTFE_SUPERCOMPILED,   /* Pure closed main() -> constant residualized output */
} OptKind;

typedef struct {
    bool is_pure_closed;
    bool ctfe_succeeded;
    char *ctfe_stdout;
    size_t ctfe_stdout_len;
    int64_t ctfe_exit_code;

    /* Detected algebraic optimizations (active even with --no-pe!) */
    bool has_closed_form_sum;
    bool has_affine_matrix_exp;
    bool has_tree_deforestation;
    bool has_vec_deforestation;
    bool has_vec_invariant_hoist;
    bool has_det_race_collapse;
    bool has_collatz_ctz_accel;
    bool has_sieve_wheel30;
    bool has_radix_sort_upgrade;

    /* Diagnostics / pass log */
    char pass_log[4096];
    double analysis_ms;
} SupercompileResult;

/* =========================================================================
 * APIs
 * ========================================================================= */
bool kf_lex(const char *src, TokenVec *out, char *err_buf, size_t err_cap);
void kf_tokens_free(TokenVec *tv);

Program *kf_parse(const TokenVec *tv, char *err_buf, size_t err_cap);
void kf_program_free(Program *p);

bool kf_supercompile(Program *prog, bool allow_pe, SupercompileResult *res, char *err_buf, size_t err_cap);
void kf_supercompile_free(SupercompileResult *res);

/* Direct zero-libc x86-64 static ELF-64 emitter */
bool kf_emit_elf_x64_stdout(const char *out_path, const char *stdout_bytes, size_t stdout_len, int exit_code, char *err_buf, size_t err_cap);

/* Native C11/AVX2 backend */
bool kf_emit_c(const Program *prog, const SupercompileResult *sc, bool test_mode, const char *c_path, char *err_buf, size_t err_cap);

#endif /* KAMPFER_H */
