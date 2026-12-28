#include "kampfer.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Kampfer 0.2.0 Static Type Checker, QTT Linear Checker (0/1/omega),
 * Second-Class & Disjoint Field Split Borrows, and FBIP Reuse Analyzer
 * ========================================================================= */

#define TC_MAX_VARS    256
#define TC_MAX_BORROWS 64

typedef enum {
    VAR_LIVE = 0,
    VAR_MOVED,
    VAR_BORROWED_SHARED,
    VAR_BORROWED_MUT,
    VAR_DROPPED,
} VarState;

typedef struct {
    char name[64];
    TypeRef type;
    Multiplicity mult;
    ResourceKind resource;
    VarState state;
    int scope_depth;
    int decl_line;
    int consume_count;
} VarBinding;

typedef struct {
    char owner[64];
    char field[64]; /* "" means whole-value borrow */
    BorrowKind kind;
    int scope_depth;
    bool active;
} BorrowEntry;

typedef struct {
    bool active;
    char type_name[64];
    int payload_slots;
} FbipCtx;

typedef struct {
    const Program *prog;
    TypeCheckResult *res;
    VarBinding vars[TC_MAX_VARS];
    int var_count;
    int scope_depth;
    BorrowEntry borrows[TC_MAX_BORROWS];
    int borrow_count;
    TypeRef cur_ret_type;
    int in_erased_ctx;
    FbipCtx fbip;
} Checker;

static void tc_err(Checker *c, int line, const char *code, const char *fmt, ...) {
    c->res->ok = false;
    c->res->error_count++;
    if (c->res->error_count <= KF_MAX_DIAGS) {
        KfDiag *d = &c->res->errors[c->res->error_count - 1];
        d->line = line;
        snprintf(d->code, sizeof(d->code), "%s", code);
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(d->message, sizeof(d->message), fmt, ap);
        va_end(ap);
    }
}

static TypeRef ty_make(TypeKind k) {
    TypeRef t;
    memset(&t, 0, sizeof(t));
    t.kind = k;
    t.mult = MULT_OMEGA;
    return t;
}

static const StructDecl *find_struct(const Program *p, const char *name) {
    for (int i = 0; i < p->struct_count; i++) {
        if (strcmp(p->structs[i].name, name) == 0) return &p->structs[i];
    }
    return NULL;
}

static const EnumDecl *find_enum(const Program *p, const char *name) {
    for (int i = 0; i < p->enum_count; i++) {
        if (strcmp(p->enums[i].name, name) == 0) return &p->enums[i];
    }
    return NULL;
}

static const FnDecl *find_fn(const Program *p, const char *name) {
    for (int i = 0; i < p->fn_count; i++) {
        if (strcmp(p->fns[i].name, name) == 0) return &p->fns[i];
    }
    return NULL;
}

static ResourceKind type_resource(const Program *p, TypeRef t) {
    if (t.kind == TY_BORROW) return RES_COPY;
    if (t.kind == TY_STRUCT || t.kind == TY_ENUM) {
        const StructDecl *sd = find_struct(p, t.name);
        if (sd) return sd->resource;
        const EnumDecl *ed = find_enum(p, t.name);
        if (ed) return ed->resource;
    }
    if (t.mult == MULT_ONE) return RES_LINEAR;
    return RES_COPY;
}

static VarBinding *lookup_var(Checker *c, const char *name) {
    for (int i = c->var_count - 1; i >= 0; i--) {
        if (strcmp(c->vars[i].name, name) == 0) return &c->vars[i];
    }
    return NULL;
}

