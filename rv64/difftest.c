/*
 * Differential fuzz: every rv64 assembly routine against the C reference
 * (src/no_asm.h compiled under ref_* names), on the real hardware.
 * Inputs mix uniformly random limbs with carry-chain corner cases
 * (all-ones / all-zero limbs, p-1, values straddling p) and aliased outputs.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t limb_t;
typedef unsigned __int128 u128;

#define DECL3(n)  void n(limb_t *, const limb_t *, const limb_t *, const limb_t *); \
                  void ref_##n(limb_t *, const limb_t *, const limb_t *, const limb_t *);
#define DECLM(n)  void n(limb_t *, const limb_t *, const limb_t *, const limb_t *, limb_t); \
                  void ref_##n(limb_t *, const limb_t *, const limb_t *, const limb_t *, limb_t);
#define DECLS(n)  void n(limb_t *, const limb_t *, const limb_t *, limb_t); \
                  void ref_##n(limb_t *, const limb_t *, const limb_t *, limb_t);
#define DECL2(n)  void n(limb_t *, const limb_t *, const limb_t *); \
                  void ref_##n(limb_t *, const limb_t *, const limb_t *);
#define DECLC(n)  void n(limb_t *, const limb_t *, limb_t, const limb_t *); \
                  void ref_##n(limb_t *, const limb_t *, limb_t, const limb_t *);
DECLM(mul_mont_384) DECLM(mul_mont_sparse_256)
DECLS(sqr_mont_384) DECLS(sqr_mont_sparse_256)
DECLS(redc_mont_384) DECLS(from_mont_384) DECLS(redc_mont_256) DECLS(from_mont_256)
DECL3(add_mod_384) DECL3(sub_mod_384) DECL3(add_mod_256) DECL3(sub_mod_256)
DECL2(mul_by_3_mod_384) DECL2(mul_by_3_mod_256)
void mul_by_8_mod_384(limb_t *, const limb_t *, const limb_t *);
static void ref_mul_by_8_mod_384(limb_t *r, const limb_t *a, const limb_t *m)
{   ref_add_mod_384(r, a, a, m); ref_add_mod_384(r, r, r, m); ref_add_mod_384(r, r, r, m);   }
DECLC(cneg_mod_384) DECLC(cneg_mod_256)
void mul_384(limb_t *, const limb_t *, const limb_t *);
void sqr_384(limb_t *, const limb_t *);
void add_mod_384x384(limb_t *, const limb_t *, const limb_t *, const limb_t *);
void sub_mod_384x384(limb_t *, const limb_t *, const limb_t *, const limb_t *);

static const limb_t P384[6] = {
    0xb9feffffffffaaabull, 0x1eabfffeb153ffffull, 0x6730d2a0f6b0f624ull,
    0x64774b84f38512bfull, 0x4b1ba7b6434bacd7ull, 0x1a0111ea397fe69aull };
static const limb_t R256[4] = {
    0xffffffff00000001ull, 0x53bda402fffe5bfeull, 0x3339d80809a1d805ull, 0x73eda753299d7d48ull };

static uint64_t s[2] = { 0x243F6A8885A308D3ull, 0x13198A2E03707344ull };
static uint64_t rnd(void)
{
    uint64_t s1 = s[0], s0 = s[1], r = s0 + s1;
    s[0] = s0; s1 ^= s1 << 23; s[1] = s1 ^ s0 ^ (s1 >> 18) ^ (s0 >> 5);
    return r;
}

/* ---- tiny multi-precision helpers (plain C, independent of both sides) */
static int cmp(const limb_t *a, const limb_t *b, int n)
{   int i; for (i = n - 1; i >= 0; i--) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1; return 0;   }
static limb_t sub(limb_t *r, const limb_t *a, const limb_t *b, int n)
{
    limb_t bw = 0; int i;
    for (i = 0; i < n; i++) { u128 t = (u128)a[i] - b[i] - bw; r[i] = (limb_t)t; bw = (limb_t)(t >> 64) & 1; }
    return bw;
}
static limb_t add(limb_t *r, const limb_t *a, const limb_t *b, int n)
{
    limb_t c = 0; int i;
    for (i = 0; i < n; i++) { u128 t = (u128)a[i] + b[i] + c; r[i] = (limb_t)t; c = (limb_t)(t >> 64); }
    return c;
}
static void mul(limb_t *r, const limb_t *a, const limb_t *b, int n)
{
    int i, j;
    memset(r, 0, 16 * n);
    for (j = 0; j < n; j++) {
        limb_t c = 0;
        for (i = 0; i < n; i++) { u128 t = (u128)a[i] * b[j] + r[i + j] + c; r[i + j] = (limb_t)t; c = (limb_t)(t >> 64); }
        r[j + n] = c;
    }
}

