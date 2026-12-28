#include "kampfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Kampfer 0.3.0 Zero-Dependency Wasm32 Binary Emitter
 * Emits spec-compliant WebAssembly 1.0 binary (.wasm) directly from AST:
 *   - Exported linear memory (16 pages = 1 MiB)
 *   - All `pub fn` exported with i64 ABI
 *   - Full i64 arithmetic, bitwise, comparison, if/else, while, for, break, continue
 *   - Direct linear-memory ops: mem.load, mem.store, mem.load8, mem.store8
 * ========================================================================= */

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} WBuf;

static void wb_push(WBuf *b, uint8_t v) {
    if (b->len == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 256;
        b->data = (uint8_t *)realloc(b->data, b->cap);
    }
    b->data[b->len++] = v;
}

static void wb_bytes(WBuf *b, const void *p, size_t n) {
    const uint8_t *s = (const uint8_t *)p;
    for (size_t i = 0; i < n; i++) wb_push(b, s[i]);
}

static void wb_uleb(WBuf *b, uint64_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7F);
        v >>= 7;
        if (v != 0) byte |= 0x80;
        wb_push(b, byte);
    } while (v != 0);
}

static void wb_sleb(WBuf *b, int64_t v) {
    bool more = true;
    while (more) {
        uint8_t byte = (uint8_t)(v & 0x7F);
        v >>= 7;
        if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0)) {
            more = false;
        } else {
            byte |= 0x80;
        }
        wb_push(b, byte);
    }
}

static void wb_str(WBuf *b, const char *s) {
    size_t n = strlen(s);
    wb_uleb(b, n);
    wb_bytes(b, s, n);
}

static void wb_section(WBuf *out, uint8_t id, const WBuf *sec) {
    wb_push(out, id);
    wb_uleb(out, sec->len);
    wb_bytes(out, sec->data, sec->len);
}

typedef struct {
    const Program *prog;
    const FnDecl *fn;
    char locals[128][64];
    int local_count;
    int param_count;
    int loop_depth;
    int break_depths[32];
    int cont_depths[32];
    int ctrl_depth;
    WBuf code;
} WFnGen;

static int wf_find_local(const WFnGen *g, const char *name) {
    for (int i = g->local_count - 1; i >= 0; i--) {
        if (strcmp(g->locals[i], name) == 0) return i;
    }
    return -1;
}

static int wf_add_local(WFnGen *g, const char *name) {
    int existing = wf_find_local(g, name);
    if (existing >= 0) return existing;
    if (g->local_count < 128) {
        strcpy(g->locals[g->local_count], name);
        return g->local_count++;
    }
    return 0;
}

static int wf_find_fn_idx(const Program *p, const char *name) {
    for (int i = 0; i < p->fn_count; i++) {
        if (strcmp(p->fns[i].name, name) == 0) return i;
    }
    return -1;
}

static void wf_collect_locals(WFnGen *g, Stmt **stmts, int count) {
    for (int i = 0; i < count; i++) {
        const Stmt *s = stmts[i];
        switch (s->kind) {
            case STMT_LET: wf_add_local(g, s->u.let_s.name); break;
            case STMT_FOR:
                wf_add_local(g, s->u.for_s.var);
                wf_collect_locals(g, s->u.for_s.body, s->u.for_s.body_count);
                break;
            case STMT_WHILE:
                wf_collect_locals(g, s->u.while_s.body, s->u.while_s.body_count);
                break;
            case STMT_IF:
                wf_collect_locals(g, s->u.if_s.then_stmts, s->u.if_s.then_count);
                wf_collect_locals(g, s->u.if_s.else_stmts, s->u.if_s.else_count);
                break;
            case STMT_BLOCK:
                wf_collect_locals(g, s->u.block.stmts, s->u.block.count);
                break;
            default: break;
        }
    }
}

static void wf_emit_expr(WFnGen *g, const Expr *e);
static void wf_emit_stmts(WFnGen *g, Stmt **stmts, int count, bool tail_ret);

/* Emit i64 expression and convert to i32 condition (!= 0) */
static void wf_emit_cond(WFnGen *g, const Expr *e) {
    wf_emit_expr(g, e);
    wb_push(&g->code, 0x42); wb_sleb(&g->code, 0); /* i64.const 0 */
    wb_push(&g->code, 0x52);                       /* i64.ne -> i32 */
}

