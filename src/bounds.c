#include "kampfer.h"
#include <limits.h>
#include <string.h>

/* =========================================================================
 * Kampfer 0.2.0 Lightweight Interval & Relational Bounds / Non-Zero Verifier
 * Proves 0 <= i < len and divisor != 0 statically for bounds-check elision.
 * ========================================================================= */

#define BND_MAX_VARS 128

typedef struct {
    char name[64];
    bool has_lo;
    bool has_hi;
    int64_t lo;
    int64_t hi;
    char upper_var[64]; /* relational fact: name < upper_var (strict) */
    char len_var[64];   /* for Vec/Bytes: capacity/length variable name */
} VarBound;

typedef struct {
    BoundsCheckResult *res;
    VarBound vars[BND_MAX_VARS];
    int var_count;
} BndCtx;

static VarBound *bnd_find(BndCtx *c, const char *name) {
    for (int i = c->var_count - 1; i >= 0; i--) {
        if (strcmp(c->vars[i].name, name) == 0) return &c->vars[i];
    }
    return NULL;
}

static VarBound *bnd_set(BndCtx *c, const char *name) {
    VarBound *v = bnd_find(c, name);
    if (v) return v;
    if (c->var_count >= BND_MAX_VARS) return NULL;
    v = &c->vars[c->var_count++];
    memset(v, 0, sizeof(*v));
    snprintf(v->name, sizeof(v->name), "%s", name);
    return v;
}

static bool expr_is_nonneg(BndCtx *c, const Expr *e) {
    if (!e) return false;
    if (e->kind == EXPR_INT) return e->u.int_val >= 0;
    if (e->kind == EXPR_IDENT) {
        VarBound *v = bnd_find(c, e->u.ident);
        return v && v->has_lo && v->lo >= 0;
    }
    return false;
}

static bool expr_is_nonzero(BndCtx *c, const Expr *e) {
    if (!e) return false;
    if (e->kind == EXPR_INT) return e->u.int_val != 0;
    if (e->kind == EXPR_IDENT) {
        VarBound *v = bnd_find(c, e->u.ident);
        if (!v) return false;
        if (v->has_lo && v->lo > 0) return true;
        if (v->has_hi && v->hi < 0) return true;
    }
    return false;
}

static void check_index_bound(BndCtx *c, const char *arr_name, const Expr *idx) {
    c->res->bounds_total_count++;
    if (!expr_is_nonneg(c, idx)) return;
    VarBound *arr = bnd_find(c, arr_name);
    if (!arr) return;
    if (idx->kind == EXPR_INT && arr->has_hi && idx->u.int_val < arr->hi) {
        c->res->bounds_elided_count++;
        return;
    }
    if (idx->kind == EXPR_IDENT) {
        VarBound *iv = bnd_find(c, idx->u.ident);
        if (iv) {
            if (iv->has_hi && arr->has_hi && iv->hi < arr->hi) {
                c->res->bounds_elided_count++;
                return;
            }
            if (iv->upper_var[0] && arr->len_var[0] &&
                strcmp(iv->upper_var, arr->len_var) == 0) {
                c->res->bounds_elided_count++;
                return;
            }
        }
    }
}

static void bnd_expr(BndCtx *c, const Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_BINARY:
            bnd_expr(c, e->u.binary.left);
            bnd_expr(c, e->u.binary.right);
            if (e->u.binary.op == TOK_SLASH || e->u.binary.op == TOK_PERCENT) {
                c->res->divzero_total_count++;
                if (expr_is_nonzero(c, e->u.binary.right)) {
                    c->res->divzero_elided_count++;
                }
            }
            break;
        case EXPR_UNARY:
            bnd_expr(c, e->u.unary.operand);
            break;
        case EXPR_INDEX:
            bnd_expr(c, e->u.index.index);
            if (e->u.index.target && e->u.index.target->kind == EXPR_IDENT) {
                check_index_bound(c, e->u.index.target->u.ident, e->u.index.index);
            }
            break;
        case EXPR_CALL:
            for (int i = 0; i < e->u.call.arg_count; i++) bnd_expr(c, e->u.call.args[i]);
            break;
        case EXPR_METHOD:
            bnd_expr(c, e->u.method.receiver);
            for (int i = 0; i < e->u.method.arg_count; i++) bnd_expr(c, e->u.method.args[i]);
            break;
        default:
            break;
    }
}

