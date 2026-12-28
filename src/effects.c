#include "kampfer.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* =========================================================================
 * Kampfer 0.2.0 3-Tier Row-Polymorphic Algebraic Effect Checker
 * - Tier 0: Pure (/ {}) -> sound Partial Evaluation / Supercompilation
 * - Tier 1: sync (tail-resumptive) -> Evidence-Passing + Inlining
 * - Tier 2: abort (non-resuming) -> Tagged Return / Early Exit
 * - Tier 3: ctl (general/one-shot continuation) + Linear x Effect Safety
 * ========================================================================= */

static void eff_err(EffectCheckResult *res, int line, const char *code, const char *fmt, ...) {
    res->ok = false;
    res->error_count++;
    if (res->error_count <= KF_MAX_DIAGS) {
        KfDiag *d = &res->errors[res->error_count - 1];
        d->line = line;
        snprintf(d->code, sizeof(d->code), "%s", code);
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(d->message, sizeof(d->message), fmt, ap);
        va_end(ap);
    }
}

static bool row_has(const EffectRow *r, const char *name) {
    for (int i = 0; i < r->count; i++) {
        if (strcmp(r->names[i], name) == 0) return true;
    }
    return false;
}

static void row_add(EffectRow *r, const char *name) {
    if (!name || !name[0] || row_has(r, name)) return;
    if (r->count < KF_MAX_EFFECT_ROW) {
        snprintf(r->names[r->count++], 64, "%s", name);
    }
}

static void row_remove(EffectRow *r, const char *name) {
    for (int i = 0; i < r->count; i++) {
        if (strcmp(r->names[i], name) == 0) {
            for (int j = i + 1; j < r->count; j++) {
                memcpy(r->names[j - 1], r->names[j], 64);
            }
            r->count--;
            return;
        }
    }
}

static bool is_builtin_effect(const char *name) {
    return strcmp(name, "IO") == 0 || strcmp(name, "Alloc") == 0 ||
           strcmp(name, "Arena") == 0 || strcmp(name, "Clock") == 0 ||
           strcmp(name, "task.Async") == 0 || strcmp(name, "Fail") == 0 ||
           strcmp(name, "TestFail") == 0;
}

static const EffectDecl *find_effect(const Program *p, const char *name) {
    for (int i = 0; i < p->effect_count; i++) {
        if (strcmp(p->effects[i].name, name) == 0) return &p->effects[i];
    }
    return NULL;
}

static const StructDecl *find_struct_decl(const Program *p, const char *name) {
    for (int i = 0; i < p->struct_count; i++) {
        if (strcmp(p->structs[i].name, name) == 0) return &p->structs[i];
    }
    return NULL;
}

static const FnDecl *find_fn_decl(const Program *p, const char *name) {
    for (int i = 0; i < p->fn_count; i++) {
        if (strcmp(p->fns[i].name, name) == 0) return &p->fns[i];
    }
    return NULL;
}

static int count_resumes_expr(const Expr *e) {
    if (!e) return 0;
    if (e->kind == EXPR_RESUME) return 1 + count_resumes_expr(e->u.resume.value);
    if (e->kind == EXPR_BINARY) return count_resumes_expr(e->u.binary.left) + count_resumes_expr(e->u.binary.right);
    if (e->kind == EXPR_UNARY) return count_resumes_expr(e->u.unary.operand);
    if (e->kind == EXPR_CALL) {
        int n = 0;
        for (int i = 0; i < e->u.call.arg_count; i++) n += count_resumes_expr(e->u.call.args[i]);
        return n;
    }
    return 0;
}