static void wf_emit_expr(WFnGen *g, const Expr *e) {
    if (!e) { wb_push(&g->code, 0x42); wb_sleb(&g->code, 0); return; }
    switch (e->kind) {
        case EXPR_INT:
            wb_push(&g->code, 0x42); wb_sleb(&g->code, e->u.int_val);
            break;
        case EXPR_BOOL:
            wb_push(&g->code, 0x42); wb_sleb(&g->code, e->u.bool_val ? 1 : 0);
            break;
        case EXPR_IDENT: {
            int idx = wf_find_local(g, e->u.ident);
            if (idx >= 0) {
                wb_push(&g->code, 0x20); wb_uleb(&g->code, (uint64_t)idx); /* local.get */
            } else {
                wb_push(&g->code, 0x42); wb_sleb(&g->code, 0);
            }
            break;
        }
        case EXPR_UNARY:
            if (e->u.unary.op == TOK_MINUS) {
                wb_push(&g->code, 0x42); wb_sleb(&g->code, 0);
                wf_emit_expr(g, e->u.unary.operand);
                wb_push(&g->code, 0x7D); /* i64.sub */
            } else if (e->u.unary.op == TOK_BANG) {
                wf_emit_expr(g, e->u.unary.operand);
                wb_push(&g->code, 0x50); /* i64.eqz -> i32 */
                wb_push(&g->code, 0xAD); /* i64.extend_i32_u */
            } else {
                wf_emit_expr(g, e->u.unary.operand);
            }
            break;
        case EXPR_BINARY: {
            TokenKind op = e->u.binary.op;
            if (op == TOK_AMPAMP) {
                wf_emit_cond(g, e->u.binary.left);
                wb_push(&g->code, 0x04); wb_push(&g->code, 0x7E); /* if (result i64) */
                wf_emit_cond(g, e->u.binary.right);
                wb_push(&g->code, 0xAD);
                wb_push(&g->code, 0x05); /* else */
                wb_push(&g->code, 0x42); wb_sleb(&g->code, 0);
                wb_push(&g->code, 0x0B); /* end */
                break;
            }
            if (op == TOK_PIPEPIPE) {
                wf_emit_cond(g, e->u.binary.left);
                wb_push(&g->code, 0x04); wb_push(&g->code, 0x7E); /* if (result i64) */
                wb_push(&g->code, 0x42); wb_sleb(&g->code, 1);
                wb_push(&g->code, 0x05); /* else */
                wf_emit_cond(g, e->u.binary.right);
                wb_push(&g->code, 0xAD);
                wb_push(&g->code, 0x0B); /* end */
                break;
            }
            wf_emit_expr(g, e->u.binary.left);
            wf_emit_expr(g, e->u.binary.right);
            switch (op) {
                case TOK_PLUS:    wb_push(&g->code, 0x7C); break; /* i64.add */
                case TOK_MINUS:   wb_push(&g->code, 0x7D); break; /* i64.sub */
                case TOK_STAR:    wb_push(&g->code, 0x7E); break; /* i64.mul */
                case TOK_SLASH:   wb_push(&g->code, 0x7F); break; /* i64.div_s */
                case TOK_PERCENT: wb_push(&g->code, 0x81); break; /* i64.rem_s */
                case TOK_AMP:     wb_push(&g->code, 0x83); break; /* i64.and */
                case TOK_PIPE:    wb_push(&g->code, 0x84); break; /* i64.or */
                case TOK_CARET:   wb_push(&g->code, 0x85); break; /* i64.xor */
                case TOK_SHL:     wb_push(&g->code, 0x86); break; /* i64.shl */
                case TOK_SHR:     wb_push(&g->code, 0x87); break; /* i64.shr_s */
                case TOK_EQEQ:    wb_push(&g->code, 0x51); wb_push(&g->code, 0xAD); break;
                case TOK_BANGEQ:  wb_push(&g->code, 0x52); wb_push(&g->code, 0xAD); break;
                case TOK_LT:      wb_push(&g->code, 0x53); wb_push(&g->code, 0xAD); break;
                case TOK_GT:      wb_push(&g->code, 0x55); wb_push(&g->code, 0xAD); break;
                case TOK_LTEQ:    wb_push(&g->code, 0x57); wb_push(&g->code, 0xAD); break;
                case TOK_GTEQ:    wb_push(&g->code, 0x59); wb_push(&g->code, 0xAD); break;
                default:          wb_push(&g->code, 0x7C); break;
            }
            break;
        }
        case EXPR_CALL: {
            const char *c = e->u.call.callee;
            if (strcmp(c, "mem.load") == 0 && e->u.call.arg_count == 1) {
                wf_emit_expr(g, e->u.call.args[0]);
                wb_push(&g->code, 0xA7); /* i32.wrap_i64 */
                wb_push(&g->code, 0x29); wb_uleb(&g->code, 3); wb_uleb(&g->code, 0); /* i64.load align=8 */
                break;
            }
            if (strcmp(c, "mem.store") == 0 && e->u.call.arg_count == 2) {
                wf_emit_expr(g, e->u.call.args[0]);
                wb_push(&g->code, 0xA7); /* i32.wrap_i64 */
                wf_emit_expr(g, e->u.call.args[1]);
                wb_push(&g->code, 0x37); wb_uleb(&g->code, 3); wb_uleb(&g->code, 0); /* i64.store align=8 */
                wb_push(&g->code, 0x42); wb_sleb(&g->code, 0); /* return 0 */
                break;
            }
            if (strcmp(c, "mem.load8") == 0 && e->u.call.arg_count == 1) {
                wf_emit_expr(g, e->u.call.args[0]);
                wb_push(&g->code, 0xA7);
                wb_push(&g->code, 0x31); wb_uleb(&g->code, 0); wb_uleb(&g->code, 0); /* i64.load8_u */
                break;
            }
            if (strcmp(c, "mem.store8") == 0 && e->u.call.arg_count == 2) {
                wf_emit_expr(g, e->u.call.args[0]);
                wb_push(&g->code, 0xA7);
                wf_emit_expr(g, e->u.call.args[1]);
                wb_push(&g->code, 0x3C); wb_uleb(&g->code, 0); wb_uleb(&g->code, 0); /* i64.store8 */
                wb_push(&g->code, 0x42); wb_sleb(&g->code, 0);
                break;
            }
            int fidx = wf_find_fn_idx(g->prog, c);
            if (fidx >= 0) {
                for (int i = 0; i < e->u.call.arg_count; i++) wf_emit_expr(g, e->u.call.args[i]);
                wb_push(&g->code, 0x10); wb_uleb(&g->code, (uint64_t)fidx); /* call */
            } else {
                wb_push(&g->code, 0x42); wb_sleb(&g->code, 0);
            }
            break;
        }
        default:
            wb_push(&g->code, 0x42); wb_sleb(&g->code, 0);
            break;
    }
}

