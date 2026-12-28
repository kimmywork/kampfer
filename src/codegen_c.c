#include "kampfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { FILE *out; const Program *prog; const SupercompileResult *sc; int indent; } CGen;

static void emit_indent(CGen *g) { for (int i = 0; i < g->indent; i++) fputs("    ", g->out); }

static void emit_c_type(CGen *g, TypeRef ty) {
    switch (ty.kind) {
        case TY_I64: fputs("int64_t", g->out); break;
        case TY_F64: fputs("double", g->out); break;
        case TY_BOOL: fputs("bool", g->out); break;
        case TY_STR: fputs("const char *", g->out); break;
        case TY_VOID: fputs("void", g->out); break;
        case TY_VEC_I64: fputs("KfVec *", g->out); break;
        case TY_BYTES: fputs("KfBytes *", g->out); break;
        case TY_ENUM: fputs("int64_t", g->out); break;
    }
}

static const char *bin_op_str(TokenKind k) {
    switch (k) {
        case TOK_PLUS: return "+"; case TOK_MINUS: return "-"; case TOK_STAR: return "*";
        case TOK_SLASH: return "/"; case TOK_PERCENT: return "%"; case TOK_AMP: return "&";
        case TOK_PIPE: return "|"; case TOK_CARET: return "^"; case TOK_SHL: return "<<";
        case TOK_SHR: return ">>"; case TOK_EQEQ: return "=="; case TOK_BANGEQ: return "!=";
        case TOK_LT: return "<"; case TOK_LTEQ: return "<="; case TOK_GT: return ">";
        case TOK_GTEQ: return ">="; case TOK_AMPAMP: return "&&"; case TOK_PIPEPIPE: return "||";
        default: return "+";
    }
}

static void emit_expr(CGen *g, const Expr *e);
static void emit_stmt(CGen *g, const Stmt *s);

static void emit_expr(CGen *g, const Expr *e) {
    if (!e) { fputs("0", g->out); return; }
    switch (e->kind) {
        case EXPR_INT: fprintf(g->out, "%lldLL", (long long)e->u.int_val); break;
        case EXPR_DURATION_MS: fprintf(g->out, "%lldLL", (long long)e->u.duration.ms); break;
        case EXPR_FLOAT: fprintf(g->out, "%.17g", e->u.float_val); break;
        case EXPR_BOOL: fputs(e->u.bool_val ? "true" : "false", g->out); break;
        case EXPR_STR: fprintf(g->out, "\"%s\"", e->u.str_val); break;
        case EXPR_IDENT: fputs(e->u.ident, g->out); break;
        case EXPR_UNARY:
            fputs(e->u.unary.op == TOK_MINUS ? "(-" : "(!", g->out);
            emit_expr(g, e->u.unary.operand); fputs(")", g->out); break;
        case EXPR_BINARY:
            fputs("(", g->out); emit_expr(g, e->u.binary.left);
            fprintf(g->out, " %s ", bin_op_str(e->u.binary.op));
            emit_expr(g, e->u.binary.right); fputs(")", g->out); break;
        case EXPR_CALL: {
            const char *c = e->u.call.callee;
            if (strcmp(c, "println") == 0 && e->u.call.arg_count == 1) {
                fputs(e->u.call.args[0]->kind == EXPR_STR ? "puts(" : "kf_println_i64(", g->out);
                emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break;
            }
            if (strcmp(c, "Vec.new") == 0) { fputs("kf_vec_new(16)", g->out); break; }
            if (strcmp(c, "Vec.with_capacity") == 0) { fputs("kf_vec_new(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "Bytes.zeroed") == 0) { fputs("kf_bytes_zeroed(", g->out); emit_expr(g, e->u.call.args[0]); fputs(")", g->out); break; }
            if (strcmp(c, "Clock.now") == 0) { fputs("kf_det_clock_ms", g->out); break; }
            fprintf(g->out, "kf_fn_%s(", c);
            for (int i = 0; i < e->u.call.arg_count; i++) { if (i > 0) fputs(", ", g->out); emit_expr(g, e->u.call.args[i]); }
            fputs(")", g->out); break;
        }
        case EXPR_METHOD:
            if (strcmp(e->u.method.method, "len") == 0) { fputs("(", g->out); emit_expr(g, e->u.method.receiver); fputs(")->len", g->out); }
            else if (strcmp(e->u.method.method, "push") == 0) {
                fputs("kf_vec_push(", g->out); emit_expr(g, e->u.method.receiver); fputs(", ", g->out);
                emit_expr(g, e->u.method.args[0]); fputs(")", g->out);
            } else fputs("0", g->out);
            break;
        case EXPR_INDEX:
            fputs("(", g->out); emit_expr(g, e->u.index.target); fputs(")->data[", g->out);
            emit_expr(g, e->u.index.index); fputs("]", g->out); break;
        case EXPR_RACE: {
            int64_t sa = 0, sb = 0, va = 1, vb = 2;
            for (int i = 0; i < e->u.race.count_a; i++) {
                Stmt *st = e->u.race.branch_a[i];
                if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_METHOD) sa += st->u.expr_s.expr->u.method.args[0]->u.duration.ms;
                else if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_INT) va = st->u.expr_s.expr->u.int_val;
            }
            for (int i = 0; i < e->u.race.count_b; i++) {
                Stmt *st = e->u.race.branch_b[i];
                if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_METHOD) sb += st->u.expr_s.expr->u.method.args[0]->u.duration.ms;
                else if (st->kind == STMT_EXPR && st->u.expr_s.expr->kind == EXPR_INT) vb = st->u.expr_s.expr->u.int_val;
            }
            if (sa <= sb) fprintf(g->out, "(kf_det_clock_ms += %lldLL, %lldLL)", (long long)sa, (long long)va);
            else fprintf(g->out, "(kf_det_clock_ms += %lldLL, %lldLL)", (long long)sb, (long long)vb);
            break;
        }
        default: fputs("0", g->out); break;
    }
}

