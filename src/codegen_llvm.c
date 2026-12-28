#define _POSIX_C_SOURCE 200809L
#include "kampfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Kampfer 0.3.0 Native LLVM IR Backend (src/codegen_llvm.c)
 * Emits clean, self-contained LLVM 14 IR (.ll) targeting x86_64-pc-linux-gnu.
 * Compiles directly via: clang -x ir -O3 -march=native file.ll -o out
 * Zero external C runtime files required (links directly against libc).
 * ========================================================================= */

typedef struct {
    char name[64];
    char ir_ptr[80];
    TypeKind kind;
} LVar;

typedef struct {
    FILE *out;
    const Program *prog;
    const FnDecl *cur_fn;
    int tmp_id;
    int lbl_id;
    LVar vars[128];
    int var_count;
    int brk_lbl[32];
    int cont_lbl[32];
    int loop_depth;
    /* String literal pool */
    char **str_lits;
    int str_count;
} LGen;

static int lg_intern_str(LGen *g, const char *s) {
    for (int i = 0; i < g->str_count; i++) {
        if (strcmp(g->str_lits[i], s) == 0) return i;
    }
    g->str_lits = (char **)realloc(g->str_lits, (size_t)(g->str_count + 1) * sizeof(char *));
    g->str_lits[g->str_count] = strdup(s);
    return g->str_count++;
}

static LVar *lg_find_var(LGen *g, const char *name) {
    for (int i = g->var_count - 1; i >= 0; i--) {
        if (strcmp(g->vars[i].name, name) == 0) return &g->vars[i];
    }
    return NULL;
}

static int lg_next_tmp(LGen *g) { return ++g->tmp_id; }
static int lg_next_lbl(LGen *g) { return ++g->lbl_id; }

static void lg_collect_strs_expr(LGen *g, const Expr *e);
static void lg_collect_strs_stmts(LGen *g, Stmt **stmts, int count);

static void lg_collect_strs_expr(LGen *g, const Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_STR: lg_intern_str(g, e->u.str_val); break;
        case EXPR_UNARY: lg_collect_strs_expr(g, e->u.unary.operand); break;
        case EXPR_BINARY: lg_collect_strs_expr(g, e->u.binary.left); lg_collect_strs_expr(g, e->u.binary.right); break;
        case EXPR_CALL:
            for (int i = 0; i < e->u.call.arg_count; i++) lg_collect_strs_expr(g, e->u.call.args[i]);
            break;
        case EXPR_METHOD:
            lg_collect_strs_expr(g, e->u.method.receiver);
            for (int i = 0; i < e->u.method.arg_count; i++) lg_collect_strs_expr(g, e->u.method.args[i]);
            break;
        case EXPR_INDEX:
            lg_collect_strs_expr(g, e->u.index.target);
            lg_collect_strs_expr(g, e->u.index.index);
            break;
        case EXPR_FIELD: lg_collect_strs_expr(g, e->u.field.target); break;
        case EXPR_STRUCT_LIT:
            for (int i = 0; i < e->u.struct_lit.field_count; i++) lg_collect_strs_expr(g, e->u.struct_lit.fields[i].value);
            break;
        default: break;
    }
}

static void lg_collect_strs_stmts(LGen *g, Stmt **stmts, int count) {
    for (int i = 0; i < count; i++) {
        const Stmt *s = stmts[i];
        switch (s->kind) {
            case STMT_LET: lg_collect_strs_expr(g, s->u.let_s.init); break;
            case STMT_ASSIGN: lg_collect_strs_expr(g, s->u.assign.value); break;
            case STMT_INDEX_ASSIGN: lg_collect_strs_expr(g, s->u.idx_assign.index); lg_collect_strs_expr(g, s->u.idx_assign.value); break;
            case STMT_FIELD_ASSIGN: lg_collect_strs_expr(g, s->u.field_assign.value); break;
            case STMT_IF:
                lg_collect_strs_expr(g, s->u.if_s.cond);
                lg_collect_strs_stmts(g, s->u.if_s.then_stmts, s->u.if_s.then_count);
                lg_collect_strs_stmts(g, s->u.if_s.else_stmts, s->u.if_s.else_count);
                break;
            case STMT_WHILE:
                lg_collect_strs_expr(g, s->u.while_s.cond);
                lg_collect_strs_stmts(g, s->u.while_s.body, s->u.while_s.body_count);
                break;
            case STMT_FOR:
                lg_collect_strs_expr(g, s->u.for_s.start);
                lg_collect_strs_expr(g, s->u.for_s.end);
                lg_collect_strs_stmts(g, s->u.for_s.body, s->u.for_s.body_count);
                break;
            case STMT_RETURN: lg_collect_strs_expr(g, s->u.ret.value); break;
            case STMT_BECOME:
                for (int a = 0; a < s->u.become.arg_count; a++) lg_collect_strs_expr(g, s->u.become.args[a]);
                break;
            case STMT_EXPR: lg_collect_strs_expr(g, s->u.expr_s.expr); break;
            case STMT_WITH_ARENA:
            case STMT_WITH_DET:
                lg_collect_strs_stmts(g, s->u.with_s.body, s->u.with_s.body_count);
                break;
            case STMT_BLOCK:
                lg_collect_strs_stmts(g, s->u.block.stmts, s->u.block.count);
                break;
            default: break;
        }
    }
}

/* Uniform 64-bit value representation in LLVM IR: i64 for ints/bools/pointers (via ptrtoint/inttoptr)
 * This keeps SSA emission rock-solid, self-hostable, and zero-overhead on x86_64! */
static int lg_emit_expr(LGen *g, const Expr *e);
static void lg_emit_stmts(LGen *g, Stmt **stmts, int count, bool tail_ret);

static void emit_llvm_escaped_str(FILE *fp, const char *s, size_t *out_len) {
    size_t n = 0;
    fputc('"', fp);
    for (const char *p = s; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch == '\\' && p[1] == 'n') { fputs("\\0A", fp); p++; n++; }
        else if (ch == '\\' && p[1] == 't') { fputs("\\09", fp); p++; n++; }
        else if (ch == '\\' && p[1] == 'r') { fputs("\\0D", fp); p++; n++; }
        else if (ch == '\\' && p[1] == '"') { fputs("\\22", fp); p++; n++; }
        else if (ch == '\\' && p[1] == '\\') { fputs("\\5C", fp); p++; n++; }
        else if (ch < 32 || ch >= 127 || ch == '"' || ch == '\\') {
            fprintf(fp, "\\%02X", ch); n++;
        } else {
            fputc(ch, fp); n++;
        }
    }
    fputs("\\00\"", fp);
    *out_len = n + 1;
}