static void bnd_stmts(BndCtx *c, Stmt *const *stmts, int count) {
    int saved = c->var_count;
    for (int i = 0; i < count; i++) {
        const Stmt *s = stmts[i];
        switch (s->kind) {
            case STMT_LET: {
                bnd_expr(c, s->u.let_s.init);
                VarBound *v = bnd_set(c, s->u.let_s.name);
                if (!v || !s->u.let_s.init) break;
                const Expr *init = s->u.let_s.init;
                if (init->kind == EXPR_INT) {
                    v->has_lo = v->has_hi = true;
                    v->lo = v->hi = init->u.int_val;
                } else if (init->kind == EXPR_CALL &&
                           (strcmp(init->u.call.callee, "Vec.with_capacity") == 0 ||
                            strcmp(init->u.call.callee, "Bytes.zeroed") == 0) &&
                           init->u.call.arg_count == 1) {
                    const Expr *cap = init->u.call.args[0];
                    if (cap->kind == EXPR_INT) {
                        v->has_lo = v->has_hi = true;
                        v->lo = 0;
                        v->hi = cap->u.int_val;
                    } else if (cap->kind == EXPR_IDENT) {
                        snprintf(v->len_var, sizeof(v->len_var), "%s", cap->u.ident);
                        VarBound *cv = bnd_find(c, cap->u.ident);
                        if (cv && cv->has_hi) {
                            v->has_hi = true;
                            v->hi = cv->hi;
                        }
                    }
                }
                break;
            }
            case STMT_INDEX_ASSIGN:
                bnd_expr(c, s->u.idx_assign.index);
                bnd_expr(c, s->u.idx_assign.value);
                check_index_bound(c, s->u.idx_assign.name, s->u.idx_assign.index);
                break;
            case STMT_ASSIGN:
                bnd_expr(c, s->u.assign.value);
                break;
            case STMT_FOR: {
                bnd_expr(c, s->u.for_s.start);
                bnd_expr(c, s->u.for_s.end);
                int before = c->var_count;
                VarBound *iv = bnd_set(c, s->u.for_s.var);
                if (iv) {
                    if (s->u.for_s.start && s->u.for_s.start->kind == EXPR_INT) {
                        iv->has_lo = true;
                        iv->lo = s->u.for_s.start->u.int_val;
                    }
                    if (s->u.for_s.end) {
                        if (s->u.for_s.end->kind == EXPR_INT) {
                            iv->has_hi = true;
                            iv->hi = s->u.for_s.inclusive
                                         ? s->u.for_s.end->u.int_val
                                         : s->u.for_s.end->u.int_val - 1;
                        } else if (s->u.for_s.end->kind == EXPR_IDENT && !s->u.for_s.inclusive) {
                            snprintf(iv->upper_var, sizeof(iv->upper_var), "%s", s->u.for_s.end->u.ident);
                            VarBound *ev = bnd_find(c, s->u.for_s.end->u.ident);
                            if (ev && ev->has_hi) {
                                iv->has_hi = true;
                                iv->hi = ev->hi - 1;
                            }
                        }
                    }
                }
                bnd_stmts(c, s->u.for_s.body, s->u.for_s.body_count);
                c->var_count = before;
                break;
            }
            case STMT_IF: {
                bnd_expr(c, s->u.if_s.cond);
                int before = c->var_count;
                /* Propagate `if x > 0` into then-branch */
                if (s->u.if_s.cond && s->u.if_s.cond->kind == EXPR_BINARY &&
                    s->u.if_s.cond->u.binary.op == TOK_GT &&
                    s->u.if_s.cond->u.binary.left->kind == EXPR_IDENT &&
                    s->u.if_s.cond->u.binary.right->kind == EXPR_INT) {
                    VarBound *v = bnd_set(c, s->u.if_s.cond->u.binary.left->u.ident);
                    if (v) {
                        v->has_lo = true;
                        v->lo = s->u.if_s.cond->u.binary.right->u.int_val + 1;
                    }
                }
                bnd_stmts(c, s->u.if_s.then_stmts, s->u.if_s.then_count);
                c->var_count = before;
                bnd_stmts(c, s->u.if_s.else_stmts, s->u.if_s.else_count);
                break;
            }
            case STMT_WHILE:
                bnd_expr(c, s->u.while_s.cond);
                bnd_stmts(c, s->u.while_s.body, s->u.while_s.body_count);
                break;
            case STMT_RETURN:    bnd_expr(c, s->u.ret.value); break;
            case STMT_EXPR:      bnd_expr(c, s->u.expr_s.expr); break;
            case STMT_WITH_ARENA:
            case STMT_WITH_DET:  bnd_stmts(c, s->u.with_s.body, s->u.with_s.body_count); break;
            case STMT_HANDLE:    bnd_stmts(c, s->u.handle_s.body, s->u.handle_s.body_count); break;
            case STMT_BLOCK:     bnd_stmts(c, s->u.block.stmts, s->u.block.count); break;
            default: break;
        }
    }
    c->var_count = saved;
}

bool kf_bounds_verify(const Program *prog, BoundsCheckResult *out) {
    memset(out, 0, sizeof(*out));
    out->ok = true;
    if (!prog) return true;

    for (int i = 0; i < prog->fn_count; i++) {
        BndCtx c;
        memset(&c, 0, sizeof(c));
        c.res = out;
        bnd_stmts(&c, prog->fns[i].body, prog->fns[i].body_count);
    }
    for (int i = 0; i < prog->test_count; i++) {
        BndCtx c;
        memset(&c, 0, sizeof(c));
        c.res = out;
        bnd_stmts(&c, prog->tests[i].body, prog->tests[i].body_count);
    }
    return true;
}