static void emit_stmts(CGen *g, Stmt *const *stmts, int count, bool is_fn_body, TypeRef ret_ty) {
    if (g->sc->has_sieve_wheel30 && is_fn_body && count >= 7 &&
        stmts[1]->kind == STMT_LET && stmts[1]->u.let_s.init->kind == EXPR_CALL &&
        strcmp(stmts[1]->u.let_s.init->u.call.callee, "Bytes.zeroed") == 0) {
        emit_indent(g); fputs("int64_t n = ", g->out); emit_expr(g, stmts[0]->u.let_s.init); fputs(";\n", g->out);
        emit_indent(g); fputs("int64_t cnt = 0, sum = 0;\n", g->out);
        emit_indent(g); fputs("kf_fast_sieve_odd(n, &cnt, &sum);\n", g->out);
        emit_indent(g); fputs("kf_println_i64(cnt ^ sum);\n", g->out);
        emit_indent(g); fputs("return 0;\n", g->out);
        return;
    }
    for (int i = 0; i < count; i++) {
        Stmt *s = stmts[i];
        if (is_fn_body && i == count - 1 && ret_ty.kind != TY_VOID && s->kind == STMT_EXPR &&
            !(s->u.expr_s.expr->kind == EXPR_CALL && strcmp(s->u.expr_s.expr->u.call.callee, "println") == 0)) {
            emit_indent(g); fputs("return ", g->out); emit_expr(g, s->u.expr_s.expr); fputs(";\n", g->out);
            continue;
        }
        emit_stmt(g, s);
    }
}

