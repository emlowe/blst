/* Micro-benchmark for individual rv64 assembly routines (no libblst needed). */
#include "warmup.h"
#include <stdint.h>
#include <string.h>

typedef uint64_t limb_t;
void mul_mont_384(limb_t *ret, const limb_t *a, const limb_t *b, const limb_t *p, limb_t n0);
void sqr_mont_384(limb_t *ret, const limb_t *a, const limb_t *p, limb_t n0);
void mul_mont_sparse_256(limb_t *ret, const limb_t *a, const limb_t *b, const limb_t *p, limb_t n0);

static const limb_t P[6] = {
    0xb9feffffffffaaabull, 0x1eabfffeb153ffffull, 0x6730d2a0f6b0f624ull,
    0x64774b84f38512bfull, 0x4b1ba7b6434bacd7ull, 0x1a0111ea397fe69aull };
static const limb_t R[4] = {
    0xffffffff00000001ull, 0x53bda402fffe5bfeull, 0x3339d80809a1d805ull, 0x73eda753299d7d48ull };
#define P0 0x89f3fffcfffcfffdull
#define R0 0xfffffffeffffffffull

#define BENCH(name, iters, stmt) do {                                   \
    double best = 1e30; int r_, i_;                                     \
    for (r_ = 0; r_ < 9; r_++) {                                        \
        double t0 = now_ns(), t;                                        \
        for (i_ = 0; i_ < (iters); i_++) { stmt; }                      \
        t = (now_ns() - t0) / (iters);                                  \
        if (t < best) best = t;                                         \
    }                                                                   \
    printf("%s %.1f ns  ", name, best);                                 \
} while (0)

int main(int argc, char **argv)
{
    limb_t a[6] = {1,2,3,4,5,6}, b[6] = {7,8,9,10,11,0x1234};
    limb_t x[4] = {1,2,3,4}, y[4] = {5,6,7,8};
    (void)argc; (void)argv;
    wait_full_speed();
    BENCH("mul384", 300000, mul_mont_384(a, a, b, P, P0));
    BENCH("sqr384", 300000, sqr_mont_384(a, a, P, P0));
    BENCH("mul256", 300000, mul_mont_sparse_256(x, x, y, R, R0));
    printf("\n");
    return (int)(a[0] & x[0] & 0);
}