static int count_resumes_stmts(Stmt *const *stmts, int count, int loop_mult) {
    int total = 0;
    for (int i = 0; i < count; i++) {
        const Stmt *s = stmts[i];
        switch (s->kind) {
            case STMT_EXPR:   total += loop_mult * count_resumes_expr(s->u.expr_s.expr); break;
            case STMT_RETURN: total += loop_mult * count_resumes_expr(s->u.ret.value); break;
            case STMT_LET:    total += loop_mult * count_resumes_expr(s->u.let_s.init); break;
            case STMT_ASSIGN: total += loop_mult * count_resumes_expr(s->u.assign.value); break;
            case STMT_IF: {
                int a = count_resumes_stmts(s->u.if_s.then_stmts, s->u.if_s.then_count, loop_mult);
                int b = count_resumes_stmts(s->u.if_s.else_stmts, s->u.if_s.else_count, loop_mult);
                total += (a > b) ? a : b;
                break;
            }
            case STMT_WHILE:
                total += count_resumes_stmts(s->u.while_s.body, s->u.while_s.body_count, 2);
                break;
            case STMT_FOR:
                total += count_resumes_stmts(s->u.for_s.body, s->u.for_s.body_count, 2);
                break;
            case STMT_BLOCK:
                total += count_resumes_stmts(s->u.block.stmts, s->u.block.count, loop_mult);
                break;
            default: break;
        }
    }
    return total;
}

typedef struct {
    Program *prog;
    FnDecl *fn;
    EffectCheckResult *res;
    EffectRow handled;
    int linear_depth;
} EffCtx;

static void require_eff(EffCtx *ctx, int line, const char *eff_name) {
    if (row_has(&ctx->handled, eff_name)) return;
    if (ctx->fn) {
        row_add(&ctx->fn->inferred_effects, eff_name);
        if (!row_has(&ctx->fn->declared_effects, eff_name) && !ctx->fn->declared_effects.is_open) {
            eff_err(ctx->res, line, "E_UNHANDLED_EFFECT",
                    "unhandled effect '%s' in '%s': declare 'with %s' or wrap in handle/with",
                    eff_name, ctx->fn->name, eff_name);
        }
    }
}

static void eff_check_expr(EffCtx *ctx, const Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_UNARY:
            eff_check_expr(ctx, e->u.unary.operand);
            break;
        case EXPR_BINARY:
            eff_check_expr(ctx, e->u.binary.left);
            eff_check_expr(ctx, e->u.binary.right);
            break;
        case EXPR_CALL: {
            for (int i = 0; i < e->u.call.arg_count; i++) eff_check_expr(ctx, e->u.call.args[i]);
            const FnDecl *callee = find_fn_decl(ctx->prog, e->u.call.callee);
            if (callee) {
                for (int i = 0; i < callee->declared_effects.count; i++) {
                    require_eff(ctx, e->line, callee->declared_effects.names[i]);
                }
            }
            break;
        }
        case EXPR_METHOD:
            eff_check_expr(ctx, e->u.method.receiver);
            for (int i = 0; i < e->u.method.arg_count; i++) eff_check_expr(ctx, e->u.method.args[i]);
            break;
        case EXPR_INDEX:
            eff_check_expr(ctx, e->u.index.target);
            eff_check_expr(ctx, e->u.index.index);
            break;
        case EXPR_FIELD:
            eff_check_expr(ctx, e->u.field.target);
            break;
        case EXPR_BORROW:
            eff_check_expr(ctx, e->u.borrow.target);
            break;
        case EXPR_STRUCT_LIT:
            for (int i = 0; i < e->u.struct_lit.field_count; i++) {
                eff_check_expr(ctx, e->u.struct_lit.fields[i].value);
            }
            break;
        case EXPR_ENUM_VARIANT:
            for (int i = 0; i < e->u.enum_v.arg_count; i++) {
                eff_check_expr(ctx, e->u.enum_v.args[i]);
            }
            break;
        case EXPR_MATCH:
            eff_check_expr(ctx, e->u.match_expr.scrutinee);
            for (int i = 0; i < e->u.match_expr.arm_count; i++) {
                eff_check_expr(ctx, e->u.match_expr.arms[i].body);
            }
            break;
        case EXPR_PERFORM: {
            for (int i = 0; i < e->u.perform.arg_count; i++) {
                eff_check_expr(ctx, e->u.perform.args[i]);
            }
            const char *en = e->u.perform.effect_name;
            if (!is_builtin_effect(en) && !find_effect(ctx->prog, en)) {
                eff_err(ctx->res, e->line, "E_UNKNOWN_EFFECT",
                        "unknown effect '%s' in perform %s.%s", en, en, e->u.perform.op_name);
                return;
            }
            require_eff(ctx, e->line, en);
            break;
        }
        case EXPR_RESUME:
            eff_check_expr(ctx, e->u.resume.value);
            break;
        default:
            break;
    }
}

