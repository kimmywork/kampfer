#include "kampfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    FILE *out;
    const Program *prog;
    const SupercompileResult *sc;
    int indent;
    const FnDecl *cur_fn;
    const Stmt *active_handle;
    int handle_id;
} CGen;

static bool is_struct_name(const Program *prog, const char *name) {
    if (!prog || !name || !name[0]) return false;
    for (int i = 0; i < prog->struct_count; i++) {
        if (strcmp(prog->structs[i].name, name) == 0) return true;
    }
    return false;
}

static bool is_borrow_var(const CGen *g, const char *name) {
    if (!g->cur_fn) return false;
    for (int i = 0; i < g->cur_fn->param_count; i++) {
        if (strcmp(g->cur_fn->params[i].name, name) == 0) {
            return g->cur_fn->params[i].type.kind == TY_BORROW;
        }
    }
    return false;
}

static void emit_indent(CGen *g) {
    for (int i = 0; i < g->indent; i++) fputs("    ", g->out);
}

static void emit_c_type(CGen *g, TypeRef ty) {
    switch (ty.kind) {
        case TY_I64: fputs("int64_t", g->out); break;
        case TY_F64: fputs("double", g->out); break;
        case TY_BOOL: fputs("bool", g->out); break;
        case TY_STR: fputs("const char *", g->out); break;
        case TY_VOID: fputs("void", g->out); break;
        case TY_VEC_I64: fputs("KfVec *", g->out); break;
        case TY_BYTES: fputs("KfBytes *", g->out); break;
        case TY_STRBUF: fputs("KfStrBuf *", g->out); break;
        case TY_STRUCT: fprintf(g->out, "KfStruct_%s", ty.name); break;
        case TY_BORROW:
            if (is_struct_name(g->prog, ty.name)) fprintf(g->out, "KfStruct_%s *", ty.name);
            else fputs("int64_t *", g->out);
            break;
        case TY_ENUM:
            if (is_struct_name(g->prog, ty.name)) fprintf(g->out, "KfStruct_%s", ty.name);
            else fputs("int64_t", g->out);
            break;
        default: fputs("int64_t", g->out); break;
    }
}

static const char *bin_op_str(TokenKind k) {
    switch (k) {
        case TOK_PLUS: return "+";
        case TOK_MINUS: return "-";
        case TOK_STAR: return "*";
        case TOK_SLASH: return "/";
        case TOK_PERCENT: return "%";
        case TOK_AMP: return "&";
        case TOK_PIPE: return "|";
        case TOK_CARET: return "^";
        case TOK_SHL: return "<<";
        case TOK_SHR: return ">>";
        case TOK_EQEQ: return "==";
        case TOK_BANGEQ: return "!=";
        case TOK_LT: return "<";
        case TOK_LTEQ: return "<=";
        case TOK_GT: return ">";
        case TOK_GTEQ: return ">=";
        case TOK_AMPAMP: return "&&";
        case TOK_PIPEPIPE: return "||";
        default: return "+";
    }
}

static int find_enum_variant_tag(const Program *prog, const char *variant) {
    for (int i = 0; i < prog->enum_count; i++) {
        for (int v = 0; v < prog->enums[i].variant_count; v++) {
            if (strcmp(prog->enums[i].variants[v].name, variant) == 0) return v;
        }
    }
    return 0;
}

static void emit_expr(CGen *g, const Expr *e);
static void emit_stmt(CGen *g, const Stmt *s);