static void push_var(Checker *c, const char *name, TypeRef t,
                     Multiplicity mult, ResourceKind res, int line) {
    if (strcmp(name, "_") == 0) return;
    if (c->var_count >= TC_MAX_VARS) return;
    if (res == RES_LINEAR && mult == MULT_OMEGA) mult = MULT_ONE;
    if (mult == MULT_ONE || res == RES_LINEAR) c->res->linear_checked_count++;
    VarBinding *v = &c->vars[c->var_count++];
    memset(v, 0, sizeof(*v));
    snprintf(v->name, sizeof(v->name), "%s", name);
    v->type = t;
    v->mult = mult;
    v->resource = res;
    v->state = VAR_LIVE;
    v->scope_depth = c->scope_depth;
    v->decl_line = line;
}

static void refresh_borrow_state(Checker *c, const char *owner) {
    VarBinding *v = lookup_var(c, owner);
    if (!v || v->state == VAR_MOVED || v->state == VAR_DROPPED) return;
    bool has_mut = false, has_sh = false;
    for (int i = 0; i < c->borrow_count; i++) {
        if (!c->borrows[i].active) continue;
        if (strcmp(c->borrows[i].owner, owner) == 0) {
            if (c->borrows[i].kind == BORROW_MUT) has_mut = true;
            else has_sh = true;
        }
    }
    if (has_mut) v->state = VAR_BORROWED_MUT;
    else if (has_sh) v->state = VAR_BORROWED_SHARED;
    else v->state = VAR_LIVE;
}

static bool fields_overlap(const char *a, const char *b) {
    if (a[0] == '\0' || b[0] == '\0') return true;
    return strcmp(a, b) == 0;
}

static void add_borrow(Checker *c, const char *owner, const char *field, BorrowKind kind, int line) {
    VarBinding *v = lookup_var(c, owner);
    if (!v) return;
    c->res->borrow_checked_count++;
    if (v->state == VAR_MOVED || v->state == VAR_DROPPED) {
        tc_err(c, line, "E_USE_AFTER_MOVE", "cannot borrow moved variable '%s'", owner);
        return;
    }
    const char *fld = field ? field : "";
    bool saw_disjoint = false;
    for (int i = 0; i < c->borrow_count; i++) {
        BorrowEntry *be = &c->borrows[i];
        if (!be->active || strcmp(be->owner, owner) != 0) continue;
        if (!fields_overlap(be->field, fld)) {
            saw_disjoint = true;
            continue;
        }
        if (kind == BORROW_MUT || be->kind == BORROW_MUT) {
            tc_err(c, line, "E_BORROW_CONFLICT",
                   "conflicting %s borrow of '%s%s%s' while active %s borrow exists",
                   kind == BORROW_MUT ? "mutable" : "shared",
                   owner, fld[0] ? "." : "", fld,
                   be->kind == BORROW_MUT ? "mutable" : "shared");
            return;
        }
    }
    if (saw_disjoint) c->res->split_borrow_count++;
    if (c->borrow_count < TC_MAX_BORROWS) {
        BorrowEntry *ne = &c->borrows[c->borrow_count++];
        snprintf(ne->owner, sizeof(ne->owner), "%s", owner);
        snprintf(ne->field, sizeof(ne->field), "%s", fld);
        ne->kind = kind;
        ne->scope_depth = c->scope_depth;
        ne->active = true;
    }
    refresh_borrow_state(c, owner);
}

static void enter_scope(Checker *c) { c->scope_depth++; }

static void exit_scope(Checker *c, int line) {
    for (int i = c->borrow_count - 1; i >= 0; i--) {
        if (c->borrows[i].scope_depth >= c->scope_depth) {
            char own[64];
            snprintf(own, sizeof(own), "%s", c->borrows[i].owner);
            c->borrows[i].active = false;
            c->borrow_count--;
            refresh_borrow_state(c, own);
        }
    }
    while (c->var_count > 0 && c->vars[c->var_count - 1].scope_depth == c->scope_depth) {
        VarBinding *v = &c->vars[c->var_count - 1];
        if ((v->mult == MULT_ONE || v->resource == RES_LINEAR) && v->state == VAR_LIVE) {
            tc_err(c, line ? line : v->decl_line, "E_LINEAR_UNUSED",
                   "linear variable '%s' (line %d) is not consumed before scope exit",
                   v->name, v->decl_line);
        }
        c->var_count--;
    }
    c->scope_depth--;
}

