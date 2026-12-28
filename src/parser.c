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

static const Token *peek(Parser *p) {
    return &p->toks[p->pos < p->len ? p->pos : p->len - 1];
}

static const Token *peek_at(Parser *p, size_t off) {
    size_t idx = p->pos + off;
    return &p->toks[idx < p->len ? idx : p->len - 1];
}

static const Token *advance(Parser *p) {
    const Token *t = peek(p);
    if (p->pos + 1 < p->len) p->pos++;
    return t;
}

static bool check(Parser *p, TokenKind k) {
    return peek(p)->kind == k;
}

static bool match(Parser *p, TokenKind k) {
    if (check(p, k)) {
        advance(p);
        return true;
    }
    return false;
}

static void fail(Parser *p, const char *msg) {
    if (p->failed) return;
    p->failed = true;
    const Token *t = peek(p);
    snprintf(p->err, p->err_cap, "line %d:%d: %s", t->line, t->col, msg);
}

static void expect(Parser *p, TokenKind k, const char *msg) {
    if (!match(p, k)) fail(p, msg);
}

static void copy_ident(char *dst, size_t cap, const Token *t) {
    size_t n = t->len < cap - 1 ? t->len : cap - 1;
    memcpy(dst, t->start, n);
    dst[n] = '\0';
}

static Expr *new_expr(ExprKind k, int line) {
    Expr *e = (Expr *)calloc(1, sizeof(Expr));
    e->kind = k;
    e->line = line;
    return e;
}

static Stmt *new_stmt(StmtKind k, int line) {
    Stmt *s = (Stmt *)calloc(1, sizeof(Stmt));
    s->kind = k;
    s->line = line;
    return s;
}

static Expr *parse_expr(Parser *p);
static Stmt *parse_stmt(Parser *p);

