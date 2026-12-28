#include "kampfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const Token *toks;
    size_t len;
    size_t pos;
    char *err;
    size_t err_cap;
    bool failed;
} Parser;

static const Token *peek(Parser *p) { return &p->toks[p->pos < p->len ? p->pos : p->len - 1]; }
static const Token *peek_at(Parser *p, size_t off) { size_t idx = p->pos + off; return &p->toks[idx < p->len ? idx : p->len - 1]; }
static const Token *advance(Parser *p) { const Token *t = peek(p); if (p->pos + 1 < p->len) p->pos++; return t; }
static bool check(Parser *p, TokenKind k) { return peek(p)->kind == k; }
static bool match(Parser *p, TokenKind k) { if (check(p, k)) { advance(p); return true; } return false; }

static void fail(Parser *p, const char *msg) {
    if (p->failed) return;
    p->failed = true;
    const Token *t = peek(p);
    snprintf(p->err, p->err_cap, "line %d:%d: %s", t->line, t->col, msg);
}

static void expect(Parser *p, TokenKind k, const char *msg) { if (!match(p, k)) fail(p, msg); }
static void copy_ident(char *dst, size_t cap, const Token *t) { size_t n = t->len < cap - 1 ? t->len : cap - 1; memcpy(dst, t->start, n); dst[n] = '\0'; }
static Expr *new_expr(ExprKind k, int line) { Expr *e = (Expr *)calloc(1, sizeof(Expr)); e->kind = k; e->line = line; return e; }
static Stmt *new_stmt(StmtKind k, int line) { Stmt *s = (Stmt *)calloc(1, sizeof(Stmt)); s->kind = k; s->line = line; return s; }

static Expr *parse_expr(Parser *p);
static Stmt *parse_stmt(Parser *p);

static TypeRef parse_type(Parser *p) {
    TypeRef ty;
    memset(&ty, 0, sizeof(ty));
    if (match(p, TOK_LBRACKET)) {
        parse_type(p);
        expect(p, TOK_RBRACKET, "expected ']' in slice type");
        ty.kind = TY_VEC_I64;
        strcpy(ty.name, "Vec[i64]");
        return ty;
    }
    if (!check(p, TOK_IDENT)) { fail(p, "expected type name"); return ty; }
    const Token *t = advance(p);
    copy_ident(ty.name, sizeof(ty.name), t);
    if (strcmp(ty.name, "i64") == 0) ty.kind = TY_I64;
    else if (strcmp(ty.name, "f64") == 0) ty.kind = TY_F64;
    else if (strcmp(ty.name, "bool") == 0) ty.kind = TY_BOOL;
    else if (strcmp(ty.name, "str") == 0) ty.kind = TY_STR;
    else if (strcmp(ty.name, "Bytes") == 0) ty.kind = TY_BYTES;
    else if (strcmp(ty.name, "Vec") == 0) {
        ty.kind = TY_VEC_I64;
        if (match(p, TOK_LBRACKET)) { parse_type(p); expect(p, TOK_RBRACKET, "expected ']' after Vec type argument"); }
    } else ty.kind = TY_ENUM;
    return ty;
}

static void parse_block_stmts(Parser *p, Stmt ***out_stmts, int *out_count) {
    expect(p, TOK_LBRACE, "expected '{'");
    Stmt **arr = NULL;
    int count = 0, cap = 0;
    while (!p->failed && !check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        while (match(p, TOK_SEMI)) {}
        if (check(p, TOK_RBRACE) || check(p, TOK_EOF)) break;
        Stmt *s = parse_stmt(p);
        if (p->failed) break;
        if (count == cap) { cap = cap ? cap * 2 : 16; arr = (Stmt **)realloc(arr, (size_t)cap * sizeof(Stmt *)); }
        arr[count++] = s;
        match(p, TOK_SEMI);
    }
    expect(p, TOK_RBRACE, "expected '}'");
    *out_stmts = arr;
    *out_count = count;
}

