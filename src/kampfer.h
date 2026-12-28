#ifndef KAMPFER_H
#define KAMPFER_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

#define KAMPFER_VERSION "0.3.1"

#define KF_MAX_EFFECT_ROW   16
#define KF_MAX_EFFECT_OPS   16
#define KF_MAX_OP_PARAMS    8
#define KF_MAX_DIAGS        64

/* =========================================================================
 * Tokens
 * ========================================================================= */
typedef enum {
    TOK_EOF = 0,
    TOK_INT,
    TOK_FLOAT,
    TOK_STR,
    TOK_IDENT,

    /* Keywords (0.1.0) */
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
    TOK_IMPL,
    TOK_BREAK,
    TOK_CONTINUE,
    TOK_MATCH,
    TOK_WITH,
    TOK_TRUE,
    TOK_FALSE,
    TOK_ASSERT,
    TOK_TEST,

    /* Keywords (0.2.0: Linear Types, Algebraic Effects, Modules, xUnit) */
    TOK_LINEAR,
    TOK_AFFINE,
    TOK_ERASED,
    TOK_USE,
    TOK_EFFECT,
    TOK_SYNC,
    TOK_ABORT,
    TOK_CTL,
    TOK_PERFORM,
    TOK_HANDLE,
    TOK_RESUME,
    TOK_STAGE,
    TOK_ASSERT_EQ,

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
 * QTT Linear Types, Borrows & Algebraic Effects Metadata
 * ========================================================================= */
typedef enum {
    MULT_ZERO  = 0, /* Erased (compile-time / proof only) */
    MULT_ONE   = 1, /* Linear (must be consumed exactly once) */
    MULT_OMEGA = 2, /* Unrestricted */
} Multiplicity;

typedef enum {
    RES_COPY = 0,   /* Unrestricted */
    RES_AFFINE,     /* Use at most once */
    RES_LINEAR,     /* Use exactly once */
} ResourceKind;

typedef enum {
    BORROW_NONE = 0,
    BORROW_SHARED,  /* &T */
    BORROW_MUT,     /* &mut T */
} BorrowKind;

typedef enum {
    EFF_TIER_PURE  = 0,
    EFF_TIER_SYNC  = 1, /* Tail-resumptive: evidence-passing + inline */
    EFF_TIER_ABORT = 2, /* Non-resuming: tagged return / early exit */
    EFF_TIER_CTL   = 3, /* General / one-shot linear continuation */
} EffectTier;

typedef struct {
    char names[KF_MAX_EFFECT_ROW][64];
    int count;
    bool is_open;
    char row_var[64];
} EffectRow;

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
    TY_STRUCT,
    TY_BORROW,
    TY_STRBUF,
    TY_UNKNOWN,
} TypeKind;

typedef struct {
    TypeKind kind;
    char name[64];
    BorrowKind borrow;
    Multiplicity mult;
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
    EXPR_ENUM_VARIANT,  /* .Leaf or Tree.Leaf(...) */
    EXPR_BORROW,        /* &x or &mut x or &mut s.f */
    EXPR_STRUCT_LIT,    /* Point { x: 1, y: 2 } */
    EXPR_PERFORM,       /* perform Effect.op(args...) */
    EXPR_RESUME,        /* resume(val) */
} ExprKind;

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef struct {
    char variant[64];
    char bindings[4][64];
    int binding_count;
    Expr *body;
} MatchArm;

typedef struct {
    char name[64];
    Expr *value;
} FieldInit;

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
        struct {
            BorrowKind kind;
            Expr *target;
        } borrow;
        struct {
            char struct_name[64];
            FieldInit *fields;
            int field_count;
        } struct_lit;
        struct {
            char effect_name[64];
            char op_name[64];
            Expr **args;
            int arg_count;
        } perform;
        struct {
            Expr *value;
        } resume;
    } u;
};

typedef struct {
    EffectTier tier;
    char effect_name[64];
    char op_name[64];
    char params[KF_MAX_OP_PARAMS][64];
    int param_count;
    Multiplicity resume_mult;
    Stmt **body;
    int body_count;
    Expr *expr_body;
} HandleArm;

typedef enum {
    STMT_LET,
    STMT_ASSIGN,
    STMT_INDEX_ASSIGN,
    STMT_FIELD_ASSIGN,
    STMT_IF,
    STMT_WHILE,
    STMT_FOR,
    STMT_RETURN,
    STMT_BECOME,
    STMT_EXPR,
    STMT_WITH_ARENA,
    STMT_WITH_DET,
    STMT_HANDLE,
    STMT_ASSERT,
    STMT_ASSERT_EQ,
    STMT_BLOCK,
    STMT_BREAK,
    STMT_CONTINUE,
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
            Multiplicity mult;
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
            char name[64];
            char field[64];
            TokenKind op;
            Expr *value;
        } field_assign;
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
            Stmt **body;
            int body_count;
            HandleArm *arms;
            int arm_count;
            EffectTier resolved_tier;
        } handle_s;
        struct {
            Expr *cond;
        } assert_s;
        struct {
            Expr *lhs;
            Expr *rhs;
        } assert_eq_s;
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
    Multiplicity mult;
} Param;