static void use_var(Checker *c, VarBinding *v, bool is_move, int line) {
    if (!v) return;
    if (v->mult == MULT_ZERO && c->in_erased_ctx == 0) {
        tc_err(c, line, "E_ERASED_RUNTIME_USE",
               "erased (0) variable '%s' cannot be used at runtime", v->name);
        return;
    }
    if (v->state == VAR_MOVED || v->state == VAR_DROPPED) {
        tc_err(c, line, "E_USE_AFTER_MOVE",
               "use of moved linear/affine variable '%s' (line %d)", v->name, v->decl_line);
        return;
    }
    if (is_move && (v->mult == MULT_ONE || v->resource == RES_LINEAR || v->resource == RES_AFFINE)) {
        if (v->state == VAR_BORROWED_MUT || v->state == VAR_BORROWED_SHARED) {
            tc_err(c, line, "E_MOVE_WHILE_BORROWED",
                   "cannot move variable '%s' while borrowed", v->name);
            return;
        }
        v->state = VAR_MOVED;
        v->consume_count++;
    }
}

static void snapshot_states(const Checker *c, VarState *out, int n) {
    for (int i = 0; i < n; i++) out[i] = c->vars[i].state;
}

static void restore_states(Checker *c, const VarState *in, int n) {
    for (int i = 0; i < n; i++) c->vars[i].state = in[i];
}

static void check_branch_join(Checker *c, const VarState *a, const VarState *b,
                              int n, int line, const char *ctx) {
    for (int i = 0; i < n; i++) {
        const VarBinding *v = &c->vars[i];
        if (v->mult == MULT_ONE || v->resource == RES_LINEAR) {
            bool ca = (a[i] == VAR_MOVED || a[i] == VAR_DROPPED);
            bool cb = (b[i] == VAR_MOVED || b[i] == VAR_DROPPED);
            if (ca != cb) {
                tc_err(c, line, "E_BRANCH_LINEAR_MISMATCH",
                       "linear variable '%s' consumed inconsistently across %s branches",
                       v->name, ctx);
            }
        }
    }
}

static TypeRef check_expr(Checker *c, const Expr *e);
static void check_stmts(Checker *c, Stmt *const *stmts, int count);