static void wf_emit_stmt(WFnGen *g, const Stmt *s) {
    switch (s->kind) {
        case STMT_LET: {
            int idx = wf_find_local(g, s->u.let_s.name);
            wf_emit_expr(g, s->u.let_s.init);
            wb_push(&g->code, 0x21); wb_uleb(&g->code, (uint64_t)idx); /* local.set */
            break;
        }
        case STMT_ASSIGN: {
            int idx = wf_find_local(g, s->u.assign.name);
            if (s->u.assign.op == TOK_EQ) {
                wf_emit_expr(g, s->u.assign.value);
            } else {
                wb_push(&g->code, 0x20); wb_uleb(&g->code, (uint64_t)idx);
                wf_emit_expr(g, s->u.assign.value);
                if (s->u.assign.op == TOK_PLUSEQ) wb_push(&g->code, 0x7C);
                else if (s->u.assign.op == TOK_MINUSEQ) wb_push(&g->code, 0x7D);
                else if (s->u.assign.op == TOK_STAREQ) wb_push(&g->code, 0x7E);
            }
            wb_push(&g->code, 0x21); wb_uleb(&g->code, (uint64_t)idx);
            break;
        }
        case STMT_IF: {
            wf_emit_cond(g, s->u.if_s.cond);
            wb_push(&g->code, 0x04); wb_push(&g->code, 0x40); /* if (void) */
            g->ctrl_depth++;
            wf_emit_stmts(g, s->u.if_s.then_stmts, s->u.if_s.then_count, false);
            if (s->u.if_s.else_count > 0) {
                wb_push(&g->code, 0x05); /* else */
                wf_emit_stmts(g, s->u.if_s.else_stmts, s->u.if_s.else_count, false);
            }
            g->ctrl_depth--;
            wb_push(&g->code, 0x0B); /* end */
            break;
        }
        case STMT_WHILE: {
            wb_push(&g->code, 0x02); wb_push(&g->code, 0x40); /* block $brk */
            g->ctrl_depth++;
            int brk_d = g->ctrl_depth;
            wb_push(&g->code, 0x03); wb_push(&g->code, 0x40); /* loop $cont */
            g->ctrl_depth++;
            int cont_d = g->ctrl_depth;

            g->break_depths[g->loop_depth] = brk_d;
            g->cont_depths[g->loop_depth] = cont_d;
            g->loop_depth++;

            wf_emit_cond(g, s->u.while_s.cond);
            wb_push(&g->code, 0x45); /* i32.eqz */
            wb_push(&g->code, 0x0D); wb_uleb(&g->code, 1); /* br_if $brk */

            wf_emit_stmts(g, s->u.while_s.body, s->u.while_s.body_count, false);
            wb_push(&g->code, 0x0C); wb_uleb(&g->code, 0); /* br $cont */

            g->loop_depth--;
            g->ctrl_depth -= 2;
            wb_push(&g->code, 0x0B); /* end loop */
            wb_push(&g->code, 0x0B); /* end block */
            break;
        }
        case STMT_FOR: {
            int idx = wf_find_local(g, s->u.for_s.var);
            wf_emit_expr(g, s->u.for_s.start);
            wb_push(&g->code, 0x21); wb_uleb(&g->code, (uint64_t)idx);

            wb_push(&g->code, 0x02); wb_push(&g->code, 0x40); /* block $brk */
            g->ctrl_depth++;
            int brk_d = g->ctrl_depth;
            wb_push(&g->code, 0x03); wb_push(&g->code, 0x40); /* loop $cont */
            g->ctrl_depth++;
            int cont_d = g->ctrl_depth;

            g->break_depths[g->loop_depth] = brk_d;
            g->cont_depths[g->loop_depth] = cont_d;
            g->loop_depth++;

            wb_push(&g->code, 0x20); wb_uleb(&g->code, (uint64_t)idx);
            wf_emit_expr(g, s->u.for_s.end);
            wb_push(&g->code, s->u.for_s.inclusive ? 0x55 : 0x59); /* gt_s or ge_s -> break */
            wb_push(&g->code, 0x0D); wb_uleb(&g->code, 1); /* br_if $brk */

            wf_emit_stmts(g, s->u.for_s.body, s->u.for_s.body_count, false);

            /* var += 1 */
            wb_push(&g->code, 0x20); wb_uleb(&g->code, (uint64_t)idx);
            wb_push(&g->code, 0x42); wb_sleb(&g->code, 1);
            wb_push(&g->code, 0x7C);
            wb_push(&g->code, 0x21); wb_uleb(&g->code, (uint64_t)idx);
            wb_push(&g->code, 0x0C); wb_uleb(&g->code, 0); /* br $cont */

            g->loop_depth--;
            g->ctrl_depth -= 2;
            wb_push(&g->code, 0x0B);
            wb_push(&g->code, 0x0B);
            break;
        }
        case STMT_BREAK:
            if (g->loop_depth > 0) {
                int rel = g->ctrl_depth - g->break_depths[g->loop_depth - 1];
                wb_push(&g->code, 0x0C); wb_uleb(&g->code, (uint64_t)rel);
            }
            break;
        case STMT_CONTINUE:
            if (g->loop_depth > 0) {
                int rel = g->ctrl_depth - g->cont_depths[g->loop_depth - 1];
                wb_push(&g->code, 0x0C); wb_uleb(&g->code, (uint64_t)rel);
            }
            break;
        case STMT_RETURN:
            if (s->u.ret.value) wf_emit_expr(g, s->u.ret.value);
            else { wb_push(&g->code, 0x42); wb_sleb(&g->code, 0); }
            wb_push(&g->code, 0x0F); /* return */
            break;
        case STMT_EXPR:
            wf_emit_expr(g, s->u.expr_s.expr);
            wb_push(&g->code, 0x1A); /* drop */
            break;
        case STMT_BLOCK:
            wf_emit_stmts(g, s->u.block.stmts, s->u.block.count, false);
            break;
        default: break;
    }
}

