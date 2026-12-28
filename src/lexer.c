#include "kampfer.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void tv_push(TokenVec *tv, Token t) {
    if (tv->len == tv->cap) {
        tv->cap = tv->cap ? tv->cap * 2 : 256;
        tv->data = (Token *)realloc(tv->data, tv->cap * sizeof(Token));
    }
    tv->data[tv->len++] = t;
}

static TokenKind match_kw(const char *s, size_t len) {
    if (len == 2) {
        if (memcmp(s, "fn", 2) == 0) return TOK_FN;
        if (memcmp(s, "if", 2) == 0) return TOK_IF;
        if (memcmp(s, "in", 2) == 0) return TOK_IN;
    } else if (len == 3) {
        if (memcmp(s, "pub", 3) == 0) return TOK_PUB;
        if (memcmp(s, "let", 3) == 0) return TOK_LET;
        if (memcmp(s, "var", 3) == 0) return TOK_VAR;
        if (memcmp(s, "mut", 3) == 0) return TOK_MUT;
        if (memcmp(s, "for", 3) == 0) return TOK_FOR;
        if (memcmp(s, "use", 3) == 0) return TOK_USE;
        if (memcmp(s, "ctl", 3) == 0) return TOK_CTL;
    } else if (len == 4) {
        if (memcmp(s, "else", 4) == 0) return TOK_ELSE;
        if (memcmp(s, "enum", 4) == 0) return TOK_ENUM;
        if (memcmp(s, "with", 4) == 0) return TOK_WITH;
        if (memcmp(s, "true", 4) == 0) return TOK_TRUE;
        if (memcmp(s, "test", 4) == 0) return TOK_TEST;
        if (memcmp(s, "sync", 4) == 0) return TOK_SYNC;
        if (memcmp(s, "impl", 4) == 0) return TOK_IMPL;
    } else if (len == 5) {
        if (memcmp(s, "while", 5) == 0) return TOK_WHILE;
        if (memcmp(s, "match", 5) == 0) return TOK_MATCH;
        if (memcmp(s, "false", 5) == 0) return TOK_FALSE;
        if (memcmp(s, "abort", 5) == 0) return TOK_ABORT;
        if (memcmp(s, "stage", 5) == 0) return TOK_STAGE;
        if (memcmp(s, "break", 5) == 0) return TOK_BREAK;
    } else if (len == 6) {
        if (memcmp(s, "return", 6) == 0) return TOK_RETURN;
        if (memcmp(s, "become", 6) == 0) return TOK_BECOME;
        if (memcmp(s, "struct", 6) == 0) return TOK_STRUCT;
        if (memcmp(s, "assert", 6) == 0) return TOK_ASSERT;
        if (memcmp(s, "linear", 6) == 0) return TOK_LINEAR;
        if (memcmp(s, "affine", 6) == 0) return TOK_AFFINE;
        if (memcmp(s, "erased", 6) == 0) return TOK_ERASED;
        if (memcmp(s, "effect", 6) == 0) return TOK_EFFECT;
        if (memcmp(s, "handle", 6) == 0) return TOK_HANDLE;
        if (memcmp(s, "resume", 6) == 0) return TOK_RESUME;
    } else if (len == 7) {
        if (memcmp(s, "perform", 7) == 0) return TOK_PERFORM;
    } else if (len == 8) {
        if (memcmp(s, "continue", 8) == 0) return TOK_CONTINUE;
    } else if (len == 9) {
        if (memcmp(s, "assert_eq", 9) == 0) return TOK_ASSERT_EQ;
    }
    return TOK_IDENT;
}