static TypeRef check_expr(Checker *c, const Expr *e) {
    if (!e) return ty_make(TY_VOID);
    switch (e->kind) {
        case EXPR_INT:
        case EXPR_DURATION_MS: return ty_make(TY_I64);
        case EXPR_FLOAT:       return ty_make(TY_F64);
        case EXPR_BOOL:        return ty_make(TY_BOOL);
        case EXPR_STR:         return ty_make(TY_STR);

        case EXPR_IDENT: {
            VarBinding *v = lookup_var(c, e->u.ident);
            if (v) {
                use_var(c, v, true, e->line);
                return v->type;
            }
            return ty_make(TY_UNKNOWN);
        }

        case EXPR_BORROW: {
            TypeRef t = ty_make(TY_BORROW);
            t.borrow = e->u.borrow.kind;
            const Expr *tgt = e->u.borrow.target;
            if (tgt && tgt->kind == EXPR_IDENT) {
                add_borrow(c, tgt->u.ident, "", e->u.borrow.kind, e->line);
            } else if (tgt && tgt->kind == EXPR_FIELD &&
                       tgt->u.field.target && tgt->u.field.target->kind == EXPR_IDENT) {
                add_borrow(c, tgt->u.field.target->u.ident, tgt->u.field.field, e->u.borrow.kind, e->line);
            } else if (tgt) {
                (void)check_expr(c, tgt);
            }
            return t;
        }

        case EXPR_STRUCT_LIT: {
            const StructDecl *sd = find_struct(c->prog, e->u.struct_lit.struct_name);
            for (int i = 0; i < e->u.struct_lit.field_count; i++) {
                (void)check_expr(c, e->u.struct_lit.fields[i].value);
            }
            if (sd && c->fbip.active &&
                strcmp(c->fbip.type_name, sd->name) == 0 &&
                c->fbip.payload_slots == sd->field_count) {
                c->res->fbip_reuse_count++;
            }
            TypeRef t = ty_make(TY_STRUCT);
            snprintf(t.name, sizeof(t.name), "%s", e->u.struct_lit.struct_name);
            if (sd && sd->resource == RES_LINEAR) t.mult = MULT_ONE;
            return t;
        }

        case EXPR_ENUM_VARIANT: {
            for (int i = 0; i < e->u.enum_v.arg_count; i++) {
                (void)check_expr(c, e->u.enum_v.args[i]);
            }
            if (c->fbip.active && e->u.enum_v.enum_name[0] &&
                strcmp(c->fbip.type_name, e->u.enum_v.enum_name) == 0 &&
                c->fbip.payload_slots == e->u.enum_v.arg_count) {
                c->res->fbip_reuse_count++;
            }
            TypeRef t = ty_make(TY_ENUM);
            snprintf(t.name, sizeof(t.name), "%s", e->u.enum_v.enum_name);
            return t;
        }

        case EXPR_FIELD: {
            if (e->u.field.target && e->u.field.target->kind == EXPR_IDENT) {
                VarBinding *v = lookup_var(c, e->u.field.target->u.ident);
                if (v) {
                    /* Field read borrows rather than moving the whole struct */
                    use_var(c, v, false, e->line);
                    const StructDecl *sd = find_struct(c->prog, v->type.name);
                    if (sd) {
                        for (int i = 0; i < sd->field_count; i++) {
                            if (strcmp(sd->fields[i].name, e->u.field.field) == 0) {
                                return sd->fields[i].type;
                            }
                        }
                    }
                }
                return ty_make(TY_I64);
            }
            (void)check_expr(c, e->u.field.target);
            return ty_make(TY_UNKNOWN);
        }

        case EXPR_UNARY: {
            TypeRef inner = check_expr(c, e->u.unary.operand);
            return (e->u.unary.op == TOK_BANG) ? ty_make(TY_BOOL) : inner;
        }

        case EXPR_BINARY: {
            TypeRef lt = check_expr(c, e->u.binary.left);
            (void)check_expr(c, e->u.binary.right);
            TokenKind op = e->u.binary.op;
            if (op == TOK_EQEQ || op == TOK_BANGEQ || op == TOK_LT || op == TOK_LTEQ ||
                op == TOK_GT || op == TOK_GTEQ || op == TOK_AMPAMP || op == TOK_PIPEPIPE) {
                return ty_make(TY_BOOL);
            }
            return (lt.kind != TY_UNKNOWN) ? lt : ty_make(TY_I64);
        }

        case EXPR_CALL: {
            const FnDecl *callee = find_fn(c->prog, e->u.call.callee);
            if (callee && callee->param_count != e->u.call.arg_count) {
                tc_err(c, e->line, "E_ARITY_MISMATCH",
                       "function '%s' expects %d argument(s), got %d",
                       callee->name, callee->param_count, e->u.call.arg_count);
            }
            int saved_borrows = c->borrow_count;
            for (int i = 0; i < e->u.call.arg_count; i++) {
                bool param_erased = (callee && i < callee->param_count && callee->params[i].mult == MULT_ZERO);
                if (param_erased) c->in_erased_ctx++;
                (void)check_expr(c, e->u.call.args[i]);
                if (param_erased) c->in_erased_ctx--;
            }
            /* Second-class temporary call borrows expire upon call return */
            while (c->borrow_count > saved_borrows) {
                char own[64];
                snprintf(own, sizeof(own), "%s", c->borrows[c->borrow_count - 1].owner);
                c->borrows[c->borrow_count - 1].active = false;
                c->borrow_count--;
                refresh_borrow_state(c, own);
            }
            if (strcmp(e->u.call.callee, "Vec.new") == 0 ||
                strcmp(e->u.call.callee, "Vec.with_capacity") == 0) return ty_make(TY_VEC_I64);
            if (strcmp(e->u.call.callee, "Bytes.zeroed") == 0) return ty_make(TY_BYTES);
            if (callee) return callee->ret_type;
            return ty_make(TY_I64);
        }

        case EXPR_METHOD: {
            (void)check_expr(c, e->u.method.receiver);
            for (int i = 0; i < e->u.method.arg_count; i++) {
                (void)check_expr(c, e->u.method.args[i]);
            }
            return ty_make(TY_I64);
        }

        case EXPR_INDEX: {
            if (e->u.index.target && e->u.index.target->kind == EXPR_IDENT) {
                VarBinding *v = lookup_var(c, e->u.index.target->u.ident);
                if (v) use_var(c, v, false, e->line);
            } else {
                (void)check_expr(c, e->u.index.target);
            }
            (void)check_expr(c, e->u.index.index);
            return ty_make(TY_I64);
        }

        case EXPR_MATCH: {
            TypeRef scr = check_expr(c, e->u.match_expr.scrutinee);
            const EnumDecl *ed = (scr.kind == TY_ENUM) ? find_enum(c->prog, scr.name) : NULL;
            ResourceKind sres = type_resource(c->prog, scr);
            bool covered[64] = {0};
            bool has_wild = false;

            int outer_n = c->var_count;
            VarState pre[TC_MAX_VARS], first[TC_MAX_VARS];
            bool have_first = false;
            snapshot_states(c, pre, outer_n);

            TypeRef out_ty = ty_make(TY_UNKNOWN);
            for (int i = 0; i < e->u.match_expr.arm_count; i++) {
                const MatchArm *arm = &e->u.match_expr.arms[i];
                restore_states(c, pre, outer_n);
                enter_scope(c);

                FbipCtx saved_fbip = c->fbip;
                c->fbip.active = false;
                if (strcmp(arm->variant, "_") == 0) {
                    has_wild = true;
                } else if (ed) {
                    for (int v = 0; v < ed->variant_count && v < 64; v++) {
                        if (strcmp(ed->variants[v].name, arm->variant) == 0) {
                            covered[v] = true;
                            if (sres == RES_LINEAR || sres == RES_AFFINE) {
                                c->fbip.active = true;
                                snprintf(c->fbip.type_name, sizeof(c->fbip.type_name), "%s", ed->name);
                                c->fbip.payload_slots = ed->variants[v].field_count;
                            }
                            break;
                        }
                    }
                }

                for (int b = 0; b < arm->binding_count; b++) {
                    push_var(c, arm->bindings[b], ty_make(TY_UNKNOWN), MULT_OMEGA, RES_COPY, e->line);
                }
                TypeRef at = check_expr(c, arm->body);
                if (out_ty.kind == TY_UNKNOWN) out_ty = at;

                c->fbip = saved_fbip;
                exit_scope(c, e->line);

                VarState cur[TC_MAX_VARS];
                snapshot_states(c, cur, outer_n);
                if (!have_first) {
                    memcpy(first, cur, (size_t)outer_n * sizeof(VarState));
                    have_first = true;
                } else {
                    check_branch_join(c, first, cur, outer_n, e->line, "match");
                }
            }
            if (have_first) restore_states(c, first, outer_n);
            if (ed && !has_wild) {
                for (int v = 0; v < ed->variant_count && v < 64; v++) {
                    if (!covered[v]) {
                        tc_err(c, e->line, "E_NON_EXHAUSTIVE_MATCH",
                               "non-exhaustive match on enum '%s': missing variant '%s'",
                               ed->name, ed->variants[v].name);
                    }
                }
            }
            return out_ty;
        }

        case EXPR_PERFORM: {
            for (int i = 0; i < e->u.perform.arg_count; i++) {
                (void)check_expr(c, e->u.perform.args[i]);
            }
            return ty_make(TY_I64);
        }

        case EXPR_RESUME: {
            if (e->u.resume.value) return check_expr(c, e->u.resume.value);
            return ty_make(TY_VOID);
        }

        case EXPR_RACE: {
            enter_scope(c);
            check_stmts(c, e->u.race.branch_a, e->u.race.count_a);
            exit_scope(c, e->line);
            enter_scope(c);
            check_stmts(c, e->u.race.branch_b, e->u.race.count_b);
            exit_scope(c, e->line);
            return ty_make(TY_I64);
        }
    }
    return ty_make(TY_UNKNOWN);
}

