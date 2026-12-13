#!/bin/sh
# Point a chia_rs checkout at this blst tree and add the block benchmark.
#   rv64/chia_rs/setup.sh [chia_rs checkout, default ~/source/chia_rs-rv64]
set -e
blst=$(cd "$(dirname "$0")/../.." && pwd)
cd "${1:-$HOME/source/chia_rs-rv64}"
cp "$blst/rv64/chia_rs/block-validation.rs" crates/chia-consensus/benches/
grep -q 'name = "block-validation"' crates/chia-consensus/Cargo.toml || cat >> crates/chia-consensus/Cargo.toml <<'T'

[[bench]]
name = "block-validation"
harness = false
T
grep -q '^\[patch.crates-io\]' Cargo.toml || cat >> Cargo.toml <<T

# RV64 blst experiment
[patch.crates-io]
blst = { path = "$blst/bindings/rust" }
T
# the lock file pins the released blst; without this the patch is ignored
cargo update -p blst
git status --short
