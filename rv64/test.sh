#!/bin/sh
# rv64/test.sh [fuzz iterations] : everything that checks the assembly.
#   1. generator self-test (Python model of every routine vs big integers)
#   2. rv64-asm.S is exactly what the generator emits
#   3. known-answer digests through the public blst API       (riscv64 only)
#   4. differential fuzz of each routine against the C code   (riscv64 only)
set -e
cd "$(dirname "$0")/.."
python3 rv64/gen.py --selftest > /dev/null
python3 rv64/gen.py 2>/dev/null | cmp - rv64/rv64-asm.S
echo "generator: selftest ok, rv64-asm.S is up to date"
[ "$(uname -m)" = riscv64 ] || { echo "not riscv64: skipping the on-hardware tests"; exit 0; }
CC=${CC:-gcc}
A="-D__BLST_RV64_ASM__ -D__BLST_RV64_FP2X2__ rv64/rv64-asm.S"
sh rv64/build.sh test-asm $CC -O2 $A
./rv64/out/h-test-asm kat | diff - rv64/kat.ref && echo "known answers: match"
$CC -O2 -fno-builtin -D__BLST_NO_ASM__ -c rv64/ref.c -o rv64/out/ref.o
$CC -O2 rv64/difftest.c rv64/rv64-asm.S rv64/out/ref.o -o rv64/out/difftest
./rv64/out/difftest ${1:-200000}