bool kf_lex(const char *src, TokenVec *out, char *err_buf, size_t err_cap) {
    memset(out, 0, sizeof(*out));
    const char *p = src;
    int line = 1;
    int col = 1;

    while (*p) {
        char c = *p;

        /* Whitespace */
        if (c == ' ' || c == '\t' || c == '\r') {
            p++;
            col++;
            continue;
        }
        if (c == '\n') {
            p++;
            line++;
            col = 1;
            continue;
        }

        /* Line comment */
        if (c == '/' && p[1] == '/') {
            p += 2;
            col += 2;
            while (*p && *p != '\n') {
                p++;
                col++;
            }
            continue;
        }

        /* Nestable block comment */
        if (c == '/' && p[1] == '*') {
            int depth = 1;
            p += 2;
            col += 2;
            while (*p && depth > 0) {
                if (*p == '/' && p[1] == '*') {
                    depth++;
                    p += 2;
                    col += 2;
                } else if (*p == '*' && p[1] == '/') {
                    depth--;
                    p += 2;
                    col += 2;
                } else {
                    if (*p == '\n') {
                        line++;
                        col = 1;
                    } else {
                        col++;
                    }
                    p++;
                }
            }
            if (depth > 0) {
                snprintf(err_buf, err_cap, "line %d: unterminated block comment", line);
                return false;
            }
            continue;
        }

        Token tok;
        memset(&tok, 0, sizeof(tok));
        tok.start = p;
        tok.line = line;
        tok.col = col;

        /* Numbers (supports 1_000_000 and 10_000.ms) */
        if (isdigit((unsigned char)c)) {
            int64_t val = 0;
            bool is_float = false;
            while (isdigit((unsigned char)*p) || *p == '_') {
                if (*p != '_') {
                    val = val * 10 + (*p - '0');
                }
                p++;
                col++;
            }
            if (*p == '.' && isdigit((unsigned char)p[1])) {
                is_float = true;
                p++;
                col++;
                while (isdigit((unsigned char)*p) || *p == '_') {
                    p++;
                    col++;
                }
            }
            tok.len = (size_t)(p - tok.start);
            if (is_float) {
                tok.kind = TOK_FLOAT;
                char buf[64];
                size_t bi = 0;
                for (size_t i = 0; i < tok.len && bi < 63; i++) {
                    if (tok.start[i] != '_') buf[bi++] = tok.start[i];
                }
                buf[bi] = '\0';
                tok.float_val = strtod(buf, NULL);
            } else {
                tok.kind = TOK_INT;
                tok.int_val = val;
            }
            tv_push(out, tok);
            continue;
        }

        /* Identifiers / keywords */
        if (isalpha((unsigned char)c) || c == '_') {
            while (isalnum((unsigned char)*p) || *p == '_') {
                p++;
                col++;
            }
            tok.len = (size_t)(p - tok.start);
            tok.kind = match_kw(tok.start, tok.len);
            tv_push(out, tok);
            continue;
        }

        /* String literal */
        if (c == '"') {
            p++;
            col++;
            tok.start = p;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) {
                    p += 2;
                    col += 2;
                } else {
                    if (*p == '\n') {
                        line++;
                        col = 1;
                    } else {
                        col++;
                    }
                    p++;
                }
            }
            if (*p != '"') {
                snprintf(err_buf, err_cap, "line %d: unterminated string", line);
                return false;
            }
            tok.len = (size_t)(p - tok.start);
            tok.kind = TOK_STR;
            p++;
            col++;
            tv_push(out, tok);
            continue;
        }

        /* Multi-char operators */
        if (c == '.' && p[1] == '.' && p[2] == '=') {
            tok.kind = TOK_DOTDOTEQ; tok.len = 3; p += 3; col += 3; tv_push(out, tok); continue;
        }
        if (c == '.' && p[1] == '.') {
            tok.kind = TOK_DOTDOT; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '-' && p[1] == '>') {
            tok.kind = TOK_ARROW; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '=' && p[1] == '>') {
            tok.kind = TOK_FATARROW; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '=' && p[1] == '=') {
            tok.kind = TOK_EQEQ; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '!' && p[1] == '=') {
            tok.kind = TOK_BANGEQ; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '<' && p[1] == '=') {
            tok.kind = TOK_LTEQ; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '>' && p[1] == '=') {
            tok.kind = TOK_GTEQ; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '<' && p[1] == '<') {
            tok.kind = TOK_SHL; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '>' && p[1] == '>') {
            tok.kind = TOK_SHR; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '+' && p[1] == '=') {
            tok.kind = TOK_PLUSEQ; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '-' && p[1] == '=') {
            tok.kind = TOK_MINUSEQ; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '*' && p[1] == '=') {
            tok.kind = TOK_STAREQ; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '&' && p[1] == '&') {
            tok.kind = TOK_AMPAMP; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }
        if (c == '|' && p[1] == '|') {
            tok.kind = TOK_PIPEPIPE; tok.len = 2; p += 2; col += 2; tv_push(out, tok); continue;
        }

        /* Single-char tokens */
        tok.len = 1;
        p++;
        col++;
        switch (c) {
            case '(': tok.kind = TOK_LPAREN; break;
            case ')': tok.kind = TOK_RPAREN; break;
            case '{': tok.kind = TOK_LBRACE; break;
            case '}': tok.kind = TOK_RBRACE; break;
            case '[': tok.kind = TOK_LBRACKET; break;
            case ']': tok.kind = TOK_RBRACKET; break;
            case ',': tok.kind = TOK_COMMA; break;
            case ':': tok.kind = TOK_COLON; break;
            case ';': tok.kind = TOK_SEMI; break;
            case '.': tok.kind = TOK_DOT; break;
            case '+': tok.kind = TOK_PLUS; break;
            case '-': tok.kind = TOK_MINUS; break;
            case '*': tok.kind = TOK_STAR; break;
            case '/': tok.kind = TOK_SLASH; break;
            case '%': tok.kind = TOK_PERCENT; break;
            case '&': tok.kind = TOK_AMP; break;
            case '|': tok.kind = TOK_PIPE; break;
            case '^': tok.kind = TOK_CARET; break;
            case '!': tok.kind = TOK_BANG; break;
            case '=': tok.kind = TOK_EQ; break;
            case '<': tok.kind = TOK_LT; break;
            case '>': tok.kind = TOK_GT; break;
            default:
                snprintf(err_buf, err_cap, "line %d:%d: unexpected character '%c'", line, col, c);
                return false;
        }
        tv_push(out, tok);
    }

    Token eof;
    memset(&eof, 0, sizeof(eof));
    eof.kind = TOK_EOF;
    eof.line = line;
    eof.col = col;
    tv_push(out, eof);
    return true;
}

void kf_tokens_free(TokenVec *tv) {
    free(tv->data);
    tv->data = NULL;
    tv->len = 0;
    tv->cap = 0;
}
