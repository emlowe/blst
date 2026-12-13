#!/bin/sh
# Build one harness variant:  rv64/build.sh <name> [compiler and flags...]
# e.g.  rv64/build.sh gcc-c64 gcc -O2
#       rv64/build.sh gcc-asm gcc -O2 -D__BLST_RV64_ASM__ rv64/rv64-asm.S
set -e
cd "$(dirname "$0")/.."
name=$1; shift
cc=$1; shift
mkdir -p rv64/out
$cc -fno-builtin -Wall -Wextra -I bindings -D__BLST_NO_ASM__ "$@" \
    rv64/harness.c src/server.c -o rv64/out/h-$name
