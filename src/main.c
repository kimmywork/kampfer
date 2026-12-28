#define _POSIX_C_SOURCE 200809L
#include "kampfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char *read_file(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    buf[n] = '\0';
    fclose(fp);
    return buf;
}

static void print_usage(void) {
    printf(
        "Kampfer %s — Supercompiling Systems Language (QTT Linear Types, 3-Tier Algebraic Effects, Direct x86-64 ELF)\n\n"
        "Usage:\n"
        "  kampfer build   <file.kf> [-o <out>] [--release] [--no-pe] [--emit-c]\n"
        "  kampfer run     <file.kf> [--no-pe]\n"
        "  kampfer check   <file.kf>\n"
        "  kampfer test    <file.kf>\n"
        "  kampfer inspect <file.kf> [--no-pe]\n"
        "  kampfer fmt     <file.kf>\n"
        "  kampfer doc     <file.kf>\n"
        "  kampfer kmeta   <file.kf>\n"
        "  kampfer --version\n",
        KAMPFER_VERSION
    );
}

static int run_gcc(const char *c_path, const char *out_path, bool release) {
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "gcc %s -march=native -std=c11 -Wall -Wno-unused-function -Wno-unused-value -Wno-return-type -o '%s' '%s'",
             release ? "-O3 -flto -s" : "-O2", out_path, c_path);
    int rc = system(cmd);
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
}

