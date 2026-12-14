/*
 * Minimal DXBC (shader model 4/5) pixel-shader patcher.
 *
 * Problem: some of the game's pixel shaders turn SV_Position (which is in
 * real render-target pixels) into texture coordinates using a constant screen
 * size of 1360x768. When the target is scaled 2.82x, those coordinates run
 * 2.82x too far and the image tiles.
 *
 * Fix: make a copy of such a shader where every arithmetic read of the
 * SV_Position register goes through a temp holding SV_Position * (1/sx, 1/sy).
 * Reads by ld / ld_ms / ftoi / ftou (integer texel fetches, which are already
 * correct on scaled textures) keep the real position.
 */
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include "dxbc.h"

/* ---------------------------------------------------------------- checksum */
/* DXBC uses MD5's compression function with its own padding scheme. */

static void md5_block(uint32_t s[4], const uint32_t x[16])
{
    static const uint32_t K[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
    static const int R[64] = { 7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20, 4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16)      { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d;          g = (3 * i + 5) & 15; }
        else             { f = c ^ (b | ~d);       g = (7 * i) & 15; }
        uint32_t t = d; d = c; c = b;
        uint32_t v = a + f + K[i] + x[g];
        b = b + ((v << R[i]) | (v >> (32 - R[i])));
        a = t;
    }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
}

void dxbc_checksum(const uint8_t *blob, uint32_t size, uint32_t out[4])
{
    const uint8_t *p = blob + 20;
    uint32_t len = size - 20, bits = len * 8, bits2 = (bits >> 2) | 1;
    uint32_t s[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    uint32_t blk[16];
    uint32_t full = len & ~63u, rem = len & 63;
    for (uint32_t i = 0; i < full; i += 64) { memcpy(blk, p + i, 64); md5_block(s, blk); }
    uint8_t *b = (uint8_t*)blk;
    if (rem >= 56) {
        memset(blk, 0, 64);
        memcpy(b, p + full, rem);
        b[rem] = 0x80;
        md5_block(s, blk);
        memset(blk, 0, 64);
        blk[0] = bits; blk[15] = bits2;
        md5_block(s, blk);
    } else {
        memset(blk, 0, 64);
        blk[0] = bits;
        memcpy(b + 4, p + full, rem);
        b[4 + rem] = 0x80;
        blk[15] = bits2;
        md5_block(s, blk);
    }
    memcpy(out, s, 16);
}

/* ---------------------------------------------------------------- parsing */

#define OP_FTOI 27
#define OP_FTOU 28
#define OP_LD 45
#define OP_LD_MS 46
#define OP_CUSTOMDATA 53
#define OP_MOV 54
#define OP_MUL 56
#define OP_DCL_TEMPS 104

static int is_decl(uint32_t op)
{
    return (op >= 88 && op <= 106) || (op >= 143 && op <= 163) || op == OP_CUSTOMDATA;
}

static const uint8_t *find_chunk(const uint8_t *blob, uint32_t size, const char *tag, uint32_t *csize)
{
    uint32_t n = *(const uint32_t*)(blob + 28);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t off = ((const uint32_t*)(blob + 32))[i];
        if (off + 8 > size) return NULL;
        if (!memcmp(blob + off, tag, 4)) { *csize = *(const uint32_t*)(blob + off + 4); return blob + off + 8; }
    }
    return NULL;
}

/* Walk one operand starting at t[i]; returns index after it, or -1.
 * If rewrite is set and the operand is input register `reg` (1-D, immediate
 * index), turn it into temp register `tmp`. */