static size_t llvm_str_byte_len(const char *s) {
    size_t n = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '\\' && (p[1] == 'n' || p[1] == 't' || p[1] == 'r' || p[1] == '"' || p[1] == '\\')) {
            p++; n++;
        } else {
            n++;
        }
    }
    return n + 1;
}

static int lg_emit_expr(LGen *g, const Expr *e) {
    if (!e) {
        int t = lg_next_tmp(g);
        fprintf(g->out, "  %%t%d = add i64 0, 0\n", t);
        return t;
    }
    switch (e->kind) {
        case EXPR_INT: {
            int t = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = add i64 0, %lld\n", t, (long long)e->u.int_val);
            return t;
        }
        case EXPR_BOOL: {
            int t = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = add i64 0, %d\n", t, e->u.bool_val ? 1 : 0);
            return t;
        }
        case EXPR_STR: {
            int sid = lg_intern_str(g, e->u.str_val);
            size_t slen = llvm_str_byte_len(e->u.str_val);
            int p = lg_next_tmp(g);
            int t = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = getelementptr inbounds [%zu x i8], [%zu x i8]* @.str.%d, i64 0, i64 0\n",
                    p, slen, slen, sid);
            fprintf(g->out, "  %%t%d = ptrtoint i8* %%t%d to i64\n", t, p);
            return t;
        }
        case EXPR_IDENT: {
            LVar *v = lg_find_var(g, e->u.ident);
            int t = lg_next_tmp(g);
            if (v) fprintf(g->out, "  %%t%d = load i64, i64* %s\n", t, v->ir_ptr);
            else fprintf(g->out, "  %%t%d = add i64 0, 0\n", t);
            return t;
        }
        case EXPR_UNARY: {
            int x = lg_emit_expr(g, e->u.unary.operand);
            int t = lg_next_tmp(g);
            if (e->u.unary.op == TOK_MINUS) {
                fprintf(g->out, "  %%t%d = sub i64 0, %%t%d\n", t, x);
            } else if (e->u.unary.op == TOK_BANG) {
                int c = lg_next_tmp(g);
                fprintf(g->out, "  %%t%d = icmp eq i64 %%t%d, 0\n", c, x);
                fprintf(g->out, "  %%t%d = zext i1 %%t%d to i64\n", t, c);
            } else {
                fprintf(g->out, "  %%t%d = add i64 %%t%d, 0\n", t, x);
            }
            return t;
        }
        case EXPR_BINARY: {
            TokenKind op = e->u.binary.op;
            if (op == TOK_AMPAMP || op == TOK_PIPEPIPE) {
                int lv = lg_emit_expr(g, e->u.binary.left);
                int lc = lg_next_tmp(g);
                int slot = lg_next_tmp(g);
                int l_rhs = lg_next_lbl(g);
                int l_done = lg_next_lbl(g);
                fprintf(g->out, "  %%t%d = alloca i64\n", slot);
                fprintf(g->out, "  %%t%d = icmp ne i64 %%t%d, 0\n", lc, lv);
                if (op == TOK_AMPAMP) {
                    fprintf(g->out, "  store i64 0, i64* %%t%d\n", slot);
                    fprintf(g->out, "  br i1 %%t%d, label %%L%d, label %%L%d\n", lc, l_rhs, l_done);
                } else {
                    fprintf(g->out, "  store i64 1, i64* %%t%d\n", slot);
                    fprintf(g->out, "  br i1 %%t%d, label %%L%d, label %%L%d\n", lc, l_done, l_rhs);
                }
                fprintf(g->out, "L%d:\n", l_rhs);
                int rv = lg_emit_expr(g, e->u.binary.right);
                int rc = lg_next_tmp(g);
                int rz = lg_next_tmp(g);
                fprintf(g->out, "  %%t%d = icmp ne i64 %%t%d, 0\n", rc, rv);
                fprintf(g->out, "  %%t%d = zext i1 %%t%d to i64\n", rz, rc);
                fprintf(g->out, "  store i64 %%t%d, i64* %%t%d\n", rz, slot);
                fprintf(g->out, "  br label %%L%d\n", l_done);
                fprintf(g->out, "L%d:\n", l_done);
                int res = lg_next_tmp(g);
                fprintf(g->out, "  %%t%d = load i64, i64* %%t%d\n", res, slot);
                return res;
            }
            int l = lg_emit_expr(g, e->u.binary.left);
            int r = lg_emit_expr(g, e->u.binary.right);
            int t = lg_next_tmp(g);
            switch (op) {
                case TOK_PLUS:    fprintf(g->out, "  %%t%d = add i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_MINUS:   fprintf(g->out, "  %%t%d = sub i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_STAR:    fprintf(g->out, "  %%t%d = mul i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_SLASH:   fprintf(g->out, "  %%t%d = sdiv i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_PERCENT: fprintf(g->out, "  %%t%d = srem i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_AMP:     fprintf(g->out, "  %%t%d = and i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_PIPE:    fprintf(g->out, "  %%t%d = or i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_CARET:   fprintf(g->out, "  %%t%d = xor i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_SHL:     fprintf(g->out, "  %%t%d = shl i64 %%t%d, %%t%d\n", t, l, r); break;
                case TOK_SHR:     fprintf(g->out, "  %%t%d = ashr i64 %%t%d, %%t%d\n", t, l, r); break;
                default: {
                    const char *pred = "eq";
                    if (op == TOK_BANGEQ) pred = "ne";
                    else if (op == TOK_LT) pred = "slt";
                    else if (op == TOK_LTEQ) pred = "sle";
                    else if (op == TOK_GT) pred = "sgt";
                    else if (op == TOK_GTEQ) pred = "sge";
                    int c = lg_next_tmp(g);
                    fprintf(g->out, "  %%t%d = icmp %s i64 %%t%d, %%t%d\n", c, pred, l, r);
                    fprintf(g->out, "  %%t%d = zext i1 %%t%d to i64\n", t, c);
                    break;
                }
            }
            return t;
        }
        case EXPR_INDEX: {
            int tv = lg_emit_expr(g, e->u.index.target);
            int iv = lg_emit_expr(g, e->u.index.index);
            bool is_bytes = false;
            if (e->u.index.target->kind == EXPR_IDENT) {
                LVar *lv = lg_find_var(g, e->u.index.target->u.ident);
                if (lv && lv->kind == TY_BYTES) is_bytes = true;
            }
            int res = lg_next_tmp(g);
            if (is_bytes) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_bytes_get(i64 %%t%d, i64 %%t%d)\n", res, tv, iv);
            } else {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_vec_get(i64 %%t%d, i64 %%t%d)\n", res, tv, iv);
            }
            return res;
        }
        case EXPR_CALL: {
            const char *c = e->u.call.callee;
            int args[32];
            int na = e->u.call.arg_count < 32 ? e->u.call.arg_count : 32;
            for (int i = 0; i < na; i++) args[i] = lg_emit_expr(g, e->u.call.args[i]);
            int t = lg_next_tmp(g);

            if (strcmp(c, "println") == 0 && na == 1) {
                if (e->u.call.args[0]->kind == EXPR_STR) {
                    fprintf(g->out, "  %%t%d = call i64 @kf_rt_println_str(i64 %%t%d)\n", t, args[0]);
                } else {
                    fprintf(g->out, "  %%t%d = call i64 @kf_rt_println_i64(i64 %%t%d)\n", t, args[0]);
                }
                return t;
            }
            if (strcmp(c, "println_str") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_println_str(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "Vec.new") == 0) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_vec_new(i64 16)\n", t);
                return t;
            }
            if (strcmp(c, "Vec.with_capacity") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_vec_new(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "Bytes.zeroed") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_bytes_zeroed(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "StrBuf.new") == 0) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_sb_new()\n", t);
                return t;
            }
            if (strcmp(c, "args.count") == 0) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_args_count()\n", t);
                return t;
            }
            if (strcmp(c, "args.get") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_args_get(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "args.i64") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_args_i64(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "str.len") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_str_len(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "str.byte_at") == 0 && na == 2) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_str_byte_at(i64 %%t%d, i64 %%t%d)\n", t, args[0], args[1]);
                return t;
            }
            if (strcmp(c, "str.eq") == 0 && na == 2) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_str_eq(i64 %%t%d, i64 %%t%d)\n", t, args[0], args[1]);
                return t;
            }
            if (strcmp(c, "str.slice") == 0 && na == 3) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_str_slice(i64 %%t%d, i64 %%t%d, i64 %%t%d)\n", t, args[0], args[1], args[2]);
                return t;
            }
            if (strcmp(c, "str.concat") == 0 && na == 2) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_str_concat(i64 %%t%d, i64 %%t%d)\n", t, args[0], args[1]);
                return t;
            }
            if (strcmp(c, "str.from_i64") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_str_from_i64(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "fs.read_file") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_fs_read(i64 %%t%d)\n", t, args[0]);
                return t;
            }
            if (strcmp(c, "fs.write_file") == 0 && na == 2) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_fs_write(i64 %%t%d, i64 %%t%d)\n", t, args[0], args[1]);
                return t;
            }
            if (strcmp(c, "sys.exec") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_sys_exec(i64 %%t%d)\n", t, args[0]);
                return t;
            }

            char mangled[128];
            const char *dot = strchr(c, '.');
            if (dot) snprintf(mangled, sizeof(mangled), "%.*s__%s", (int)(dot - c), c, dot + 1);
            else snprintf(mangled, sizeof(mangled), "%s", c);

            fprintf(g->out, "  %%t%d = call i64 @kf_fn_%s(", t, mangled);
            for (int i = 0; i < na; i++) {
                if (i > 0) fputs(", ", g->out);
                fprintf(g->out, "i64 %%t%d", args[i]);
            }
            fputs(")\n", g->out);
            return t;
        }
        case EXPR_METHOD: {
            int rv = lg_emit_expr(g, e->u.method.receiver);
            int args[32];
            int na = e->u.method.arg_count < 32 ? e->u.method.arg_count : 32;
            for (int i = 0; i < na; i++) args[i] = lg_emit_expr(g, e->u.method.args[i]);
            const char *m = e->u.method.method;
            int t = lg_next_tmp(g);
            if (strcmp(m, "len") == 0) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_vec_len(i64 %%t%d)\n", t, rv);
            } else if (strcmp(m, "push") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_vec_push(i64 %%t%d, i64 %%t%d)\n", t, rv, args[0]);
            } else if (strcmp(m, "push_str") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_sb_push(i64 %%t%d, i64 %%t%d)\n", t, rv, args[0]);
            } else if (strcmp(m, "push_byte") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_sb_push_byte(i64 %%t%d, i64 %%t%d)\n", t, rv, args[0]);
            } else if (strcmp(m, "push_i64") == 0 && na == 1) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_sb_push_i64(i64 %%t%d, i64 %%t%d)\n", t, rv, args[0]);
            } else if (strcmp(m, "to_str") == 0) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_sb_to_str(i64 %%t%d)\n", t, rv);
            } else {
                const FnDecl *found = NULL;
                char suffix[72];
                snprintf(suffix, sizeof(suffix), "__%s", m);
                size_t slen = strlen(suffix);
                for (int fi = 0; fi < g->prog->fn_count; fi++) {
                    size_t flen = strlen(g->prog->fns[fi].name);
                    if (flen > slen && strcmp(g->prog->fns[fi].name + flen - slen, suffix) == 0) {
                        found = &g->prog->fns[fi]; break;
                    }
                }
                if (found) {
                    fprintf(g->out, "  %%t%d = call i64 @kf_fn_%s(i64 %%t%d", t, found->name, rv);
                    for (int i = 0; i < na; i++) fprintf(g->out, ", i64 %%t%d", args[i]);
                    fputs(")\n", g->out);
                } else {
                    fprintf(g->out, "  %%t%d = add i64 0, 0\n", t);
                }
            }
            return t;
        }
        case EXPR_STRUCT_LIT: {
            /* Heap-allocate struct as i64 array of fields */
            int fc = e->u.struct_lit.field_count;
            int ptr = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = call i64 @kf_rt_struct_alloc(i64 %d)\n", ptr, fc > 0 ? fc : 1);
            for (int i = 0; i < fc; i++) {
                int fv = lg_emit_expr(g, e->u.struct_lit.fields[i].value);
                int ign = lg_next_tmp(g);
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_struct_set(i64 %%t%d, i64 %d, i64 %%t%d)\n", ign, ptr, i, fv);
            }
            return ptr;
        }
        case EXPR_FIELD: {
            int obj = lg_emit_expr(g, e->u.field.target);
            int fidx = 0;
            for (int si = 0; si < g->prog->struct_count; si++) {
                for (int fi = 0; fi < g->prog->structs[si].field_count; fi++) {
                    if (strcmp(g->prog->structs[si].fields[fi].name, e->u.field.field) == 0) {
                        fidx = fi; break;
                    }
                }
            }
            int t = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = call i64 @kf_rt_struct_get(i64 %%t%d, i64 %d)\n", t, obj, fidx);
            return t;
        }
        default: {
            int t = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = add i64 0, 0\n", t);
            return t;
        }
    }
}

