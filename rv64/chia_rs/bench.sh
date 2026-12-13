#!/bin/sh
# rv64/chia_rs/bench.sh <stock|c64|asm>...
# For each blst variant: build chia_rs against it, run the chia-bls tests, then
# the chia-bls and block-validation benchmarks. Run setup.sh first.
# Raw output goes to rv64/out/chia_rs-<mode>.{build,test,bls,block}.txt
# CHIA_RS selects the checkout (default ~/source/chia_rs-rv64).
out=$(cd "$(dirname "$0")/.." && pwd)/out
mkdir -p $out
cd "${CHIA_RS:-$HOME/source/chia_rs-rv64}" || exit 1
# chia-bls is in the dependency graph twice (clvmr pulls a released one), so
# "-p chia-bls" is ambiguous; select the workspace crates by manifest instead
bls="--manifest-path crates/chia-bls/Cargo.toml"
con="--manifest-path crates/chia-consensus/Cargo.toml"
C="--warm-up-time 3 --measurement-time 4 --sample-size 10 --noplot"
for mode in "$@"; do
    export BLST_RV64_MODE=$mode
    f=$out/chia_rs-$mode
    { cargo bench $bls --no-run && cargo bench $con --no-run; } > $f.build.txt 2>&1 ||
        { echo "BUILD FAILED $mode"; continue; }
    # which blst did we really get?
    cat target/release/build/blst-*/output 2>/dev/null | grep "cargo:warning=blst" | sort | uniq -c >> $f.build.txt
    cargo test --release $bls > $f.test.txt 2>&1
    echo "tests exit $?" >> $f.test.txt
    taskset -c 2 cargo bench $bls --bench verify --bench sign --bench parse -- $C > $f.bls.txt 2>&1
    taskset -c 2 cargo bench $con --bench block-validation -- $C > $f.block.txt 2>&1
    echo "done $mode $(date +%T)"
done
