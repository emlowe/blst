/*
 * RV64 experiment harness for blst.
 *
 *   harness kat    - deterministic known-answer digests over the public API.
 *                    Output must be byte-identical across every build variant
 *                    (32-bit limbs, 64-bit limbs, hand-written assembly).
 *   harness bench  - wall-clock timings, best of several batches.
 *
 * Only the public API is used and everything that gets hashed goes through
 * canonical big-endian/compressed encodings, so the digests do not depend on
 * the internal limb size.
 */
#include "warmup.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blst.h"
#include "blst_aux.h"

/* ---------------------------------------------------------------- PRNG */
static uint64_t rng_s[2];
static void rng_seed(uint64_t s)
{   rng_s[0] = s ^ 0x9E3779B97F4A7C15ull; rng_s[1] = s * 0xD1B54A32D192ED03ull + 1;   }
static uint64_t rng_next(void)
{
    uint64_t s1 = rng_s[0], s0 = rng_s[1], r = s0 + s1;
    rng_s[0] = s0;
    s1 ^= s1 << 23;
    rng_s[1] = s1 ^ s0 ^ (s1 >> 18) ^ (s0 >> 5);
    return r;
}
static void rnd_bytes(byte *out, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) out[i] = (byte)(rng_next() >> 32);
}

/* -------------------------------------------------------------- digest */
static byte H[32];
static void absorb(const void *p, size_t n)
{
    byte buf[32 + 1024];
    if (n > 1024) abort();
    memcpy(buf, H, 32);
    memcpy(buf + 32, p, n);
    blst_sha256(H, buf, 32 + n);
}
static void section(const char *name)
{
    int i;
    printf("%-10s ", name);
    for (i = 0; i < 32; i++) printf("%02x", H[i]);
    printf("\n");
    memset(H, 0, sizeof(H));
}

static const byte P_BE[48] = {
    0x1a,0x01,0x11,0xea,0x39,0x7f,0xe6,0x9a,0x4b,0x1b,0xa7,0xb6,0x43,0x4b,0xac,0xd7,
    0x64,0x77,0x4b,0x84,0xf3,0x85,0x12,0xbf,0x67,0x30,0xd2,0xa0,0xf6,0xb0,0xf6,0x24,
    0x1e,0xab,0xff,0xfe,0xb1,0x53,0xff,0xff,0xb9,0xfe,0xff,0xff,0xff,0xff,0xaa,0xab
};

/* a handful of structured 48-byte values mixed in with the random ones */
static void fp_input(byte out[48], int i)
{
    int k;
    switch (i) {
    case 0: memset(out, 0, 48); break;
    case 1: memset(out, 0, 48); out[47] = 1; break;
    case 2: memcpy(out, P_BE, 48); out[47] -= 1; break;         /* p-1 */
    case 3: memcpy(out, P_BE, 48); break;                       /* p   */
    case 4: memcpy(out, P_BE, 48); out[47] += 1; break;         /* p+1 */
    case 5: memset(out, 0xff, 48); break;                       /* 2^384-1 */
    case 6: memset(out, 0, 48); out[0] = 0x80; break;           /* 2^383 */
    case 7: memset(out, 0xff, 48); out[0] = 0x19; break;        /* just under p */
    case 8: memset(out, 0, 48); for (k = 0; k < 48; k += 8) out[k] = 0x80; break;
    case 9: memset(out, 0xff, 48); for (k = 7; k < 48; k += 8) out[k] = 0xfe; break;
    case 10: memset(out, 0, 48); memset(out + 40, 0xff, 8); break;   /* 2^64-1 */
    case 11: memset(out, 0, 48); out[39] = 1; break;                /* 2^64 */
    default: rnd_bytes(out, 48);
             if ((i & 7) == 0) memset(out, 0, 8 * (1 + (i >> 3) % 5));
             if ((i & 7) == 1) memset(out + 16, 0xff, 8 * (1 + (i >> 3) % 4));
             break;
    }
}