static void eff_check_stmts(EffCtx *ctx, Stmt *const *stmts, int count) {
    int saved_linear = ctx->linear_depth;
    for (int i = 0; i < count; i++) {
        Stmt *s = stmts[i];
        switch (s->kind) {
            case STMT_LET: {
                eff_check_expr(ctx, s->u.let_s.init);
                bool is_lin = (s->u.let_s.mult == MULT_ONE);
                if (!is_lin && s->u.let_s.has_type) {
                    const StructDecl *sd = find_struct_decl(ctx->prog, s->u.let_s.type.name);
                    if (sd && sd->resource == RES_LINEAR) is_lin = true;
                }
                if (!is_lin && s->u.let_s.init && s->u.let_s.init->kind == EXPR_STRUCT_LIT) {
                    const StructDecl *sd = find_struct_decl(ctx->prog, s->u.let_s.init->u.struct_lit.struct_name);
                    if (sd && sd->resource == RES_LINEAR) is_lin = true;
                }
                if (is_lin) ctx->linear_depth++;
                break;
            }
            case STMT_ASSIGN:       eff_check_expr(ctx, s->u.assign.value); break;
            case STMT_FIELD_ASSIGN: eff_check_expr(ctx, s->u.field_assign.value); break;
            case STMT_INDEX_ASSIGN:
                eff_check_expr(ctx, s->u.idx_assign.index);
                eff_check_expr(ctx, s->u.idx_assign.value);
                break;
            case STMT_IF:
                eff_check_expr(ctx, s->u.if_s.cond);
                eff_check_stmts(ctx, s->u.if_s.then_stmts, s->u.if_s.then_count);
                eff_check_stmts(ctx, s->u.if_s.else_stmts, s->u.if_s.else_count);
                break;
            case STMT_WHILE:
                eff_check_expr(ctx, s->u.while_s.cond);
                eff_check_stmts(ctx, s->u.while_s.body, s->u.while_s.body_count);
                break;
            case STMT_FOR:
                eff_check_expr(ctx, s->u.for_s.start);
                eff_check_expr(ctx, s->u.for_s.end);
                eff_check_stmts(ctx, s->u.for_s.body, s->u.for_s.body_count);
                break;
            case STMT_RETURN:    eff_check_expr(ctx, s->u.ret.value); break;
            case STMT_BECOME:
                for (int a = 0; a < s->u.become.arg_count; a++) eff_check_expr(ctx, s->u.become.args[a]);
                break;
            case STMT_EXPR:      eff_check_expr(ctx, s->u.expr_s.expr); break;
            case STMT_ASSERT:    eff_check_expr(ctx, s->u.assert_s.cond); break;
            case STMT_ASSERT_EQ:
                eff_check_expr(ctx, s->u.assert_eq_s.lhs);
                eff_check_expr(ctx, s->u.assert_eq_s.rhs);
                break;
            case STMT_BLOCK:
                eff_check_stmts(ctx, s->u.block.stmts, s->u.block.count);
                break;
            case STMT_WITH_ARENA: {
                ctx->res->tier1_sync_count++;
                bool had = row_has(&ctx->handled, "Arena");
                if (!had) row_add(&ctx->handled, "Arena");
                eff_check_stmts(ctx, s->u.with_s.body, s->u.with_s.body_count);
                if (!had) row_remove(&ctx->handled, "Arena");
                break;
            }
            case STMT_WITH_DET: {
                ctx->res->tier3_ctl_count++;
                bool h1 = row_has(&ctx->handled, "task.Async");
                bool h2 = row_has(&ctx->handled, "Clock");
                if (!h1) row_add(&ctx->handled, "task.Async");
                if (!h2) row_add(&ctx->handled, "Clock");
                eff_check_stmts(ctx, s->u.with_s.body, s->u.with_s.body_count);
                if (!h1) row_remove(&ctx->handled, "task.Async");
                if (!h2) row_remove(&ctx->handled, "Clock");
                break;
            }
            case STMT_HANDLE: {
                EffectTier max_tier = EFF_TIER_SYNC;
                bool has_multishot = false;
                char added[KF_MAX_EFFECT_OPS][64];
                int added_count = 0;

                for (int a = 0; a < s->u.handle_s.arm_count; a++) {
                    HandleArm *arm = &s->u.handle_s.arms[a];
                    EffectTier t = arm->tier;
                    int rcnt = arm->expr_body
                                   ? count_resumes_expr(arm->expr_body)
                                   : count_resumes_stmts(arm->body, arm->body_count, 1);
                    if (t == EFF_TIER_CTL) {
                        if (rcnt > 1) {
                            arm->resume_mult = MULT_OMEGA;
                            has_multishot = true;
                        } else if (rcnt == 1) {
                            arm->resume_mult = MULT_ONE;
                        } else {
                            arm->resume_mult = MULT_ZERO;
                        }
                    } else if (t == EFF_TIER_ABORT) {
                        arm->resume_mult = MULT_ZERO;
                    } else {
                        arm->resume_mult = MULT_ONE;
                    }
                    if (t > max_tier) max_tier = t;
                    if (!row_has(&ctx->handled, arm->effect_name) && added_count < KF_MAX_EFFECT_OPS) {
                        row_add(&ctx->handled, arm->effect_name);
                        snprintf(added[added_count++], 64, "%s", arm->effect_name);
                    }
                }

                s->u.handle_s.resolved_tier = max_tier;
                if (max_tier == EFF_TIER_SYNC) ctx->res->tier1_sync_count++;
                else if (max_tier == EFF_TIER_ABORT) ctx->res->tier2_abort_count++;
                else ctx->res->tier3_ctl_count++;

                /* Linear x Effect Safety Theorem:
                 * Reject multi-shot ctl handler when linear resources are live. */
                if (has_multishot && ctx->linear_depth > 0) {
                    eff_err(ctx->res, s->line, "E_LINEAR_MULTISHOT",
                            "multi-shot ctl handler cannot capture %d live linear resource(s)",
                            ctx->linear_depth);
                }

                eff_check_stmts(ctx, s->u.handle_s.body, s->u.handle_s.body_count);
                for (int k = 0; k < added_count; k++) row_remove(&ctx->handled, added[k]);

                for (int a = 0; a < s->u.handle_s.arm_count; a++) {
                    const HandleArm *arm = &s->u.handle_s.arms[a];
                    if (arm->expr_body) eff_check_expr(ctx, arm->expr_body);
                    else eff_check_stmts(ctx, arm->body, arm->body_count);
                }
                break;
            }
        }
    }
    ctx->linear_depth = saved_linear;
}