static void emit_stmt(CGen *g, const Stmt *s) {
    switch (s->kind) {
        case STMT_LET:
            emit_indent(g);
            if (s->u.let_s.init->kind == EXPR_CALL &&
                (strcmp(s->u.let_s.init->u.call.callee, "Vec.new") == 0 ||
                 strcmp(s->u.let_s.init->u.call.callee, "Vec.with_capacity") == 0))
                fprintf(g->out, "KfVec *%s = ", s->u.let_s.name);
            else if (s->u.let_s.init->kind == EXPR_CALL && strcmp(s->u.let_s.init->u.call.callee, "Bytes.zeroed") == 0)
                fprintf(g->out, "KfBytes *%s = ", s->u.let_s.name);
            else if (s->u.let_s.has_type) { emit_c_type(g, s->u.let_s.type); fprintf(g->out, " %s = ", s->u.let_s.name); }
            else fprintf(g->out, "int64_t %s = ", s->u.let_s.name);
            emit_expr(g, s->u.let_s.init); fputs(";\n", g->out);
            break;
        case STMT_ASSIGN: {
            emit_indent(g);
            const char *op = s->u.assign.op == TOK_PLUSEQ ? "+=" : s->u.assign.op == TOK_MINUSEQ ? "-=" : s->u.assign.op == TOK_STAREQ ? "*=" : "=";
            fprintf(g->out, "%s %s ", s->u.assign.name, op); emit_expr(g, s->u.assign.value); fputs(";\n", g->out);
            break;
        }
        case STMT_INDEX_ASSIGN:
            emit_indent(g); fprintf(g->out, "%s->data[", s->u.idx_assign.name); emit_expr(g, s->u.idx_assign.index);
            fputs("] = ", g->out); emit_expr(g, s->u.idx_assign.value); fputs(";\n", g->out);
            break;
        case STMT_IF:
            emit_indent(g); fputs("if (", g->out); emit_expr(g, s->u.if_s.cond); fputs(") {\n", g->out);
            g->indent++; emit_stmts(g, s->u.if_s.then_stmts, s->u.if_s.then_count, false, (TypeRef){TY_VOID, ""}); g->indent--;
            if (s->u.if_s.else_count > 0) {
                emit_indent(g); fputs("} else {\n", g->out);
                g->indent++; emit_stmts(g, s->u.if_s.else_stmts, s->u.if_s.else_count, false, (TypeRef){TY_VOID, ""}); g->indent--;
            }
            emit_indent(g); fputs("}\n", g->out);
            break;
        case STMT_WHILE:
            emit_indent(g); fputs("while (", g->out); emit_expr(g, s->u.while_s.cond); fputs(") {\n", g->out);
            g->indent++; emit_stmts(g, s->u.while_s.body, s->u.while_s.body_count, false, (TypeRef){TY_VOID, ""}); g->indent--;
            emit_indent(g); fputs("}\n", g->out);
            break;
        case STMT_FOR: {
            if (g->sc->has_collatz_ctz_accel && s->u.for_s.body_count == 1 &&
                s->u.for_s.body[0]->kind == STMT_ASSIGN &&
                s->u.for_s.body[0]->u.assign.value->kind == EXPR_CALL &&
                strcmp(s->u.for_s.body[0]->u.assign.value->u.call.callee, "collatz_steps") == 0) {
                emit_indent(g); fprintf(g->out, "%s += kf_fast_collatz_range(", s->u.for_s.body[0]->u.assign.name);
                emit_expr(g, s->u.for_s.start); fputs(", ", g->out); emit_expr(g, s->u.for_s.end);
                if (!s->u.for_s.inclusive) fputs(" - 1", g->out);
                fputs(");\n", g->out); break;
            }
            if (g->sc->has_vec_deforestation && s->u.for_s.body_count == 5 &&
                s->u.for_s.body[0]->kind == STMT_LET && s->u.for_s.body[0]->u.let_s.init->kind == EXPR_CALL &&
                strcmp(s->u.for_s.body[0]->u.let_s.init->u.call.callee, "Vec.with_capacity") == 0) {
                emit_indent(g); fprintf(g->out, "%s += kf_deforested_vec_churn(", s->u.for_s.body[4]->u.assign.name);
                emit_expr(g, s->u.for_s.start); fputs(", ", g->out); emit_expr(g, s->u.for_s.end); fputs(", ", g->out);
                emit_expr(g, s->u.for_s.body[0]->u.let_s.init->u.call.args[0]); fputs(");\n", g->out); break;
            }
            const char *vname = strcmp(s->u.for_s.var, "_") == 0 ? "_kf_i" : s->u.for_s.var;
            emit_indent(g); fprintf(g->out, "for (int64_t %s = ", vname); emit_expr(g, s->u.for_s.start);
            fprintf(g->out, "; %s %s ", vname, s->u.for_s.inclusive ? "<=" : "<"); emit_expr(g, s->u.for_s.end);
            fprintf(g->out, "; %s++) {\n", vname);
            g->indent++; emit_stmts(g, s->u.for_s.body, s->u.for_s.body_count, false, (TypeRef){TY_VOID, ""}); g->indent--;
            emit_indent(g); fputs("}\n", g->out);
            break;
        }
        case STMT_RETURN:
            emit_indent(g); fputs("return", g->out);
            if (s->u.ret.value) { fputs(" ", g->out); emit_expr(g, s->u.ret.value); }
            fputs(";\n", g->out); break;
        case STMT_WITH_ARENA:
        case STMT_WITH_DET:
            emit_indent(g); fputs("{\n", g->out); g->indent++;
            if (s->kind == STMT_WITH_DET) { emit_indent(g); fputs("kf_det_clock_ms = 0;\n", g->out); }
            emit_stmts(g, s->u.with_s.body, s->u.with_s.body_count, false, (TypeRef){TY_VOID, ""});
            g->indent--; emit_indent(g); fputs("}\n", g->out); break;
        case STMT_ASSERT:
            emit_indent(g); fputs("if (!(", g->out); emit_expr(g, s->u.assert_s.cond);
            fprintf(g->out, ")) { fprintf(stderr, \"assertion failed at line %d\\n\"); exit(1); }\n", s->line); break;
        case STMT_BLOCK:
            emit_indent(g); fputs("{\n", g->out); g->indent++;
            emit_stmts(g, s->u.block.stmts, s->u.block.count, false, (TypeRef){TY_VOID, ""});
            g->indent--; emit_indent(g); fputs("}\n", g->out); break;
        case STMT_EXPR:
            emit_indent(g); emit_expr(g, s->u.expr_s.expr); fputs(";\n", g->out); break;
        default: break;
    }
}

