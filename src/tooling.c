#define _POSIX_C_SOURCE 200809L
#include "kampfer.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Kampfer 0.2.0 Developer Tooling
 * - kf_fmt_source   : Deterministic 4-space formatter (`kampfer fmt`)
 * - kf_doc_generate : Markdown API doc extractor (`kampfer doc`)
 * - kf_emit_kmeta   : Exported interface + FNV-1a 64-bit early-cutoff ABI hash
 * ========================================================================= */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_append_n(StrBuf *sb, const char *s, size_t n) {
    if (sb->len + n + 1 > sb->cap) {
        size_t ncap = sb->cap ? sb->cap * 2 : 512;
        while (ncap < sb->len + n + 1) ncap *= 2;
        sb->data = (char *)realloc(sb->data, ncap);
        sb->cap = ncap;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append(StrBuf *sb, const char *s) {
    sb_append_n(sb, s, strlen(s));
}

bool kf_fmt_source(const char *src, char **out_formatted) {
    if (!src || !out_formatted) return false;
    StrBuf sb = {0};
    int indent = 0;
    const char *p = src;
    bool prev_blank = false;

    while (*p) {
        const char *line_start = p;
        while (*p && *p != '\n') p++;
        const char *line_end = p;
        if (*p == '\n') p++;

        while (line_start < line_end && (*line_start == ' ' || *line_start == '\t' || *line_start == '\r'))
            line_start++;
        while (line_end > line_start && (line_end[-1] == ' ' || line_end[-1] == '\t' || line_end[-1] == '\r'))
            line_end--;

        size_t len = (size_t)(line_end - line_start);
        if (len == 0) {
            if (!prev_blank && sb.len > 0) sb_append(&sb, "\n");
            prev_blank = true;
            continue;
        }
        prev_blank = false;

        int close_lead = 0;
        if (line_start[0] == '}') close_lead = 1;
        int cur_indent = indent - close_lead;
        if (cur_indent < 0) cur_indent = 0;

        for (int i = 0; i < cur_indent; i++) sb_append(&sb, "    ");
        sb_append_n(&sb, line_start, len);
        sb_append(&sb, "\n");

        /* Update brace nesting outside strings and line comments */
        bool in_str = false;
        for (size_t i = 0; i < len; i++) {
            if (!in_str && i + 1 < len && line_start[i] == '/' && line_start[i + 1] == '/') break;
            if (line_start[i] == '"' && (i == 0 || line_start[i - 1] != '\\')) in_str = !in_str;
            if (!in_str) {
                if (line_start[i] == '{') indent++;
                else if (line_start[i] == '}' && indent > 0) indent--;
            }
        }
    }

    *out_formatted = sb.data ? sb.data : strdup("");
    return true;
}

bool kf_doc_generate(const char *src, const char *module_name, char **out_md) {
    if (!src || !out_md) return false;
    StrBuf sb = {0};
    sb_append(&sb, "# Module `");
    sb_append(&sb, module_name ? module_name : "main");
    sb_append(&sb, "`\n\n");

    StrBuf pending_doc = {0};
    const char *p = src;
    while (*p) {
        const char *ls = p;
        while (*p && *p != '\n') p++;
        const char *le = p;
        if (*p == '\n') p++;

        while (ls < le && (*ls == ' ' || *ls == '\t')) ls++;
        while (le > ls && (le[-1] == ' ' || le[-1] == '\t' || le[-1] == '\r')) le--;
        size_t len = (size_t)(le - ls);

        if (len >= 3 && memcmp(ls, "//!", 3) == 0) {
            const char *txt = ls + 3;
            if (txt < le && *txt == ' ') txt++;
            sb_append_n(&sb, txt, (size_t)(le - txt));
            sb_append(&sb, "\n");
            continue;
        }
        if (len >= 3 && memcmp(ls, "///", 3) == 0) {
            const char *txt = ls + 3;
            if (txt < le && *txt == ' ') txt++;
            sb_append_n(&pending_doc, txt, (size_t)(le - txt));
            sb_append(&pending_doc, "\n");
            continue;
        }
        if (len >= 4 && memcmp(ls, "pub ", 4) == 0) {
            /* Strip trailing '{' from signature */
            const char *sig_end = le;
            while (sig_end > ls && (sig_end[-1] == '{' || sig_end[-1] == ' ')) sig_end--;
            sb_append(&sb, "\n## `");
            sb_append_n(&sb, ls, (size_t)(sig_end - ls));
            sb_append(&sb, "`\n\n");
            if (pending_doc.data && pending_doc.len > 0) {
                sb_append_n(&sb, pending_doc.data, pending_doc.len);
            }
            pending_doc.len = 0;
        } else if (len == 0) {
            pending_doc.len = 0;
        }
    }

    free(pending_doc.data);
    *out_md = sb.data ? sb.data : strdup("");
    return true;
}

static uint64_t fnv1a_update(uint64_t h, const void *data, size_t n) {
    const unsigned char *b = (const unsigned char *)data;
    for (size_t i = 0; i < n; i++) {
        h ^= (uint64_t)b[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t fnv1a_str(uint64_t h, const char *s) {
    return fnv1a_update(h, s, strlen(s) + 1);
}

static const char *ty_str(const TypeRef *t) {
    switch (t->kind) {
        case TY_I64: return "i64";
        case TY_F64: return "f64";
        case TY_BOOL: return "bool";
        case TY_STR: return "str";
        case TY_VOID: return "void";
        case TY_VEC_I64: return "Vec[i64]";
        case TY_BYTES: return "Bytes";
        case TY_BORROW: return t->borrow == BORROW_MUT ? "&mut" : "&";
        default: return t->name[0] ? t->name : "unknown";
    }
}

bool kf_emit_kmeta(const Program *prog, const char *module_name, FILE *out) {
    if (!prog || !out) return false;
    uint64_t abi_hash = 14695981039346656037ULL;
    abi_hash = fnv1a_str(abi_hash, module_name ? module_name : "main");

    for (int i = 0; i < prog->struct_count; i++) {
        const StructDecl *s = &prog->structs[i];
        if (!s->is_pub) continue;
        abi_hash = fnv1a_str(abi_hash, "struct");
        abi_hash = fnv1a_str(abi_hash, s->name);
        abi_hash = fnv1a_update(abi_hash, &s->resource, sizeof(s->resource));
    }
    for (int i = 0; i < prog->effect_count; i++) {
        const EffectDecl *e = &prog->effects[i];
        if (!e->is_pub) continue;
        abi_hash = fnv1a_str(abi_hash, "effect");
        abi_hash = fnv1a_str(abi_hash, e->name);
    }
    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *f = &prog->fns[i];
        if (!f->is_pub) continue;
        abi_hash = fnv1a_str(abi_hash, "fn");
        abi_hash = fnv1a_str(abi_hash, f->name);
        for (int p = 0; p < f->param_count; p++) {
            abi_hash = fnv1a_str(abi_hash, ty_str(&f->params[p].type));
        }
        abi_hash = fnv1a_str(abi_hash, ty_str(&f->ret_type));
        for (int e = 0; e < f->declared_effects.count; e++) {
            abi_hash = fnv1a_str(abi_hash, f->declared_effects.names[e]);
        }
    }

    fprintf(out, "kmeta_version 1\n");
    fprintf(out, "module %s\n", module_name ? module_name : "main");
    fprintf(out, "abi_hash %016llx\n", (unsigned long long)abi_hash);

    for (int i = 0; i < prog->struct_count; i++) {
        const StructDecl *s = &prog->structs[i];
        if (!s->is_pub) continue;
        fprintf(out, "pub %sstruct %s { fields: %d }\n",
                s->resource == RES_LINEAR ? "linear " : (s->resource == RES_AFFINE ? "affine " : ""),
                s->name, s->field_count);
    }
    for (int i = 0; i < prog->effect_count; i++) {
        const EffectDecl *e = &prog->effects[i];
        if (!e->is_pub) continue;
        fprintf(out, "pub effect %s { ops: %d }\n", e->name, e->op_count);
    }
    for (int i = 0; i < prog->fn_count; i++) {
        const FnDecl *f = &prog->fns[i];
        if (!f->is_pub) continue;
        fprintf(out, "pub fn %s(", f->name);
        for (int p = 0; p < f->param_count; p++) {
            if (p > 0) fputs(", ", out);
            fprintf(out, "%s: %s", f->params[p].name, ty_str(&f->params[p].type));
        }
        fprintf(out, ") -> %s", ty_str(&f->ret_type));
        if (f->declared_effects.count > 0) {
            fputs(" with ", out);
            for (int e = 0; e < f->declared_effects.count; e++) {
                if (e > 0) fputs(" + ", out);
                fputs(f->declared_effects.names[e], out);
            }
        }
        fputc('\n', out);
    }
    return true;
}
