/*
 * Host tests of the R200-to-Evergreen translator (src/r2eg), make test.
 *
 * The inputs are frame dumps of RadeonGL's own simulator scenes
 * (host/r2eg/fixtures/NAME.r2d.gz, written by EvergreenGL's test_sim with
 * R2D_DIR set; the format is RadeonGL's RadeonGLDump, version 1), each with
 * the picture RadeonGL's software R200 draws from it (NAME.ppm.gz).
 *
 *   test_r2eg DIR      DIR holds the unpacked .r2d files
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

#include "r2eg.h"

static int Failures;
static int Checks;

#define CHECK(cond, ...) do { ++Checks; if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); ++Failures; } } while (0)

struct Dump
{
    char name[96];
    ULONG swap, tex_swap, width, height;
    ULONG color_gpu, color_pitch, color_format;
    ULONG depth_gpu, depth_pitch;
    ULONG heap_gpu, heap_bytes;
    ULONG ndw;
    ULONG *stream;          /* as a 68k would hold it in memory */
    UBYTE *heap;
};

static ULONG BE(const UBYTE *p)
{
    return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3];
}

static int LoadDump(const char *path, struct Dump *d)
{
    FILE *f = fopen(path, "rb");
    UBYTE h[60], *raw;
    ULONG i;

    if (!f)
        return 0;
    if (fread(h, 1, 60, f) != 60 || BE(h) != 0x5232444dUL || BE(h + 4) != 1) {
        fclose(f);
        return 0;
    }
    d->swap = BE(h + 8);
    d->tex_swap = BE(h + 12);
    d->width = BE(h + 16);
    d->height = BE(h + 20);
    d->color_gpu = BE(h + 24);
    d->color_pitch = BE(h + 28);
    d->color_format = BE(h + 32);
    d->depth_gpu = BE(h + 36);
    d->depth_pitch = BE(h + 40);
    d->heap_gpu = BE(h + 44);
    d->heap_bytes = BE(h + 48);
    d->ndw = BE(h + 52);
    raw = malloc(4 * (size_t)d->ndw + 4);
    d->stream = malloc(4 * (size_t)d->ndw + 4);
    d->heap = malloc((size_t)d->heap_bytes + 4);
    if (fread(raw, 4, d->ndw, f) != d->ndw ||
        fread(d->heap, 1, d->heap_bytes, f) != d->heap_bytes) {
        fclose(f);
        return 0;
    }
    /* the file holds the dwords big-endian, as the 68k's memory did: a
     * host ULONG with the same numeric value is what the 68k would read */
    for (i = 0; i < d->ndw; ++i)
        d->stream[i] = BE(raw + 4 * i);
    free(raw);
    fclose(f);
    return 1;
}

static void FreeDump(struct Dump *d)
{
    free(d->stream);
    free(d->heap);
}

/* --- a sink that only counts ------------------------------------------------ */

struct Count
{
    ULONG draws[4];         /* by kind */
    ULONG prims[16];
    ULONG verts;
    ULONG fences, waits;
    ULONG sum;              /* a checksum of every draw's data, byte order independent */
    ULONG want_target;      /* the dump's colour target ... */
    ULONG on_target;        /* ... and the draws that went into it */
};

static LONG CountDraw(void *ud, struct R2Vchip *v, const struct R2Draw *d)
{
    struct Count *c = ud;
    ULONG i;

    ++c->draws[d->kind];
    ++c->prims[d->prim];
    c->verts += d->count;
    c->sum = c->sum * 31 + d->cntl + d->vtx_dw;
    if (d->kind == R2DRAW_IMMD)
        for (i = 0; i < d->count * d->vtx_dw; ++i)
            c->sum = c->sum * 31 + (d->swap ? R2V_Swap32(d->immd[i]) : d->immd[i]);
    else
        /* not the arrays' addresses: the core's packing paths differ with
         * the byte order and may place a block elsewhere in the heap */
        for (i = 0; i < v->aos_n; ++i)
            c->sum = c->sum * 31 + v->aos[i].comps + v->aos[i].stride * 7;
    if ((R2V_REG(v, R_RB3D_COLOROFFSET) & R_COLOROFFSET_MASK) == c->want_target)
        ++c->on_target;
    return R2EG_OK;
}

static LONG CountFence(void *ud, struct R2Vchip *v, ULONG reg, ULONG seq)
{
    (void)v; (void)reg; (void)seq;
    ++((struct Count *)ud)->fences;
    return R2EG_OK;
}

static LONG CountWait(void *ud, struct R2Vchip *v, ULONG w)
{
    (void)v; (void)w;
    ++((struct Count *)ud)->waits;
    return R2EG_OK;
}

static struct R2Vchip Chip;         /* 14 KB: not on the stack */