static void check_stmts(Checker *c, Stmt *const *stmts, int count) {
    for (int i = 0; i < count; i++) {
        const Stmt *s = stmts[i];
        switch (s->kind) {
            case STMT_LET: {
                if (s->u.let_s.mult == MULT_ZERO) c->in_erased_ctx++;
                TypeRef init_t = check_expr(c, s->u.let_s.init);
                if (s->u.let_s.mult == MULT_ZERO) c->in_erased_ctx--;
                TypeRef final_t = s->u.let_s.has_type ? s->u.let_s.type : init_t;
                if (final_t.kind == TY_ENUM && find_struct(c->prog, final_t.name)) {
                    final_t.kind = TY_STRUCT;
                }
                ResourceKind res = type_resource(c->prog, final_t);
                Multiplicity m = s->u.let_s.mult;
                if (m == MULT_OMEGA && res == RES_LINEAR) m = MULT_ONE;
                push_var(c, s->u.let_s.name, final_t, m, res, s->line);
                break;
            }
            case STMT_ASSIGN: {
                (void)check_expr(c, s->u.assign.value);
                VarBinding *v = lookup_var(c, s->u.assign.name);
                if (v && (v->state == VAR_BORROWED_MUT || v->state == VAR_BORROWED_SHARED)) {
                    tc_err(c, s->line, "E_ASSIGN_WHILE_BORROWED",
                           "cannot assign to '%s' while it is borrowed", v->name);
                }
                break;
            }
            case STMT_FIELD_ASSIGN: {
                (void)check_expr(c, s->u.field_assign.value);
                break;
            }
            case STMT_INDEX_ASSIGN: {
                (void)check_expr(c, s->u.idx_assign.index);
                (void)check_expr(c, s->u.idx_assign.value);
                break;
            }
            case STMT_IF: {
                (void)check_expr(c, s->u.if_s.cond);
                int outer_n = c->var_count;
                VarState pre[TC_MAX_VARS], then_st[TC_MAX_VARS], else_st[TC_MAX_VARS];
                snapshot_states(c, pre, outer_n);

                enter_scope(c);
                check_stmts(c, s->u.if_s.then_stmts, s->u.if_s.then_count);
                exit_scope(c, s->line);
                snapshot_states(c, then_st, outer_n);

                restore_states(c, pre, outer_n);
                if (s->u.if_s.else_count > 0) {
                    enter_scope(c);
                    check_stmts(c, s->u.if_s.else_stmts, s->u.if_s.else_count);
                    exit_scope(c, s->line);
                }
                snapshot_states(c, else_st, outer_n);

                check_branch_join(c, then_st, else_st, outer_n, s->line, "if/else");
                restore_states(c, then_st, outer_n);
                break;
            }
            case STMT_WHILE: {
                (void)check_expr(c, s->u.while_s.cond);
                enter_scope(c);
                check_stmts(c, s->u.while_s.body, s->u.while_s.body_count);
                exit_scope(c, s->line);
                break;
            }
            case STMT_FOR: {
                (void)check_expr(c, s->u.for_s.start);
                (void)check_expr(c, s->u.for_s.end);
                enter_scope(c);
                push_var(c, s->u.for_s.var, ty_make(TY_I64), MULT_OMEGA, RES_COPY, s->line);
                check_stmts(c, s->u.for_s.body, s->u.for_s.body_count);
                exit_scope(c, s->line);
                break;
            }
            case STMT_RETURN: {
                if (s->u.ret.value) {
                    TypeRef rt = check_expr(c, s->u.ret.value);
                    if (rt.kind == TY_BORROW) {
                        tc_err(c, s->line, "E_BORROW_ESCAPE",
                               "second-class borrow cannot escape via return");
                    }
                }
                break;
            }
            case STMT_BECOME: {
                for (int a = 0; a < s->u.become.arg_count; a++) {
                    (void)check_expr(c, s->u.become.args[a]);
                }
                break;
            }
            case STMT_EXPR:
                (void)check_expr(c, s->u.expr_s.expr);
                break;
            case STMT_WITH_ARENA:
            case STMT_WITH_DET:
                enter_scope(c);
                check_stmts(c, s->u.with_s.body, s->u.with_s.body_count);
                exit_scope(c, s->line);
                break;
            case STMT_HANDLE:
                enter_scope(c);
                check_stmts(c, s->u.handle_s.body, s->u.handle_s.body_count);
                exit_scope(c, s->line);
                for (int a = 0; a < s->u.handle_s.arm_count; a++) {
                    const HandleArm *arm = &s->u.handle_s.arms[a];
                    enter_scope(c);
                    for (int p = 0; p < arm->param_count; p++) {
                        push_var(c, arm->params[p], ty_make(TY_I64), MULT_OMEGA, RES_COPY, s->line);
                    }
                    if (arm->expr_body) (void)check_expr(c, arm->expr_body);
                    else check_stmts(c, arm->body, arm->body_count);
                    exit_scope(c, s->line);
                }
                break;
            case STMT_ASSERT:
                (void)check_expr(c, s->u.assert_s.cond);
                break;
            case STMT_ASSERT_EQ:
                (void)check_expr(c, s->u.assert_eq_s.lhs);
                (void)check_expr(c, s->u.assert_eq_s.rhs);
                break;
            case STMT_BLOCK:
                enter_scope(c);
                check_stmts(c, s->u.block.stmts, s->u.block.count);
                exit_scope(c, s->line);
                break;
        }
    }
}