static int walk_operand(uint32_t *t, int i, int end, int rewrite, uint32_t reg, uint32_t tmp, int *hits)
{
    if (i >= end) return -1;
    int optok = i;
    uint32_t tok = t[i++];
    uint32_t ncomp = tok & 3, type = (tok >> 12) & 0xff, dim = (tok >> 20) & 3;
    if (tok & 0x80000000u) { /* extended operand tokens */
        uint32_t e;
        do { if (i >= end) return -1; e = t[i++]; } while (e & 0x80000000u);
    }
    if (type == 4 || type == 5) { /* immediate32 / immediate64 */
        int n = ncomp == 2 ? 4 : ncomp == 1 ? 1 : 0;
        return i + n * (type == 5 ? 2 : 1);
    }
    int idx0 = i;
    for (uint32_t d = 0; d < dim; d++) {
        uint32_t rep = (tok >> (22 + 3 * d)) & 7;
        if (rep == 0) i += 1;
        else if (rep == 1) i += 2;
        else if (rep == 2) { i = walk_operand(t, i, end, 0, 0, 0, NULL); if (i < 0) return -1; }
        else if (rep == 3) { i += 1; i = walk_operand(t, i, end, 0, 0, 0, NULL); if (i < 0) return -1; }
        else if (rep == 4) { i += 2; i = walk_operand(t, i, end, 0, 0, 0, NULL); if (i < 0) return -1; }
        else return -1;
        if (i > end) return -1;
    }
    if (rewrite && type == 1 && dim == 1 && ((tok >> 22) & 7) == 0 && t[idx0] == reg) {
        t[optok] = tok & ~(0xffu << 12);   /* operand type input(1) -> temp(0) */
        t[idx0] = tmp;
        if (hits) (*hits)++;
    }
    return i;
}

