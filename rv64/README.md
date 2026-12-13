# RV64 assembly for blst (experiment)

Hand-scheduled RISC-V assembly for the hot BLS12-381 field routines, plus the
64-bit-limb change it depends on. This is an experiment kept in a fork so it is
not lost. It is not proposed upstream.

Developed and measured on one machine: StarFive JH7110 (VisionFive 2), four
SiFive U74 cores at 1.5 GHz, gcc 14, Debian.

## Status

Works, and passes every check listed under "Testing" below. Before relying on
it, know what has **not** been done:

- **No constant-time review.** The code is branch-free with no data-dependent
  addresses by construction, but nobody has audited it, and the U74 gives no
  formal guarantee (Zkt) that `mul`/`mulhu` timing is data-independent.
- **One chip.** It is plain RV64IM and should run on any RV64 core, but it has
  only been run on the U74 and the instruction order is tuned for that core.
- **Only the Rust build is wired up.** `build.sh` and the Go bindings still
  build the C-only library on riscv64 (with 64-bit limbs).
- **Not a complete port.** 21 routines are in assembly; everything else still
  comes from `src/no_asm.h`. See "Is finishing the port worth it?".

## Two layers

1. **64-bit limbs for C builds** (`src/vect.h`, `src/no_asm.h`). This is
   [supranational/blst#109](https://github.com/supranational/blst/pull/109) by
   Ulrich Weigand: `llimb_t` becomes `unsigned __int128` and `quot_rem_n` stops
   assuming an even limb count. One addition here: `-D__BLST_LIMB32__` restores
   the 32-bit limbs. Needs a compiler with `__int128` (gcc, clang).
2. **The assembly** (`rv64/`, `src/no_asm.h`, `src/fp12_tower.c`,
   `bindings/rust/build.rs`). It works on six 64-bit limbs, so it needs layer 1
   for the C code that remains.

Defines, all on top of `__BLST_NO_ASM__`:

| Define | Effect |
|---|---|
| `__BLST_LIMB32__` | 32-bit limbs, as released blst does on riscv64 |
| `__BLST_RV64_ASM__` | `no_asm.h` drops its C versions of the 21 routines; link `rv64/rv64-asm.S` |
| `__BLST_RV64_FP2X2__` | use the lazy-reduction tower code in `fp12_tower.c` (about 2% on verify) |
| `__BLST_RV64_LAZY384X__` | lazy `mul_mont_384x`; measured, no gain, off |

Rust: on riscv64 `build.rs` reads `BLST_RV64_MODE`, one of `stock` (32-bit
limbs), `c64` (64-bit limbs, C only) or `asm` (default).

## Routines

`mul_mont_384`, `sqr_mont_384`, `mul_384`, `sqr_384`, `redc_mont_384`,
`from_mont_384`, `add_mod_384`, `sub_mod_384`, `add_mod_384x384`,
`sub_mod_384x384`, `mul_by_3_mod_384`, `mul_by_8_mod_384`, `cneg_mod_384`,
`mul_mont_sparse_256`, `sqr_mont_sparse_256`, `redc_mont_256`, `from_mont_256`,
`add_mod_256`, `sub_mod_256`, `mul_by_3_mod_256`, `cneg_mod_256`.

RISC-V has no carry flag, so one multiply-accumulate step is eight
instructions (`mul, mulhu, add, sltu, add, add, sltu, add`), the same sequence
OpenSSL, GMP and Go use. Montgomery multiplication is fully unrolled CIOS with
operands, modulus and accumulator in registers; squaring computes the
off-diagonal products once.

## The generator

`rv64-asm.S` is generated and committed, as blst does with its perlasm output:

    python3 rv64/gen.py > rv64/rv64-asm.S

Each routine is written as straight-line code over virtual registers. The
generator then schedules it for a dual-issue in-order pipeline with one
3-cycle multiplier, allocates registers, and checks the result with a built-in
interpreter against Python big integers. The scheduler only reorders along
true dependencies, so tuning it cannot change what a routine computes.

Scheduling matters on this core: `mul_mont_384` takes 312 ns in the naive
order and 234 ns scheduled. `rv64/sweep.sh` and `rv64/mbench.c` time generator
options on real hardware.

## Testing

    sh rv64/test.sh [fuzz iterations]

1. Generator self-test, and `rv64-asm.S` matches the generator output.
2. Known-answer digests through the public API (`harness kat`) against
   `kat.ref`, which was produced by blst's x86_64 assembly build.
3. Differential fuzz of every routine against the C code (`difftest.c`):
   random and corner-case inputs, aliased outputs, random odd moduli. One
   million iterations per width ran with 0 mismatches.

Through Rust, the `chia-bls` test suite passes (90 of 90) in `asm` mode.

## Results (U74, 1.5 GHz, gcc 14 -O2 unless noted)

| Operation | 32-bit limbs | 64-bit C | 64-bit C, -O3 | assembly |
|---|---|---|---|---|
| fp_mul | 2130 ns | 567 ns | 422 ns | 236 ns |
| fp_sqr | 2129 ns | 566 ns | 422 ns | 207 ns |
| fp_add | 188 ns | 107 ns | 77 ns | 46 ns |
| fp2_mul | 7196 ns | 2121 ns | 1619 ns | 901 ns |
| fr_mul | 999 ns | 286 ns | 210 ns | 115 ns |
| hash_to_g2 | 11.86 ms | 3.51 ms | 2.55 ms | 1.51 ms |
| sign_g2 | 12.02 ms | 3.74 ms | 2.87 ms | 1.72 ms |
| miller_loop | 18.64 ms | 6.02 ms | 4.60 ms | 2.47 ms |
| final_exp | 23.18 ms | 8.01 ms | 6.13 ms | 3.49 ms |
| verify (aug scheme) | 78.71 ms | 25.54 ms | 19.41 ms | 10.80 ms |

`sh rv64/build.sh <name> <cc> [flags]` builds a harness variant and
`rv64/out/h-<name> bench` runs it. The board's `ondemand` governor idles at a
fraction of full speed; the harness waits for full frequency before timing.

Per call of `mul_mont_384` (`icount.c`): C at -O2 1247 instructions and 830
cycles, C at -O3 714 and 468, assembly 656 and 345.

## Is finishing the port worth it?

Probably not. A sampling profile (`rv64/prof.sh`) puts 93.8% of verify and
86.3% of sign inside the 21 assembly routines already. What is left is mostly
the C that sequences field operations, plus the constant-time table lookup in
scalar multiplication (4.7% of sign) and SHA-256 (under 2%).

The profile points somewhere else: about 42% of verify is modular addition and
subtraction, which is cheap with a carry flag and is not here. Cheaper
additions (skipping reductions where the spare bits allow it) look like the
better next step. Not attempted.

## chia_rs

`rv64/chia_rs/setup.sh` patches a chia_rs checkout to use this tree and adds a
block-validation benchmark. `rv64/chia_rs/bench.sh stock c64 asm` then builds
chia_rs against each variant, runs the `chia-bls` tests and the benchmarks.

Measured with chia_rs at ac483b36 (0.56.1), Rust 1.92, one core. The
`chia-bls` test suite passes 90 of 90 in all three modes.

| `chia-bls` benchmark | stock | c64 | asm | stock / asm |
|---|---|---|---|---|
| verify | 79.16 ms | 25.72 ms | 10.85 ms | 7.3x |
| sign | 29.72 ms | 8.97 ms | 3.99 ms | 7.4x |
| aggregate verify, 1000 signatures | 27.83 s | 8.54 s | 3.60 s | 7.7x |
| aggregate verify, 1000 cached pairings | 199.2 ms | 66.4 ms | 26.9 ms | 7.4x |
| parse signature | 5.31 ms | 1.55 ms | 0.66 ms | 8.1x |
| parse public key | 3.55 ms | 1.00 ms | 0.40 ms | 8.8x |

Block validation runs mainnet block generators from chia_rs's
`generator-tests` through `run_block_generator2` with the aggregate-signature
check on and no BLS cache:

| Block | Signatures | stock | c64 | asm | stock / asm |
|---|---|---|---|---|---|
| 834752 | 6 | 301 ms | 124 ms | 78 ms | 3.9x |
| 225758 | 10 | 438 ms | 162 ms | 91 ms | 4.8x |
| 4671894 | 532 | 20.94 s | 7.96 s | 4.71 s | 4.4x |
| 1ee588dc | 514 | 18.39 s | 5.85 s | 2.71 s | 6.8x |
| 6fe59b24 | 476 | 17.12 s | 5.51 s | 2.60 s | 6.6x |
| b45268ac | 492 | 17.62 s | 5.62 s | 2.61 s | 6.7x |
| c2a8df0d | 583 | 20.85 s | 6.64 s | 3.08 s | 6.8x |
| e5002df2 | 487 | 17.47 s | 5.59 s | 2.62 s | 6.7x |

The same generators with the signature check off take 2.2 to 2.6 s (stock),
about 1.0 s (c64) and about 0.7 s (asm) for the 500-signature blocks. That
part depends on blst too, because every public key in an AGG_SIG condition is
decompressed and subgroup-checked; what is left for CLVM itself is roughly
0.46 s. So BLS is about 97% of validating such a block with stock blst and
still about 83% with the assembly.

Caveats: the test files carry no block signature, so the benchmark verifies
against a well-formed signature over something else. The verifier does all the
same work and fails only at the final comparison. A node also caches pairings
for transactions it has already seen in the mempool and validates on several
cores, so these are worst-case single-core figures, not sync speed.

## Found along the way

`mul_mont_n` in `src/no_asm.h` returns a non-congruent result when the
multiplicand is not reduced (for example 2^384-1) and the multiplier has
all-ones limbs: a carry is added at the wrong weight. Such inputs are outside
the function's contract and the callers in blst appear not to produce them, so
this is not known to be reachable. `carrycheck.c` demonstrates it. The
assembly returns a·b·R⁻¹ mod p for those inputs.

## Files

| File | Purpose |
|---|---|
| `gen.py` | generator, scheduler, register allocator, self-test |
| `rv64-asm.S` | generated assembly |
| `test.sh` | runs all the checks |
| `harness.c`, `kat.ref`, `build.sh`, `warmup.h` | known-answer test and benchmark |
| `difftest.c`, `ref.c` | differential fuzz against the C code |
| `mbench.c`, `sweep.sh` | per-routine timing, generator option sweep |
| `icount.c` | instructions and cycles per call (needs root for the counters) |
| `prof.c`, `prof.sh` | sampling profile of verify and sign |
| `carrycheck.c` | the `mul_mont_n` carry case |
| `chia_rs/` | chia_rs patch and block-validation benchmark |