bool kf_typecheck(const Program *prog, TypeCheckResult *out) {
    memset(out, 0, sizeof(*out));
    out->ok = true;
    if (!prog) return true;

    Checker c;
    memset(&c, 0, sizeof(c));
    c.prog = prog;
    c.res = out;

    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *f = &prog->fns[i];
        c.var_count = 0;
        c.borrow_count = 0;
        c.scope_depth = 0;
        c.cur_ret_type = f->ret_type;
        enter_scope(&c);
        for (int p = 0; p < f->param_count; p++) {
            TypeRef pt = f->params[p].type;
            if (pt.kind == TY_ENUM && find_struct(prog, pt.name)) pt.kind = TY_STRUCT;
            ResourceKind rk = type_resource(prog, pt);
            Multiplicity m = f->params[p].mult;
            if (m == MULT_OMEGA && rk == RES_LINEAR) m = MULT_ONE;
            push_var(&c, f->params[p].name, pt, m, rk, 0);
        }
        check_stmts(&c, f->body, f->body_count);
        exit_scope(&c, 0);
    }

    for (int i = 0; i < prog->test_count; i++) {
        c.var_count = 0;
        c.borrow_count = 0;
        c.scope_depth = 0;
        enter_scope(&c);
        check_stmts(&c, prog->tests[i].body, prog->tests[i].body_count);
        exit_scope(&c, 0);
    }

    return out->ok;
}