static TypeRef parse_type(Parser *p) {
    TypeRef ty;
    memset(&ty, 0, sizeof(ty));
    ty.mult = MULT_OMEGA;
    if (match(p, TOK_AMP)) {
        BorrowKind bk = match(p, TOK_MUT) ? BORROW_MUT : BORROW_SHARED;
        TypeRef inner = parse_type(p);
        ty.kind = TY_BORROW;
        ty.borrow = bk;
        strcpy(ty.name, inner.name);
        return ty;
    }
    if (match(p, TOK_LBRACKET)) {
        /* Slice type [i64] -> treat as Vec[i64] reference */
        TypeRef inner = parse_type(p);
        (void)inner;
        expect(p, TOK_RBRACKET, "expected ']' in slice type");
        ty.kind = TY_VEC_I64;
        strcpy(ty.name, "Vec[i64]");
        return ty;
    }
    if (!check(p, TOK_IDENT)) {
        fail(p, "expected type name");
        return ty;
    }
    const Token *t = advance(p);
    copy_ident(ty.name, sizeof(ty.name), t);
    if (strcmp(ty.name, "i64") == 0) {
        ty.kind = TY_I64;
    } else if (strcmp(ty.name, "f64") == 0) {
        ty.kind = TY_F64;
    } else if (strcmp(ty.name, "bool") == 0) {
        ty.kind = TY_BOOL;
    } else if (strcmp(ty.name, "str") == 0) {
        ty.kind = TY_STR;
    } else if (strcmp(ty.name, "Bytes") == 0) {
        ty.kind = TY_BYTES;
    } else if (strcmp(ty.name, "Vec") == 0) {
        ty.kind = TY_VEC_I64;
        if (match(p, TOK_LBRACKET)) {
            parse_type(p);
            expect(p, TOK_RBRACKET, "expected ']' after Vec type argument");
        }
    } else {
        ty.kind = TY_ENUM;
    }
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
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            arr = (Stmt **)realloc(arr, (size_t)cap * sizeof(Stmt *));
        }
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
        /* Check for duration suffix like 40.ms or 10_000.ms */
        if (check(p, TOK_DOT) && peek_at(p, 1)->kind == TOK_IDENT &&
            peek_at(p, 1)->len == 2 && memcmp(peek_at(p, 1)->start, "ms", 2) == 0) {
            advance(p);
            advance(p);
            Expr *e = new_expr(EXPR_DURATION_MS, t->line);
            e->u.duration.ms = t->int_val;
            return e;
        }
        Expr *e = new_expr(EXPR_INT, t->line);
        e->u.int_val = t->int_val;
        return e;
    }
    if (t->kind == TOK_FLOAT) {
        advance(p);
        Expr *e = new_expr(EXPR_FLOAT, t->line);
        e->u.float_val = t->float_val;
        return e;
    }
    if (t->kind == TOK_TRUE || t->kind == TOK_FALSE) {
        advance(p);
        Expr *e = new_expr(EXPR_BOOL, t->line);
        e->u.bool_val = (t->kind == TOK_TRUE);
        return e;
    }
    if (t->kind == TOK_STR) {
        advance(p);
        Expr *e = new_expr(EXPR_STR, t->line);
        e->u.str_val = (char *)malloc(t->len + 1);
        memcpy(e->u.str_val, t->start, t->len);
        e->u.str_val[t->len] = '\0';
        return e;
    }
    if (t->kind == TOK_LPAREN) {
        advance(p);
        Expr *e = parse_expr(p);
        expect(p, TOK_RPAREN, "expected ')'");
        return e;
    }
    if (t->kind == TOK_PERFORM) {
        advance(p);
        Expr *e = new_expr(EXPR_PERFORM, t->line);
        const Token *et = advance(p);
        copy_ident(e->u.perform.effect_name, sizeof(e->u.perform.effect_name), et);
        expect(p, TOK_DOT, "expected '.' after effect name in perform");
        const Token *ot = advance(p);
        copy_ident(e->u.perform.op_name, sizeof(e->u.perform.op_name), ot);
        expect(p, TOK_LPAREN, "expected '(' after effect operation");
        while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
            Expr *arg = parse_expr(p);
            int n = e->u.perform.arg_count;
            e->u.perform.args = (Expr **)realloc(e->u.perform.args, (size_t)(n + 1) * sizeof(Expr *));
            e->u.perform.args[n] = arg;
            e->u.perform.arg_count++;
            if (!match(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RPAREN, "expected ')' after perform args");
        return e;
    }
    if (t->kind == TOK_RESUME) {
        advance(p);
        Expr *e = new_expr(EXPR_RESUME, t->line);
        expect(p, TOK_LPAREN, "expected '(' after resume");
        if (!check(p, TOK_RPAREN)) {
            e->u.resume.value = parse_expr(p);
        }
        expect(p, TOK_RPAREN, "expected ')' after resume");
        return e;
    }
    if (t->kind == TOK_MATCH) {
        advance(p);
        Expr *e = new_expr(EXPR_MATCH, t->line);
        e->u.match_expr.scrutinee = parse_expr(p);
        expect(p, TOK_LBRACE, "expected '{' in match");
        MatchArm *arms = NULL;
        int count = 0, cap = 0;
        while (!p->failed && !check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
            if (count == cap) {
                cap = cap ? cap * 2 : 4;
                arms = (MatchArm *)realloc(arms, (size_t)cap * sizeof(MatchArm));
            }
            MatchArm *arm = &arms[count++];
            memset(arm, 0, sizeof(*arm));
            match(p, TOK_DOT);
            const Token *vt = advance(p);
            copy_ident(arm->variant, sizeof(arm->variant), vt);
            if (match(p, TOK_LPAREN)) {
                while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    const Token *bt = advance(p);
                    if (arm->binding_count < 4) {
                        copy_ident(arm->bindings[arm->binding_count++], 64, bt);
                    }
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')' in match pattern");
            }
            expect(p, TOK_FATARROW, "expected '=>' in match arm");
            arm->body = parse_expr(p);
            match(p, TOK_COMMA);
        }
        expect(p, TOK_RBRACE, "expected '}' closing match");
        e->u.match_expr.arms = arms;
        e->u.match_expr.arm_count = count;
        return e;
    }
    if (t->kind == TOK_IDENT) {
        advance(p);
        char name[64];
        copy_ident(name, sizeof(name), t);

        /* Special: task.race({ ... }, { ... }) */
        if (strcmp(name, "task") == 0 && check(p, TOK_DOT) &&
            peek_at(p, 1)->kind == TOK_IDENT &&
            peek_at(p, 1)->len == 4 && memcmp(peek_at(p, 1)->start, "race", 4) == 0) {
            advance(p); /* . */
            advance(p); /* race */
            expect(p, TOK_LPAREN, "expected '(' after task.race");
            Expr *e = new_expr(EXPR_RACE, t->line);
            parse_block_stmts(p, &e->u.race.branch_a, &e->u.race.count_a);
            expect(p, TOK_COMMA, "expected ',' between race branches");
            parse_block_stmts(p, &e->u.race.branch_b, &e->u.race.count_b);
            match(p, TOK_COMMA);
            expect(p, TOK_RPAREN, "expected ')' closing task.race");
            return e;
        }

        /* Module-qualified builtin calls: args.*, str.*, fs.*, sys.*, mem.*, task.* */
        if (check(p, TOK_DOT) && peek_at(p, 1)->kind == TOK_IDENT &&
            peek_at(p, 2)->kind == TOK_LPAREN &&
            (strcmp(name, "args") == 0 || strcmp(name, "str") == 0 ||
             strcmp(name, "fs") == 0 || strcmp(name, "sys") == 0 ||
             strcmp(name, "mem") == 0 || strcmp(name, "task") == 0 ||
             strcmp(name, "hash") == 0 || strcmp(name, "enc") == 0 ||
             strcmp(name, "crypto") == 0 || strcmp(name, "sort") == 0 ||
             strcmp(name, "json") == 0)) {
            advance(p); /* . */
            const Token *m = advance(p);
            char member[64];
            copy_ident(member, sizeof(member), m);
            Expr *e = new_expr(EXPR_CALL, t->line);
            snprintf(e->u.call.callee, sizeof(e->u.call.callee), "%s.%s", name, member);
            expect(p, TOK_LPAREN, "expected '(' in module call");
            while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                bool is_m = match(p, TOK_MUT);
                Expr *arg = parse_expr(p);
                int n = e->u.call.arg_count;
                e->u.call.args = (Expr **)realloc(e->u.call.args, (size_t)(n + 1) * sizeof(Expr *));
                e->u.call.arg_mut = (bool *)realloc(e->u.call.arg_mut, (size_t)(n + 1) * sizeof(bool));
                e->u.call.args[n] = arg;
                e->u.call.arg_mut[n] = is_m;
                e->u.call.arg_count++;
                if (!match(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, "expected ')'");
            return e;
        }

        /* Enum / static impl call: Type.Variant(...) (Upper) or Type.method(...) (lower) */
        if (check(p, TOK_DOT) && peek_at(p, 1)->kind == TOK_IDENT &&
            (name[0] >= 'A' && name[0] <= 'Z')) {
            advance(p); /* . */
            const Token *m = advance(p);
            char member[64];
            copy_ident(member, sizeof(member), m);

            if (member[0] >= 'a' && member[0] <= 'z') {
                Expr *e = new_expr(EXPR_CALL, t->line);
                snprintf(e->u.call.callee, sizeof(e->u.call.callee), "%s.%s", name, member);
                expect(p, TOK_LPAREN, "expected '(' in static method call");
                while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    bool is_m = match(p, TOK_MUT);
                    Expr *arg = parse_expr(p);
                    int n = e->u.call.arg_count;
                    e->u.call.args = (Expr **)realloc(e->u.call.args, (size_t)(n + 1) * sizeof(Expr *));
                    e->u.call.arg_mut = (bool *)realloc(e->u.call.arg_mut, (size_t)(n + 1) * sizeof(bool));
                    e->u.call.args[n] = arg;
                    e->u.call.arg_mut[n] = is_m;
                    e->u.call.arg_count++;
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')'");
                return e;
            }

            /* Enum variant constructor: Tree.Leaf or Tree.Node(l, r) */
            Expr *e = new_expr(EXPR_ENUM_VARIANT, t->line);
            strcpy(e->u.enum_v.enum_name, name);
            strcpy(e->u.enum_v.variant, member);
            if (match(p, TOK_LPAREN)) {
                while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    Expr *arg = parse_expr(p);
                    int n = e->u.enum_v.arg_count;
                    e->u.enum_v.args = (Expr **)realloc(e->u.enum_v.args, (size_t)(n + 1) * sizeof(Expr *));
                    e->u.enum_v.args[n] = arg;
                    e->u.enum_v.arg_count++;
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')' after enum variant args");
            }
            return e;
        }

        /* Struct literal: Name { field: expr, ... } */
        if ((name[0] >= 'A' && name[0] <= 'Z') && check(p, TOK_LBRACE)) {
            advance(p);
            Expr *e = new_expr(EXPR_STRUCT_LIT, t->line);
            strcpy(e->u.struct_lit.struct_name, name);
            while (!p->failed && !check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                const Token *ft = advance(p);
                expect(p, TOK_COLON, "expected ':' in struct literal");
                Expr *fv = parse_expr(p);
                int n = e->u.struct_lit.field_count;
                e->u.struct_lit.fields = (FieldInit *)realloc(e->u.struct_lit.fields, (size_t)(n + 1) * sizeof(FieldInit));
                copy_ident(e->u.struct_lit.fields[n].name, 64, ft);
                e->u.struct_lit.fields[n].value = fv;
                e->u.struct_lit.field_count++;
                if (!match(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RBRACE, "expected '}' closing struct literal");
            return e;
        }

        /* Regular function call: foo(...) */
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
                e->u.call.args[n] = arg;
                e->u.call.arg_mut[n] = is_m;
                e->u.call.arg_count++;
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
            ie->u.index.target = e;
            ie->u.index.index = idx;
            e = ie;
        } else if (match(p, TOK_DOT)) {
            const Token *m = advance(p);
            char mname[64];
            copy_ident(mname, sizeof(mname), m);
            if (match(p, TOK_LPAREN)) {
                Expr *me = new_expr(EXPR_METHOD, e->line);
                me->u.method.receiver = e;
                strcpy(me->u.method.method, mname);
                while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    Expr *arg = parse_expr(p);
                    int n = me->u.method.arg_count;
                    me->u.method.args = (Expr **)realloc(me->u.method.args, (size_t)(n + 1) * sizeof(Expr *));
                    me->u.method.args[n] = arg;
                    me->u.method.arg_count++;
                    if (!match(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')' after method args");
                e = me;
            } else {
                Expr *fe = new_expr(EXPR_FIELD, e->line);
                fe->u.field.target = e;
                strcpy(fe->u.field.field, mname);
                e = fe;
            }
        } else {
            break;
        }
    }
    return e;
}

static Expr *parse_unary(Parser *p) {
    if (check(p, TOK_AMP)) {
        const Token *op = advance(p);
        BorrowKind bk = match(p, TOK_MUT) ? BORROW_MUT : BORROW_SHARED;
        Expr *e = new_expr(EXPR_BORROW, op->line);
        e->u.borrow.kind = bk;
        e->u.borrow.target = parse_postfix(p);
        return e;
    }
    if (check(p, TOK_MINUS) || check(p, TOK_BANG)) {
        const Token *op = advance(p);
        Expr *e = new_expr(EXPR_UNARY, op->line);
        e->u.unary.op = op->kind;
        e->u.unary.operand = parse_unary(p);
        return e;
    }
    return parse_postfix(p);
}

static int bin_prec(TokenKind k) {
    switch (k) {
        case TOK_PIPEPIPE: return 1;
        case TOK_AMPAMP: return 2;
        case TOK_PIPE: return 3;
        case TOK_CARET: return 4;
        case TOK_AMP: return 5;
        case TOK_EQEQ:
        case TOK_BANGEQ: return 6;
        case TOK_LT:
        case TOK_LTEQ:
        case TOK_GT:
        case TOK_GTEQ: return 7;
        case TOK_SHL:
        case TOK_SHR: return 8;
        case TOK_PLUS:
        case TOK_MINUS: return 9;
        case TOK_STAR:
        case TOK_SLASH:
        case TOK_PERCENT: return 10;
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
        b->u.binary.op = op->kind;
        b->u.binary.left = left;
        b->u.binary.right = right;
        left = b;
    }
    return left;
}

static Expr *parse_expr(Parser *p) {
    return parse_bin(p, 1);
}

static Stmt *parse_stmt(Parser *p) {
    const Token *t = peek(p);

    if (t->kind == TOK_LET || t->kind == TOK_VAR) {
        advance(p);
        Stmt *s = new_stmt(STMT_LET, t->line);
        s->u.let_s.mult = MULT_OMEGA;
        if (match(p, TOK_ERASED)) s->u.let_s.mult = MULT_ZERO;
        else if (match(p, TOK_LINEAR)) s->u.let_s.mult = MULT_ONE;
        s->u.let_s.is_mut = (t->kind == TOK_VAR) || match(p, TOK_MUT);
        const Token *nt = advance(p);
        copy_ident(s->u.let_s.name, sizeof(s->u.let_s.name), nt);
        if (match(p, TOK_COLON)) {
            s->u.let_s.has_type = true;
            s->u.let_s.type = parse_type(p);
        }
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
                s->u.if_s.else_stmts[0] = elif;
                s->u.if_s.else_count = 1;
            } else {
                parse_block_stmts(p, &s->u.if_s.else_stmts, &s->u.if_s.else_count);
            }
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
        const Token *vt = advance(p);
        copy_ident(s->u.for_s.var, sizeof(s->u.for_s.var), vt);
        expect(p, TOK_IN, "expected 'in' in for loop");
        s->u.for_s.start = parse_expr(p);
        if (match(p, TOK_DOTDOTEQ)) {
            s->u.for_s.inclusive = true;
        } else {
            expect(p, TOK_DOTDOT, "expected '..' or '..=' in for range");
            s->u.for_s.inclusive = false;
        }
        s->u.for_s.end = parse_expr(p);
        parse_block_stmts(p, &s->u.for_s.body, &s->u.for_s.body_count);
        return s;
    }

    if (t->kind == TOK_RETURN) {
        advance(p);
        Stmt *s = new_stmt(STMT_RETURN, t->line);
        if (!check(p, TOK_RBRACE) && !check(p, TOK_SEMI) && !check(p, TOK_EOF)) {
            s->u.ret.value = parse_expr(p);
        }
        return s;
    }

    if (t->kind == TOK_BREAK) { advance(p); match(p, TOK_SEMI); return new_stmt(STMT_BREAK, t->line); }
    if (t->kind == TOK_CONTINUE) { advance(p); match(p, TOK_SEMI); return new_stmt(STMT_CONTINUE, t->line); }

    if (t->kind == TOK_BECOME) {
        advance(p);
        Stmt *s = new_stmt(STMT_BECOME, t->line);
        const Token *ct = advance(p);
        copy_ident(s->u.become.callee, sizeof(s->u.become.callee), ct);
        expect(p, TOK_LPAREN, "expected '(' after become target");
        while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
            Expr *arg = parse_expr(p);
            int n = s->u.become.arg_count;
            s->u.become.args = (Expr **)realloc(s->u.become.args, (size_t)(n + 1) * sizeof(Expr *));
            s->u.become.args[n] = arg;
            s->u.become.arg_count++;
            if (!match(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RPAREN, "expected ')' after become args");
        return s;
    }

    if (t->kind == TOK_WITH) {
        advance(p);
        /* Parse either `with Arena.new() { ... }` or `with task.deterministic(seed: 0) { ... }` */
        const Token *head = advance(p);
        char hname[64];
        copy_ident(hname, sizeof(hname), head);
        if (strcmp(hname, "Arena") == 0) {
            expect(p, TOK_DOT, "expected '.' after Arena");
            advance(p); /* new */
            expect(p, TOK_LPAREN, "expected '('");
            expect(p, TOK_RPAREN, "expected ')'");
            Stmt *s = new_stmt(STMT_WITH_ARENA, t->line);
            parse_block_stmts(p, &s->u.with_s.body, &s->u.with_s.body_count);
            return s;
        } else {
            expect(p, TOK_DOT, "expected '.' after task");
            advance(p); /* deterministic */
            expect(p, TOK_LPAREN, "expected '('");
            int64_t seed = 0;
            if (!check(p, TOK_RPAREN)) {
                if (check(p, TOK_IDENT) && peek_at(p, 1)->kind == TOK_COLON) {
                    advance(p); /* seed */
                    advance(p); /* : */
                }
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

    if (t->kind == TOK_ASSERT) {
        advance(p);
        Stmt *s = new_stmt(STMT_ASSERT, t->line);
        s->u.assert_s.cond = parse_expr(p);
        return s;
    }

    if (t->kind == TOK_ASSERT_EQ) {
        advance(p);
        expect(p, TOK_LPAREN, "expected '(' after assert_eq");
        Stmt *s = new_stmt(STMT_ASSERT_EQ, t->line);
        s->u.assert_eq_s.lhs = parse_expr(p);
        expect(p, TOK_COMMA, "expected ',' in assert_eq");
        s->u.assert_eq_s.rhs = parse_expr(p);
        expect(p, TOK_RPAREN, "expected ')' closing assert_eq");
        return s;
    }

    if (t->kind == TOK_HANDLE) {
        advance(p);
        Stmt *s = new_stmt(STMT_HANDLE, t->line);
        parse_block_stmts(p, &s->u.handle_s.body, &s->u.handle_s.body_count);
        expect(p, TOK_WITH, "expected 'with' after handle block");
        expect(p, TOK_LBRACE, "expected '{' for handler arms");
        while (!p->failed && !check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
            int n = s->u.handle_s.arm_count;
            s->u.handle_s.arms = (HandleArm *)realloc(s->u.handle_s.arms, (size_t)(n + 1) * sizeof(HandleArm));
            HandleArm *arm = &s->u.handle_s.arms[s->u.handle_s.arm_count++];
            memset(arm, 0, sizeof(*arm));
            if (match(p, TOK_SYNC)) arm->tier = EFF_TIER_SYNC;
            else if (match(p, TOK_ABORT)) arm->tier = EFF_TIER_ABORT;
            else if (match(p, TOK_CTL)) arm->tier = EFF_TIER_CTL;
            else arm->tier = EFF_TIER_SYNC;
            const Token *et = advance(p);
            copy_ident(arm->effect_name, sizeof(arm->effect_name), et);
            expect(p, TOK_DOT, "expected '.' in handler arm");
            const Token *ot = advance(p);
            copy_ident(arm->op_name, sizeof(arm->op_name), ot);
            expect(p, TOK_LPAREN, "expected '(' in handler arm");
            while (!p->failed && !check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                const Token *pt = advance(p);
                if (arm->param_count < KF_MAX_OP_PARAMS) {
                    copy_ident(arm->params[arm->param_count++], 64, pt);
                }
                if (!match(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, "expected ')' in handler arm");
            expect(p, TOK_FATARROW, "expected '=>' in handler arm");
            if (check(p, TOK_LBRACE)) {
                parse_block_stmts(p, &arm->body, &arm->body_count);
            } else {
                arm->expr_body = parse_expr(p);
            }
            match(p, TOK_COMMA);
        }
        expect(p, TOK_RBRACE, "expected '}' closing handle with");
        return s;
    }

    if (t->kind == TOK_LBRACE) {
        Stmt *s = new_stmt(STMT_BLOCK, t->line);
        parse_block_stmts(p, &s->u.block.stmts, &s->u.block.count);
        return s;
    }

    /* Assignment or index assignment or expression statement */
    if (t->kind == TOK_IDENT) {
        TokenKind nextk = peek_at(p, 1)->kind;
        if (nextk == TOK_EQ || nextk == TOK_PLUSEQ || nextk == TOK_MINUSEQ || nextk == TOK_STAREQ) {
            advance(p);
            const Token *op = advance(p);
            Stmt *s = new_stmt(STMT_ASSIGN, t->line);
            copy_ident(s->u.assign.name, sizeof(s->u.assign.name), t);
            s->u.assign.op = op->kind;
            s->u.assign.value = parse_expr(p);
            return s;
        }
        if (nextk == TOK_DOT && peek_at(p, 2)->kind == TOK_IDENT) {
            TokenKind opk = peek_at(p, 3)->kind;
            if (opk == TOK_EQ || opk == TOK_PLUSEQ || opk == TOK_MINUSEQ || opk == TOK_STAREQ) {
                advance(p);
                advance(p);
                const Token *ft = advance(p);
                const Token *op = advance(p);
                Stmt *s = new_stmt(STMT_FIELD_ASSIGN, t->line);
                copy_ident(s->u.field_assign.name, sizeof(s->u.field_assign.name), t);
                copy_ident(s->u.field_assign.field, sizeof(s->u.field_assign.field), ft);
                s->u.field_assign.op = op->kind;
                s->u.field_assign.value = parse_expr(p);
                return s;
            }
        }
        if (nextk == TOK_LBRACKET) {
            /* Look ahead to see if a[idx] = val */
            size_t save = p->pos;
            advance(p); /* ident */
            advance(p); /* [ */
            Expr *idx = parse_expr(p);
            if (!p->failed && match(p, TOK_RBRACKET) && match(p, TOK_EQ)) {
                Stmt *s = new_stmt(STMT_INDEX_ASSIGN, t->line);
                copy_ident(s->u.idx_assign.name, sizeof(s->u.idx_assign.name), t);
                s->u.idx_assign.index = idx;
                s->u.idx_assign.value = parse_expr(p);
                return s;
            }
            p->pos = save;
            p->failed = false;
        }
    }

    Stmt *s = new_stmt(STMT_EXPR, t->line);
    s->u.expr_s.expr = parse_expr(p);
    return s;
}

Program *kf_parse(const TokenVec *tv, char *err_buf, size_t err_cap) {
    Parser p;
    memset(&p, 0, sizeof(p));
    p.toks = tv->data;
    p.len = tv->len;
    p.err = err_buf;
    p.err_cap = err_cap;

    Program *prog = (Program *)calloc(1, sizeof(Program));

    while (!p.failed && !check(&p, TOK_EOF)) {
        if (match(&p, TOK_USE)) {
            UseDecl ud;
            memset(&ud, 0, sizeof(ud));
            ud.line = peek(&p)->line;
            while (!p.failed && (check(&p, TOK_IDENT) || check(&p, TOK_DOT))) {
                const Token *ut = advance(&p);
                size_t cur = strlen(ud.module_path);
                if (cur + ut->len + 1 < sizeof(ud.module_path)) {
                    memcpy(ud.module_path + cur, ut->start, ut->len);
                    ud.module_path[cur + ut->len] = '\0';
                }
            }
            if (match(&p, TOK_LBRACE)) {
                while (!p.failed && !check(&p, TOK_RBRACE) && !check(&p, TOK_EOF)) {
                    advance(&p);
                }
                match(&p, TOK_RBRACE);
            }
            match(&p, TOK_SEMI);
            prog->uses = (UseDecl *)realloc(prog->uses, (size_t)(prog->use_count + 1) * sizeof(UseDecl));
            prog->uses[prog->use_count++] = ud;
            continue;
        }

        bool is_pub = match(&p, TOK_PUB);
        ResourceKind res_kind = RES_COPY;
        if (match(&p, TOK_LINEAR)) res_kind = RES_LINEAR;
        else if (match(&p, TOK_AFFINE)) res_kind = RES_AFFINE;

        if (match(&p, TOK_IMPL)) {
            const Token *tt = advance(&p);
            char type_name[64];
            copy_ident(type_name, sizeof(type_name), tt);
            expect(&p, TOK_LBRACE, "expected '{' in impl block");
            while (!p.failed && !check(&p, TOK_RBRACE) && !check(&p, TOK_EOF)) {
                bool m_pub = match(&p, TOK_PUB);
                if (!match(&p, TOK_FN)) {
                    fail(&p, "expected 'fn' inside impl block");
                    break;
                }
                FnDecl fd;
                memset(&fd, 0, sizeof(fd));
                fd.is_pub = m_pub;
                fd.ret_type.kind = TY_VOID;
                const Token *nt = advance(&p);
                char mname[64];
                copy_ident(mname, sizeof(mname), nt);
                snprintf(fd.name, sizeof(fd.name), "%s__%s", type_name, mname);
                expect(&p, TOK_LPAREN, "expected '(' after impl method name");
                while (!p.failed && !check(&p, TOK_RPAREN) && !check(&p, TOK_EOF)) {
                    Multiplicity pm = MULT_OMEGA;
                    if (match(&p, TOK_ERASED)) pm = MULT_ZERO;
                    else if (match(&p, TOK_LINEAR)) pm = MULT_ONE;
                    BorrowKind bk = BORROW_NONE;
                    if (match(&p, TOK_AMP)) {
                        bk = match(&p, TOK_MUT) ? BORROW_MUT : BORROW_SHARED;
                    }
                    bool is_m = match(&p, TOK_MUT);
                    const Token *pt = advance(&p);
                    char pname[64];
                    copy_ident(pname, sizeof(pname), pt);
                    TypeRef pty;
                    memset(&pty, 0, sizeof(pty));
                    if (strcmp(pname, "self") == 0 && !check(&p, TOK_COLON)) {
                        pty.kind = TY_STRUCT;
                        strcpy(pty.name, type_name);
                        pty.borrow = bk;
                        pty.mult = pm;
                    } else {
                        expect(&p, TOK_COLON, "expected ':' after parameter name");
                        pty = parse_type(&p);
                    }
                    fd.params = (Param *)realloc(fd.params, (size_t)(fd.param_count + 1) * sizeof(Param));
                    Param *pr = &fd.params[fd.param_count++];
                    memset(pr, 0, sizeof(*pr));
                    strcpy(pr->name, pname);
                    pr->type = pty;
                    pr->is_mut = is_m || (bk == BORROW_MUT);
                    pr->mult = pm;
                    if (!match(&p, TOK_COMMA)) break;
                }
                expect(&p, TOK_RPAREN, "expected ')' after impl method params");
                if (match(&p, TOK_ARROW)) {
                    fd.ret_type = parse_type(&p);
                }
                if (match(&p, TOK_WITH)) {
                    while (!p.failed && !check(&p, TOK_LBRACE) && !check(&p, TOK_EOF)) {
                        if (match(&p, TOK_DOTDOT)) {
                            fd.declared_effects.is_open = true;
                            if (check(&p, TOK_IDENT)) copy_ident(fd.declared_effects.row_var, 64, advance(&p));
                        } else if (check(&p, TOK_IDENT)) {
                            char ename[64] = {0};
                            copy_ident(ename, sizeof(ename), advance(&p));
                            if (fd.declared_effects.count < KF_MAX_EFFECT_ROW) {
                                strcpy(fd.declared_effects.names[fd.declared_effects.count++], ename);
                            }
                        } else {
                            advance(&p);
                        }
                        match(&p, TOK_PLUS);
                    }
                }
                parse_block_stmts(&p, &fd.body, &fd.body_count);
                prog->fns = (FnDecl *)realloc(prog->fns, (size_t)(prog->fn_count + 1) * sizeof(FnDecl));
                prog->fns[prog->fn_count++] = fd;
            }
            expect(&p, TOK_RBRACE, "expected '}' closing impl block");
            continue;
        }

        if (match(&p, TOK_STRUCT)) {
            StructDecl sd;
            memset(&sd, 0, sizeof(sd));
            sd.is_pub = is_pub;
            sd.resource = res_kind;
            sd.line = peek(&p)->line;
            const Token *nt = advance(&p);
            copy_ident(sd.name, sizeof(sd.name), nt);
            expect(&p, TOK_LBRACE, "expected '{' in struct");
            while (!p.failed && !check(&p, TOK_RBRACE) && !check(&p, TOK_EOF)) {
                Multiplicity fm = MULT_OMEGA;
                if (match(&p, TOK_ERASED)) fm = MULT_ZERO;
                else if (match(&p, TOK_LINEAR)) fm = MULT_ONE;
                const Token *ft = advance(&p);
                expect(&p, TOK_COLON, "expected ':' after struct field");
                TypeRef fty = parse_type(&p);
                sd.fields = (StructField *)realloc(sd.fields, (size_t)(sd.field_count + 1) * sizeof(StructField));
                StructField *sf = &sd.fields[sd.field_count++];
                memset(sf, 0, sizeof(*sf));
                copy_ident(sf->name, sizeof(sf->name), ft);
                sf->type = fty;
                sf->mult = fm;
                match(&p, TOK_COMMA);
            }
            expect(&p, TOK_RBRACE, "expected '}' closing struct");
            prog->structs = (StructDecl *)realloc(prog->structs, (size_t)(prog->struct_count + 1) * sizeof(StructDecl));
            prog->structs[prog->struct_count++] = sd;
            continue;
        }

        if (match(&p, TOK_EFFECT)) {
            EffectDecl ed;
            memset(&ed, 0, sizeof(ed));
            ed.is_pub = is_pub;
            ed.line = peek(&p)->line;
            const Token *nt = advance(&p);
            copy_ident(ed.name, sizeof(ed.name), nt);
            expect(&p, TOK_LBRACE, "expected '{' in effect");
            while (!p.failed && !check(&p, TOK_RBRACE) && !check(&p, TOK_EOF)) {
                if (ed.op_count >= KF_MAX_EFFECT_OPS) break;
                EffectOpDecl *op = &ed.ops[ed.op_count++];
                memset(op, 0, sizeof(*op));
                if (match(&p, TOK_SYNC)) { op->tier = EFF_TIER_SYNC; op->resume_mult = MULT_ONE; }
                else if (match(&p, TOK_ABORT)) { op->tier = EFF_TIER_ABORT; op->resume_mult = MULT_ZERO; }
                else if (match(&p, TOK_CTL)) { op->tier = EFF_TIER_CTL; op->resume_mult = MULT_ONE; }
                else { op->tier = EFF_TIER_SYNC; op->resume_mult = MULT_ONE; }
                const Token *ot = advance(&p);
                copy_ident(op->name, sizeof(op->name), ot);
                expect(&p, TOK_LPAREN, "expected '(' in effect op");
                while (!p.failed && !check(&p, TOK_RPAREN) && !check(&p, TOK_EOF)) {
                    const Token *pt = advance(&p);
                    expect(&p, TOK_COLON, "expected ':' in effect op param");
                    TypeRef pty = parse_type(&p);
                    if (op->param_count < KF_MAX_OP_PARAMS) {
                        copy_ident(op->params[op->param_count].name, 64, pt);
                        op->params[op->param_count].type = pty;
                        op->param_count++;
                    }
                    if (!match(&p, TOK_COMMA)) break;
                }
                expect(&p, TOK_RPAREN, "expected ')' in effect op");
                op->ret_type.kind = TY_VOID;
                if (match(&p, TOK_ARROW)) op->ret_type = parse_type(&p);
                match(&p, TOK_SEMI);
            }
            expect(&p, TOK_RBRACE, "expected '}' closing effect");
            prog->effects = (EffectDecl *)realloc(prog->effects, (size_t)(prog->effect_count + 1) * sizeof(EffectDecl));
            prog->effects[prog->effect_count++] = ed;
            continue;
        }

        if (match(&p, TOK_ENUM)) {
            EnumDecl ed;
            memset(&ed, 0, sizeof(ed));
            ed.is_pub = is_pub;
            ed.resource = res_kind;
            const Token *nt = advance(&p);
            copy_ident(ed.name, sizeof(ed.name), nt);
            expect(&p, TOK_LBRACE, "expected '{' in enum");
            while (!p.failed && !check(&p, TOK_RBRACE) && !check(&p, TOK_EOF)) {
                const Token *vt = advance(&p);
                ed.variants = (EnumVariant *)realloc(ed.variants, (size_t)(ed.variant_count + 1) * sizeof(EnumVariant));
                EnumVariant *v = &ed.variants[ed.variant_count++];
                memset(v, 0, sizeof(*v));
                copy_ident(v->name, sizeof(v->name), vt);
                if (match(&p, TOK_LPAREN)) {
                    while (!check(&p, TOK_RPAREN) && !check(&p, TOK_EOF)) {
                        parse_type(&p);
                        v->field_count++;
                        if (!match(&p, TOK_COMMA)) break;
                    }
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
            TestDecl td;
            memset(&td, 0, sizeof(td));
            const Token *nt = advance(&p);
            copy_ident(td.name, sizeof(td.name), nt);
            parse_block_stmts(&p, &td.body, &td.body_count);
            prog->tests = (TestDecl *)realloc(prog->tests, (size_t)(prog->test_count + 1) * sizeof(TestDecl));
            prog->tests[prog->test_count++] = td;
            continue;
        }

        if (match(&p, TOK_FN)) {
            FnDecl fd;
            memset(&fd, 0, sizeof(fd));
            fd.is_pub = is_pub;
            fd.ret_type.kind = TY_VOID;
            const Token *nt = advance(&p);
            copy_ident(fd.name, sizeof(fd.name), nt);
            expect(&p, TOK_LPAREN, "expected '(' after fn name");
            while (!p.failed && !check(&p, TOK_RPAREN) && !check(&p, TOK_EOF)) {
                Multiplicity pm = MULT_OMEGA;
                if (match(&p, TOK_ERASED)) pm = MULT_ZERO;
                else if (match(&p, TOK_LINEAR)) pm = MULT_ONE;
                bool is_m = match(&p, TOK_MUT);
                const Token *pt = advance(&p);
                expect(&p, TOK_COLON, "expected ':' after parameter name");
                TypeRef pty = parse_type(&p);
                fd.params = (Param *)realloc(fd.params, (size_t)(fd.param_count + 1) * sizeof(Param));
                Param *pr = &fd.params[fd.param_count++];
                memset(pr, 0, sizeof(*pr));
                copy_ident(pr->name, sizeof(pr->name), pt);
                pr->type = pty;
                pr->is_mut = is_m;
                pr->mult = pm;
                if (!match(&p, TOK_COMMA)) break;
            }
            expect(&p, TOK_RPAREN, "expected ')' after params");
            if (match(&p, TOK_ARROW)) {
                fd.ret_type = parse_type(&p);
            }
            /* Optional effect row: `with task.Async + Clock` */
            if (match(&p, TOK_WITH)) {
                while (!p.failed && !check(&p, TOK_LBRACE) && !check(&p, TOK_EOF)) {
                    if (match(&p, TOK_DOTDOT)) {
                        fd.declared_effects.is_open = true;
                        if (check(&p, TOK_IDENT)) {
                            copy_ident(fd.declared_effects.row_var, 64, advance(&p));
                        }
                    } else if (check(&p, TOK_IDENT)) {
                        char ename[64] = {0};
                        const Token *et = advance(&p);
                        copy_ident(ename, sizeof(ename), et);
                        while (match(&p, TOK_DOT) && check(&p, TOK_IDENT)) {
                            const Token *st = advance(&p);
                            size_t cur = strlen(ename);
                            if (cur + 1 + st->len < sizeof(ename)) {
                                ename[cur] = '.';
                                memcpy(ename + cur + 1, st->start, st->len);
                                ename[cur + 1 + st->len] = '\0';
                            }
                        }
                        if (fd.declared_effects.count < KF_MAX_EFFECT_ROW) {
                            strcpy(fd.declared_effects.names[fd.declared_effects.count++], ename);
                        }
                    } else {
                        advance(&p);
                    }
                    match(&p, TOK_PLUS);
                }
            }
            parse_block_stmts(&p, &fd.body, &fd.body_count);
            prog->fns = (FnDecl *)realloc(prog->fns, (size_t)(prog->fn_count + 1) * sizeof(FnDecl));
            prog->fns[prog->fn_count++] = fd;
            continue;
        }

        fail(&p, "expected top-level declaration (fn, enum, test)");
    }

    if (p.failed) {
        free(prog);
        return NULL;
    }
    return prog;
}

void kf_program_free(Program *p) {
    if (!p) return;
    free(p->uses);
    for (int i = 0; i < p->struct_count; i++) free(p->structs[i].fields);
    free(p->structs);
    free(p->effects);
    for (int i = 0; i < p->enum_count; i++) free(p->enums[i].variants);
    free(p->enums);
    for (int i = 0; i < p->fn_count; i++) {
        free(p->fns[i].params);
        free(p->fns[i].body);
    }
    free(p->fns);
    for (int i = 0; i < p->test_count; i++) free(p->tests[i].body);
    free(p->tests);
    free(p);
}