typedef struct {
    char name[64];
    bool is_pub;
    Param *params;
    int param_count;
    TypeRef ret_type;
    EffectRow declared_effects;
    EffectRow inferred_effects;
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
    bool is_pub;
    ResourceKind resource;
    EnumVariant *variants;
    int variant_count;
} EnumDecl;

typedef struct {
    char name[64];
    TypeRef type;
    Multiplicity mult;
} StructField;

typedef struct {
    char name[64];
    bool is_pub;
    ResourceKind resource;
    StructField *fields;
    int field_count;
    int line;
} StructDecl;

typedef struct {
    char name[64];
    EffectTier tier;
    Param params[KF_MAX_OP_PARAMS];
    int param_count;
    TypeRef ret_type;
    Multiplicity resume_mult;
} EffectOpDecl;

typedef struct {
    char name[64];
    bool is_pub;
    EffectOpDecl ops[KF_MAX_EFFECT_OPS];
    int op_count;
    int line;
} EffectDecl;

typedef struct {
    char module_path[128];
    int line;
} UseDecl;

typedef struct {
    char name[128];
    Stmt **body;
    int body_count;
} TestDecl;

typedef struct {
    UseDecl *uses;
    int use_count;
    StructDecl *structs;
    int struct_count;
    EnumDecl *enums;
    int enum_count;
    EffectDecl *effects;
    int effect_count;
    FnDecl *fns;
    int fn_count;
    TestDecl *tests;
    int test_count;
} Program;

/* =========================================================================
 * Verification & Supercompiler Result Structs
 * ========================================================================= */
typedef struct {
    int line;
    char code[32];
    char message[224];
} KfDiag;

typedef struct {
    bool ok;
    int error_count;
    int linear_checked_count;
    int borrow_checked_count;
    int split_borrow_count;
    int fbip_reuse_count;
    KfDiag errors[KF_MAX_DIAGS];
} TypeCheckResult;

typedef struct {
    bool ok;
    int error_count;
    int pure_fn_count;
    int tier1_sync_count;
    int tier2_abort_count;
    int tier3_ctl_count;
    KfDiag errors[KF_MAX_DIAGS];
} EffectCheckResult;

typedef struct {
    bool ok;
    int bounds_total_count;
    int bounds_elided_count;
    int divzero_total_count;
    int divzero_elided_count;
} BoundsCheckResult;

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

    /* Phase 1-4 static verification summaries */
    TypeCheckResult tc;
    EffectCheckResult eff;
    BoundsCheckResult bnd;

    /* Diagnostics / pass log */
    char pass_log[4096];
    double analysis_ms;
} SupercompileResult;

/* =========================================================================
 * Compiler APIs
 * ========================================================================= */
bool kf_lex(const char *src, TokenVec *out, char *err_buf, size_t err_cap);
void kf_tokens_free(TokenVec *tv);

Program *kf_parse(const TokenVec *tv, char *err_buf, size_t err_cap);
void kf_program_free(Program *p);

bool kf_typecheck(const Program *prog, TypeCheckResult *out);
bool kf_effects_check(Program *prog, EffectCheckResult *out);
bool kf_bounds_verify(const Program *prog, BoundsCheckResult *out);

bool kf_supercompile(Program *prog, bool allow_pe, SupercompileResult *res, char *err_buf, size_t err_cap);
void kf_supercompile_free(SupercompileResult *res);

/* Direct zero-libc x86-64 static ELF-64 emitter */
bool kf_emit_elf_x64_stdout(const char *out_path, const char *stdout_bytes, size_t stdout_len, int exit_code, char *err_buf, size_t err_cap);

typedef enum {
    ELF_MODE_COMPACT = 0,
    ELF_MODE_CLEAN   = 1,
} ElfMode;

bool kf_emit_elf_x64_mode(const char *out_path, const char *stdout_bytes, size_t stdout_len, int exit_code, ElfMode mode, char *err_buf, size_t err_cap);
bool kf_emit_llvm(const Program *prog, const SupercompileResult *sc, const char *ll_path, char *err_buf, size_t err_cap);
bool kf_emit_wasm(const Program *prog, const char *wasm_path, char *err_buf, size_t err_cap);

/* Native C11/AVX2 backend */
bool kf_emit_c(const Program *prog, const SupercompileResult *sc, bool test_mode, const char *c_path, char *err_buf, size_t err_cap);

/* Phase 5 Tooling APIs */
bool kf_fmt_source(const char *src, char **out_formatted);
bool kf_doc_generate(const char *src, const char *module_name, char **out_md);
bool kf_emit_kmeta(const Program *prog, const char *module_name, FILE *out);

#endif /* KAMPFER_H */