static void WalkDump(const struct Dump *d, struct Count *c, struct R2Vchip *v)
{
    struct R2Sink sink;
    LONG r;

    memset(c, 0, sizeof(*c));
    c->want_target = d->color_gpu;
    sink.draw = CountDraw;
    sink.fence = CountFence;
    sink.wait = CountWait;
    sink.ud = c;
    R2V_Reset(v);
    r = R2V_Walk(v, d->stream, d->ndw, d->swap, &sink);
    CHECK(r == R2EG_OK, "%s: walk returned %ld", d->name, (long)r);
}

static void TestWalk(const struct Dump *d)
{
    struct Count c;
    struct R2Vchip *v = &Chip;
    ULONG draws, fmt;

    WalkDump(d, &c, v);
    draws = c.draws[R2DRAW_IMMD] + c.draws[R2DRAW_VBUF] + c.draws[R2DRAW_INDX];
    printf("  %-28s %5lu dwords: %3lu draws (immd %lu, vbuf %lu, indx %lu), %5lu vertices\n",
           d->name, (unsigned long)d->ndw, (unsigned long)draws,
           (unsigned long)c.draws[R2DRAW_IMMD], (unsigned long)c.draws[R2DRAW_VBUF],
           (unsigned long)c.draws[R2DRAW_INDX], (unsigned long)c.verts);
    CHECK(draws > 0, "%s: no draw", d->name);
    /* every scene draws into the dump's colour target; a scene that ends
     * with a present (a blit of that target onto a screen) leaves another
     * target in the registers */
    CHECK(c.on_target > 0, "%s: nothing drawn into the dump's colour target %08lx", d->name,
          (unsigned long)d->color_gpu);
    if ((R2V_REG(v, R_RB3D_COLOROFFSET) & R_COLOROFFSET_MASK) == d->color_gpu) {
        CHECK((R2V_REG(v, R_RB3D_COLORPITCH) & R_COLORPITCH_MASK) == d->color_pitch,
              "%s: colour pitch", d->name);
        fmt = R2V_REG(v, R_RB3D_CNTL) & (15UL << R_COLOR_FORMAT_SHIFT);
        CHECK(fmt == d->color_format, "%s: colour format %lx", d->name, (unsigned long)fmt);
    } else
        printf("    (ends on another target: %08lx, format %lx)\n",
               (unsigned long)R2V_REG(v, R_RB3D_COLOROFFSET),
               (unsigned long)((R2V_REG(v, R_RB3D_CNTL) >> R_COLOR_FORMAT_SHIFT) & 15UL));
    CHECK(R2V_REG(v, R_RB3D_DEPTHOFFSET) == d->depth_gpu, "%s: depth target", d->name);
    /* the vertex fetcher's swap follows the stream's (R2E_TclDefaults) */
    CHECK(R2V_REG(v, R_SE_VAP_CNTL_STATUS) == (d->swap ? R_VC_NO_SWAP : R_VC_32BIT_SWAP),
          "%s: SE_VAP_CNTL_STATUS %lx with swap %lu", d->name,
          (unsigned long)R2V_REG(v, R_SE_VAP_CNTL_STATUS), (unsigned long)d->swap);
    /* the walker left nothing half done */
    CHECK(!v->pend, "%s: an indexed draw without its index buffer", d->name);
}

/* A scene recorded in both byte orders must give the same draws and the
 * same chip, except the one register that names the byte order. */
static void TestBothOrders(const struct Dump *le, const struct Dump *be)
{
    static struct R2Vchip a, b;
    struct Count ca, cb;
    ULONG i, diff = 0;

    CHECK(le->swap == 1 && be->swap == 0, "%s / %s: not a swapped and a plain dump",
          le->name, be->name);
    WalkDump(le, &ca, &a);
    WalkDump(be, &cb, &b);
    CHECK(ca.verts == cb.verts && ca.sum == cb.sum &&
          !memcmp(ca.draws, cb.draws, sizeof(ca.draws)) &&
          !memcmp(ca.prims, cb.prims, sizeof(ca.prims)),
          "%s / %s: the draws differ", le->name, be->name);
    for (i = 0; i < R2V_REG_WORDS; ++i)
        if (a.reg[i] != b.reg[i] && i * 4 != R_SE_VAP_CNTL_STATUS)
            ++diff;
    CHECK(diff == 0, "%s / %s: %lu registers differ", le->name, be->name, (unsigned long)diff);
    CHECK(!memcmp(a.vec, b.vec, sizeof(a.vec)) && !memcmp(a.scal, b.scal, sizeof(a.scal)),
          "%s / %s: TCL memory differs", le->name, be->name);
}