static Expr *parse_primary(Parser *p) {
    const Token *t = peek(p);
    if (t->kind == TOK_INT) {
        advance(p);
        if (check(p, TOK_DOT) && peek_at(p, 1)->kind == TOK_IDENT &&
            peek_at(p, 1)->len == 2 && memcmp(peek_at(p, 1)->start, "ms", 2) == 0) {
            advance(p); advance(p);
            Expr *e = new_expr(EXPR_DURATION_MS, t->line);
            e->u.duration.ms = t->int_val;
            return e;
        }
        Expr *e = new_expr(EXPR_INT, t->line);
        e->u.int_val = t->int_val;
        return e;
    }
    if (t->kind == TOK_FLOAT) { advance(p); Expr *e = new_expr(EXPR_FLOAT, t->line); e->u.float_val = t->float_val; return e; }
    if (t->kind == TOK_TRUE || t->kind == TOK_FALSE) { advance(p); Expr *e = new_expr(EXPR_BOOL, t->line); e->u.bool_val = (t->kind == TOK_TRUE); return e; }
    if (t->kind == TOK_STR) {
        advance(p);
        Expr *e = new_expr(EXPR_STR, t->line);
        e->u.str_val = (char *)malloc(t->len + 1);
        memcpy(e->u.str_val, t->start, t->len);
        e->u.str_val[t->len] = '\0';
        return e;
    }
    if (t->kind == TOK_LPAREN) { advance(p); Expr *e = parse_expr(p); expect(p, TOK_RPAREN, "expected ')'"); return e; }
    if (t->kind == TOK_MATCH) {
        advance(p);
        Expr *e = new_expr(EXPR_MATCH, t->line);
        e->u.match_expr.scrutinee = parse_expr(p);
        expect(p, TOK_LBRACE, "expected '{' in match");
        MatchArm *arms = NULL; int count = 0, cap = 0;
        while (!p->failed && !check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
            if (count == cap) { cap = cap ? cap * 2 : 4; arms = (MatchArm *)realloc(arms, (size_t)cap * sizeof(MatchArm)); }
            MatchArm *arm = &arms[count++];
            memset(arm, 0, sizeof(*arm));
            match(p, TOK_DOT);
            copy_ident(arm->variant, sizeof(arm->variant), advance(p));
            if (match(p, TOK_LPAREN)) {
                while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    const Token *bt = advance(p);
                    if (arm->binding_count < 4) copy_ident(arm->bindings[arm->binding_count++], 64, bt);
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')' in match pattern");
            }
            expect(p, TOK_FATARROW, "expected '=>' in match arm");
            arm->body = parse_expr(p);
            match(p, TOK_COMMA);
        }
        expect(p, TOK_RBRACE, "expected '}' closing match");
        e->u.match_expr.arms = arms; e->u.match_expr.arm_count = count;
        return e;
    }
    if (t->kind == TOK_IDENT) {
        advance(p);
        char name[64];
        copy_ident(name, sizeof(name), t);

        if (strcmp(name, "task") == 0 && check(p, TOK_DOT) &&
            peek_at(p, 1)->kind == TOK_IDENT && peek_at(p, 1)->len == 4 &&
            memcmp(peek_at(p, 1)->start, "race", 4) == 0) {
            advance(p); advance(p);
            expect(p, TOK_LPAREN, "expected '(' after task.race");
            Expr *e = new_expr(EXPR_RACE, t->line);
            parse_block_stmts(p, &e->u.race.branch_a, &e->u.race.count_a);
            expect(p, TOK_COMMA, "expected ',' between race branches");
            parse_block_stmts(p, &e->u.race.branch_b, &e->u.race.count_b);
            match(p, TOK_COMMA);
            expect(p, TOK_RPAREN, "expected ')' closing task.race");
            return e;
        }

        if (check(p, TOK_DOT) && peek_at(p, 1)->kind == TOK_IDENT && (name[0] >= 'A' && name[0] <= 'Z')) {
            advance(p);
            const Token *m = advance(p);
            char member[64];
            copy_ident(member, sizeof(member), m);
            if (strcmp(name, "Vec") == 0 || strcmp(name, "Bytes") == 0 ||
                strcmp(name, "Clock") == 0 || strcmp(name, "Arena") == 0) {
                Expr *e = new_expr(EXPR_CALL, t->line);
                snprintf(e->u.call.callee, sizeof(e->u.call.callee), "%s.%s", name, member);
                expect(p, TOK_LPAREN, "expected '(' in static method call");
                while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    bool is_m = match(p, TOK_MUT);
                    Expr *arg = parse_expr(p);
                    int n = e->u.call.arg_count;
                    e->u.call.args = (Expr **)realloc(e->u.call.args, (size_t)(n + 1) * sizeof(Expr *));
                    e->u.call.arg_mut = (bool *)realloc(e->u.call.arg_mut, (size_t)(n + 1) * sizeof(bool));
                    e->u.call.args[n] = arg; e->u.call.arg_mut[n] = is_m; e->u.call.arg_count++;
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')'");
                return e;
            }
            Expr *e = new_expr(EXPR_ENUM_VARIANT, t->line);
            strcpy(e->u.enum_v.enum_name, name);
            strcpy(e->u.enum_v.variant, member);
            if (match(p, TOK_LPAREN)) {
                while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    Expr *arg = parse_expr(p);
                    int n = e->u.enum_v.arg_count;
                    e->u.enum_v.args = (Expr **)realloc(e->u.enum_v.args, (size_t)(n + 1) * sizeof(Expr *));
                    e->u.enum_v.args[n] = arg; e->u.enum_v.arg_count++;
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')' after enum variant args");
            }
            return e;
        }

        if (check(p, TOK_LPAREN)) {
            advance(p);
            Expr *e = new_expr(EXPR_CALL, t->line);
            strcpy(e->u.call.callee, name);
            while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                bool is_m = match(p, TOK_MUT);
                Expr *arg = parse_expr(p);
                int n = e->u.call.arg_count;
                e->u.call.args = (Expr **)realloc(e->u.call.args, (size_t)(n + 1) * sizeof(Expr *));
                e->u.call.arg_mut = (bool *)realloc(e->u.call.arg_mut, (size_t)(n + 1) * sizeof(bool));
                e->u.call.args[n] = arg; e->u.call.arg_mut[n] = is_m; e->u.call.arg_count++;
                if (!match(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, "expected ')' after call args");
            return e;
        }

        Expr *e = new_expr(EXPR_IDENT, t->line);
        strcpy(e->u.ident, name);
        return e;
    }
    fail(p, "expected expression");
    return new_expr(EXPR_INT, t->line);
}

static Expr *parse_postfix(Parser *p) {
    Expr *e = parse_primary(p);
    while (!p->failed) {
        if (match(p, TOK_LBRACKET)) {
            Expr *idx = parse_expr(p);
            expect(p, TOK_RBRACKET, "expected ']'");
            Expr *ie = new_expr(EXPR_INDEX, e->line);
            ie->u.index.target = e; ie->u.index.index = idx; e = ie;
        } else if (match(p, TOK_DOT)) {
            const Token *m = advance(p);
            char mname[64]; copy_ident(mname, sizeof(mname), m);
            if (match(p, TOK_LPAREN)) {
                Expr *me = new_expr(EXPR_METHOD, e->line);
                me->u.method.receiver = e; strcpy(me->u.method.method, mname);
                while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    Expr *arg = parse_expr(p);
                    int n = me->u.method.arg_count;
                    me->u.method.args = (Expr **)realloc(me->u.method.args, (size_t)(n + 1) * sizeof(Expr *));
                    me->u.method.args[n] = arg; me->u.method.arg_count++;
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')' after method args");
                e = me;
            } else {
                Expr *fe = new_expr(EXPR_FIELD, e->line);
                fe->u.field.target = e; strcpy(fe->u.field.field, mname); e = fe;
            }
        } else break;
    }
    return e;
}

static Expr *parse_unary(Parser *p) {
    if (check(p, TOK_MINUS) || check(p, TOK_BANG)) {
        const Token *op = advance(p);
        Expr *e = new_expr(EXPR_UNARY, op->line);
        e->u.unary.op = op->kind; e->u.unary.operand = parse_unary(p);
        return e;
    }
    return parse_postfix(p);
}

static int bin_prec(TokenKind k) {
    switch (k) {
        case TOK_PIPEPIPE: return 1; case TOK_AMPAMP: return 2; case TOK_PIPE: return 3;
        case TOK_CARET: return 4; case TOK_AMP: return 5;
        case TOK_EQEQ: case TOK_BANGEQ: return 6;
        case TOK_LT: case TOK_LTEQ: case TOK_GT: case TOK_GTEQ: return 7;
        case TOK_SHL: case TOK_SHR: return 8;
        case TOK_PLUS: case TOK_MINUS: return 9;
        case TOK_STAR: case TOK_SLASH: case TOK_PERCENT: return 10;
        default: return 0;
    }
}

static Expr *parse_bin(Parser *p, int min_prec) {
    Expr *left = parse_unary(p);
    while (!p->failed) {
        int prec = bin_prec(peek(p)->kind);
        if (prec < min_prec || prec == 0) break;
        const Token *op = advance(p);
        Expr *right = parse_bin(p, prec + 1);
        Expr *b = new_expr(EXPR_BINARY, op->line);
        b->u.binary.op = op->kind; b->u.binary.left = left; b->u.binary.right = right;
        left = b;
    }
    return left;
}

static Expr *parse_expr(Parser *p) { return parse_bin(p, 1); }

static Stmt *parse_stmt(Parser *p) {
    const Token *t = peek(p);
    if (t->kind == TOK_LET || t->kind == TOK_VAR) {
        advance(p);
        Stmt *s = new_stmt(STMT_LET, t->line);
        s->u.let_s.is_mut = (t->kind == TOK_VAR);
        copy_ident(s->u.let_s.name, sizeof(s->u.let_s.name), advance(p));
        if (match(p, TOK_COLON)) { s->u.let_s.has_type = true; s->u.let_s.type = parse_type(p); }
        expect(p, TOK_EQ, "expected '=' in let/var binding");
        s->u.let_s.init = parse_expr(p);
        return s;
    }
    if (t->kind == TOK_IF) {
        advance(p);
        Stmt *s = new_stmt(STMT_IF, t->line);
        s->u.if_s.cond = parse_expr(p);
        parse_block_stmts(p, &s->u.if_s.then_stmts, &s->u.if_s.then_count);
        if (match(p, TOK_ELSE)) {
            if (check(p, TOK_IF)) {
                Stmt *elif = parse_stmt(p);
                s->u.if_s.else_stmts = (Stmt **)malloc(sizeof(Stmt *));
                s->u.if_s.else_stmts[0] = elif; s->u.if_s.else_count = 1;
            } else parse_block_stmts(p, &s->u.if_s.else_stmts, &s->u.if_s.else_count);
        }
        return s;
    }
    if (t->kind == TOK_WHILE) {
        advance(p);
        Stmt *s = new_stmt(STMT_WHILE, t->line);
        s->u.while_s.cond = parse_expr(p);
        parse_block_stmts(p, &s->u.while_s.body, &s->u.while_s.body_count);
        return s;
    }
    if (t->kind == TOK_FOR) {
        advance(p);
        Stmt *s = new_stmt(STMT_FOR, t->line);
        copy_ident(s->u.for_s.var, sizeof(s->u.for_s.var), advance(p));
        expect(p, TOK_IN, "expected 'in' in for loop");
        s->u.for_s.start = parse_expr(p);
        if (match(p, TOK_DOTDOTEQ)) s->u.for_s.inclusive = true;
        else { expect(p, TOK_DOTDOT, "expected '..' or '..=' in for range"); s->u.for_s.inclusive = false; }
        s->u.for_s.end = parse_expr(p);
        parse_block_stmts(p, &s->u.for_s.body, &s->u.for_s.body_count);
        return s;
    }
    if (t->kind == TOK_RETURN) {
        advance(p);
        Stmt *s = new_stmt(STMT_RETURN, t->line);
        if (!check(p, TOK_RBRACE) && !check(p, TOK_SEMI) && !check(p, TOK_EOF)) s->u.ret.value = parse_expr(p);
        return s;
    }
    if (t->kind == TOK_BECOME) {
        advance(p);
        Stmt *s = new_stmt(STMT_BECOME, t->line);
        copy_ident(s->u.become.callee, sizeof(s->u.become.callee), advance(p));
        expect(p, TOK_LPAREN, "expected '(' after become target");
        while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
            Expr *arg = parse_expr(p);
            int n = s->u.become.arg_count;
            s->u.become.args = (Expr **)realloc(s->u.become.args, (size_t)(n + 1) * sizeof(Expr *));
            s->u.become.args[n] = arg; s->u.become.arg_count++;
            if (!match(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RPAREN, "expected ')' after become args");
        return s;
    }
    if (t->kind == TOK_WITH) {
        advance(p);
        const Token *head = advance(p);
        char hname[64]; copy_ident(hname, sizeof(hname), head);
        if (strcmp(hname, "Arena") == 0) {
            expect(p, TOK_DOT, "expected '.' after Arena");
            advance(p); expect(p, TOK_LPAREN, "expected '('"); expect(p, TOK_RPAREN, "expected ')'");
            Stmt *s = new_stmt(STMT_WITH_ARENA, t->line);
            parse_block_stmts(p, &s->u.with_s.body, &s->u.with_s.body_count);
            return s;
        } else {
            expect(p, TOK_DOT, "expected '.' after task");
            advance(p); expect(p, TOK_LPAREN, "expected '('");
            int64_t seed = 0;
            if (!check(p, TOK_RPAREN)) {
                if (check(p, TOK_IDENT) && peek_at(p, 1)->kind == TOK_COLON) { advance(p); advance(p); }
                Expr *se = parse_expr(p);
                if (se->kind == EXPR_INT) seed = se->u.int_val;
            }
            expect(p, TOK_RPAREN, "expected ')'");
            Stmt *s = new_stmt(STMT_WITH_DET, t->line);
            s->u.with_s.seed = seed;
            parse_block_stmts(p, &s->u.with_s.body, &s->u.with_s.body_count);
            return s;
        }
    }
    if (t->kind == TOK_ASSERT) { advance(p); Stmt *s = new_stmt(STMT_ASSERT, t->line); s->u.assert_s.cond = parse_expr(p); return s; }
    if (t->kind == TOK_LBRACE) { Stmt *s = new_stmt(STMT_BLOCK, t->line); parse_block_stmts(p, &s->u.block.stmts, &s->u.block.count); return s; }
    if (t->kind == TOK_IDENT) {
        TokenKind nextk = peek_at(p, 1)->kind;
        if (nextk == TOK_EQ || nextk == TOK_PLUSEQ || nextk == TOK_MINUSEQ || nextk == TOK_STAREQ) {
            advance(p); const Token *op = advance(p);
            Stmt *s = new_stmt(STMT_ASSIGN, t->line);
            copy_ident(s->u.assign.name, sizeof(s->u.assign.name), t);
            s->u.assign.op = op->kind; s->u.assign.value = parse_expr(p);
            return s;
        }
        if (nextk == TOK_LBRACKET) {
            size_t save = p->pos;
            advance(p); advance(p);
            Expr *idx = parse_expr(p);
            if (!p->failed && match(p, TOK_RBRACKET) && match(p, TOK_EQ)) {
                Stmt *s = new_stmt(STMT_INDEX_ASSIGN, t->line);
                copy_ident(s->u.idx_assign.name, sizeof(s->u.idx_assign.name), t);
                s->u.idx_assign.index = idx; s->u.idx_assign.value = parse_expr(p);
                return s;
            }
            p->pos = save; p->failed = false;
        }
    }
    Stmt *s = new_stmt(STMT_EXPR, t->line);
    s->u.expr_s.expr = parse_expr(p);
    return s;
}

Program *kf_parse(const TokenVec *tv, char *err_buf, size_t err_cap) {
    Parser p; memset(&p, 0, sizeof(p));
    p.toks = tv->data; p.len = tv->len; p.err = err_buf; p.err_cap = err_cap;
    Program *prog = (Program *)calloc(1, sizeof(Program));

    while (!p.failed && !check(&p, TOK_EOF)) {
        bool is_pub = match(&p, TOK_PUB);
        if (match(&p, TOK_ENUM)) {
            EnumDecl ed; memset(&ed, 0, sizeof(ed));
            copy_ident(ed.name, sizeof(ed.name), advance(&p));
            expect(&p, TOK_LBRACE, "expected '{' in enum");
            while (!p.failed && !check(&p, TOK_RBRACE) && !check(&p, TOK_EOF)) {
                const Token *vt = advance(&p);
                ed.variants = (EnumVariant *)realloc(ed.variants, (size_t)(ed.variant_count + 1) * sizeof(EnumVariant));
                EnumVariant *v = &ed.variants[ed.variant_count++]; memset(v, 0, sizeof(*v));
                copy_ident(v->name, sizeof(v->name), vt);
                if (match(&p, TOK_LPAREN)) {
                    while (!check(&p, TOK_RPAREN) && !check(&p, TOK_EOF)) { parse_type(&p); v->field_count++; if (!match(&p, TOK_COMMA)) break; }
                    expect(&p, TOK_RPAREN, "expected ')'");
                }
                match(&p, TOK_COMMA);
            }
            expect(&p, TOK_RBRACE, "expected '}' closing enum");
            prog->enums = (EnumDecl *)realloc(prog->enums, (size_t)(prog->enum_count + 1) * sizeof(EnumDecl));
            prog->enums[prog->enum_count++] = ed;
            continue;
        }
        if (match(&p, TOK_TEST)) {
            TestDecl td; memset(&td, 0, sizeof(td));
            copy_ident(td.name, sizeof(td.name), advance(&p));
            parse_block_stmts(&p, &td.body, &td.body_count);
            prog->tests = (TestDecl *)realloc(prog->tests, (size_t)(prog->test_count + 1) * sizeof(TestDecl));
            prog->tests[prog->test_count++] = td;
            continue;
        }
        if (match(&p, TOK_FN)) {
            FnDecl fd; memset(&fd, 0, sizeof(fd));
            fd.is_pub = is_pub; fd.ret_type.kind = TY_VOID;
            copy_ident(fd.name, sizeof(fd.name), advance(&p));
            expect(&p, TOK_LPAREN, "expected '(' after fn name");
            while (!p.failed && !check(&p, TOK_RPAREN) && !check(&p, TOK_EOF)) {
                bool is_m = match(&p, TOK_MUT);
                const Token *pt = advance(&p);
                expect(&p, TOK_COLON, "expected ':' after parameter name");
                TypeRef pty = parse_type(&p);
                fd.params = (Param *)realloc(fd.params, (size_t)(fd.param_count + 1) * sizeof(Param));
                Param *pr = &fd.params[fd.param_count++];
                copy_ident(pr->name, sizeof(pr->name), pt); pr->type = pty; pr->is_mut = is_m;
                if (!match(&p, TOK_COMMA)) break;
            }
            expect(&p, TOK_RPAREN, "expected ')' after params");
            if (match(&p, TOK_ARROW)) fd.ret_type = parse_type(&p);
            if (match(&p, TOK_WITH)) { while (!p.failed && !check(&p, TOK_LBRACE) && !check(&p, TOK_EOF)) advance(&p); }
            parse_block_stmts(&p, &fd.body, &fd.body_count);
            prog->fns = (FnDecl *)realloc(prog->fns, (size_t)(prog->fn_count + 1) * sizeof(FnDecl));
            prog->fns[prog->fn_count++] = fd;
            continue;
        }
        fail(&p, "expected top-level declaration (fn, enum, test)");
    }
    if (p.failed) { free(prog); return NULL; }
    return prog;
}

void kf_program_free(Program *p) {
    if (!p) return;
    for (int i = 0; i < p->enum_count; i++) free(p->enums[i].variants);
    free(p->enums);
    for (int i = 0; i < p->fn_count; i++) { free(p->fns[i].params); free(p->fns[i].body); }
    free(p->fns);
    for (int i = 0; i < p->test_count; i++) free(p->tests[i].body);
    free(p->tests);
    free(p);
}