static void lg_emit_stmt(LGen *g, const Stmt *s) {
    switch (s->kind) {
        case STMT_LET: {
            int val = lg_emit_expr(g, s->u.let_s.init);
            int slot = lg_next_tmp(g);
            fprintf(g->out, "  %%v%d = alloca i64\n", slot);
            fprintf(g->out, "  store i64 %%t%d, i64* %%v%d\n", val, slot);
            if (g->var_count < 128) {
                LVar *lv = &g->vars[g->var_count++];
                strcpy(lv->name, s->u.let_s.name);
                snprintf(lv->ir_ptr, sizeof(lv->ir_ptr), "%%v%d", slot);
                lv->kind = s->u.let_s.has_type ? s->u.let_s.type.kind : TY_I64;
                if (s->u.let_s.init && s->u.let_s.init->kind == EXPR_CALL &&
                    strcmp(s->u.let_s.init->u.call.callee, "Bytes.zeroed") == 0) lv->kind = TY_BYTES;
            }
            break;
        }
        case STMT_ASSIGN: {
            LVar *lv = lg_find_var(g, s->u.assign.name);
            int rhs = lg_emit_expr(g, s->u.assign.value);
            if (!lv) break;
            if (s->u.assign.op == TOK_EQ) {
                fprintf(g->out, "  store i64 %%t%d, i64* %s\n", rhs, lv->ir_ptr);
            } else {
                int cur = lg_next_tmp(g);
                int nw = lg_next_tmp(g);
                const char *op = (s->u.assign.op == TOK_PLUSEQ) ? "add" : (s->u.assign.op == TOK_MINUSEQ ? "sub" : "mul");
                fprintf(g->out, "  %%t%d = load i64, i64* %s\n", cur, lv->ir_ptr);
                fprintf(g->out, "  %%t%d = %s i64 %%t%d, %%t%d\n", nw, op, cur, rhs);
                fprintf(g->out, "  store i64 %%t%d, i64* %s\n", nw, lv->ir_ptr);
            }
            break;
        }
        case STMT_INDEX_ASSIGN: {
            LVar *lv = lg_find_var(g, s->u.idx_assign.name);
            if (!lv) break;
            int obj = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = load i64, i64* %s\n", obj, lv->ir_ptr);
            int idx = lg_emit_expr(g, s->u.idx_assign.index);
            int val = lg_emit_expr(g, s->u.idx_assign.value);
            int ign = lg_next_tmp(g);
            if (lv->kind == TY_BYTES) {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_bytes_set(i64 %%t%d, i64 %%t%d, i64 %%t%d)\n", ign, obj, idx, val);
            } else {
                fprintf(g->out, "  %%t%d = call i64 @kf_rt_vec_set(i64 %%t%d, i64 %%t%d, i64 %%t%d)\n", ign, obj, idx, val);
            }
            break;
        }
        case STMT_IF: {
            int cv = lg_emit_expr(g, s->u.if_s.cond);
            int cmp = lg_next_tmp(g);
            int l_then = lg_next_lbl(g);
            int l_else = lg_next_lbl(g);
            int l_end = lg_next_lbl(g);
            fprintf(g->out, "  %%t%d = icmp ne i64 %%t%d, 0\n", cmp, cv);
            fprintf(g->out, "  br i1 %%t%d, label %%L%d, label %%L%d\n", cmp, l_then,
                    s->u.if_s.else_count > 0 ? l_else : l_end);
            fprintf(g->out, "L%d:\n", l_then);
            int saved = g->var_count;
            lg_emit_stmts(g, s->u.if_s.then_stmts, s->u.if_s.then_count, false);
            g->var_count = saved;
            fprintf(g->out, "  br label %%L%d\n", l_end);
            if (s->u.if_s.else_count > 0) {
                fprintf(g->out, "L%d:\n", l_else);
                lg_emit_stmts(g, s->u.if_s.else_stmts, s->u.if_s.else_count, false);
                g->var_count = saved;
                fprintf(g->out, "  br label %%L%d\n", l_end);
            }
            fprintf(g->out, "L%d:\n", l_end);
            break;
        }
        case STMT_WHILE: {
            int l_cond = lg_next_lbl(g);
            int l_body = lg_next_lbl(g);
            int l_end = lg_next_lbl(g);
            fprintf(g->out, "  br label %%L%d\n", l_cond);
            fprintf(g->out, "L%d:\n", l_cond);
            int cv = lg_emit_expr(g, s->u.while_s.cond);
            int cmp = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = icmp ne i64 %%t%d, 0\n", cmp, cv);
            fprintf(g->out, "  br i1 %%t%d, label %%L%d, label %%L%d\n", cmp, l_body, l_end);
            fprintf(g->out, "L%d:\n", l_body);
            g->brk_lbl[g->loop_depth] = l_end;
            g->cont_lbl[g->loop_depth] = l_cond;
            g->loop_depth++;
            int saved = g->var_count;
            lg_emit_stmts(g, s->u.while_s.body, s->u.while_s.body_count, false);
            g->var_count = saved;
            g->loop_depth--;
            fprintf(g->out, "  br label %%L%d\n", l_cond);
            fprintf(g->out, "L%d:\n", l_end);
            break;
        }
        case STMT_FOR: {
            int sv = lg_emit_expr(g, s->u.for_s.start);
            int ev = lg_emit_expr(g, s->u.for_s.end);
            int slot = lg_next_tmp(g);
            fprintf(g->out, "  %%v%d = alloca i64\n", slot);
            fprintf(g->out, "  store i64 %%t%d, i64* %%v%d\n", sv, slot);
            int saved = g->var_count;
            if (g->var_count < 128) {
                LVar *lv = &g->vars[g->var_count++];
                strcpy(lv->name, s->u.for_s.var);
                snprintf(lv->ir_ptr, sizeof(lv->ir_ptr), "%%v%d", slot);
                lv->kind = TY_I64;
            }
            int l_cond = lg_next_lbl(g);
            int l_body = lg_next_lbl(g);
            int l_step = lg_next_lbl(g);
            int l_end = lg_next_lbl(g);
            fprintf(g->out, "  br label %%L%d\n", l_cond);
            fprintf(g->out, "L%d:\n", l_cond);
            int cur = lg_next_tmp(g);
            int cmp = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = load i64, i64* %%v%d\n", cur, slot);
            fprintf(g->out, "  %%t%d = icmp %s i64 %%t%d, %%t%d\n", cmp, s->u.for_s.inclusive ? "sle" : "slt", cur, ev);
            fprintf(g->out, "  br i1 %%t%d, label %%L%d, label %%L%d\n", cmp, l_body, l_end);
            fprintf(g->out, "L%d:\n", l_body);
            g->brk_lbl[g->loop_depth] = l_end;
            g->cont_lbl[g->loop_depth] = l_step;
            g->loop_depth++;
            lg_emit_stmts(g, s->u.for_s.body, s->u.for_s.body_count, false);
            g->loop_depth--;
            fprintf(g->out, "  br label %%L%d\n", l_step);
            fprintf(g->out, "L%d:\n", l_step);
            int cur2 = lg_next_tmp(g);
            int nxt = lg_next_tmp(g);
            fprintf(g->out, "  %%t%d = load i64, i64* %%v%d\n", cur2, slot);
            fprintf(g->out, "  %%t%d = add i64 %%t%d, 1\n", nxt, cur2);
            fprintf(g->out, "  store i64 %%t%d, i64* %%v%d\n", nxt, slot);
            fprintf(g->out, "  br label %%L%d\n", l_cond);
            fprintf(g->out, "L%d:\n", l_end);
            g->var_count = saved;
            break;
        }
        case STMT_BREAK:
            if (g->loop_depth > 0) {
                fprintf(g->out, "  br label %%L%d\n", g->brk_lbl[g->loop_depth - 1]);
                fprintf(g->out, "L%d:\n", lg_next_lbl(g));
            }
            break;
        case STMT_CONTINUE:
            if (g->loop_depth > 0) {
                fprintf(g->out, "  br label %%L%d\n", g->cont_lbl[g->loop_depth - 1]);
                fprintf(g->out, "L%d:\n", lg_next_lbl(g));
            }
            break;
        case STMT_RETURN: {
            int rv = s->u.ret.value ? lg_emit_expr(g, s->u.ret.value) : lg_emit_expr(g, NULL);
            fprintf(g->out, "  ret i64 %%t%d\n", rv);
            fprintf(g->out, "L%d:\n", lg_next_lbl(g));
            break;
        }
        case STMT_BECOME: {
            int args[32];
            int na = s->u.become.arg_count < 32 ? s->u.become.arg_count : 32;
            for (int a = 0; a < na; a++) args[a] = lg_emit_expr(g, s->u.become.args[a]);
            if (g->cur_fn && strcmp(s->u.become.callee, g->cur_fn->name) == 0) {
                for (int a = 0; a < na && a < g->cur_fn->param_count; a++) {
                    fprintf(g->out, "  store i64 %%t%d, i64* %%p%d\n", args[a], a);
                }
                fprintf(g->out, "  br label %%tco_entry\n");
                fprintf(g->out, "L%d:\n", lg_next_lbl(g));
            } else {
                int t = lg_next_tmp(g);
                fprintf(g->out, "  %%t%d = musttail call i64 @kf_fn_%s(", t, s->u.become.callee);
                for (int a = 0; a < na; a++) {
                    if (a > 0) fputs(", ", g->out);
                    fprintf(g->out, "i64 %%t%d", args[a]);
                }
                fprintf(g->out, ")\n  ret i64 %%t%d\nL%d:\n", t, lg_next_lbl(g));
            }
            break;
        }
        case STMT_EXPR:
            (void)lg_emit_expr(g, s->u.expr_s.expr);
            break;
        case STMT_WITH_ARENA:
        case STMT_WITH_DET:
            lg_emit_stmts(g, s->u.with_s.body, s->u.with_s.body_count, false);
            break;
        case STMT_BLOCK:
            lg_emit_stmts(g, s->u.block.stmts, s->u.block.count, false);
            break;
        default: break;
    }
}