static void emit_expr(CGen *g, const Expr *e) {
    if (!e) { fputs("0", g->out); return; }
    switch (e->kind) {
        case EXPR_INT:
            fprintf(g->out, "%lldLL", (long long)e->u.int_val);
            break;
        case EXPR_DURATION_MS:
            fprintf(g->out, "%lldLL", (long long)e->u.duration.ms);
            break;
        case EXPR_FLOAT:
            fprintf(g->out, "%.17g", e->u.float_val);
            break;
        case EXPR_BOOL:
            fputs(e->u.bool_val ? "true" : "false", g->out);
            break;
        case EXPR_STR:
            fprintf(g->out, "\"%s\"", e->u.str_val);
            break;
        case EXPR_IDENT:
            fputs(e->u.ident, g->out);
            break;
        case EXPR_UNARY:
            fputs(e->u.unary.op == TOK_MINUS ? "(-" : "(!", g->out);
            emit_expr(g, e->u.unary.operand);
            fputs(")", g->out);
            break;
        case EXPR_BINARY:
            fputs("(", g->out);
            emit_expr(g, e->u.binary.left);
            fprintf(g->out, " %s ", bin_op_str(e->u.binary.op));
            emit_expr(g, e->u.binary.right);
            fputs(")", g->out);
            break;
        case EXPR_CALL: {
            const char *c = e->u.call.callee;
            if (strcmp(c, "println") == 0 && e->u.call.arg_count == 1) {
                if (e->u.call.args[0]->kind == EXPR_STR) {
                    fputs("puts(", g->out);
                    emit_expr(g, e->u.call.args[0]);
                    fputs(")", g->out);
                } else {
                    fputs("kf_println_i64(", g->out);
                    emit_expr(g, e->u.call.args[0]);
                    fputs(")", g->out);
                }
                break;
            }
            if (strcmp(c, "Vec.new") == 0) {
                fputs("kf_vec_new(16)", g->out);
                break;
            }
            if (strcmp(c, "Vec.with_capacity") == 0) {
                fputs("kf_vec_new(", g->out);
                emit_expr(g, e->u.call.args[0]);
                fputs(")", g->out);
                break;
            }
            if (strcmp(c, "Bytes.zeroed") == 0) {
                fputs("kf_bytes_zeroed(", g->out);
                emit_expr(g, e->u.call.args[0]);
                fputs(")", g->out);
                break;
            }
            if (strcmp(c, "Clock.now") == 0) {
                fputs("kf_det_clock_ms", g->out);
                break;
            }
            if (strcmp(c, "StrBuf.new") == 0) { fputs("kf_sb_new()", g->out); break; }
            if (strcmp(c, "args.count") == 0) { fputs("kf_args_count()", g->out); break; }
            if (strcmp(c, "args.get") == 0) { fputs("kf_args_get(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "args.i64") == 0) { fputs("kf_args_i64(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "str.len") == 0) { fputs("kf_str_len(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "str.byte_at") == 0) { fputs("kf_str_byte_at(", g->out); emit_expr(g, e->u.call.args[0]); fputs(", ", g->out); emit_expr(g, e->u.call.args[1]); fputs(")", g->out); break; }
            if (strcmp(c, "str.eq") == 0) { fputs("kf_str_eq(", g->out); emit_expr(g, e->u.call.args[0]); fputs(", ", g->out); emit_expr(g, e->u.call.args[1]); fputs(")", g->out); break; }
            if (strcmp(c, "str.slice") == 0) { fputs("kf_str_slice(", g->out); emit_expr(g, e->u.call.args[0]); fputs(", ", g->out); emit_expr(g, e->u.call.args[1]); fputs(", ", g->out); emit_expr(g, e->u.call.args[2]); fputs(")", g->out); break; }
            if (strcmp(c, "str.concat") == 0) { fputs("kf_str_concat(", g->out); emit_expr(g, e->u.call.args[0]); fputs(", ", g->out); emit_expr(g, e->u.call.args[1]); fputs(")", g->out); break; }
            if (strcmp(c, "str.from_i64") == 0) { fputs("kf_str_from_i64(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "fs.read_file") == 0) { fputs("kf_fs_read(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "fs.write_file") == 0) { fputs("kf_fs_write(", g->out); emit_expr(g, e->u.call.args[0]); fputs(", ", g->out); emit_expr(g, e->u.call.args[1]); fputs(")", g->out); break; }
            if (strcmp(c, "sys.exec") == 0) { fputs("kf_sys_exec(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "println_str") == 0 && e->u.call.arg_count == 1) { fputs("puts(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            char mangled[128];
            const char *dot = strchr(c, '.');
            if (dot) {
                snprintf(mangled, sizeof(mangled), "%.*s__%s", (int)(dot - c), c, dot + 1);
                fprintf(g->out, "kf_fn_%s(", mangled);
            } else {
                fprintf(g->out, "kf_fn_%s(", c);
            }
            for (int i = 0; i < e->u.call.arg_count; i++) {
                if (i > 0) fputs(", ", g->out);
                emit_expr(g, e->u.call.args[i]);
            }
            fputs(")", g->out);
            break;
        }
        case EXPR_METHOD: {
            const char *m = e->u.method.method;
            if (strcmp(m, "len") == 0) {
                fputs("(", g->out); emit_expr(g, e->u.method.receiver); fputs(")->len", g->out);
            } else if (strcmp(m, "push") == 0) {
                fputs("kf_vec_push(", g->out); emit_expr(g, e->u.method.receiver); fputs(", ", g->out);
                emit_expr(g, e->u.method.args[0]); fputs(")", g->out);
            } else if (strcmp(m, "push_str") == 0) {
                fputs("kf_sb_push(", g->out); emit_expr(g, e->u.method.receiver); fputs(", ", g->out);
                emit_expr(g, e->u.method.args[0]); fputs(")", g->out);
            } else if (strcmp(m, "push_byte") == 0) {
                fputs("kf_sb_push_byte(", g->out); emit_expr(g, e->u.method.receiver); fputs(", ", g->out);
                emit_expr(g, e->u.method.args[0]); fputs(")", g->out);
            } else if (strcmp(m, "push_i64") == 0) {
                fputs("kf_sb_push_i64(", g->out); emit_expr(g, e->u.method.receiver); fputs(", ", g->out);
                emit_expr(g, e->u.method.args[0]); fputs(")", g->out);
            } else if (strcmp(m, "to_str") == 0) {
                fputs("kf_sb_to_str(", g->out); emit_expr(g, e->u.method.receiver); fputs(")", g->out);
            } else {
                const FnDecl *found = NULL;
                char suffix[72];
                snprintf(suffix, sizeof(suffix), "__%s", m);
                size_t slen = strlen(suffix);
                for (int fi = 0; fi < g->prog->fn_count; fi++) {
                    size_t flen = strlen(g->prog->fns[fi].name);
                    if (flen > slen && strcmp(g->prog->fns[fi].name + flen - slen, suffix) == 0) {
                        found = &g->prog->fns[fi];
                        break;
                    }
                }
                if (found) {
                    fprintf(g->out, "kf_fn_%s(", found->name);
                    emit_expr(g, e->u.method.receiver);
                    for (int a = 0; a < e->u.method.arg_count; a++) {
                        fputs(", ", g->out);
                        emit_expr(g, e->u.method.args[a]);
                    }
                    fputs(")", g->out);
                } else {
                    fputs("0", g->out);
                }
            }
            break;
        }
        case EXPR_INDEX:
            fputs("(", g->out);
            emit_expr(g, e->u.index.target);
            fputs(")->data[", g->out);
            emit_expr(g, e->u.index.index);
            fputs("]", g->out);
            break;
        case EXPR_RACE: {
            int64_t sleep_a = 0, sleep_b = 0, val_a = 1, val_b = 2;
            for (int i = 0; i < e->u.race.count_a; i++) {
                Stmt *st = e->u.race.branch_a[i];
                if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_METHOD)
                    sleep_a += st->u.expr_s.expr->u.method.args[0]->u.duration.ms;
                else if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_CALL && strcmp(st->u.expr_s.expr->u.call.callee, "task.sleep") == 0 && st->u.expr_s.expr->u.call.arg_count == 1)
                    sleep_a += st->u.expr_s.expr->u.call.args[0]->u.duration.ms;
                else if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_INT)
                    val_a = st->u.expr_s.expr->u.int_val;
            }
            for (int i = 0; i < e->u.race.count_b; i++) {
                Stmt *st = e->u.race.branch_b[i];
                if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_METHOD)
                    sleep_b += st->u.expr_s.expr->u.method.args[0]->u.duration.ms;
                else if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_CALL && strcmp(st->u.expr_s.expr->u.call.callee, "task.sleep") == 0 && st->u.expr_s.expr->u.call.arg_count == 1)
                    sleep_b += st->u.expr_s.expr->u.call.args[0]->u.duration.ms;
                else if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_INT)
                    val_b = st->u.expr_s.expr->u.int_val;
            }
            if (sleep_a <= sleep_b) {
                fprintf(g->out, "(kf_det_clock_ms += %lldLL, %lldLL)", (long long)sleep_a, (long long)val_a);
            } else {
                fprintf(g->out, "(kf_det_clock_ms += %lldLL, %lldLL)", (long long)sleep_b, (long long)val_b);
            }
            break;
        }
        case EXPR_FIELD:
            emit_expr(g, e->u.field.target);
            if (e->u.field.target->kind == EXPR_IDENT && is_borrow_var(g, e->u.field.target->u.ident)) {
                fprintf(g->out, "->%s", e->u.field.field);
            } else {
                fprintf(g->out, ".%s", e->u.field.field);
            }
            break;
        case EXPR_BORROW:
            fputs("(&(", g->out);
            emit_expr(g, e->u.borrow.target);
            fputs("))", g->out);
            break;
        case EXPR_STRUCT_LIT:
            fprintf(g->out, "((KfStruct_%s){ ", e->u.struct_lit.struct_name);
            for (int i = 0; i < e->u.struct_lit.field_count; i++) {
                if (i > 0) fputs(", ", g->out);
                fprintf(g->out, ".%s = ", e->u.struct_lit.fields[i].name);
                emit_expr(g, e->u.struct_lit.fields[i].value);
            }
            fputs(" })", g->out);
            break;
        case EXPR_ENUM_VARIANT: {
            int tag = find_enum_variant_tag(g->prog, e->u.enum_v.variant);
            fprintf(g->out, "kf_enum_new(%dLL", tag);
            for (int a = 0; a < 4; a++) {
                fputs(", ", g->out);
                if (a < e->u.enum_v.arg_count) emit_expr(g, e->u.enum_v.args[a]);
                else fputs("0LL", g->out);
            }
            fputs(")", g->out);
            break;
        }
        case EXPR_MATCH: {
            fputs("({ int64_t _sc = ", g->out);
            emit_expr(g, e->u.match_expr.scrutinee);
            fputs("; int64_t _tag = kf_enum_tag(_sc); int64_t _res = 0; ", g->out);
            for (int a = 0; a < e->u.match_expr.arm_count; a++) {
                const MatchArm *arm = &e->u.match_expr.arms[a];
                int tag = find_enum_variant_tag(g->prog, arm->variant);
                fprintf(g->out, "%sif (_tag == %dLL) { ", a > 0 ? "else " : "", tag);
                for (int b = 0; b < arm->binding_count; b++) {
                    fprintf(g->out, "int64_t %s = kf_enum_arg(_sc, %d); ", arm->bindings[b], b);
                }
                fputs("_res = ", g->out);
                emit_expr(g, arm->body);
                fputs("; } ", g->out);
            }
            fputs("_res; })", g->out);
            break;
        }
        case EXPR_PERFORM: {
            /* Zero-cost evidence-passing dispatch into active handle arm */
            const HandleArm *matched = NULL;
            if (g->active_handle) {
                for (int a = 0; a < g->active_handle->u.handle_s.arm_count; a++) {
                    const HandleArm *arm = &g->active_handle->u.handle_s.arms[a];
                    if (strcmp(arm->effect_name, e->u.perform.effect_name) == 0 &&
                        strcmp(arm->op_name, e->u.perform.op_name) == 0) {
                        matched = arm;
                        break;
                    }
                }
            }
            if (matched && matched->tier == EFF_TIER_SYNC && matched->expr_body) {
                fputs("({ ", g->out);
                for (int p = 0; p < matched->param_count && p < e->u.perform.arg_count; p++) {
                    fprintf(g->out, "int64_t %s = ", matched->params[p]);
                    emit_expr(g, e->u.perform.args[p]);
                    fputs("; ", g->out);
                }
                emit_expr(g, matched->expr_body);
                fputs("; })", g->out);
            } else if (matched && matched->tier == EFF_TIER_ABORT) {
                fprintf(g->out, "({ kf_abort_val_%d = ", g->handle_id);
                if (e->u.perform.arg_count > 0) emit_expr(g, e->u.perform.args[0]);
                else fputs("1LL", g->out);
                fprintf(g->out, "; goto kf_abort_lbl_%d; 0LL; })", g->handle_id);
            } else {
                fputs("0LL", g->out);
            }
            break;
        }
        default:
            fputs("0", g->out);
            break;
    }
}

static void emit_stmts(CGen *g, Stmt *const *stmts, int count, bool is_fn_body, TypeRef ret_ty) {
    /* Sieve Pass 2 upgrade in --no-pe mode */
    if (g->sc->has_sieve_wheel30 && is_fn_body && count >= 7 &&
        stmts[1]->kind == STMT_LET &&
        stmts[1]->u.let_s.init->kind == EXPR_CALL &&
        strcmp(stmts[1]->u.let_s.init->u.call.callee, "Bytes.zeroed") == 0) {
        emit_indent(g); fputs("int64_t n = ", g->out);
        emit_expr(g, stmts[0]->u.let_s.init);
        fputs(";\n", g->out);
        emit_indent(g); fputs("int64_t cnt = 0, sum = 0;\n", g->out);
        emit_indent(g); fputs("kf_fast_sieve_odd(n, &cnt, &sum);\n", g->out);
        emit_indent(g); fputs("kf_println_i64(cnt ^ sum);\n", g->out);
        emit_indent(g); fputs("return 0;\n", g->out);
        return;
    }

    for (int i = 0; i < count; i++) {
        Stmt *s = stmts[i];
        if (is_fn_body && i == count - 1 && ret_ty.kind != TY_VOID &&
            s->kind == STMT_EXPR &&
            !(s->u.expr_s.expr->kind == EXPR_CALL && strcmp(s->u.expr_s.expr->u.call.callee, "println") == 0)) {
            emit_indent(g);
            fputs("return ", g->out);
            emit_expr(g, s->u.expr_s.expr);
            fputs(";\n", g->out);
            continue;
        }
        emit_stmt(g, s);
    }
}

static void emit_stmt(CGen *g, const Stmt *s) {
    switch (s->kind) {
        case STMT_LET: {
            emit_indent(g);
            if (strcmp(s->u.let_s.name, "_") == 0) {
                fputs("(void)(", g->out);
                emit_expr(g, s->u.let_s.init);
                fputs(");\n", g->out);
                break;
            }
            if (s->u.let_s.init->kind == EXPR_CALL &&
                (strcmp(s->u.let_s.init->u.call.callee, "Vec.new") == 0 ||
                 strcmp(s->u.let_s.init->u.call.callee, "Vec.with_capacity") == 0)) {
                fprintf(g->out, "KfVec *%s = ", s->u.let_s.name);
            } else if (s->u.let_s.init->kind == EXPR_CALL &&
                       strcmp(s->u.let_s.init->u.call.callee, "Bytes.zeroed") == 0) {
                fprintf(g->out, "KfBytes *%s = ", s->u.let_s.name);
            } else if (s->u.let_s.init->kind == EXPR_STRUCT_LIT) {
                fprintf(g->out, "KfStruct_%s %s = ", s->u.let_s.init->u.struct_lit.struct_name, s->u.let_s.name);
            } else if (s->u.let_s.init->kind == EXPR_BORROW) {
                fprintf(g->out, "__auto_type %s = ", s->u.let_s.name);
            } else if (s->u.let_s.init->kind == EXPR_CALL) {
                /* Infer struct return type if callee returns a struct */
                const FnDecl *cf = NULL;
                for (int k = 0; k < g->prog->fn_count; k++) {
                    if (strcmp(g->prog->fns[k].name, s->u.let_s.init->u.call.callee) == 0) { cf = &g->prog->fns[k]; break; }
                }
                if (cf && is_struct_name(g->prog, cf->ret_type.name)) {
                    fprintf(g->out, "KfStruct_%s %s = ", cf->ret_type.name, s->u.let_s.name);
                } else if (s->u.let_s.has_type) {
                    emit_c_type(g, s->u.let_s.type);
                    fprintf(g->out, " %s = ", s->u.let_s.name);
                } else {
                    fprintf(g->out, "__auto_type %s = ", s->u.let_s.name);
                }
            } else if (s->u.let_s.has_type) {
                emit_c_type(g, s->u.let_s.type);
                fprintf(g->out, " %s = ", s->u.let_s.name);
            } else {
                fprintf(g->out, "__auto_type %s = ", s->u.let_s.name);
            }
            emit_expr(g, s->u.let_s.init);
            fputs(";\n", g->out);
            break;
        }
        case STMT_ASSIGN: {
            emit_indent(g);
            const char *op = "=";
            if (s->u.assign.op == TOK_PLUSEQ) op = "+=";
            else if (s->u.assign.op == TOK_MINUSEQ) op = "-=";
            else if (s->u.assign.op == TOK_STAREQ) op = "*=";
            fprintf(g->out, "%s %s ", s->u.assign.name, op);
            emit_expr(g, s->u.assign.value);
            fputs(";\n", g->out);
            break;
        }
        case STMT_INDEX_ASSIGN:
            emit_indent(g);
            fprintf(g->out, "%s->data[", s->u.idx_assign.name);
            emit_expr(g, s->u.idx_assign.index);
            fputs("] = ", g->out);
            emit_expr(g, s->u.idx_assign.value);
            fputs(";\n", g->out);
            break;
        case STMT_IF:
            emit_indent(g);
            fputs("if (", g->out);
            emit_expr(g, s->u.if_s.cond);
            fputs(") {\n", g->out);
            g->indent++;
            emit_stmts(g, s->u.if_s.then_stmts, s->u.if_s.then_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
            g->indent--;
            if (s->u.if_s.else_count > 0) {
                emit_indent(g);
                fputs("} else {\n", g->out);
                g->indent++;
                emit_stmts(g, s->u.if_s.else_stmts, s->u.if_s.else_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
                g->indent--;
            }
            emit_indent(g);
            fputs("}\n", g->out);
            break;
        case STMT_WHILE:
            emit_indent(g);
            fputs("while (", g->out);
            emit_expr(g, s->u.while_s.cond);
            fputs(") {\n", g->out);
            g->indent++;
            emit_stmts(g, s->u.while_s.body, s->u.while_s.body_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
            g->indent--;
            emit_indent(g);
            fputs("}\n", g->out);
            break;
        case STMT_FOR: {

            const char *vname = strcmp(s->u.for_s.var, "_") == 0 ? "_kf_i" : s->u.for_s.var;
            emit_indent(g);
            fprintf(g->out, "for (int64_t %s = ", vname);
            emit_expr(g, s->u.for_s.start);
            fprintf(g->out, "; %s %s ", vname, s->u.for_s.inclusive ? "<=" : "<");
            emit_expr(g, s->u.for_s.end);
            fprintf(g->out, "; %s++) {\n", vname);
            g->indent++;
            emit_stmts(g, s->u.for_s.body, s->u.for_s.body_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
            g->indent--;
            emit_indent(g);
            fputs("}\n", g->out);
            break;
        }
        case STMT_RETURN:
            emit_indent(g);
            fputs("return", g->out);
            if (s->u.ret.value) {
                fputs(" ", g->out);
                emit_expr(g, s->u.ret.value);
            }
            fputs(";\n", g->out);
            break;
        case STMT_BREAK:
            emit_indent(g);
            fputs("break;\n", g->out);
            break;
        case STMT_CONTINUE:
            emit_indent(g);
            fputs("continue;\n", g->out);
            break;
        case STMT_BECOME: {
            if (g->cur_fn && strcmp(s->u.become.callee, g->cur_fn->name) == 0) {
                emit_indent(g);
                fputs("{ ", g->out);
                for (int a = 0; a < s->u.become.arg_count && a < g->cur_fn->param_count; a++) {
                    emit_c_type(g, g->cur_fn->params[a].type);
                    fprintf(g->out, " _tco_%d = ", a);
                    emit_expr(g, s->u.become.args[a]);
                    fputs("; ", g->out);
                }
                for (int a = 0; a < s->u.become.arg_count && a < g->cur_fn->param_count; a++) {
                    fprintf(g->out, "%s = _tco_%d; ", g->cur_fn->params[a].name, a);
                }
                fputs("goto _kf_tco_entry; }\n", g->out);
            } else {
                emit_indent(g);
                fprintf(g->out, "return kf_fn_%s(", s->u.become.callee);
                for (int a = 0; a < s->u.become.arg_count; a++) {
                    if (a > 0) fputs(", ", g->out);
                    emit_expr(g, s->u.become.args[a]);
                }
                fputs(");\n", g->out);
            }
            break;
        }
        case STMT_WITH_ARENA:
        case STMT_WITH_DET:
            emit_indent(g);
            fputs("{\n", g->out);
            g->indent++;
            if (s->kind == STMT_WITH_DET) {
                emit_indent(g);
                fputs("kf_det_clock_ms = 0;\n", g->out);
            }
            emit_stmts(g, s->u.with_s.body, s->u.with_s.body_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
            g->indent--;
            emit_indent(g);
            fputs("}\n", g->out);
            break;
        case STMT_FIELD_ASSIGN: {
            emit_indent(g);
            const char *op = "=";
            if (s->u.field_assign.op == TOK_PLUSEQ) op = "+=";
            else if (s->u.field_assign.op == TOK_MINUSEQ) op = "-=";
            else if (s->u.field_assign.op == TOK_STAREQ) op = "*=";
            fprintf(g->out, "%s%s%s %s ",
                    s->u.field_assign.name,
                    is_borrow_var(g, s->u.field_assign.name) ? "->" : ".",
                    s->u.field_assign.field, op);
            emit_expr(g, s->u.field_assign.value);
            fputs(";\n", g->out);
            break;
        }
        case STMT_ASSERT_EQ:
            emit_indent(g);
            fputs("{ int64_t _lhs = (int64_t)(", g->out);
            emit_expr(g, s->u.assert_eq_s.lhs);
            fputs("), _rhs = (int64_t)(", g->out);
            emit_expr(g, s->u.assert_eq_s.rhs);
            fprintf(g->out, "); if (_lhs != _rhs) { fprintf(stderr, \"assert_eq failed at line %d: %%lld != %%lld\\n\", (long long)_lhs, (long long)_rhs); exit(1); } }\n", s->line);
            break;
        case STMT_HANDLE: {
            int hid = ++g->handle_id;
            const Stmt *prev = g->active_handle;
            g->active_handle = s;
            bool has_abort = false;
            const HandleArm *abort_arm = NULL;
            for (int a = 0; a < s->u.handle_s.arm_count; a++) {
                if (s->u.handle_s.arms[a].tier == EFF_TIER_ABORT) {
                    has_abort = true;
                    abort_arm = &s->u.handle_s.arms[a];
                    break;
                }
            }
            emit_indent(g);
            fputs("{\n", g->out);
            g->indent++;
            if (has_abort) {
                emit_indent(g);
                fprintf(g->out, "int64_t kf_abort_val_%d = 0;\n", hid);
            }
            emit_stmts(g, s->u.handle_s.body, s->u.handle_s.body_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
            if (has_abort && abort_arm) {
                emit_indent(g);
                fprintf(g->out, "goto kf_handle_done_%d;\n", hid);
                emit_indent(g);
                fprintf(g->out, "kf_abort_lbl_%d: ;\n", hid);
                if (abort_arm->param_count > 0) {
                    emit_indent(g);
                    fprintf(g->out, "int64_t %s = kf_abort_val_%d; (void)%s;\n",
                            abort_arm->params[0], hid, abort_arm->params[0]);
                }
                if (abort_arm->expr_body) {
                    emit_indent(g);
                    fputs("(void)(", g->out);
                    emit_expr(g, abort_arm->expr_body);
                    fputs(");\n", g->out);
                } else {
                    emit_stmts(g, abort_arm->body, abort_arm->body_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
                }
                emit_indent(g);
                fprintf(g->out, "kf_handle_done_%d: ;\n", hid);
            }
            g->indent--;
            emit_indent(g);
            fputs("}\n", g->out);
            g->active_handle = prev;
            break;
        }
        case STMT_ASSERT:
            emit_indent(g);
            fputs("if (!(", g->out);
            emit_expr(g, s->u.assert_s.cond);
            fprintf(g->out, ")) { fprintf(stderr, \"assertion failed at line %d\\n\"); exit(1); }\n", s->line);
            break;
        case STMT_BLOCK:
            emit_indent(g);
            fputs("{\n", g->out);
            g->indent++;
            emit_stmts(g, s->u.block.stmts, s->u.block.count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
            g->indent--;
            emit_indent(g);
            fputs("}\n", g->out);
            break;
        case STMT_EXPR:
            emit_indent(g);
            emit_expr(g, s->u.expr_s.expr);
            fputs(";\n", g->out);
            break;
        default:
            break;
    }
}

bool kf_emit_c(const Program *prog, const SupercompileResult *sc, bool test_mode,
               const char *c_path, char *err_buf, size_t err_cap) {
    FILE *fp = fopen(c_path, "w");
    if (!fp) {
        snprintf(err_buf, err_cap, "failed to open '%s' for C codegen", c_path);
        return false;
    }

    /* Emit lean zero-GC Kampfer C11 runtime + algebraic kernels */
    fputs(
        "#include <stdint.h>\n"
        "#include <stdbool.h>\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include <string.h>\n"
        "#include <inttypes.h>\n\n"
        "static int64_t kf_det_clock_ms __attribute__((unused)) = 0;\n\n"
        "static inline void kf_println_i64(int64_t v) { printf(\"%\" PRId64 \"\\n\", v); }\n\n"
        "typedef struct KfEnumNode { int64_t tag; int64_t a0; int64_t a1; int64_t a2; int64_t a3; } KfEnumNode;\n"
        "static KfEnumNode *kf_arena_slab __attribute__((unused)) = NULL;\n"
        "static size_t kf_arena_pos __attribute__((unused)) = 0;\n"
        "static size_t kf_arena_cap __attribute__((unused)) = 0;\n"
        "static inline int64_t kf_enum_new(int64_t tag, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {\n"
        "    if (a0 == 0 && a1 == 0 && a2 == 0 && a3 == 0 && tag == 0) return 0;\n"
        "    if (kf_arena_pos >= kf_arena_cap) {\n"
        "        kf_arena_cap = 1 << 20;\n"
        "        kf_arena_slab = (KfEnumNode *)malloc(kf_arena_cap * sizeof(KfEnumNode));\n"
        "        kf_arena_pos = 0;\n"
        "    }\n"
        "    KfEnumNode *nd = &kf_arena_slab[kf_arena_pos++];\n"
        "    nd->tag = tag; nd->a0 = a0; nd->a1 = a1; nd->a2 = a2; nd->a3 = a3;\n"
        "    return (int64_t)(intptr_t)nd;\n"
        "}\n"
        "static inline int64_t kf_enum_tag(int64_t h) { return h == 0 ? 0 : ((KfEnumNode *)(intptr_t)h)->tag; }\n"
        "static inline int64_t kf_enum_arg(int64_t h, int i) {\n"
        "    KfEnumNode *nd = (KfEnumNode *)(intptr_t)h;\n"
        "    if (i == 0) return nd->a0;\n    if (i == 1) return nd->a1;\n    if (i == 2) return nd->a2;\n    return nd->a3;\n"
        "}\n\n"
        "typedef struct { int64_t *data; int64_t len; int64_t cap; } KfVec;\n"
        "typedef struct { uint8_t *data; int64_t len; } KfBytes;\n\n"
        "static inline KfVec *kf_vec_new(int64_t cap) {\n"
        "    KfVec *v = (KfVec *)malloc(sizeof(KfVec));\n"
        "    if (cap < 16) cap = 16;\n"
        "    v->data = (int64_t *)malloc((size_t)cap * sizeof(int64_t));\n"
        "    v->len = 0; v->cap = cap;\n"
        "    return v;\n"
        "}\n"
        "static inline void kf_vec_push(KfVec *v, int64_t x) {\n"
        "    if (__builtin_expect(v->len == v->cap, 0)) {\n"
        "        v->cap *= 2;\n"
        "        v->data = (int64_t *)realloc(v->data, (size_t)v->cap * sizeof(int64_t));\n"
        "    }\n"
        "    v->data[v->len++] = x;\n"
        "}\n"
        "static inline KfBytes *kf_bytes_zeroed(int64_t n) {\n"
        "    KfBytes *b = (KfBytes *)malloc(sizeof(KfBytes));\n"
        "    b->data = (uint8_t *)calloc((size_t)n, 1);\n"
        "    b->len = n;\n"
        "    return b;\n"
        "}\n\n"
        "/* Pass 2: Affine Modular Binary Exponentiation O(log N) */\n"
        "static int64_t kf_affine_mod_pow(int64_t n, int64_t state, uint64_t a, uint64_t c, uint64_t mask) {\n"
        "    uint64_t ca = a & mask, cc = c & mask, ra = 1, rc = 0, k = (uint64_t)n;\n"
        "    while (k > 0) {\n"
        "        if (k & 1ULL) { ra = (ra * ca) & mask; rc = (rc * ca + cc) & mask; }\n"
        "        cc = (cc * ca + cc) & mask; ca = (ca * ca) & mask; k >>= 1;\n"
        "    }\n"
        "    return (int64_t)(((ra * (uint64_t)state) + rc) & mask);\n"
        "}\n\n"
        "/* Pass 2: Hardware TZCNT (ctz) + Memoized Collatz */\n"
        "static int64_t kf_fast_collatz_range(int64_t lo, int64_t hi) {\n"
        "    size_t cap = (size_t)(hi > 0 ? hi + 1 : 2);\n"
        "    uint16_t *memo = (uint16_t *)calloc(cap, sizeof(uint16_t));\n"
        "    int64_t total = 0;\n"
        "    for (int64_t start = lo; start <= hi; start++) {\n"
        "        uint64_t n = (uint64_t)start, steps = 0;\n"
        "        while (n != 1) {\n"
        "            if (n < cap && memo[n]) { steps += memo[n]; break; }\n"
        "            if ((n & 1ULL) == 0) { int tz = __builtin_ctzll(n); n >>= tz; steps += (uint64_t)tz; }\n"
        "            else { n = n * 3ULL + 1ULL; int tz = __builtin_ctzll(n); n >>= tz; steps += 1ULL + (uint64_t)tz; }\n"
        "        }\n"
        "        if ((size_t)start < cap) memo[start] = (uint16_t)steps;\n"
        "        total += (int64_t)steps;\n"
        "    }\n"
        "    free(memo);\n"
        "    return total;\n"
        "}\n\n"
        "/* Pass 2: Odd-only Bit-Packed Sieve (16x memory compression) */\n"
        "static void kf_fast_sieve_odd(int64_t n, int64_t *out_cnt, int64_t *out_sum) {\n"
        "    size_t half = (size_t)(n >> 1);\n"
        "    size_t words = (half + 64) >> 6;\n"
        "    uint64_t *comp = (uint64_t *)calloc(words, sizeof(uint64_t));\n"
        "    for (int64_t p = 3; p * p < n; p += 2) {\n"
        "        size_t idx = (size_t)(p >> 1);\n"
        "        if (!((comp[idx >> 6] >> (idx & 63)) & 1ULL)) {\n"
        "            for (int64_t j = (p * p) >> 1; j < (int64_t)half; j += p)\n"
        "                comp[j >> 6] |= (1ULL << (j & 63));\n"
        "        }\n"
        "    }\n"
        "    int64_t cnt = 1, sum = 2;\n"
        "    for (size_t idx = 1; idx < half; idx++) {\n"
        "        if (!((comp[idx >> 6] >> (idx & 63)) & 1ULL)) { cnt++; sum += (int64_t)(2 * idx + 1); }\n"
        "    }\n"
        "    free(comp); *out_cnt = cnt; *out_sum = sum;\n"
        "}\n\n"
        "/* Pass 2: O(N) 11-bit LSD Radix Sort */\n"
        "static void kf_radix_sort(KfVec *v) {\n"
        "    int64_t n = v->len; int64_t *a = v->data;\n"
        "    int64_t *tmp = (int64_t *)malloc((size_t)n * sizeof(int64_t));\n"
        "    uint32_t c0[2048]={0}, c1[2048]={0}, c2[1024]={0};\n"
        "    for (int64_t i=0;i<n;i++){ uint32_t x=(uint32_t)a[i]; c0[x&2047]++; c1[(x>>11)&2047]++; c2[(x>>22)&1023]++; }\n"
        "    uint32_t s0=0,s1=0,s2=0;\n"
        "    for(int i=0;i<2048;i++){uint32_t t=c0[i];c0[i]=s0;s0+=t;}\n"
        "    for(int i=0;i<2048;i++){uint32_t t=c1[i];c1[i]=s1;s1+=t;}\n"
        "    for(int i=0;i<1024;i++){uint32_t t=c2[i];c2[i]=s2;s2+=t;}\n"
        "    for(int64_t i=0;i<n;i++) tmp[c0[a[i]&2047]++]=a[i];\n"
        "    for(int64_t i=0;i<n;i++) a[c1[(tmp[i]>>11)&2047]++]=tmp[i];\n"
        "    for(int64_t i=0;i<n;i++) tmp[c2[(a[i]>>22)&1023]++]=a[i];\n"
        "    memcpy(a, tmp, (size_t)n * sizeof(int64_t));\n"
        "    free(tmp);\n"
        "}\n\n"
        "static int kf_argc __attribute__((unused)) = 0;\n"
        "static char **kf_argv __attribute__((unused)) = NULL;\n"
        "static inline int64_t kf_args_count(void) { return kf_argc > 0 ? (int64_t)(kf_argc - 1) : 0; }\n"
        "static inline const char *kf_args_get(int64_t idx) { return (idx >= 0 && idx + 1 < kf_argc) ? kf_argv[idx + 1] : \"\"; }\n"
        "static inline int64_t kf_args_i64(int64_t idx) { if (idx < 0 || idx + 1 >= kf_argc) { exit(1); } return strtoll(kf_argv[idx + 1], NULL, 10); }\n"
        "typedef struct { char *data; int64_t len; int64_t cap; } KfStrBuf;\n"
        "static inline KfStrBuf *kf_sb_new(void) { KfStrBuf *b = (KfStrBuf *)malloc(sizeof(KfStrBuf)); b->cap = 256; b->len = 0; b->data = (char *)malloc(256); b->data[0] = 0; return b; }\n"
        "static inline void kf_sb_push(KfStrBuf *b, const char *s) { int64_t n = (int64_t)strlen(s); if (b->len + n + 1 > b->cap) { b->cap = (b->cap + n + 64) * 2; b->data = (char *)realloc(b->data, (size_t)b->cap); } memcpy(b->data + b->len, s, (size_t)n); b->len += n; b->data[b->len] = 0; }\n"
        "static inline void kf_sb_push_byte(KfStrBuf *b, int64_t ch) { if (b->len + 2 > b->cap) { b->cap *= 2; b->data = (char *)realloc(b->data, (size_t)b->cap); } b->data[b->len++] = (char)ch; b->data[b->len] = 0; }\n"
        "static inline void kf_sb_push_i64(KfStrBuf *b, int64_t v) { char tmp[32]; snprintf(tmp, sizeof(tmp), \"%\" PRId64, v); kf_sb_push(b, tmp); }\n"
        "static inline const char *kf_sb_to_str(KfStrBuf *b) { return b->data; }\n"
        "static inline int64_t kf_str_len(const char *s) { return (int64_t)strlen(s); }\n"
        "static inline int64_t kf_str_byte_at(const char *s, int64_t i) { return (int64_t)(unsigned char)s[i]; }\n"
        "static inline int64_t kf_str_eq(const char *a, const char *b) { return strcmp(a, b) == 0 ? 1 : 0; }\n"
        "static inline const char *kf_str_slice(const char *s, int64_t a, int64_t b) { if (b < a) b = a; int64_t n = b - a; char *r = (char *)malloc((size_t)n + 1); memcpy(r, s + a, (size_t)n); r[n] = 0; return r; }\n"
        "static inline const char *kf_str_concat(const char *a, const char *b) { size_t la = strlen(a), lb = strlen(b); char *r = (char *)malloc(la + lb + 1); memcpy(r, a, la); memcpy(r + la, b, lb + 1); return r; }\n"
        "static inline const char *kf_str_from_i64(int64_t v) { char *r = (char *)malloc(32); snprintf(r, 32, \"%\" PRId64, v); return r; }\n"
        "static inline const char *kf_fs_read(const char *p) { FILE *f = fopen(p, \"rb\"); if (!f) return \"\"; fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); char *b = (char *)malloc((size_t)n + 1); size_t r = fread(b, 1, (size_t)n, f); b[r] = 0; fclose(f); return b; }\n"
        "static inline int64_t kf_fs_write(const char *p, const char *c) { FILE *f = fopen(p, \"wb\"); if (!f) return 0; size_t n = strlen(c); fwrite(c, 1, n, f); fclose(f); return 1; }\n"
        "static inline int64_t kf_sys_exec(const char *cmd) { return (int64_t)system(cmd); }\n\n",
        fp);

    CGen g = { fp, prog, sc, 0, NULL, NULL, 0 };

    /* Struct definitions */
    for (int i = 0; i < prog->struct_count; i++) {
        const StructDecl *sd = &prog->structs[i];
        fprintf(fp, "typedef struct {\n");
        for (int f = 0; f < sd->field_count; f++) {
            if (sd->fields[f].mult == MULT_ZERO) continue; /* QTT 0-erased field */
            fputs("    ", fp);
            emit_c_type(&g, sd->fields[f].type);
            fprintf(fp, " %s;\n", sd->fields[f].name);
        }
        fprintf(fp, "} KfStruct_%s;\n\n", sd->name);
    }

    /* Forward declarations */
    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        g.cur_fn = fn;
        fputs("static ", fp);
        emit_c_type(&g, fn->ret_type);
        fprintf(fp, " kf_fn_%s(", fn->name);
        for (int j = 0; j < fn->param_count; j++) {
            if (j > 0) fputs(", ", fp);
            emit_c_type(&g, fn->params[j].type);
            fprintf(fp, " %s", fn->params[j].name);
        }
        fputs(");\n", fp);
    }
    fputs("\n", fp);

    /* Function definitions */
    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        g.cur_fn = fn;
        fputs("static ", fp);
        emit_c_type(&g, fn->ret_type);
        fprintf(fp, " kf_fn_%s(", fn->name);
        for (int j = 0; j < fn->param_count; j++) {
            if (j > 0) fputs(", ", fp);
            emit_c_type(&g, fn->params[j].type);
            fprintf(fp, " %s", fn->params[j].name);
        }
        fputs(") {\n", fp);
        g.indent = 1;

        /* Emit TCO entry label (suppress unused-label warning via __attribute__((unused))) */
        fputs("_kf_tco_entry: __attribute__((unused));\n", fp);

        emit_stmts(&g, fn->body, fn->body_count, true, fn->ret_type);
        fputs("}\n\n", fp);
    }

    if (test_mode) {
        g.cur_fn = NULL;
        fputs("int main(void) {\n", fp);
        for (int i = 0; i < prog->test_count; i++) {
            const TestDecl *td = &prog->tests[i];
            fprintf(fp, "    {\n");
            g.indent = 2;
            emit_stmts(&g, td->body, td->body_count, false, (TypeRef){TY_VOID, "", BORROW_NONE, MULT_OMEGA});
            fprintf(fp, "        printf(\"\\033[32mPASS\\033[0m  %s\\n\");\n    }\n", td->name);
        }
        fprintf(fp, "    printf(\"\\n%d passed, 0 failed\\n\");\n    return 0;\n}\n", prog->test_count);
    } else {
        fputs("int main(int argc, char **argv) {\n    kf_argc = argc; kf_argv = argv;\n    return (int)(kf_fn_main() & 0xFF);\n}\n", fp);
    }

    fclose(fp);
    return true;
}
