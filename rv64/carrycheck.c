/* Which side is right when the multiplicand is unreduced?  Print inputs and
 * both outputs for the first few disagreements; checked offline with Python. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
typedef uint64_t limb_t;
void mul_mont_384(limb_t *, const limb_t *, const limb_t *, const limb_t *, limb_t);
void ref_mul_mont_384(limb_t *, const limb_t *, const limb_t *, const limb_t *, limb_t);
static const limb_t P[6] = {
    0xb9feffffffffaaabull, 0x1eabfffeb153ffffull, 0x6730d2a0f6b0f624ull,
    0x64774b84f38512bfull, 0x4b1ba7b6434bacd7ull, 0x1a0111ea397fe69aull };
static uint64_t s[2] = { 1, 2 };
static uint64_t rnd(void)
{   uint64_t s1 = s[0], s0 = s[1], r = s0 + s1; s[0] = s0; s1 ^= s1 << 23; s[1] = s1 ^ s0 ^ (s1 >> 18) ^ (s0 >> 5); return r;   }
static void hex(const char *n, const limb_t *a)
{   int i; printf("%s=0x", n); for (i = 5; i >= 0; i--) printf("%016llx", (unsigned long long)a[i]); printf("\n");   }
int main(void)
{
    limb_t a[6], b[6], g[6], w[6]; int i, it, shown = 0;
    for (it = 0; it < 100000 && shown < 3; it++) {
        for (i = 0; i < 6; i++) { a[i] = ~(limb_t)0; b[i] = (rnd() & 1) ? ~(limb_t)0 : rnd(); }
        b[5] = rnd() % 0x1a0111ea397fe69aull;                 /* b < p */
        ref_mul_mont_384(w, a, b, P, 0x89f3fffcfffcfffdull);
        mul_mont_384(g, a, b, P, 0x89f3fffcfffcfffdull);
        if (memcmp(g, w, 48)) { hex("a", a); hex("b", b); hex("asm", g); hex("c", w); shown++; }
    }
    return 0;
}
