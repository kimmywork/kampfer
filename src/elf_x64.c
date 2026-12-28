#include "kampfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void put_u64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)((v >> (i * 8)) & 0xFF);
    }
}

/*
 * Kampfer 0.3.0 Direct Zero-Libc x86-64 Static ELF-64 Emitter
 *
 * Modes:
 *   ELF_MODE_COMPACT (default): 112 B overlapped Ehdr∩Phdr + 22 B stub = 134 + N bytes
 *       (for 0 < N <= 127, exit_code == 0; falls back to full loop otherwise)
 *   ELF_MODE_CLEAN:             120 B strict gABI Ehdr+Phdr + 22 B stub = 142 + N bytes
 *       (full short-write / EINTR retry loop for N > 127 or exit_code != 0)
 */
bool kf_emit_elf_x64_mode(const char *out_path, const char *stdout_bytes,
                          size_t stdout_len, int exit_code, ElfMode mode,
                          char *err_buf, size_t err_cap) {
    const uint64_t base_vaddr = 0x400000ULL;
    const bool can_tiny = (stdout_len > 0 && stdout_len <= 127 && (exit_code & 0xFF) == 0);
    const bool use_overlap = (mode == ELF_MODE_COMPACT && can_tiny);
    const size_t hdr_size = use_overlap ? 112 : 120;

    uint8_t code[96];
    size_t code_len = 0;

    if (can_tiny) {
        /* 22-byte x86-64 syscall stub: write(1, msg, len); exit(0); */
        uint32_t msg_vaddr = (uint32_t)(base_vaddr + hdr_size + 22);
        /* push 1; pop rax (3B) */
        code[code_len++] = 0x6A; code[code_len++] = 0x01; code[code_len++] = 0x58;
        /* mov edi, eax (2B) */
        code[code_len++] = 0x89; code[code_len++] = 0xC7;
        /* mov esi, msg_vaddr (5B) */
        code[code_len++] = 0xBE; put_u32(code + code_len, msg_vaddr); code_len += 4;
        /* push imm8(stdout_len); pop rdx (3B) */
        code[code_len++] = 0x6A; code[code_len++] = (uint8_t)stdout_len; code[code_len++] = 0x5A;
        /* syscall (2B) */
        code[code_len++] = 0x0F; code[code_len++] = 0x05;
        /* push 60; pop rax (3B) */
        code[code_len++] = 0x6A; code[code_len++] = 0x3C; code[code_len++] = 0x58;
        /* xor edi, edi (2B) */
        code[code_len++] = 0x31; code[code_len++] = 0xFF;
        /* syscall (2B) */
        code[code_len++] = 0x0F; code[code_len++] = 0x05;
    } else if (stdout_len > 0) {
        /* Full short-write / EINTR retry loop for arbitrary payload sizes */
        /* lea rsi, [rip + disp32] */
        code[code_len++] = 0x48; code[code_len++] = 0x8D; code[code_len++] = 0x35;
        size_t disp_patch = code_len;
        put_u32(code + code_len, 0); code_len += 4;
        /* mov edx, stdout_len */
        code[code_len++] = 0xBA; put_u32(code + code_len, (uint32_t)stdout_len); code_len += 4;
        /* loop_top: */
        size_t loop_top = code_len;
        /* mov eax, 1 (SYS_write); mov edi, 1 (stdout); syscall */
        code[code_len++] = 0x6A; code[code_len++] = 0x01; code[code_len++] = 0x58;
        code[code_len++] = 0x89; code[code_len++] = 0xC7;
        code[code_len++] = 0x0F; code[code_len++] = 0x05;
        /* cmp rax, -4 (EINTR); je loop_top */
        code[code_len++] = 0x48; code[code_len++] = 0x83; code[code_len++] = 0xF8; code[code_len++] = 0xFC;
        code[code_len++] = 0x74; { uint8_t rel = (uint8_t)(loop_top - (code_len + 1)); code[code_len++] = rel; }
        /* test rax, rax; jle err_exit */
        code[code_len++] = 0x48; code[code_len++] = 0x85; code[code_len++] = 0xC0;
        code[code_len++] = 0x7E;
        size_t err_jle_patch = code_len++;
        /* add rsi, rax; sub rdx, rax; jnz loop_top */
        code[code_len++] = 0x48; code[code_len++] = 0x01; code[code_len++] = 0xC6;
        code[code_len++] = 0x48; code[code_len++] = 0x29; code[code_len++] = 0xC2;
        code[code_len++] = 0x75; { uint8_t rel = (uint8_t)(loop_top - (code_len + 1)); code[code_len++] = rel; }
        /* normal exit: mov eax, 60; mov edi, exit_code; syscall */
        code[code_len++] = 0x6A; code[code_len++] = 0x3C; code[code_len++] = 0x58;
        code[code_len++] = 0xBF; put_u32(code + code_len, (uint32_t)(exit_code & 0xFF)); code_len += 4;
        code[code_len++] = 0x0F; code[code_len++] = 0x05;
        /* err_exit: mov eax, 60; mov edi, 1; syscall */
        size_t err_label = code_len;
        code[err_jle_patch] = (uint8_t)(err_label - (err_jle_patch + 1));
        code[code_len++] = 0x6A; code[code_len++] = 0x3C; code[code_len++] = 0x58;
        code[code_len++] = 0x6A; code[code_len++] = 0x01; code[code_len++] = 0x5F;
        code[code_len++] = 0x0F; code[code_len++] = 0x05;

        uint32_t rip_after_lea = (uint32_t)(disp_patch + 4);
        put_u32(code + disp_patch, (uint32_t)(code_len - rip_after_lea));
    } else {
        /* Empty stdout: exit(exit_code) */
        code[code_len++] = 0x6A; code[code_len++] = 0x3C; code[code_len++] = 0x58;
        code[code_len++] = 0xBF; put_u32(code + code_len, (uint32_t)(exit_code & 0xFF)); code_len += 4;
        code[code_len++] = 0x0F; code[code_len++] = 0x05;
    }

    size_t total_size = hdr_size + code_len + stdout_len;
    uint8_t *buf = (uint8_t *)calloc(1, total_size);
    if (!buf) {
        snprintf(err_buf, err_cap, "out of memory allocating ELF buffer");
        return false;
    }

    /* ELF64 Header */
    buf[0] = 0x7F; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2;    /* ELFCLASS64 */
    buf[5] = 1;    /* ELFDATA2LSB */
    buf[6] = 1;    /* EV_CURRENT */
    buf[7] = 0;    /* ELFOSABI_NONE */
    put_u16(buf + 16, 2);                      /* e_type = ET_EXEC */
    put_u16(buf + 18, 62);                     /* e_machine = EM_X86_64 */
    put_u32(buf + 20, 1);                      /* e_version */
    put_u64(buf + 24, base_vaddr + hdr_size);  /* e_entry */
    put_u64(buf + 32, use_overlap ? 56 : 64);  /* e_phoff */
    put_u64(buf + 40, 0);                      /* e_shoff */
    put_u32(buf + 48, 0);                      /* e_flags */
    put_u16(buf + 52, 64);                     /* e_ehsize */
    put_u16(buf + 54, 56);                     /* e_phentsize */
    put_u16(buf + 56, 1);                      /* e_phnum (= p_type low 16 bits in overlap!) */
    put_u16(buf + 58, 0);                      /* e_shentsize (= p_type high 16 bits = 0) */
    put_u16(buf + 60, use_overlap ? 5 : 0);    /* e_shnum (= p_flags=5 in overlap, ignored since e_shoff==0) */
    put_u16(buf + 62, 0);                      /* e_shstrndx */

    /* Program Header (PT_LOAD) */
    uint8_t *ph = buf + (use_overlap ? 56 : 64);
    put_u32(ph + 0, 1);            /* p_type = PT_LOAD */
    put_u32(ph + 4, 5);            /* p_flags = PF_R | PF_X */
    put_u64(ph + 8, 0);            /* p_offset */
    put_u64(ph + 16, base_vaddr);  /* p_vaddr */
    put_u64(ph + 24, base_vaddr);  /* p_paddr */
    put_u64(ph + 32, total_size);  /* p_filesz */
    put_u64(ph + 40, total_size);  /* p_memsz */
    put_u64(ph + 48, 0x1000);      /* p_align */

    memcpy(buf + hdr_size, code, code_len);
    if (stdout_len > 0) {
        memcpy(buf + hdr_size + code_len, stdout_bytes, stdout_len);
    }

    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        free(buf);
        snprintf(err_buf, err_cap, "failed to open '%s' for writing", out_path);
        return false;
    }
    size_t written = fwrite(buf, 1, total_size, fp);
    fclose(fp);
    free(buf);

    if (written != total_size) {
        snprintf(err_buf, err_cap, "short write to '%s'", out_path);
        return false;
    }
    chmod(out_path, 0755);
    return true;
}

bool kf_emit_elf_x64_stdout(const char *out_path, const char *stdout_bytes,
                            size_t stdout_len, int exit_code,
                            char *err_buf, size_t err_cap) {
    return kf_emit_elf_x64_mode(out_path, stdout_bytes, stdout_len, exit_code,
                                ELF_MODE_COMPACT, err_buf, err_cap);
}
