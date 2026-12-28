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
        "Kampfer %s — Zero-Cheat Supercompiling Systems Language (LLVM IR, Wasm32, Direct ELF-64, QTT Linear Types, 3-Tier Effects)\n\n"
        "Usage:\n"
        "  kampfer build     <file.kf> [-o <out>] [--release] [--no-pe] [--llvm] [--target wasm32] [--elf-mode compact|clean] [--emit-c]\n"
        "  kampfer emit-llvm <file.kf> [-o <out.ll>]\n"
        "  kampfer run       <file.kf> [--no-pe] [--llvm]\n"
        "  kampfer diff      <file.kf>\n"
        "  kampfer check     <file.kf>\n"
        "  kampfer test      <file.kf>\n"
        "  kampfer inspect   <file.kf> [--no-pe]\n"
        "  kampfer fmt       <file.kf>\n"
        "  kampfer doc       <file.kf>\n"
        "  kampfer kmeta     <file.kf>\n"
        "  kampfer --version\n",
        KAMPFER_VERSION
    );
}

static int run_gcc(const char *c_path, const char *out_path, bool release) {
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "gcc %s -Isrc -march=native -std=c11 -Wall -Wno-unused-function -Wno-unused-value -Wno-return-type -o '%s' '%s'",
             release ? "-O3 -flto -s" : "-O2", out_path, c_path);
    int rc = system(cmd);
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
}

static int run_clang_ir(const char *ll_path, const char *out_path, bool release) {
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "clang -x ir %s -Wno-override-module -o '%s' '%s'",
             release ? "-O3 -march=native -s" : "-O2", out_path, ll_path);
    int rc = system(cmd);
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
}

