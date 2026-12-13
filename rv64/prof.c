/* Where does the time go once the hot field routines are in assembly?
 * Built without -pg and linked with it, so glibc's PC sampling runs but no
 * function is instrumented:  see rv64/prof.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blst.h"

#define DST "BLS_SIG_BLS12381G2_XMD:SHA-256_SSWU_RO_AUG_"

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "verify";
    int n = argc > 2 ? atoi(argv[2]) : 1000, i, ok = 0;
    byte ikm[32], msg[32], aug[48];
    blst_scalar sk; blst_p1 pk; blst_p1_affine pka;
    blst_p2 hash, sig; blst_p2_affine siga;

    for (i = 0; i < 32; i++) { ikm[i] = (byte)(i * 7 + 1); msg[i] = (byte)(i * 13 + 5); }
    blst_keygen(&sk, ikm, 32, NULL, 0);
    blst_sk_to_pk_in_g1(&pk, &sk); blst_p1_to_affine(&pka, &pk); blst_p1_compress(aug, &pk);
    blst_hash_to_g2(&hash, msg, 32, (const byte *)DST, sizeof(DST) - 1, aug, 48);
    blst_sign_pk_in_g1(&sig, &hash, &sk); blst_p2_to_affine(&siga, &sig);

    if (strcmp(what, "verify") == 0) {
        for (i = 0; i < n; i++)
            ok += blst_core_verify_pk_in_g1(&pka, &siga, 1, msg, 32, (const byte *)DST,
                                            sizeof(DST) - 1, aug, 48) == BLST_SUCCESS;
    } else {
        for (i = 0; i < n; i++) {
            msg[0] = (byte)i;
            blst_hash_to_g2(&hash, msg, 32, (const byte *)DST, sizeof(DST) - 1, aug, 48);
            blst_sign_pk_in_g1(&sig, &hash, &sk);
            ok += !blst_p2_is_inf(&sig);
        }
    }
    printf("%s x%d ok=%d\n", what, n, ok);
    return 0;
}