static void lg_emit_stmts(LGen *g, Stmt **stmts, int count, bool tail_ret) {
    for (int i = 0; i < count; i++) {
        if (tail_ret && i == count - 1 && stmts[i]->kind == STMT_EXPR) {
            int v = lg_emit_expr(g, stmts[i]->u.expr_s.expr);
            fprintf(g->out, "  ret i64 %%t%d\n", v);
            return;
        }
        lg_emit_stmt(g, stmts[i]);
    }
}

/* Self-contained LLVM IR runtime helpers using only standard libc calls */
static void emit_llvm_runtime(FILE *fp) {
    fputs(
        "target triple = \"x86_64-pc-linux-gnu\"\n\n"
        "@kf_g_argc = internal global i32 0\n"
        "@kf_g_argv = internal global i8** null\n"
        "@.fmt_i64 = private unnamed_addr constant [6 x i8] c\"%lld\\0A\\00\"\n"
        "@.fmt_i64_no_nl = private unnamed_addr constant [5 x i8] c\"%lld\\00\"\n"
        "@.mode_rb = private unnamed_addr constant [3 x i8] c\"rb\\00\"\n"
        "@.mode_wb = private unnamed_addr constant [3 x i8] c\"wb\\00\"\n"
        "@.empty_s = private unnamed_addr constant [1 x i8] c\"\\00\"\n\n"
        "declare i32 @printf(i8*, ...)\n"
        "declare i32 @puts(i8*)\n"
        "declare i8* @malloc(i64)\n"
        "declare i8* @calloc(i64, i64)\n"
        "declare i8* @realloc(i8*, i64)\n"
        "declare void @free(i8*)\n"
        "declare i64 @strlen(i8*)\n"
        "declare i32 @strcmp(i8*, i8*)\n"
        "declare i8* @memcpy(i8*, i8*, i64)\n"
        "declare i32 @snprintf(i8*, i64, i8*, ...)\n"
        "declare i64 @strtoll(i8*, i8**, i32)\n"
        "declare i8* @fopen(i8*, i8*)\n"
        "declare i32 @fseek(i8*, i64, i32)\n"
        "declare i64 @ftell(i8*)\n"
        "declare i64 @fread(i8*, i64, i64, i8*)\n"
        "declare i64 @fwrite(i8*, i64, i64, i8*)\n"
        "declare i32 @fclose(i8*)\n"
        "declare i32 @system(i8*)\n"
        "declare void @exit(i32)\n\n"

        "define internal i64 @kf_rt_println_i64(i64 %v) {\n"
        "  %f = getelementptr inbounds [6 x i8], [6 x i8]* @.fmt_i64, i64 0, i64 0\n"
        "  call i32 (i8*, ...) @printf(i8* %f, i64 %v)\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_println_str(i64 %s) {\n"
        "  %p = inttoptr i64 %s to i8*\n"
        "  call i32 @puts(i8* %p)\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_args_count() {\n"
        "  %c = load i32, i32* @kf_g_argc\n"
        "  %gt = icmp sgt i32 %c, 0\n"
        "  %sub = sub i32 %c, 1\n"
        "  %sel = select i1 %gt, i32 %sub, i32 0\n"
        "  %r = sext i32 %sel to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_args_get(i64 %idx) {\n"
        "  %c = load i32, i32* @kf_g_argc\n"
        "  %c64 = sext i32 %c to i64\n"
        "  %i1 = add i64 %idx, 1\n"
        "  %ok1 = icmp sge i64 %idx, 0\n"
        "  %ok2 = icmp slt i64 %i1, %c64\n"
        "  %ok = and i1 %ok1, %ok2\n"
        "  br i1 %ok, label %hit, label %miss\n"
        "hit:\n"
        "  %av = load i8**, i8*** @kf_g_argv\n"
        "  %ep = getelementptr inbounds i8*, i8** %av, i64 %i1\n"
        "  %sp = load i8*, i8** %ep\n"
        "  %r = ptrtoint i8* %sp to i64\n"
        "  ret i64 %r\n"
        "miss:\n"
        "  %e = getelementptr inbounds [1 x i8], [1 x i8]* @.empty_s, i64 0, i64 0\n"
        "  %er = ptrtoint i8* %e to i64\n"
        "  ret i64 %er\n"
        "}\n"
        "define internal i64 @kf_rt_args_i64(i64 %idx) {\n"
        "  %s = call i64 @kf_rt_args_get(i64 %idx)\n"
        "  %p = inttoptr i64 %s to i8*\n"
        "  %v = call i64 @strtoll(i8* %p, i8** null, i32 10)\n"
        "  ret i64 %v\n"
        "}\n"
        "define internal i64 @kf_rt_str_len(i64 %s) {\n"
        "  %p = inttoptr i64 %s to i8*\n"
        "  %n = call i64 @strlen(i8* %p)\n"
        "  ret i64 %n\n"
        "}\n"
        "define internal i64 @kf_rt_str_byte_at(i64 %s, i64 %i) {\n"
        "  %p = inttoptr i64 %s to i8*\n"
        "  %ep = getelementptr inbounds i8, i8* %p, i64 %i\n"
        "  %b = load i8, i8* %ep\n"
        "  %r = zext i8 %b to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_str_eq(i64 %a, i64 %b) {\n"
        "  %pa = inttoptr i64 %a to i8*\n"
        "  %pb = inttoptr i64 %b to i8*\n"
        "  %c = call i32 @strcmp(i8* %pa, i8* %pb)\n"
        "  %eq = icmp eq i32 %c, 0\n"
        "  %r = zext i1 %eq to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_str_slice(i64 %s, i64 %a, i64 %b) {\n"
        "  %p = inttoptr i64 %s to i8*\n"
        "  %gt = icmp sgt i64 %b, %a\n"
        "  %diff = sub i64 %b, %a\n"
        "  %n = select i1 %gt, i64 %diff, i64 0\n"
        "  %n1 = add i64 %n, 1\n"
        "  %buf = call i8* @malloc(i64 %n1)\n"
        "  %src = getelementptr inbounds i8, i8* %p, i64 %a\n"
        "  call i8* @memcpy(i8* %buf, i8* %src, i64 %n)\n"
        "  %endp = getelementptr inbounds i8, i8* %buf, i64 %n\n"
        "  store i8 0, i8* %endp\n"
        "  %r = ptrtoint i8* %buf to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_str_concat(i64 %a, i64 %b) {\n"
        "  %pa = inttoptr i64 %a to i8*\n"
        "  %pb = inttoptr i64 %b to i8*\n"
        "  %la = call i64 @strlen(i8* %pa)\n"
        "  %lb = call i64 @strlen(i8* %pb)\n"
        "  %tot = add i64 %la, %lb\n"
        "  %tot1 = add i64 %tot, 1\n"
        "  %buf = call i8* @malloc(i64 %tot1)\n"
        "  call i8* @memcpy(i8* %buf, i8* %pa, i64 %la)\n"
        "  %dst2 = getelementptr inbounds i8, i8* %buf, i64 %la\n"
        "  %lb1 = add i64 %lb, 1\n"
        "  call i8* @memcpy(i8* %dst2, i8* %pb, i64 %lb1)\n"
        "  %r = ptrtoint i8* %buf to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_str_from_i64(i64 %v) {\n"
        "  %buf = call i8* @malloc(i64 32)\n"
        "  %f = getelementptr inbounds [5 x i8], [5 x i8]* @.fmt_i64_no_nl, i64 0, i64 0\n"
        "  call i32 (i8*, i64, i8*, ...) @snprintf(i8* %buf, i64 32, i8* %f, i64 %v)\n"
        "  %r = ptrtoint i8* %buf to i64\n"
        "  ret i64 %r\n"
        "}\n"
        /* StrBuf layout: [0]=data ptr (i64), [1]=len (i64), [2]=cap (i64) */
        "define internal i64 @kf_rt_sb_new() {\n"
        "  %h = call i8* @malloc(i64 24)\n"
        "  %hp = bitcast i8* %h to i64*\n"
        "  %d = call i8* @malloc(i64 256)\n"
        "  store i8 0, i8* %d\n"
        "  %di = ptrtoint i8* %d to i64\n"
        "  store i64 %di, i64* %hp\n"
        "  %lp = getelementptr inbounds i64, i64* %hp, i64 1\n"
        "  store i64 0, i64* %lp\n"
        "  %cp = getelementptr inbounds i64, i64* %hp, i64 2\n"
        "  store i64 256, i64* %cp\n"
        "  %r = ptrtoint i8* %h to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_sb_push(i64 %sb, i64 %s) {\n"
        "  %hp = inttoptr i64 %sb to i64*\n"
        "  %sp = inttoptr i64 %s to i8*\n"
        "  %n = call i64 @strlen(i8* %sp)\n"
        "  %lp = getelementptr inbounds i64, i64* %hp, i64 1\n"
        "  %cp = getelementptr inbounds i64, i64* %hp, i64 2\n"
        "  %len = load i64, i64* %lp\n"
        "  %cap = load i64, i64* %cp\n"
        "  %need = add i64 %len, %n\n"
        "  %need1 = add i64 %need, 1\n"
        "  %grow = icmp sgt i64 %need1, %cap\n"
        "  br i1 %grow, label %do_grow, label %do_copy\n"
        "do_grow:\n"
        "  %c2 = mul i64 %cap, 2\n"
        "  %nc = add i64 %c2, %need1\n"
        "  %od = load i64, i64* %hp\n"
        "  %odp = inttoptr i64 %od to i8*\n"
        "  %ndp = call i8* @realloc(i8* %odp, i64 %nc)\n"
        "  %ndi = ptrtoint i8* %ndp to i64\n"
        "  store i64 %ndi, i64* %hp\n"
        "  store i64 %nc, i64* %cp\n"
        "  br label %do_copy\n"
        "do_copy:\n"
        "  %di = load i64, i64* %hp\n"
        "  %dp = inttoptr i64 %di to i8*\n"
        "  %dst = getelementptr inbounds i8, i8* %dp, i64 %len\n"
        "  call i8* @memcpy(i8* %dst, i8* %sp, i64 %n)\n"
        "  %nlen = add i64 %len, %n\n"
        "  %zp = getelementptr inbounds i8, i8* %dp, i64 %nlen\n"
        "  store i8 0, i8* %zp\n"
        "  store i64 %nlen, i64* %lp\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_sb_push_byte(i64 %sb, i64 %ch) {\n"
        "  %buf = alloca [2 x i8]\n"
        "  %p0 = getelementptr inbounds [2 x i8], [2 x i8]* %buf, i64 0, i64 0\n"
        "  %p1 = getelementptr inbounds [2 x i8], [2 x i8]* %buf, i64 0, i64 1\n"
        "  %b = trunc i64 %ch to i8\n"
        "  store i8 %b, i8* %p0\n"
        "  store i8 0, i8* %p1\n"
        "  %si = ptrtoint i8* %p0 to i64\n"
        "  call i64 @kf_rt_sb_push(i64 %sb, i64 %si)\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_sb_push_i64(i64 %sb, i64 %v) {\n"
        "  %s = call i64 @kf_rt_str_from_i64(i64 %v)\n"
        "  call i64 @kf_rt_sb_push(i64 %sb, i64 %s)\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_sb_to_str(i64 %sb) {\n"
        "  %hp = inttoptr i64 %sb to i64*\n"
        "  %di = load i64, i64* %hp\n"
        "  ret i64 %di\n"
        "}\n"
        /* Vec layout: [0]=data ptr (i64), [1]=len (i64), [2]=cap (i64) */
        "define internal i64 @kf_rt_vec_new(i64 %cap0) {\n"
        "  %ok = icmp sgt i64 %cap0, 16\n"
        "  %cap = select i1 %ok, i64 %cap0, i64 16\n"
        "  %h = call i8* @malloc(i64 24)\n"
        "  %hp = bitcast i8* %h to i64*\n"
        "  %bytes = mul i64 %cap, 8\n"
        "  %d = call i8* @malloc(i64 %bytes)\n"
        "  %di = ptrtoint i8* %d to i64\n"
        "  store i64 %di, i64* %hp\n"
        "  %lp = getelementptr inbounds i64, i64* %hp, i64 1\n"
        "  store i64 0, i64* %lp\n"
        "  %cp = getelementptr inbounds i64, i64* %hp, i64 2\n"
        "  store i64 %cap, i64* %cp\n"
        "  %r = ptrtoint i8* %h to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_vec_len(i64 %v) {\n"
        "  %hp = inttoptr i64 %v to i64*\n"
        "  %lp = getelementptr inbounds i64, i64* %hp, i64 1\n"
        "  %l = load i64, i64* %lp\n"
        "  ret i64 %l\n"
        "}\n"
        "define internal i64 @kf_rt_vec_push(i64 %v, i64 %x) {\n"
        "  %hp = inttoptr i64 %v to i64*\n"
        "  %lp = getelementptr inbounds i64, i64* %hp, i64 1\n"
        "  %cp = getelementptr inbounds i64, i64* %hp, i64 2\n"
        "  %len = load i64, i64* %lp\n"
        "  %cap = load i64, i64* %cp\n"
        "  %full = icmp eq i64 %len, %cap\n"
        "  br i1 %full, label %grow, label %ins\n"
        "grow:\n"
        "  %nc = mul i64 %cap, 2\n"
        "  %nb = mul i64 %nc, 8\n"
        "  %od = load i64, i64* %hp\n"
        "  %odp = inttoptr i64 %od to i8*\n"
        "  %ndp = call i8* @realloc(i8* %odp, i64 %nb)\n"
        "  %ndi = ptrtoint i8* %ndp to i64\n"
        "  store i64 %ndi, i64* %hp\n"
        "  store i64 %nc, i64* %cp\n"
        "  br label %ins\n"
        "ins:\n"
        "  %di = load i64, i64* %hp\n"
        "  %dp = inttoptr i64 %di to i64*\n"
        "  %ep = getelementptr inbounds i64, i64* %dp, i64 %len\n"
        "  store i64 %x, i64* %ep\n"
        "  %nl = add i64 %len, 1\n"
        "  store i64 %nl, i64* %lp\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_vec_get(i64 %v, i64 %i) {\n"
        "  %hp = inttoptr i64 %v to i64*\n"
        "  %di = load i64, i64* %hp\n"
        "  %dp = inttoptr i64 %di to i64*\n"
        "  %ep = getelementptr inbounds i64, i64* %dp, i64 %i\n"
        "  %x = load i64, i64* %ep\n"
        "  ret i64 %x\n"
        "}\n"
        "define internal i64 @kf_rt_vec_set(i64 %v, i64 %i, i64 %x) {\n"
        "  %hp = inttoptr i64 %v to i64*\n"
        "  %di = load i64, i64* %hp\n"
        "  %dp = inttoptr i64 %di to i64*\n"
        "  %ep = getelementptr inbounds i64, i64* %dp, i64 %i\n"
        "  store i64 %x, i64* %ep\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_bytes_zeroed(i64 %n) {\n"
        "  %h = call i8* @malloc(i64 16)\n"
        "  %hp = bitcast i8* %h to i64*\n"
        "  %d = call i8* @calloc(i64 %n, i64 1)\n"
        "  %di = ptrtoint i8* %d to i64\n"
        "  store i64 %di, i64* %hp\n"
        "  %lp = getelementptr inbounds i64, i64* %hp, i64 1\n"
        "  store i64 %n, i64* %lp\n"
        "  %r = ptrtoint i8* %h to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_bytes_get(i64 %b, i64 %i) {\n"
        "  %hp = inttoptr i64 %b to i64*\n"
        "  %di = load i64, i64* %hp\n"
        "  %dp = inttoptr i64 %di to i8*\n"
        "  %ep = getelementptr inbounds i8, i8* %dp, i64 %i\n"
        "  %v = load i8, i8* %ep\n"
        "  %r = zext i8 %v to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_bytes_set(i64 %b, i64 %i, i64 %v) {\n"
        "  %hp = inttoptr i64 %b to i64*\n"
        "  %di = load i64, i64* %hp\n"
        "  %dp = inttoptr i64 %di to i8*\n"
        "  %ep = getelementptr inbounds i8, i8* %dp, i64 %i\n"
        "  %t = trunc i64 %v to i8\n"
        "  store i8 %t, i8* %ep\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_struct_alloc(i64 %n) {\n"
        "  %b = mul i64 %n, 8\n"
        "  %p = call i8* @calloc(i64 %b, i64 1)\n"
        "  %r = ptrtoint i8* %p to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_struct_get(i64 %s, i64 %i) {\n"
        "  %p = inttoptr i64 %s to i64*\n"
        "  %ep = getelementptr inbounds i64, i64* %p, i64 %i\n"
        "  %v = load i64, i64* %ep\n"
        "  ret i64 %v\n"
        "}\n"
        "define internal i64 @kf_rt_struct_set(i64 %s, i64 %i, i64 %v) {\n"
        "  %p = inttoptr i64 %s to i64*\n"
        "  %ep = getelementptr inbounds i64, i64* %p, i64 %i\n"
        "  store i64 %v, i64* %ep\n"
        "  ret i64 0\n"
        "}\n"
        "define internal i64 @kf_rt_fs_read(i64 %path) {\n"
        "  %pp = inttoptr i64 %path to i8*\n"
        "  %m = getelementptr inbounds [3 x i8], [3 x i8]* @.mode_rb, i64 0, i64 0\n"
        "  %f = call i8* @fopen(i8* %pp, i8* %m)\n"
        "  %isnull = icmp eq i8* %f, null\n"
        "  br i1 %isnull, label %fail, label %ok\n"
        "fail:\n"
        "  %e = getelementptr inbounds [1 x i8], [1 x i8]* @.empty_s, i64 0, i64 0\n"
        "  %er = ptrtoint i8* %e to i64\n"
        "  ret i64 %er\n"
        "ok:\n"
        "  call i32 @fseek(i8* %f, i64 0, i32 2)\n"
        "  %sz = call i64 @ftell(i8* %f)\n"
        "  call i32 @fseek(i8* %f, i64 0, i32 0)\n"
        "  %sz1 = add i64 %sz, 1\n"
        "  %buf = call i8* @malloc(i64 %sz1)\n"
        "  %rd = call i64 @fread(i8* %buf, i64 1, i64 %sz, i8* %f)\n"
        "  %zp = getelementptr inbounds i8, i8* %buf, i64 %rd\n"
        "  store i8 0, i8* %zp\n"
        "  call i32 @fclose(i8* %f)\n"
        "  %r = ptrtoint i8* %buf to i64\n"
        "  ret i64 %r\n"
        "}\n"
        "define internal i64 @kf_rt_fs_write(i64 %path, i64 %content) {\n"
        "  %pp = inttoptr i64 %path to i8*\n"
        "  %cp = inttoptr i64 %content to i8*\n"
        "  %m = getelementptr inbounds [3 x i8], [3 x i8]* @.mode_wb, i64 0, i64 0\n"
        "  %f = call i8* @fopen(i8* %pp, i8* %m)\n"
        "  %isnull = icmp eq i8* %f, null\n"
        "  br i1 %isnull, label %fail, label %ok\n"
        "fail:\n"
        "  ret i64 0\n"
        "ok:\n"
        "  %n = call i64 @strlen(i8* %cp)\n"
        "  call i64 @fwrite(i8* %cp, i64 1, i64 %n, i8* %f)\n"
        "  call i32 @fclose(i8* %f)\n"
        "  ret i64 1\n"
        "}\n"
        "define internal i64 @kf_rt_sys_exec(i64 %cmd) {\n"
        "  %p = inttoptr i64 %cmd to i8*\n"
        "  %rc = call i32 @system(i8* %p)\n"
        "  %r = sext i32 %rc to i64\n"
        "  ret i64 %r\n"
        "}\n\n",
        fp);
}