/* Returns a newly malloc'd patched DXBC or NULL if the shader does not need it. */
uint8_t *dxbc_patch_svpos(const uint8_t *blob, uint32_t size, float inv_sx, float inv_sy, uint32_t *out_size, int *n_reads)
{
    if (size < 32 || memcmp(blob, "DXBC", 4)) return NULL;
    uint32_t isz, ssz;
    const uint8_t *isgn = find_chunk(blob, size, "ISGN", &isz);
    if (!isgn || isz < 8) return NULL;
    uint32_t nel = *(const uint32_t*)isgn, reg = ~0u, mask = 0;
    for (uint32_t e = 0; e < nel; e++) {
        const uint32_t *el = (const uint32_t*)(isgn + 8 + e * 24);
        if ((const uint8_t*)(el + 6) > isgn + isz) return NULL;
        if (el[2] == 1 /* D3D_NAME_POSITION */) { reg = el[4]; mask = ((const uint8_t*)el)[21]; }
    }
    if (reg == ~0u || !(mask & 3)) return NULL;         /* SV_Position not read */

    const uint8_t *shc = find_chunk(blob, size, "SHEX", &ssz);
    if (!shc) shc = find_chunk(blob, size, "SHDR", &ssz);
    if (!shc) return NULL;
    const uint32_t *sh = (const uint32_t*)shc;
    if ((sh[0] >> 16) != 0) return NULL;                /* pixel shaders only */
    int ntok = sh[1];
    if ((uint32_t)ntok * 4 > ssz) return NULL;

    uint32_t *t = malloc(ntok * 4);
    memcpy(t, sh, ntok * 4);

    /* pass 1: find dcl_temps and the first real instruction */
    int temps_at = -1, first = -1;
    uint32_t ntemps = 0;
    for (int i = 2; i < ntok; ) {
        uint32_t op = t[i] & 0x7ff, len = (t[i] >> 24) & 0x7f;
        if (op == OP_CUSTOMDATA) len = t[i + 1];
        if (!len || i + (int)len > ntok) { free(t); return NULL; }
        if (op == OP_DCL_TEMPS) { temps_at = i; ntemps = t[i + 1]; }
        if (first < 0 && !is_decl(op)) first = i;
        i += len;
    }
    if (first < 0) { free(t); return NULL; }
    uint32_t tmp = ntemps;

    /* pass 2: rewrite reads of v[reg] in non-integer instructions */
    int hits = 0;
    for (int i = first; i < ntok; ) {
        uint32_t op = t[i] & 0x7ff, len = (t[i] >> 24) & 0x7f;
        if (op == OP_CUSTOMDATA) { i += t[i + 1]; continue; }
        int end = i + len, j = i + 1;
        if (t[i] & 0x80000000u) { uint32_t e; do { e = t[j++]; } while ((e & 0x80000000u) && j < end); }
        int keep = (op == OP_LD || op == OP_LD_MS || op == OP_FTOI || op == OP_FTOU);
        while (j < end) {
            j = walk_operand(t, j, end, !keep, reg, tmp, &hits);
            if (j < 0) { free(t); return NULL; }
        }
        i = end;
    }
    if (!hits) { free(t); return NULL; }
    if (n_reads) *n_reads = hits;

    /* new code: [dcl_temps N+1 if missing] mul rT.xy, vR.xyxx, l(isx,isy,0,0); mov rT.zw, vR.zzzw */
    uint32_t ins[32]; int n = 0;
    if (temps_at < 0) { ins[n++] = OP_DCL_TEMPS | (2u << 24); ins[n++] = 1; }
    /* operand encodings: 4-comp (2), mask mode (0) w/ mask bits 4-7, swizzle mode (1) w/ swz bits 4-11 */
    #define TMP_DST(m)  (2u | (0u << 2) | ((m) << 4) | (0u << 12) | (1u << 20))
    #define IN_SRC(sw)  (2u | (1u << 2) | ((sw) << 4) | (1u << 12) | (1u << 20))
    #define IMM4        (2u | (4u << 12))
    #define SWZ(x,y,z,w) ((x) | ((y) << 2) | ((z) << 4) | ((w) << 6))
    union { float f; uint32_t u; } fx = { inv_sx }, fy = { inv_sy };
    ins[n++] = OP_MUL | (10u << 24);
    ins[n++] = TMP_DST(0x3); ins[n++] = tmp;
    ins[n++] = IN_SRC(SWZ(0,1,0,0)); ins[n++] = reg;
    ins[n++] = IMM4; ins[n++] = fx.u; ins[n++] = fy.u; ins[n++] = 0; ins[n++] = 0;
    ins[n++] = OP_MOV | (5u << 24);
    ins[n++] = TMP_DST(0xc); ins[n++] = tmp;
    ins[n++] = IN_SRC(SWZ(2,2,2,3)); ins[n++] = reg;
    if (temps_at >= 0) t[temps_at + 1] = ntemps + 1;

    int nnew = ntok + n;
    uint32_t *nt = malloc(nnew * 4);
    memcpy(nt, t, first * 4);
    memcpy(nt + first, ins, n * 4);
    memcpy(nt + first + n, t + first, (ntok - first) * 4);
    nt[1] = nnew;
    free(t);

    /* rebuild the container with the grown shader chunk */
    uint32_t grow = n * 4, nsize = size + grow;
    uint8_t *ob = malloc(nsize);
    uint32_t shoff = (uint32_t)(shc - 8 - blob);
    memcpy(ob, blob, shoff + 8);
    memcpy(ob + shoff + 8, nt, nnew * 4);
    memcpy(ob + shoff + 8 + nnew * 4, shc + ntok * 4, size - (shoff + 8 + ntok * 4));
    free(nt);
    *(uint32_t*)(ob + shoff + 4) = ssz + grow;
    *(uint32_t*)(ob + 24) = nsize;
    uint32_t nch = *(uint32_t*)(ob + 28);
    for (uint32_t c = 0; c < nch; c++) {
        uint32_t *off = (uint32_t*)(ob + 32) + c;
        if (*off > shoff) *off += grow;
    }
    uint32_t cs[4];
    dxbc_checksum(ob, nsize, cs);
    memcpy(ob + 4, cs, 16);
    *out_size = nsize;
    return ob;
}