static void TestBadStreams(void)
{
    static struct R2Vchip v;
    ULONG s[8];

    R2V_Reset(&v);
    s[0] = R2_PKT0(R_PP_MISC, 3);                  /* four values, two present */
    s[1] = 1; s[2] = 2;
    CHECK(R2V_Walk(&v, s, 3, 0, NULL) == R2EG_ETRUNC, "a truncated packet is refused");
    s[0] = R2_PKT3(0x99, 0);                        /* an opcode outside the set */
    s[1] = 0;
    CHECK(R2V_Walk(&v, s, 2, 0, NULL) == R2EG_EPACKET, "an unknown opcode is refused");
    s[0] = R2_PKT0(0x4000, 0);                      /* beyond the virtual chip */
    s[1] = 0;
    CHECK(R2V_Walk(&v, s, 2, 0, NULL) == R2EG_EREG, "a register beyond the chip is refused");
    s[0] = R2_PKT3(R2_OP_INDX_BUFFER, 2);           /* no draw before it */
    s[1] = R2_INDX_BUFFER_CNTL; s[2] = 0; s[3] = 1;
    CHECK(R2V_Walk(&v, s, 4, 0, NULL) == R2EG_ESTATE, "an index buffer without a draw is refused");
    s[0] = R2_PKT3(R2_OP_3D_DRAW_VBUF_2, 0);        /* a draw with no arrays loaded */
    s[1] = R_VF_PRIM_TRIANGLES | R_VF_PRIM_WALK_LIST | (3UL << R_VF_VERTEX_NUMBER_SHIFT);
    CHECK(R2V_Walk(&v, s, 2, 0, NULL) == R2EG_ESTATE, "a draw without arrays is refused");
    /* a write of the value a register has changes nothing */
    R2V_Reset(&v);
    v.dirty = 0;
    v.tex_dirty = 0;
    s[0] = R2_PKT0(R_PP_MISC, 0); s[1] = 0;
    CHECK(R2V_Walk(&v, s, 2, 0, NULL) == R2EG_OK && v.dirty == 0, "an unchanged register stays clean");
    s[1] = R_ALPHA_TEST_PASS;
    CHECK(R2V_Walk(&v, s, 2, 0, NULL) == R2EG_OK && v.dirty == R2D_ALPHA, "PP_MISC is the alpha group");
    v.dirty = 0;
    s[0] = R2_PKT0(R_PP_TXFILTER_0 + 2 * R_PP_TXUNIT_STRIDE, 0); s[1] = R_MAG_FILTER_LINEAR;
    CHECK(R2V_Walk(&v, s, 2, 0, NULL) == R2EG_OK && v.dirty == R2D_TEX && v.tex_dirty == 4,
          "unit 2's filter marks unit 2");
    /* the stored byte order of a stream */
    v.dirty = 0;
    s[0] = R2V_Swap32(R2_PKT0(R_PP_MISC, 0)); s[1] = R2V_Swap32(0x12345678UL);
    CHECK(R2V_Walk(&v, s, 2, 1, NULL) == R2EG_OK && R2V_REG(&v, R_PP_MISC) == 0x12345678UL,
          "a byte-reversed stream gives logical values");
}

int main(int argc, char **argv)
{
    static struct Dump dumps[64];
    char path[512];
    struct dirent *e;
    DIR *dir;
    int n = 0, i, j;

    if (argc < 2) {
        printf("usage: test_r2eg DIR\n");
        return 2;
    }
    dir = opendir(argv[1]);
    if (!dir) {
        printf("test_r2eg: no directory %s\n", argv[1]);
        return 2;
    }
    while ((e = readdir(dir)) != NULL && n < 64) {
        size_t len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 4, ".r2d"))
            continue;
        snprintf(path, sizeof(path), "%s/%s", argv[1], e->d_name);
        snprintf(dumps[n].name, sizeof(dumps[n].name), "%.*s", (int)(len - 4), e->d_name);
        if (LoadDump(path, &dumps[n]))
            ++n;
        else {
            printf("FAIL: cannot read %s\n", path);
            ++Failures;
        }
    }
    closedir(dir);
    CHECK(n >= 10, "only %d frame dumps in %s", n, argv[1]);

    printf("r2eg: R200 walker, %d frame dumps\n", n);
    TestBadStreams();
    for (i = 0; i < n; ++i)
        TestWalk(&dumps[i]);
    /* NAME-le and NAME-noswap-be are the same scene in both byte orders */
    for (i = 0; i < n; ++i) {
        size_t len = strlen(dumps[i].name);
        if (len < 4 || strcmp(dumps[i].name + len - 3, "-le"))
            continue;
        for (j = 0; j < n; ++j) {
            snprintf(path, sizeof(path), "%.*s-noswap-be", (int)(len - 3), dumps[i].name);
            if (!strcmp(dumps[j].name, path))
                TestBothOrders(&dumps[i], &dumps[j]);
        }
    }
    for (i = 0; i < n; ++i)
        FreeDump(&dumps[i]);
    printf("r2eg: %d checks, %d failures\n", Checks, Failures);
    return Failures ? 1 : 0;
}