static void print_check_errors(const char *src_path, const TypeCheckResult *tc, const EffectCheckResult *eff) {
    for (int i = 0; i < tc->error_count && i < KF_MAX_DIAGS; i++) {
        fprintf(stderr, "%s:%d: error[%s]: %s\n",
                src_path, tc->errors[i].line, tc->errors[i].code, tc->errors[i].message);
    }
    for (int i = 0; i < eff->error_count && i < KF_MAX_DIAGS; i++) {
        fprintf(stderr, "%s:%d: error[%s]: %s\n",
                src_path, eff->errors[i].line, eff->errors[i].code, eff->errors[i].message);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0) {
        printf("kampfer %s (qtt-linear, algebraic-effects-3tier, bounds-prover, x86_64-elf-direct, zero-gc)\n",
               KAMPFER_VERSION);
        return 0;
    }

    const char *subcmd = argv[1];
    if (argc < 3) {
        print_usage();
        return 1;
    }

    const char *src_path = argv[2];
    const char *out_path = "a.out";
    bool allow_pe = true;
    bool release = false;
    bool emit_c_only = false;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "--no-pe") == 0) {
            allow_pe = false;
        } else if (strcmp(argv[i], "--release") == 0) {
            release = true;
        } else if (strcmp(argv[i], "--emit-c") == 0) {
            emit_c_only = true;
        }
    }

    char *src = read_file(src_path);
    if (!src) {
        fprintf(stderr, "kampfer: cannot read '%s'\n", src_path);
        return 1;
    }

    /* Tooling commands that operate directly on source text */
    if (strcmp(subcmd, "fmt") == 0) {
        char *formatted = NULL;
        bool ok = kf_fmt_source(src, &formatted);
        if (ok && formatted) fputs(formatted, stdout);
        free(formatted);
        free(src);
        return ok ? 0 : 1;
    }

    if (strcmp(subcmd, "doc") == 0) {
        char *md = NULL;
        bool ok = kf_doc_generate(src, src_path, &md);
        if (ok && md) fputs(md, stdout);
        free(md);
        free(src);
        return ok ? 0 : 1;
    }

    char err[512] = {0};
    TokenVec tv;
    if (!kf_lex(src, &tv, err, sizeof(err))) {
        fprintf(stderr, "kampfer: lex error in %s: %s\n", src_path, err);
        free(src);
        return 1;
    }

    Program *prog = kf_parse(&tv, err, sizeof(err));
    if (!prog) {
        fprintf(stderr, "kampfer: parse error in %s: %s\n", src_path, err);
        kf_tokens_free(&tv);
        free(src);
        return 1;
    }

    if (strcmp(subcmd, "kmeta") == 0) {
        kf_emit_kmeta(prog, src_path, stdout);
        kf_program_free(prog);
        kf_tokens_free(&tv);
        free(src);
        return 0;
    }

    if (strcmp(subcmd, "check") == 0) {
        SupercompileResult sc;
        bool ok = kf_supercompile(prog, false, &sc, err, sizeof(err));
        if (!ok || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc);
            kf_program_free(prog);
            kf_tokens_free(&tv);
            free(src);
            return 1;
        }
        printf("ok %s (%d fns, %d structs, %d enums, %d effects, %d tests | linear:%d borrows:%d split:%d fbip:%d | pure:%d sync:%d abort:%d ctl:%d | bounds-elided:%d/%d) in %.3f ms\n",
               src_path, prog->fn_count, prog->struct_count, prog->enum_count, prog->effect_count, prog->test_count,
               sc.tc.linear_checked_count, sc.tc.borrow_checked_count, sc.tc.split_borrow_count, sc.tc.fbip_reuse_count,
               sc.eff.pure_fn_count, sc.eff.tier1_sync_count, sc.eff.tier2_abort_count, sc.eff.tier3_ctl_count,
               sc.bnd.bounds_elided_count, sc.bnd.bounds_total_count, sc.analysis_ms);
        kf_supercompile_free(&sc);
        kf_program_free(prog);
        kf_tokens_free(&tv);
        free(src);
        return 0;
    }

    if (strcmp(subcmd, "inspect") == 0) {
        SupercompileResult sc;
        kf_supercompile(prog, allow_pe, &sc, err, sizeof(err));
        printf("=== Kampfer %s Pipeline (%s) ===\n", KAMPFER_VERSION, src_path);
        printf("%s", sc.pass_log);
        if (!sc.tc.ok || !sc.eff.ok) print_check_errors(src_path, &sc.tc, &sc.eff);
        printf("Analysis + Supercompile time: %.3f ms\n", sc.analysis_ms);
        if (sc.ctfe_succeeded) {
            printf("Residualized stdout (%zu bytes): %s", sc.ctfe_stdout_len, sc.ctfe_stdout);
        }
        kf_supercompile_free(&sc);
        kf_program_free(prog);
        kf_tokens_free(&tv);
        free(src);
        return (sc.tc.ok && sc.eff.ok) ? 0 : 1;
    }

    if (strcmp(subcmd, "test") == 0) {
        SupercompileResult sc;
        if (!kf_supercompile(prog, false, &sc, err, sizeof(err)) || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc);
            kf_program_free(prog);
            kf_tokens_free(&tv);
            free(src);
            return 1;
        }
        char c_tmp[256], bin_tmp[256];
        snprintf(c_tmp, sizeof(c_tmp), "/tmp/kampfer_test_%d.c", (int)getpid());
        snprintf(bin_tmp, sizeof(bin_tmp), "/tmp/kampfer_test_%d.bin", (int)getpid());
        if (!kf_emit_c(prog, &sc, true, c_tmp, err, sizeof(err))) {
            fprintf(stderr, "kampfer: %s\n", err);
            return 1;
        }
        int rc = run_gcc(c_tmp, bin_tmp, false);
        if (rc == 0) {
            rc = system(bin_tmp);
            rc = WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
        }
        unlink(c_tmp);
        unlink(bin_tmp);
        kf_supercompile_free(&sc);
        kf_program_free(prog);
        kf_tokens_free(&tv);
        free(src);
        return rc;
    }

    if (strcmp(subcmd, "build") == 0 || strcmp(subcmd, "run") == 0) {
        bool is_run = (strcmp(subcmd, "run") == 0);
        char run_bin[256];
        if (is_run) {
            snprintf(run_bin, sizeof(run_bin), "/tmp/kampfer_run_%d.bin", (int)getpid());
            out_path = run_bin;
        }

        SupercompileResult sc;
        if (!kf_supercompile(prog, allow_pe, &sc, err, sizeof(err)) || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc);
            kf_program_free(prog);
            kf_tokens_free(&tv);
            free(src);
            return 1;
        }

        int rc = 0;
        if (sc.ctfe_succeeded && !emit_c_only) {
            if (!kf_emit_elf_x64_stdout(out_path, sc.ctfe_stdout, sc.ctfe_stdout_len,
                                        (int)sc.ctfe_exit_code, err, sizeof(err))) {
                fprintf(stderr, "kampfer: ELF emit error: %s\n", err);
                rc = 1;
            }
        } else {
            char c_tmp[256];
            const char *c_dest = emit_c_only ? out_path : c_tmp;
            snprintf(c_tmp, sizeof(c_tmp), "/tmp/kampfer_gen_%d.c", (int)getpid());
            if (!kf_emit_c(prog, &sc, false, c_dest, err, sizeof(err))) {
                fprintf(stderr, "kampfer: C emit error: %s\n", err);
                rc = 1;
            } else if (!emit_c_only) {
                rc = run_gcc(c_dest, out_path, release);
                unlink(c_tmp);
            }
        }

        if (is_run && rc == 0) {
            int run_rc = system(out_path);
            rc = WIFEXITED(run_rc) ? WEXITSTATUS(run_rc) : 1;
            unlink(out_path);
        }

        kf_supercompile_free(&sc);
        kf_program_free(prog);
        kf_tokens_free(&tv);
        free(src);
        return rc;
    }

    fprintf(stderr, "kampfer: unknown command '%s'\n", subcmd);
    print_usage();
    kf_program_free(prog);
    kf_tokens_free(&tv);
    free(src);
    return 1;
}
