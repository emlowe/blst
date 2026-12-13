#!/bin/sh
# rv64/prof.sh : flat sampling profile of verify and sign with the assembly build
set -e
cd "$(dirname "$0")/.."
o=rv64/out/prof; mkdir -p $o
F="-O2 -fno-builtin -I bindings -D__BLST_NO_ASM__ -D__BLST_RV64_ASM__ -D__BLST_RV64_FP2X2__"
gcc $F -c rv64/prof.c -o $o/prof.o
gcc $F -c src/server.c -o $o/server.o
gcc $F -c rv64/rv64-asm.S -o $o/asm.o
gcc -pg -static $o/prof.o $o/server.o $o/asm.o -o $o/prof
nm $o/asm.o | awk '$2=="T"{print $3}' > $o/asm.syms
for w in "verify 2500" "sign 6000"; do
    set -- $w
    (cd $o && taskset -c 0 ./prof $1 $2 && gprof -b -p ./prof gmon.out > flat-$1.txt)
    echo "== $1: top symbols"
    sed -n 6,26p $o/flat-$1.txt
    echo "== $1: share of samples in assembly routines"
    awk 'NR==FNR{a[$1]=1;next} FNR>5 && NF>=3 {n=$NF; t+=$1; if(a[n]) s+=$1} END{printf "asm %.1f%%  everything else %.1f%%\n", s, t-s}' $o/asm.syms $o/flat-$1.txt
done