static void wf_emit_stmts(WFnGen *g, Stmt **stmts, int count, bool tail_ret) {
    for (int i = 0; i < count; i++) {
        if (tail_ret && i == count - 1 && stmts[i]->kind == STMT_EXPR) {
            wf_emit_expr(g, stmts[i]->u.expr_s.expr);
            wb_push(&g->code, 0x0F);
            return;
        }
        wf_emit_stmt(g, stmts[i]);
    }
}

bool kf_emit_wasm(const Program *prog, const char *wasm_path, char *err_buf, size_t err_cap) {
    WBuf out = {0};
    /* Magic + Version 1 */
    const uint8_t hdr[8] = { 0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00 };
    wb_bytes(&out, hdr, 8);

    /* Type section (id=1): one func type per function, all i64 params -> i64 result */
    WBuf sec_type = {0};
    wb_uleb(&sec_type, (uint64_t)prog->fn_count);
    for (int i = 0; i < prog->fn_count; i++) {
        wb_push(&sec_type, 0x60);
        wb_uleb(&sec_type, (uint64_t)prog->fns[i].param_count);
        for (int p = 0; p < prog->fns[i].param_count; p++) wb_push(&sec_type, 0x7E); /* i64 */
        wb_uleb(&sec_type, 1);
        wb_push(&sec_type, 0x7E); /* i64 */
    }
    wb_section(&out, 1, &sec_type);

    /* Function section (id=3) */
    WBuf sec_fn = {0};
    wb_uleb(&sec_fn, (uint64_t)prog->fn_count);
    for (int i = 0; i < prog->fn_count; i++) wb_uleb(&sec_fn, (uint64_t)i);
    wb_section(&out, 3, &sec_fn);

    /* Memory section (id=5): 16 pages = 1 MiB */
    WBuf sec_mem = {0};
    wb_uleb(&sec_mem, 1);
    wb_push(&sec_mem, 0x00); /* min only */
    wb_uleb(&sec_mem, 16);
    wb_section(&out, 5, &sec_mem);

    /* Export section (id=7): memory + all pub fns */
    int pub_count = 0;
    for (int i = 0; i < prog->fn_count; i++) if (prog->fns[i].is_pub) pub_count++;
    WBuf sec_exp = {0};
    wb_uleb(&sec_exp, (uint64_t)(1 + pub_count));
    wb_str(&sec_exp, "memory");
    wb_push(&sec_exp, 0x02); /* memory */
    wb_uleb(&sec_exp, 0);
    for (int i = 0; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_pub) continue;
        wb_str(&sec_exp, prog->fns[i].name);
        wb_push(&sec_exp, 0x00); /* func */
        wb_uleb(&sec_exp, (uint64_t)i);
    }
    wb_section(&out, 7, &sec_exp);

    /* Code section (id=10) */
    WBuf sec_code = {0};
    wb_uleb(&sec_code, (uint64_t)prog->fn_count);
    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        WFnGen fg;
        memset(&fg, 0, sizeof(fg));
        fg.prog = prog;
        fg.fn = fn;
        fg.param_count = fn->param_count;
        for (int p = 0; p < fn->param_count; p++) wf_add_local(&fg, fn->params[p].name);
        wf_collect_locals(&fg, fn->body, fn->body_count);

        wf_emit_stmts(&fg, fn->body, fn->body_count, true);
        /* Default fallthrough return 0 */
        wb_push(&fg.code, 0x42); wb_sleb(&fg.code, 0);
        wb_push(&fg.code, 0x0B); /* end */

        WBuf body = {0};
        int extra_locals = fg.local_count - fg.param_count;
        if (extra_locals > 0) {
            wb_uleb(&body, 1);
            wb_uleb(&body, (uint64_t)extra_locals);
            wb_push(&body, 0x7E); /* i64 */
        } else {
            wb_uleb(&body, 0);
        }
        wb_bytes(&body, fg.code.data, fg.code.len);
        wb_uleb(&sec_code, body.len);
        wb_bytes(&sec_code, body.data, body.len);
        free(body.data);
        free(fg.code.data);
    }
    wb_section(&out, 10, &sec_code);

    FILE *fp = fopen(wasm_path, "wb");
    if (!fp) {
        snprintf(err_buf, err_cap, "cannot write wasm '%s'", wasm_path);
        free(out.data);
        return false;
    }
    fwrite(out.data, 1, out.len, fp);
    fclose(fp);

    free(sec_type.data); free(sec_fn.data); free(sec_mem.data);
    free(sec_exp.data); free(sec_code.data); free(out.data);
    return true;
}