bool kf_emit_llvm(const Program *prog, const SupercompileResult *sc,
                  const char *ll_path, char *err_buf, size_t err_cap) {
    (void)sc;
    FILE *fp = fopen(ll_path, "w");
    if (!fp) {
        snprintf(err_buf, err_cap, "cannot write LLVM IR '%s'", ll_path);
        return false;
    }

    LGen g;
    memset(&g, 0, sizeof(g));
    g.out = fp;
    g.prog = prog;

    /* Collect all string literals */
    for (int i = 0; i < prog->fn_count; i++) {
        lg_collect_strs_stmts(&g, prog->fns[i].body, prog->fns[i].body_count);
    }

    emit_llvm_runtime(fp);

    /* Emit string constants */
    for (int i = 0; i < g.str_count; i++) {
        size_t slen = llvm_str_byte_len(g.str_lits[i]);
        fprintf(fp, "@.str.%d = private unnamed_addr constant [%zu x i8] c", i, slen);
        size_t dummy = 0;
        emit_llvm_escaped_str(fp, g.str_lits[i], &dummy);
        fputc('\n', fp);
    }
    fputc('\n', fp);

    /* Emit all functions */
    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        g.cur_fn = fn;
        g.tmp_id = 0;
        g.lbl_id = 0;
        g.var_count = 0;
        g.loop_depth = 0;

        fprintf(fp, "define i64 @kf_fn_%s(", fn->name);
        for (int p = 0; p < fn->param_count; p++) {
            if (p > 0) fputs(", ", fp);
            fprintf(fp, "i64 %%arg%d", p);
        }
        fputs(") {\nentry:\n", fp);
        for (int p = 0; p < fn->param_count; p++) {
            fprintf(fp, "  %%p%d = alloca i64\n", p);
            fprintf(fp, "  store i64 %%arg%d, i64* %%p%d\n", p, p);
            LVar *lv = &g.vars[g.var_count++];
            strcpy(lv->name, fn->params[p].name);
            snprintf(lv->ir_ptr, sizeof(lv->ir_ptr), "%%p%d", p);
            lv->kind = fn->params[p].type.kind;
        }
        fputs("  br label %tco_entry\ntco_entry:\n", fp);
        lg_emit_stmts(&g, fn->body, fn->body_count, true);
        fputs("  ret i64 0\n}\n\n", fp);
    }

    /* Emit C main() entrypoint */
    fputs(
        "define i32 @main(i32 %argc, i8** %argv) {\n"
        "  store i32 %argc, i32* @kf_g_argc\n"
        "  store i8** %argv, i8*** @kf_g_argv\n"
        "  %rc = call i64 @kf_fn_main()\n"
        "  %rc8 = and i64 %rc, 255\n"
        "  %r32 = trunc i64 %rc8 to i32\n"
        "  ret i32 %r32\n"
        "}\n",
        fp);

    for (int i = 0; i < g.str_count; i++) free(g.str_lits[i]);
    free(g.str_lits);
    fclose(fp);
    return true;
}