/* a value in [0, m): random, or one of the corner cases */
static void val(limb_t *a, const limb_t *m, int n, uint64_t it)
{
    static const limb_t one[6] = { 1 };
    int i, k = (int)(rnd() % 12);
    (void)it;
    for (i = 0; i < n; i++) a[i] = rnd();
    switch (k) {
    case 0: memset(a, 0, 8 * n); break;
    case 1: sub(a, m, one, n); break;                                   /* m-1 */
    case 2: memset(a, 0, 8 * n); a[0] = 1; break;
    case 3: for (i = 0; i < n; i++) if (rnd() & 1) a[i] = ~(limb_t)0; break;
    case 4: for (i = 0; i < n; i++) if (rnd() & 1) a[i] = 0; break;
    case 5: memcpy(a, m, 8 * n); a[0] -= 1 + rnd() % 3; break;          /* just below m */
    case 6: for (i = 0; i < n; i++) a[i] = (rnd() & 1) ? ~(limb_t)0 << (rnd() % 64) : ~(limb_t)0 >> (rnd() % 64); break;
    default: break;
    }
    a[n - 1] &= ~(limb_t)0 >> 1;            /* keep the loop below short */
    while (cmp(a, m, n) >= 0) sub(a, a, m, n);
}

static long fails;
static void expect(const char *name, const limb_t *got, const limb_t *want, int n, uint64_t it)
{
    if (memcmp(got, want, 8 * n) != 0 && fails++ < 10) {
        int i;
        printf("MISMATCH %s iteration %llu\n got :", name, (unsigned long long)it);
        for (i = n - 1; i >= 0; i--) printf(" %016llx", (unsigned long long)got[i]);
        printf("\n want:");
        for (i = n - 1; i >= 0; i--) printf(" %016llx", (unsigned long long)want[i]);
        printf("\n");
    }
}

