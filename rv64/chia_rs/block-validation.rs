// RV64 blst experiment: run real mainnet block generators with and without
// the aggregate-signature check, to see how much of block validation is BLS.
//
// The test files carry no block signature, so a well-formed signature over
// something else is used. The verifier still hashes every message to G2, runs
// every Miller loop and the final exponentiation, and only fails at the very
// last comparison -- the same work as validating the real block.
use chia_bls::{SecretKey, Signature, sign};
use chia_consensus::consensus_constants::TEST_CONSTANTS;
use chia_consensus::flags::ConsensusFlags;
use chia_consensus::run_block_generator::run_block_generator2;
use criterion::{Criterion, black_box, criterion_group, criterion_main};
use std::fs;

fn run(c: &mut Criterion) {
    let mut group = c.benchmark_group("block");
    group.sample_size(10);

    let sk = SecretKey::from_seed(&[1u8; 32]);
    let bogus = sign(&sk, b"not this block");

    for name in &[
        "block-834752",
        "block-225758",
        "block-4671894",
        "block-1ee588dc",
        "block-6fe59b24",
        "block-b45268ac",
        "block-c2a8df0d",
        "block-e5002df2",
    ] {
        let filename = format!("../../generator-tests/{name}.txt");
        let test_file = fs::read_to_string(filename).expect("test file not found");
        let generator = test_file.split_once('\n').expect("invalid test file").0;
        let generator = hex::decode(generator).expect("invalid hex encoded generator");

        let mut block_refs = Vec::<Vec<u8>>::new();
        let filename = format!("../../generator-tests/{name}.env");
        if let Ok(env_hex) = fs::read_to_string(&filename) {
            block_refs.push(hex::decode(env_hex).expect("hex decode env-file"));
        }

        let pairs = match run_block_generator2(
            &generator,
            &block_refs,
            11_000_000_000,
            ConsensusFlags::DONT_VALIDATE_SIGNATURE,
            &Signature::default(),
            None,
            &TEST_CONSTANTS,
        ) {
            Ok((_, conds)) => {
                conds.agg_sig_unsafe.len()
                    + conds
                        .spends
                        .iter()
                        .map(|s| {
                            s.agg_sig_me.len()
                                + s.agg_sig_parent.len()
                                + s.agg_sig_puzzle.len()
                                + s.agg_sig_amount.len()
                                + s.agg_sig_puzzle_amount.len()
                                + s.agg_sig_parent_amount.len()
                                + s.agg_sig_parent_puzzle.len()
                        })
                        .sum::<usize>()
            }
            Err(e) => {
                println!("{name}: generator fails ({e:?}), skipped");
                continue;
            }
        };
        println!("{name}: {pairs} public-key/message pairs");

        group.bench_function(format!("{name} ({pairs} sigs) clvm only"), |b| {
            b.iter(|| {
                let r = run_block_generator2(
                    &generator,
                    &block_refs,
                    11_000_000_000,
                    ConsensusFlags::DONT_VALIDATE_SIGNATURE,
                    &Signature::default(),
                    None,
                    &TEST_CONSTANTS,
                );
                assert!(r.is_ok());
                black_box(r.is_ok())
            });
        });

        group.bench_function(format!("{name} ({pairs} sigs) clvm + signature"), |b| {
            b.iter(|| {
                let r = run_block_generator2(
                    &generator,
                    &block_refs,
                    11_000_000_000,
                    ConsensusFlags::empty(),
                    &bogus,
                    None,
                    &TEST_CONSTANTS,
                );
                // must have reached (and failed) the signature comparison
                assert!(r.is_err());
                black_box(r.is_err())
            });
        });
    }
}

criterion_group!(block, run);
criterion_main!(block);
