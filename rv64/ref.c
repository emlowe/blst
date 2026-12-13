/* C reference implementations from src/no_asm.h, compiled under ref_* names. */
#define mul_mont_384 ref_mul_mont_384
#define sqr_mont_384 ref_sqr_mont_384
#define mul_mont_sparse_256 ref_mul_mont_sparse_256
#define sqr_mont_sparse_256 ref_sqr_mont_sparse_256
#define redc_mont_384 ref_redc_mont_384
#define from_mont_384 ref_from_mont_384
#define redc_mont_256 ref_redc_mont_256
#define from_mont_256 ref_from_mont_256
#define add_mod_384 ref_add_mod_384
#define sub_mod_384 ref_sub_mod_384
#define mul_by_3_mod_384 ref_mul_by_3_mod_384
#define cneg_mod_384 ref_cneg_mod_384
#define add_mod_256 ref_add_mod_256
#define sub_mod_256 ref_sub_mod_256
#define mul_by_3_mod_256 ref_mul_by_3_mod_256
#define cneg_mod_256 ref_cneg_mod_256
#include "../src/vect.h"
#include "../src/bytes.h"
#include "../src/no_asm.h"