static void run(int n, const limb_t *fixed, uint64_t iters)
{
    limb_t m[6], a[12], b[12], g[12], w[12], t[12], hi[12], n0;
    uint64_t it;
    int i;

    for (it = 0; it < iters; it++) {
        /* modulus: the real one two times out of three, else random odd with a high top limb */
        if (it % 3) memcpy(m, fixed, 8 * n);
        else { for (i = 0; i < n; i++) m[i] = rnd(); m[0] |= 1; m[n - 1] |= (limb_t)1 << (63 - rnd() % 3); }
        for (n0 = 1, i = 0; i < 6; i++) n0 *= 2 - m[0] * n0;    /* m^-1 mod 2^64 */
        n0 = 0 - n0;
        val(a, m, n, it); val(b, m, n, it);
        if (it % 7 == 0) memcpy(b, a, 8 * n);

#define T3(f) do { ref_##f(w, a, b, m); f(g, a, b, m); expect(#f, g, w, n, it);                      \
                   memcpy(g, a, 8 * n); f(g, g, b, m); expect(#f " (ret=a)", g, w, n, it);            \
                   memcpy(g, b, 8 * n); f(g, a, g, m); expect(#f " (ret=b)", g, w, n, it); } while (0)
#define TM(f) do { ref_##f(w, a, b, m, n0); f(g, a, b, m, n0); expect(#f, g, w, n, it);               \
                   memcpy(g, a, 8 * n); f(g, g, b, m, n0); expect(#f " (ret=a)", g, w, n, it);        \
                   memcpy(g, b, 8 * n); f(g, a, g, m, n0); expect(#f " (ret=b)", g, w, n, it); } while (0)
#define TS(f) do { ref_##f(w, a, m, n0); f(g, a, m, n0); expect(#f, g, w, n, it);                     \
                   memcpy(g, a, 8 * n); f(g, g, m, n0); expect(#f " (ret=a)", g, w, n, it); } while (0)
#define T2(f) do { ref_##f(w, a, m); f(g, a, m); expect(#f, g, w, n, it);                             \
                   memcpy(g, a, 8 * n); f(g, g, m); expect(#f " (ret=a)", g, w, n, it); } while (0)
#define TC(f) do { limb_t fl = it & 1; ref_##f(w, a, fl, m); f(g, a, fl, m); expect(#f, g, w, n, it); \
                   memcpy(g, a, 8 * n); f(g, g, fl, m); expect(#f " (ret=a)", g, w, n, it); } while (0)
        if (n == 6) {
            T3(add_mod_384); T3(sub_mod_384); TM(mul_mont_384); TS(sqr_mont_384);
            T2(mul_by_3_mod_384); T2(mul_by_8_mod_384); TC(cneg_mod_384); TS(from_mont_384);
            /* unreduced multiplicand, as blst_fp_from_bendian feeds it */
            for (i = 0; i < 6; i++) t[i] = (it & 2) ? ~(limb_t)0 : rnd();
            /* The C reference mishandles a carry for multiplicands this large
             * (see carrycheck.c), so compare against mul_mont(a mod m, b),
             * which must give the same residue. */
            memcpy(hi, t, 48); while (cmp(hi, m, 6) >= 0) sub(hi, hi, m, 6);
            ref_mul_mont_384(w, hi, b, m, n0); mul_mont_384(g, t, b, m, n0); expect("mul_mont_384 (a unreduced)", g, w, n, it);
            ref_from_mont_384(w, t, m, n0); from_mont_384(g, t, m, n0); expect("from_mont_384 (a unreduced)", g, w, n, it);
            /* double-width routines against plain C */
            mul(w, a, b, 6); mul_384(g, a, b); expect("mul_384", g, w, 12, it);
            mul(w, a, a, 6); sqr_384(g, a); expect("sqr_384", g, w, 12, it);
            for (i = 0; i < 12; i++) t[i] = (it & 4) ? ~(limb_t)0 : rnd();
            mul(w, t, t + 6, 6); mul_384(g, t, t + 6); expect("mul_384 (full range)", g, w, 12, it);
            mul(w, t, t, 6); sqr_384(g, t); expect("sqr_384 (full range)", g, w, 12, it);
            /* x = a*b and y = b*t' are below m*2^384 */
            {   limb_t x[12], y[12], c[6]; limb_t cy, bw;
                val(c, m, 6, it);
                mul(x, b, c, 6); val(c, m, 6, it); mul(y, b, c, 6);
                if (it & 8) { memset(x, 0xff, 48); }           /* low half all ones -> carry into the high half */
                ref_redc_mont_384(w, x, m, n0); redc_mont_384(g, x, m, n0); expect("redc_mont_384", g, w, 6, it);
                memcpy(g, x, 96); redc_mont_384(g, g, m, n0); expect("redc_mont_384 (ret=a)", g, w, 6, it);
                /* add: low halves plain, high halves mod m */
                cy = add(w, x, y, 6); memcpy(hi, x + 6, 48);
                {   limb_t c2 = cy, top; int j; u128 tt;
                    for (top = 0, j = 0; j < 6; j++) { tt = (u128)hi[j] + y[6 + j] + c2; w[6 + j] = (limb_t)tt; c2 = (limb_t)(tt >> 64); }
                    top = c2;
                    if (top || cmp(w + 6, m, 6) >= 0) sub(w + 6, w + 6, m, 6);
                }
                add_mod_384x384(g, x, y, m); expect("add_mod_384x384", g, w, 12, it);
                memcpy(g, x, 96); add_mod_384x384(g, g, y, m); expect("add_mod_384x384 (ret=a)", g, w, 12, it);
                bw = sub(w, x, y, 12);
                if (bw) add(w + 6, w + 6, m, 6);
                sub_mod_384x384(g, x, y, m); expect("sub_mod_384x384", g, w, 12, it);
                memcpy(g, y, 96); sub_mod_384x384(g, x, g, m); expect("sub_mod_384x384 (ret=b)", g, w, 12, it);
            }
        } else {
            T3(add_mod_256); T3(sub_mod_256); TM(mul_mont_sparse_256); TS(sqr_mont_sparse_256);
            T2(mul_by_3_mod_256); TC(cneg_mod_256); TS(from_mont_256);
            {   limb_t x[8], c[4];
                val(c, m, 4, it); mul(x, b, c, 4);
                ref_redc_mont_256(w, x, m, n0); redc_mont_256(g, x, m, n0); expect("redc_mont_256", g, w, 4, it);
            }
        }
    }
}

int main(int argc, char **argv)
{
    uint64_t iters = argc > 1 ? strtoull(argv[1], NULL, 0) : 200000;
    run(6, P384, iters);
    run(4, R256, iters);
    printf("difftest: %llu iterations per width, %ld mismatches\n", (unsigned long long)iters, fails);
    return fails != 0;
}