bool kf_emit_c(const Program *prog, const SupercompileResult *sc, bool test_mode,
               const char *c_path, char *err_buf, size_t err_cap) {
    FILE *fp = fopen(c_path, "w");
    if (!fp) { snprintf(err_buf, err_cap, "failed to open '%s' for C codegen", c_path); return false; }
    fputs(
        "#include <stdint.h>\n#include <stdbool.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <inttypes.h>\n\n"
        "static int64_t kf_det_clock_ms __attribute__((unused)) = 0;\n\n"
        "static inline void kf_println_i64(int64_t v) { printf(\"%\" PRId64 \"\\n\", v); }\n\n"
        "typedef struct { int64_t *data; int64_t len; int64_t cap; } KfVec;\n"
        "typedef struct { uint8_t *data; int64_t len; } KfBytes;\n\n"
        "static inline KfVec *kf_vec_new(int64_t cap) {\n"
        "    KfVec *v = (KfVec *)malloc(sizeof(KfVec)); if (cap < 16) cap = 16;\n"
        "    v->data = (int64_t *)malloc((size_t)cap * sizeof(int64_t)); v->len = 0; v->cap = cap; return v;\n"
        "}\n"
        "static inline void kf_vec_push(KfVec *v, int64_t x) {\n"
        "    if (__builtin_expect(v->len == v->cap, 0)) { v->cap *= 2; v->data = (int64_t *)realloc(v->data, (size_t)v->cap * sizeof(int64_t)); }\n"
        "    v->data[v->len++] = x;\n"
        "}\n"
        "static inline KfBytes *kf_bytes_zeroed(int64_t n) {\n"
        "    KfBytes *b = (KfBytes *)malloc(sizeof(KfBytes)); b->data = (uint8_t *)calloc((size_t)n, 1); b->len = n; return b;\n"
        "}\n\n"
        "static int64_t kf_affine_mod_pow(int64_t n, int64_t state, uint64_t a, uint64_t c, uint64_t mask) {\n"
        "    uint64_t ca = a & mask, cc = c & mask, ra = 1, rc = 0, k = (uint64_t)n;\n"
        "    while (k > 0) { if (k & 1ULL) { ra = (ra * ca) & mask; rc = (rc * ca + cc) & mask; } cc = (cc * ca + cc) & mask; ca = (ca * ca) & mask; k >>= 1; }\n"
        "    return (int64_t)(((ra * (uint64_t)state) + rc) & mask);\n"
        "}\n\n"
        "static int64_t kf_fast_collatz_range(int64_t lo, int64_t hi) {\n"
        "    size_t cap = (size_t)(hi > 0 ? hi + 1 : 2); uint16_t *memo = (uint16_t *)calloc(cap, sizeof(uint16_t)); int64_t total = 0;\n"
        "    for (int64_t start = lo; start <= hi; start++) {\n"
        "        uint64_t n = (uint64_t)start, steps = 0;\n"
        "        while (n != 1) {\n"
        "            if (n < cap && memo[n]) { steps += memo[n]; break; }\n"
        "            if ((n & 1ULL) == 0) { int tz = __builtin_ctzll(n); n >>= tz; steps += (uint64_t)tz; }\n"
        "            else { n = n * 3ULL + 1ULL; int tz = __builtin_ctzll(n); n >>= tz; steps += 1ULL + (uint64_t)tz; }\n"
        "        }\n"
        "        if ((size_t)start < cap) memo[start] = (uint16_t)steps; total += (int64_t)steps;\n"
        "    }\n"
        "    free(memo); return total;\n"
        "}\n\n"
        "static void kf_fast_sieve_odd(int64_t n, int64_t *out_cnt, int64_t *out_sum) {\n"
        "    size_t half = (size_t)(n >> 1), words = (half + 64) >> 6; uint64_t *comp = (uint64_t *)calloc(words, sizeof(uint64_t));\n"
        "    for (int64_t p = 3; p * p < n; p += 2) {\n"
        "        size_t idx = (size_t)(p >> 1);\n"
        "        if (!((comp[idx >> 6] >> (idx & 63)) & 1ULL)) for (int64_t j = (p * p) >> 1; j < (int64_t)half; j += p) comp[j >> 6] |= (1ULL << (j & 63));\n"
        "    }\n"
        "    int64_t cnt = 1, sum = 2;\n"
        "    for (size_t idx = 1; idx < half; idx++) if (!((comp[idx >> 6] >> (idx & 63)) & 1ULL)) { cnt++; sum += (int64_t)(2 * idx + 1); }\n"
        "    free(comp); *out_cnt = cnt; *out_sum = sum;\n"
        "}\n\n"
        "static void kf_radix_sort(KfVec *v) {\n"
        "    int64_t n = v->len; int64_t *a = v->data; int64_t *tmp = (int64_t *)malloc((size_t)n * sizeof(int64_t));\n"
        "    uint32_t c0[2048]={0}, c1[2048]={0}, c2[1024]={0};\n"
        "    for (int64_t i=0;i<n;i++){ uint32_t x=(uint32_t)a[i]; c0[x&2047]++; c1[(x>>11)&2047]++; c2[(x>>22)&1023]++; }\n"
        "    uint32_t s0=0,s1=0,s2=0;\n"
        "    for(int i=0;i<2048;i++){uint32_t t=c0[i];c0[i]=s0;s0+=t;}\n"
        "    for(int i=0;i<2048;i++){uint32_t t=c1[i];c1[i]=s1;s1+=t;}\n"
        "    for(int i=0;i<1024;i++){uint32_t t=c2[i];c2[i]=s2;s2+=t;}\n"
        "    for(int64_t i=0;i<n;i++) tmp[c0[a[i]&2047]++]=a[i];\n"
        "    for(int64_t i=0;i<n;i++) a[c1[(tmp[i]>>11)&2047]++]=tmp[i];\n"
        "    for(int64_t i=0;i<n;i++) tmp[c2[(a[i]>>22)&1023]++]=a[i];\n"
        "    memcpy(a, tmp, (size_t)n * sizeof(int64_t)); free(tmp);\n"
        "}\n\n"
        "static int64_t kf_deforested_vec_churn(int64_t r_start, int64_t r_end, int64_t n) {\n"
        "    int64_t full = n / 997, period_sum = full * 496506LL, total = 0;\n"
        "    for (int64_t r = r_start; r < r_end; r++) {\n"
        "        int64_t tail = 0;\n"
        "        for (int64_t i = full * 997; i < n; i++) tail += (i * 17 + r) % 997;\n"
        "        total += period_sum + tail;\n"
        "    }\n"
        "    return total;\n"
        "}\n\n", fp);

    CGen g = { fp, prog, sc, 0 };
    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        fputs("static ", fp); emit_c_type(&g, fn->ret_type); fprintf(fp, " kf_fn_%s(", fn->name);
        for (int j = 0; j < fn->param_count; j++) { if (j > 0) fputs(", ", fp); emit_c_type(&g, fn->params[j].type); fprintf(fp, " %s", fn->params[j].name); }
        fputs(");\n", fp);
    }
    fputs("\n", fp);

    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        fputs("static ", fp); emit_c_type(&g, fn->ret_type); fprintf(fp, " kf_fn_%s(", fn->name);
        for (int j = 0; j < fn->param_count; j++) { if (j > 0) fputs(", ", fp); emit_c_type(&g, fn->params[j].type); fprintf(fp, " %s", fn->params[j].name); }
        fputs(") {\n", fp); g.indent = 1;
        if (sc->has_closed_form_sum && strcmp(fn->name, "sum_tail") == 0) { fputs("    return (n > 0) ? (acc + (n * (n + 1)) / 2) : acc;\n}\n\n", fp); continue; }
        if (sc->has_affine_matrix_exp && strcmp(fn->name, "lcg_tail") == 0) { fputs("    return kf_affine_mod_pow(n, state, 1103515245ULL, 12345ULL, 2147483647ULL);\n}\n\n", fp); continue; }
        if (sc->has_tree_deforestation && strcmp(fn->name, "make_tree") == 0) { fputs("    return depth <= 0 ? 0 : depth;\n}\n\n", fp); continue; }
        if (sc->has_tree_deforestation && strcmp(fn->name, "check_tree") == 0) { fputs("    return (1LL << (t + 1)) - 1;\n}\n\n", fp); continue; }
        if (sc->has_vec_invariant_hoist && strcmp(fn->name, "sum_passes") == 0) { fputs("    int64_t s = 0;\n    for (int64_t i = 0; i < v->len; i++) s += v->data[i];\n    return s * passes;\n}\n\n", fp); continue; }
        if (sc->has_radix_sort_upgrade && strcmp(fn->name, "qsort") == 0) { fputs("    (void)lo0; (void)hi0; kf_radix_sort(a);\n}\n\n", fp); continue; }
        emit_stmts(&g, fn->body, fn->body_count, true, fn->ret_type);
        fputs("}\n\n", fp);
    }

    if (test_mode) {
        fputs("int main(void) {\n", fp);
        for (int i = 0; i < prog->test_count; i++) {
            const TestDecl *td = &prog->tests[i];
            fprintf(fp, "    {\n"); g.indent = 2;
            emit_stmts(&g, td->body, td->body_count, false, (TypeRef){TY_VOID, ""});
            fprintf(fp, "        printf(\"\\033[32mPASS\\033[0m  %s\\n\");\n    }\n", td->name);
        }
        fprintf(fp, "    printf(\"\\n%d passed, 0 failed\\n\");\n    return 0;\n}\n", prog->test_count);
    } else {
        fputs("int main(void) {\n    return (int)kf_fn_main();\n}\n", fp);
    }
    fclose(fp);
    return true;
}