static void put_fp(const blst_fp *a)
{   byte o[48]; blst_bendian_from_fp(o, a); absorb(o, 48);   }
static void put_fp2(const blst_fp2 *a)
{   put_fp(&a->fp[0]); put_fp(&a->fp[1]);   }
static void put_fr(const blst_fr *a)
{   blst_scalar s; blst_scalar_from_fr(&s, a); absorb(s.b, 32);   }
static void put_fp12(const blst_fp12 *a)
{   byte o[48 * 12]; blst_bendian_from_fp12(o, a); absorb(o, sizeof(o));   }
static void put_p1(const blst_p1 *a)
{   byte o[96]; blst_p1_serialize(o, a); absorb(o, 96);   }
static void put_p2(const blst_p2 *a)
{   byte o[192]; blst_p2_serialize(o, a); absorb(o, 192);   }

static const char DST[] = "BLS_SIG_BLS12381G2_XMD:SHA-256_SSWU_RO_AUG_";
#define DSTLEN (sizeof(DST) - 1)

static int kat(void)
{
    int i, j, fails = 0;
    byte buf[96];

    rng_seed(1);

    /* ---- Fp ---- */
    for (i = 0; i < 600; i++) {
        blst_fp a, b, r;
        int ia = i < 144 ? i / 12 : 12 + i, ib = i < 144 ? i % 12 : 1000 + i;
        fp_input(buf, ia);      blst_fp_from_bendian(&a, buf);
        fp_input(buf + 48, ib); blst_fp_from_bendian(&b, buf + 48);
        put_fp(&a); put_fp(&b);
        blst_fp_mul(&r, &a, &b);        put_fp(&r);
        blst_fp_mul(&r, &r, &r);        put_fp(&r);     /* aliased */
        blst_fp_sqr(&r, &a);            put_fp(&r);
        blst_fp_sqr(&r, &r);            put_fp(&r);
        blst_fp_add(&r, &a, &b);        put_fp(&r);
        blst_fp_sub(&r, &a, &b);        put_fp(&r);
        blst_fp_sub(&r, &b, &a);        put_fp(&r);
        blst_fp_add(&r, &r, &r);        put_fp(&r);
        blst_fp_mul_by_3(&r, &a);       put_fp(&r);
        blst_fp_mul_by_8(&r, &b);       put_fp(&r);
        for (j = 1; j < 5; j++) { blst_fp_lshift(&r, &a, j); put_fp(&r); }
        blst_fp_cneg(&r, &a, 1);        put_fp(&r);
        blst_fp_cneg(&r, &b, 0);        put_fp(&r);
        if (i < 160) {
            bool ok;
            blst_fp_inverse(&r, &a);        put_fp(&r);
            blst_fp_eucl_inverse(&r, &b);   put_fp(&r);
            ok = blst_fp_sqrt(&r, &a);      absorb(&ok, 1); if (ok) put_fp(&r);
            blst_fp_sqr(&r, &b);
            ok = blst_fp_sqrt(&r, &r);      absorb(&ok, 1); put_fp(&r);
        }
    }
    section("fp");

    /* ---- Fr ---- */
    for (i = 0; i < 600; i++) {
        blst_scalar s; blst_fr a, b, r;
        rnd_bytes(buf, 64);
        if (i == 0) memset(buf, 0, 64);
        if (i == 1) memset(buf, 0xff, 64);
        if (i == 2) { memset(buf, 0, 64); buf[31] = 1; buf[63] = 2; }
        if (i % 9 == 3) memset(buf, 0xff, 8 + i % 24);
        if (i % 9 == 4) memset(buf + 32, 0, 8 + i % 24);
        blst_scalar_from_bendian(&s, buf);      blst_fr_from_scalar(&a, &s);
        blst_scalar_from_bendian(&s, buf + 32); blst_fr_from_scalar(&b, &s);
        put_fr(&a); put_fr(&b);
        blst_fr_mul(&r, &a, &b);    put_fr(&r);
        blst_fr_mul(&r, &r, &r);    put_fr(&r);
        blst_fr_sqr(&r, &a);        put_fr(&r);
        blst_fr_add(&r, &a, &b);    put_fr(&r);
        blst_fr_sub(&r, &a, &b);    put_fr(&r);
        blst_fr_sub(&r, &b, &a);    put_fr(&r);
        blst_fr_mul_by_3(&r, &a);   put_fr(&r);
        blst_fr_lshift(&r, &b, 1 + i % 5);  put_fr(&r);
        blst_fr_rshift(&r, &b, 1 + i % 5);  put_fr(&r);
        blst_fr_cneg(&r, &a, i & 1);        put_fr(&r);
        if (i < 100) {
            blst_fr_inverse(&r, &a);        put_fr(&r);
            blst_fr_eucl_inverse(&r, &b);   put_fr(&r);
        }
    }
    section("fr");

    /* ---- Fp2 ---- */
    for (i = 0; i < 400; i++) {
        blst_fp2 a, b, r;
        fp_input(buf, i < 12 ? i : 50 + i);          blst_fp_from_bendian(&a.fp[0], buf);
        fp_input(buf, i < 24 ? 11 - i / 2 : 60 + i); blst_fp_from_bendian(&a.fp[1], buf);
        fp_input(buf, i < 36 ? i / 3 : 70 + i);      blst_fp_from_bendian(&b.fp[0], buf);
        fp_input(buf, 80 + i);                       blst_fp_from_bendian(&b.fp[1], buf);
        put_fp2(&a); put_fp2(&b);
        blst_fp2_mul(&r, &a, &b);       put_fp2(&r);
        blst_fp2_mul(&r, &r, &a);       put_fp2(&r);
        blst_fp2_mul(&r, &b, &r);       put_fp2(&r);
        blst_fp2_sqr(&r, &a);           put_fp2(&r);
        blst_fp2_sqr(&r, &r);           put_fp2(&r);
        blst_fp2_add(&r, &a, &b);       put_fp2(&r);
        blst_fp2_sub(&r, &a, &b);       put_fp2(&r);
        blst_fp2_mul_by_3(&r, &a);      put_fp2(&r);
        blst_fp2_mul_by_8(&r, &b);      put_fp2(&r);
        blst_fp2_lshift(&r, &a, 1 + i % 4); put_fp2(&r);
        blst_fp2_cneg(&r, &b, i & 1);   put_fp2(&r);
        if (i < 80) {
            bool ok;
            blst_fp2_inverse(&r, &a);       put_fp2(&r);
            blst_fp2_eucl_inverse(&r, &b);  put_fp2(&r);
            ok = blst_fp2_sqrt(&r, &a);     absorb(&ok, 1); if (ok) put_fp2(&r);
            blst_fp2_sqr(&r, &b);
            ok = blst_fp2_sqrt(&r, &r);     absorb(&ok, 1); put_fp2(&r);
        }
    }
    section("fp2");

    /* ---- curves, signatures, pairings ---- */
    {
        enum { N = 12 };
        blst_scalar sk[N];
        blst_p1 pk[N], acc1;
        blst_p1_affine pka[N];
        blst_p2 sig[N], hash, acc2;
        blst_p2_affine siga[N];
        byte msg[N][40], aug[48];
        blst_fp12 f, g, h;

        for (i = 0; i < N; i++) {
            rnd_bytes(buf, 32);
            blst_keygen(&sk[i], buf, 32, NULL, 0);          absorb(sk[i].b, 32);
            blst_sk_to_pk_in_g1(&pk[i], &sk[i]);            put_p1(&pk[i]);
            blst_p1_compress(aug, &pk[i]);                  absorb(aug, 48);
            if (blst_p1_uncompress(&pka[i], aug) != BLST_SUCCESS) fails++;
            if (!blst_p1_affine_in_g1(&pka[i])) fails++;
            rnd_bytes(msg[i], sizeof(msg[i]));
            blst_hash_to_g2(&hash, msg[i], sizeof(msg[i]), (const byte *)DST, DSTLEN, aug, 48);
            put_p2(&hash);
            blst_sign_pk_in_g1(&sig[i], &hash, &sk[i]);     put_p2(&sig[i]);
            blst_p2_compress(buf, &sig[i]);                 absorb(buf, 96);
            if (blst_p2_uncompress(&siga[i], buf) != BLST_SUCCESS) fails++;
            if (!blst_p2_affine_in_g2(&siga[i])) fails++;
            if (blst_core_verify_pk_in_g1(&pka[i], &siga[i], 1, msg[i], sizeof(msg[i]),
                                          (const byte *)DST, DSTLEN, aug, 48) != BLST_SUCCESS)
                fails++;
            msg[i][3] ^= 1;
            if (blst_core_verify_pk_in_g1(&pka[i], &siga[i], 1, msg[i], sizeof(msg[i]),
                                          (const byte *)DST, DSTLEN, aug, 48) != BLST_VERIFY_FAIL)
                fails++;
            msg[i][3] ^= 1;
            {   blst_p1 h1;
                blst_hash_to_g1(&h1, msg[i], sizeof(msg[i]), (const byte *)DST, DSTLEN, NULL, 0);
                put_p1(&h1);
            }
        }
        section("sig");

        /* aggregate verify through the pairing context */
        {
            blst_pairing *ctx = malloc(blst_pairing_sizeof());
            blst_p2_affine agga;
            acc2 = sig[0];
            for (i = 1; i < N; i++) blst_p2_add_or_double(&acc2, &acc2, &sig[i]);
            blst_p2_to_affine(&agga, &acc2);
            put_p2(&acc2);
            blst_pairing_init(ctx, 1, (const byte *)DST, DSTLEN);
            for (i = 0; i < N; i++) {
                blst_p1_affine_compress(aug, &pka[i]);
                if (blst_pairing_aggregate_pk_in_g1(ctx, &pka[i], i == 0 ? &agga : NULL,
                                                    msg[i], sizeof(msg[i]), aug, 48) != BLST_SUCCESS)
                    fails++;
            }
            blst_pairing_commit(ctx);
            if (!blst_pairing_finalverify(ctx, NULL)) fails++;
            free(ctx);
        }

        /* point arithmetic */
        acc1 = pk[0];
        for (i = 1; i < N; i++) {
            blst_p1 t;
            blst_p1_add_or_double(&acc1, &acc1, &pk[i]);            put_p1(&acc1);
            blst_p1_add_or_double_affine(&t, &acc1, &pka[i]);       put_p1(&t);
            blst_p1_double(&t, &t);                                 put_p1(&t);
            blst_p1_mult(&t, &pk[i], sk[i - 1].b, 255);             put_p1(&t);
            blst_p2_mult(&acc2, &sig[i], sk[i - 1].b, 255);         put_p2(&acc2);
            blst_p2_double(&acc2, &acc2);                           put_p2(&acc2);
            blst_p2_add_or_double_affine(&acc2, &acc2, &siga[i]);   put_p2(&acc2);
        }
        {   /* Pippenger */
            const blst_p1_affine *pts[N]; const byte *scs[N]; blst_p1 r;
            limb_t *scratch = malloc(blst_p1s_mult_pippenger_scratch_sizeof(N));
            for (i = 0; i < N; i++) { pts[i] = &pka[i]; scs[i] = sk[i].b; }
            blst_p1s_mult_pippenger(&r, pts, N, scs, 255, scratch);
            put_p1(&r);
            free(scratch);
        }
        section("points");

        /* pairings and Fp12 */
        for (i = 0; i < 4; i++) {
            blst_miller_loop(&f, &siga[i], &pka[i]);    put_fp12(&f);
            blst_final_exp(&g, &f);                     put_fp12(&g);
            blst_fp12_sqr(&h, &g);                      put_fp12(&h);
            blst_fp12_mul(&h, &h, &f);                  put_fp12(&h);
            blst_fp12_inverse(&h, &h);                  put_fp12(&h);
            blst_fp12_cyclotomic_sqr(&h, &g);           put_fp12(&h);
            blst_fp12_frobenius_map(&h, &f, 1 + i % 3); put_fp12(&h);
        }
        {   /* e(P, sk*Q) == e(sk*P, Q) */
            blst_p2 q; blst_p2_affine qa; const blst_p1_affine *g1 = blst_p1_affine_generator();
            const blst_p2_affine *g2 = blst_p2_affine_generator();
            blst_sk_to_pk_in_g2(&q, &sk[0]); blst_p2_to_affine(&qa, &q);
            blst_miller_loop(&f, &qa, g1);  blst_final_exp(&f, &f);
            blst_miller_loop(&g, g2, &pka[0]); blst_final_exp(&g, &g);
            put_fp12(&f); put_fp12(&g);
            if (memcmp(&f, &g, sizeof(f)) != 0) fails++;
            if (blst_fp12_is_one(&f)) fails++;
        }
        section("pairing");
    }

    printf("selfcheck  %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}

/* ---------------------------------------------------------------- bench */
#define BENCH(name, iters, stmt) do {                                   \
    double best = 1e30; int r_, i_;                                     \
    for (r_ = 0; r_ < 7; r_++) {                                        \
        double t0 = now_ns(), t;                                        \
        for (i_ = 0; i_ < (iters); i_++) { stmt; }                      \
        t = (now_ns() - t0) / (iters);                                  \
        if (t < best) best = t;                                         \
    }                                                                   \
    if (best < 1e4)      printf("%-22s %10.1f ns\n", name, best);       \
    else if (best < 1e7) printf("%-22s %10.2f us\n", name, best / 1e3); \
    else                 printf("%-22s %10.2f ms\n", name, best / 1e6); \
    fflush(stdout);                                                     \
} while (0)

static int bench(void)
{
    blst_fp a, b; blst_fr x, y; blst_fp2 a2, b2;
    blst_scalar sk, s; blst_p1 pk, p1; blst_p1_affine pka;
    blst_p2 hash, sig, p2; blst_p2_affine siga;
    blst_fp12 f, g;
    byte buf[96], msg[32], aug[48], sigc[96];
    volatile int sink = 0;

    rng_seed(7);
    rnd_bytes(buf, 96);
    blst_fp_from_bendian(&a, buf); blst_fp_from_bendian(&b, buf + 48);
    a2.fp[0] = a; a2.fp[1] = b; b2.fp[0] = b; b2.fp[1] = a;
    blst_scalar_from_bendian(&s, buf); blst_fr_from_scalar(&x, &s);
    blst_scalar_from_bendian(&s, buf + 32); blst_fr_from_scalar(&y, &s);
    rnd_bytes(buf, 32); blst_keygen(&sk, buf, 32, NULL, 0);
    rnd_bytes(msg, 32);
    blst_sk_to_pk_in_g1(&pk, &sk); blst_p1_to_affine(&pka, &pk); blst_p1_compress(aug, &pk);
    blst_hash_to_g2(&hash, msg, 32, (const byte *)DST, DSTLEN, aug, 48);
    blst_sign_pk_in_g1(&sig, &hash, &sk); blst_p2_to_affine(&siga, &sig);
    blst_p2_compress(sigc, &sig);

    wait_full_speed();

    BENCH("fp_mul",        200000, blst_fp_mul(&a, &a, &b));
    BENCH("fp_sqr",        200000, blst_fp_sqr(&a, &a));
    BENCH("fp_add",        500000, blst_fp_add(&a, &a, &b));
    BENCH("fp_sub",        500000, blst_fp_sub(&a, &a, &b));
    BENCH("fp_mul_by_3",   500000, blst_fp_mul_by_3(&a, &a));
    BENCH("fp_inverse",       200, blst_fp_inverse(&a, &a));
    BENCH("fp_sqrt",          200, sink += blst_fp_sqrt(&b, &a));
    BENCH("fp2_mul",        50000, blst_fp2_mul(&a2, &a2, &b2));
    BENCH("fp2_sqr",        50000, blst_fp2_sqr(&a2, &a2));
    BENCH("fr_mul",        200000, blst_fr_mul(&x, &x, &y));
    BENCH("fr_sqr",        200000, blst_fr_sqr(&x, &x));
    BENCH("fr_add",        500000, blst_fr_add(&x, &x, &y));
    BENCH("sk_to_pk_g1",       50, blst_sk_to_pk_in_g1(&p1, &sk));
    BENCH("hash_to_g2",        50, blst_hash_to_g2(&p2, msg, 32, (const byte *)DST, DSTLEN, aug, 48));
    BENCH("sign_g2",           30, blst_sign_pk_in_g1(&p2, &hash, &sk));
    BENCH("p1_uncompress",    100, sink += blst_p1_uncompress(&pka, aug));
    BENCH("p2_uncompress",    100, sink += blst_p2_uncompress(&siga, sigc));
    BENCH("p1_in_g1",         100, sink += blst_p1_affine_in_g1(&pka));
    BENCH("p2_in_g2",         100, sink += blst_p2_affine_in_g2(&siga));
    BENCH("miller_loop",       20, blst_miller_loop(&f, &siga, &pka));
    BENCH("final_exp",         20, blst_final_exp(&g, &f));
    BENCH("verify (aug)",      10, sink += blst_core_verify_pk_in_g1(&pka, &siga, 1, msg, 32,
                                          (const byte *)DST, DSTLEN, aug, 48));
    return sink == 0x7fffffff;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "bench") == 0) return bench();
    return kat();
}