bool kf_effects_check(Program *prog, EffectCheckResult *out) {
    memset(out, 0, sizeof(*out));
    out->ok = true;
    if (!prog) return true;

    for (int i = 0; i < prog->fn_count; i++) {
        FnDecl *f = &prog->fns[i];
        memset(&f->inferred_effects, 0, sizeof(f->inferred_effects));

        EffCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.prog = prog;
        ctx.fn = f;
        ctx.res = out;
        for (int p = 0; p < f->param_count; p++) {
            const StructDecl *sd = find_struct_decl(prog, f->params[p].type.name);
            if (f->params[p].mult == MULT_ONE || (sd && sd->resource == RES_LINEAR)) {
                ctx.linear_depth++;
            }
        }
        eff_check_stmts(&ctx, f->body, f->body_count);

        f->is_pure = (f->declared_effects.count == 0 &&
                      !f->declared_effects.is_open &&
                      f->inferred_effects.count == 0);
        if (f->is_pure) out->pure_fn_count++;
    }

    for (int i = 0; i < prog->test_count; i++) {
        EffCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.prog = prog;
        ctx.fn = NULL;
        ctx.res = out;
        eff_check_stmts(&ctx, prog->tests[i].body, prog->tests[i].body_count);
    }

    return out->ok;
}
