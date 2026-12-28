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

bool kf_emit_elf_x64_stdout(const char *out_path, const char *stdout_bytes,
                            size_t stdout_len, int exit_code,
                            char *err_buf, size_t err_cap) {
    const uint64_t base_vaddr = 0x400000ULL;
    const size_t ehdr_size = 64;
    const size_t phdr_size = 56;
    const size_t hdr_size = ehdr_size + phdr_size;

    uint8_t code[64];
    size_t code_len = 0;

    if (stdout_len > 0) {
        code[code_len++] = 0xB8;
        put_u32(code + code_len, 1); code_len += 4;
        code[code_len++] = 0xBF;
        put_u32(code + code_len, 1); code_len += 4;
        code[code_len++] = 0x48;
        code[code_len++] = 0x8D;
        code[code_len++] = 0x35;
        size_t disp_patch = code_len;
        put_u32(code + code_len, 0); code_len += 4;
        code[code_len++] = 0xBA;
        put_u32(code + code_len, (uint32_t)stdout_len); code_len += 4;
        code[code_len++] = 0x0F;
        code[code_len++] = 0x05;

        code[code_len++] = 0xB8;
        put_u32(code + code_len, 60); code_len += 4;
        code[code_len++] = 0xBF;
        put_u32(code + code_len, (uint32_t)exit_code); code_len += 4;
        code[code_len++] = 0x0F;
        code[code_len++] = 0x05;

        uint32_t rip_after_lea = (uint32_t)(disp_patch + 4);
        uint32_t disp = (uint32_t)(code_len - rip_after_lea);
        put_u32(code + disp_patch, disp);
    } else {
        code[code_len++] = 0xB8;
        put_u32(code + code_len, 60); code_len += 4;
        code[code_len++] = 0xBF;
        put_u32(code + code_len, (uint32_t)exit_code); code_len += 4;
        code[code_len++] = 0x0F;
        code[code_len++] = 0x05;
    }

    size_t total_size = hdr_size + code_len + stdout_len;
    uint8_t *buf = (uint8_t *)calloc(1, total_size);
    if (!buf) {
        snprintf(err_buf, err_cap, "out of memory allocating ELF buffer");
        return false;
    }

    buf[0] = 0x7F; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2; buf[5] = 1; buf[6] = 1; buf[7] = 0;
    put_u16(buf + 16, 2);
    put_u16(buf + 18, 62);
    put_u32(buf + 20, 1);
    put_u64(buf + 24, base_vaddr + hdr_size);
    put_u64(buf + 32, ehdr_size);
    put_u64(buf + 40, 0);
    put_u32(buf + 48, 0);
    put_u16(buf + 52, (uint16_t)ehdr_size);
    put_u16(buf + 54, (uint16_t)phdr_size);
    put_u16(buf + 56, 1);
    put_u16(buf + 58, 0);
    put_u16(buf + 60, 0);
    put_u16(buf + 62, 0);

    uint8_t *ph = buf + ehdr_size;
    put_u32(ph + 0, 1);
    put_u32(ph + 4, 5);
    put_u64(ph + 8, 0);
    put_u64(ph + 16, base_vaddr);
    put_u64(ph + 24, base_vaddr);
    put_u64(ph + 32, total_size);
    put_u64(ph + 40, total_size);
    put_u64(ph + 48, 0x1000);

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