static char *capture_cmd(const char *cmd, int *out_rc) {
    FILE *fp = popen(cmd, "r");
    if (!fp) { *out_rc = -1; return NULL; }
    size_t cap = 256, len = 0;
    char *buf = (char *)malloc(cap);
    size_t n;
    while ((n = fread(buf + len, 1, cap - len - 1, fp)) > 0) {
        len += n;
        if (len + 1 >= cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
    }
    buf[len] = '\0';
    int st = pclose(fp);
    *out_rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    return buf;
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
        printf("kampfer %s (llvm-ir, wasm32, x86_64-elf-compact-134B, qtt-linear, algebraic-effects-3tier, zero-cheat)\n",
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
    bool use_llvm = false;
    bool target_wasm = false;
    ElfMode elf_mode = ELF_MODE_COMPACT;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "--no-pe") == 0) {
            allow_pe = false;
        } else if (strcmp(argv[i], "--release") == 0) {
            release = true;
        } else if (strcmp(argv[i], "--emit-c") == 0) {
            emit_c_only = true;
        } else if (strcmp(argv[i], "--llvm") == 0) {
            use_llvm = true;
            allow_pe = false;
        } else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) {
            const char *tgt = argv[++i];
            if (strcmp(tgt, "wasm32") == 0 || strcmp(tgt, "wasm") == 0) target_wasm = true;
        } else if (strcmp(argv[i], "--elf-mode") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "clean") == 0) elf_mode = ELF_MODE_CLEAN;
            else elf_mode = ELF_MODE_COMPACT;
        }
    }

    char *src = read_file(src_path);
    if (!src) {
        fprintf(stderr, "kampfer: cannot read '%s'\n", src_path);
        return 1;
    }

    if (strcmp(subcmd, "fmt") == 0) {
        char *formatted = NULL;
        bool ok = kf_fmt_source(src, &formatted);
        if (ok && formatted) fputs(formatted, stdout);
        free(formatted); free(src);
        return ok ? 0 : 1;
    }

    if (strcmp(subcmd, "doc") == 0) {
        char *md = NULL;
        bool ok = kf_doc_generate(src, src_path, &md);
        if (ok && md) fputs(md, stdout);
        free(md); free(src);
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
        kf_tokens_free(&tv); free(src);
        return 1;
    }

    if (strcmp(subcmd, "kmeta") == 0) {
        kf_emit_kmeta(prog, src_path, stdout);
        kf_program_free(prog); kf_tokens_free(&tv); free(src);
        return 0;
    }

    if (strcmp(subcmd, "emit-llvm") == 0) {
        SupercompileResult sc;
        if (!kf_supercompile(prog, false, &sc, err, sizeof(err)) || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
            return 1;
        }
        const char *ll_dest = (strcmp(out_path, "a.out") == 0) ? "out.ll" : out_path;
        bool ok = kf_emit_llvm(prog, &sc, ll_dest, err, sizeof(err));
        if (!ok) fprintf(stderr, "kampfer: LLVM emit error: %s\n", err);
        kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
        return ok ? 0 : 1;
    }

    if (strcmp(subcmd, "check") == 0) {
        SupercompileResult sc;
        bool ok = kf_supercompile(prog, false, &sc, err, sizeof(err));
        if (!ok || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
            return 1;
        }
        printf("ok %s (%d fns, %d structs, %d enums, %d effects, %d tests | linear:%d borrows:%d split:%d fbip:%d | pure:%d sync:%d abort:%d ctl:%d | bounds-elided:%d/%d) in %.3f ms\n",
               src_path, prog->fn_count, prog->struct_count, prog->enum_count, prog->effect_count, prog->test_count,
               sc.tc.linear_checked_count, sc.tc.borrow_checked_count, sc.tc.split_borrow_count, sc.tc.fbip_reuse_count,
               sc.eff.pure_fn_count, sc.eff.tier1_sync_count, sc.eff.tier2_abort_count, sc.eff.tier3_ctl_count,
               sc.bnd.bounds_elided_count, sc.bnd.bounds_total_count, sc.analysis_ms);
        kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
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
            size_t est_compact = (sc.ctfe_stdout_len > 0 && sc.ctfe_stdout_len <= 127 && sc.ctfe_exit_code == 0)
                                 ? (134 + sc.ctfe_stdout_len) : (142 + sc.ctfe_stdout_len);
            printf("Residualized stdout (%zu bytes, ELF compact=%zu B, clean=%zu B): %s",
                   sc.ctfe_stdout_len, est_compact, 142 + sc.ctfe_stdout_len, sc.ctfe_stdout);
        }
        kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
        return (sc.tc.ok && sc.eff.ok) ? 0 : 1;
    }

    if (strcmp(subcmd, "diff") == 0) {
        /* 3-way raw-byte differential equivalence: Micro-ELF vs C11 (--no-pe) vs LLVM IR */
        SupercompileResult sc;
        if (!kf_supercompile(prog, true, &sc, err, sizeof(err)) || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
            return 1;
        }
        int pid = (int)getpid();
        char c_tmp[128], c_bin[128], ll_tmp[128], ll_bin[128], elf_bin[128];
        snprintf(c_tmp, sizeof(c_tmp), "/tmp/kf_diff_%d.c", pid);
        snprintf(c_bin, sizeof(c_bin), "/tmp/kf_diff_%d_c", pid);
        snprintf(ll_tmp, sizeof(ll_tmp), "/tmp/kf_diff_%d.ll", pid);
        snprintf(ll_bin, sizeof(ll_bin), "/tmp/kf_diff_%d_ll", pid);
        snprintf(elf_bin, sizeof(elf_bin), "/tmp/kf_diff_%d_elf", pid);

        kf_emit_c(prog, &sc, false, c_tmp, err, sizeof(err));
        int rc_c = run_gcc(c_tmp, c_bin, false);
        int run_rc_c = -1;
        char *out_c = (rc_c == 0) ? capture_cmd(c_bin, &run_rc_c) : NULL;

        kf_emit_llvm(prog, &sc, ll_tmp, err, sizeof(err));
        int rc_ll = run_clang_ir(ll_tmp, ll_bin, false);
        int run_rc_ll = -1;
        char *out_ll = (rc_ll == 0) ? capture_cmd(ll_bin, &run_rc_ll) : NULL;

        int run_rc_elf = run_rc_c;
        char *out_elf = NULL;
        if (sc.ctfe_succeeded) {
            kf_emit_elf_x64_mode(elf_bin, sc.ctfe_stdout, sc.ctfe_stdout_len, (int)sc.ctfe_exit_code, ELF_MODE_COMPACT, err, sizeof(err));
            out_elf = capture_cmd(elf_bin, &run_rc_elf);
        }

        bool match_ll = (out_c && out_ll && run_rc_c == run_rc_ll && strcmp(out_c, out_ll) == 0);
        bool match_elf = (!sc.ctfe_succeeded) || (out_c && out_elf && run_rc_c == run_rc_elf && strcmp(out_c, out_elf) == 0);
        bool ok = (rc_c == 0 && rc_ll == 0 && match_ll && match_elf);
        printf("%s %s | C11=%s LLVM=%s ELF=%s (rc=%d)\n",
               ok ? "DIFF PASS" : "DIFF FAIL", src_path,
               out_c ? "ok" : "err", match_ll ? "exact" : "MISMATCH",
               sc.ctfe_succeeded ? (match_elf ? "exact" : "MISMATCH") : "n/a", run_rc_c);

        unlink(c_tmp); unlink(c_bin); unlink(ll_tmp); unlink(ll_bin); unlink(elf_bin);
        free(out_c); free(out_ll); free(out_elf);
        kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
        return ok ? 0 : 1;
    }

    if (strcmp(subcmd, "test") == 0) {
        SupercompileResult sc;
        if (!kf_supercompile(prog, false, &sc, err, sizeof(err)) || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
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
        unlink(c_tmp); unlink(bin_tmp);
        kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
        return rc;
    }

    if (strcmp(subcmd, "build") == 0 || strcmp(subcmd, "run") == 0) {
        if (target_wasm) {
            bool ok = kf_emit_wasm(prog, out_path, err, sizeof(err));
            if (!ok) fprintf(stderr, "kampfer: wasm emit error: %s\n", err);
            kf_program_free(prog); kf_tokens_free(&tv); free(src);
            return ok ? 0 : 1;
        }

        bool is_run = (strcmp(subcmd, "run") == 0);
        char run_bin[256];
        if (is_run) {
            snprintf(run_bin, sizeof(run_bin), "/tmp/kampfer_run_%d.bin", (int)getpid());
            out_path = run_bin;
        }

        SupercompileResult sc;
        if (!kf_supercompile(prog, allow_pe, &sc, err, sizeof(err)) || !sc.tc.ok || !sc.eff.ok) {
            print_check_errors(src_path, &sc.tc, &sc.eff);
            kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
            return 1;
        }

        int rc = 0;
        if (sc.ctfe_succeeded && !emit_c_only && !use_llvm) {
            if (!kf_emit_elf_x64_mode(out_path, sc.ctfe_stdout, sc.ctfe_stdout_len,
                                      (int)sc.ctfe_exit_code, elf_mode, err, sizeof(err))) {
                fprintf(stderr, "kampfer: ELF emit error: %s\n", err);
                rc = 1;
            }
        } else if (use_llvm) {
            char ll_tmp[256];
            snprintf(ll_tmp, sizeof(ll_tmp), "/tmp/kampfer_gen_%d.ll", (int)getpid());
            if (!kf_emit_llvm(prog, &sc, ll_tmp, err, sizeof(err))) {
                fprintf(stderr, "kampfer: LLVM emit error: %s\n", err);
                rc = 1;
            } else {
                rc = run_clang_ir(ll_tmp, out_path, release);
                unlink(ll_tmp);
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

        kf_supercompile_free(&sc); kf_program_free(prog); kf_tokens_free(&tv); free(src);
        return rc;
    }

    fprintf(stderr, "kampfer: unknown command '%s'\n", subcmd);
    print_usage();
    kf_program_free(prog); kf_tokens_free(&tv); free(src);
    return 1;
}
