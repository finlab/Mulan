// std_random_core — xoshiro256++ known vector, seeding, ranges, OS entropy entry points.
unit std_random_core;

use cstd.stdio;
use std.math;
use std.random;

int main() {
    // xoshiro256++ known vector: seed 0 expanded by SplitMix64.
    Random zero = Random.with_seed(0ul);
    if zero.next_u64() != 0x53175d61490b23dful { return 1; }
    if zero.next_u64() != 0x61da6f3dc380d507ul { return 2; }
    if zero.next_u64() != 0x5c0fdf91ec9a7bfcul { return 3; }
    if zero.next_u64() != 0x02eebf8c3bbe5e1aul { return 4; }
    if zero.next_u64() != 0x7eca04ebaf4a5eeaul { return 5; }
    if zero.next_u64() != 0x0543c37757f08d9aul { return 6; }

    Random s42 = Random.with_seed(42ul);
    if s42.next_u64() != 0xd0764d4f4476689ful { return 7; }
    if s42.next_u64() != 0x519e4174576f3791ul { return 8; }

    // Copies carry an independent identical state.
    Random a = Random.with_seed(7ul);
    Random copy = a;
    ulong first_a = a.next_u64();
    ulong first_b = copy.next_u64();
    if first_a != first_b { return 9; }
    if a.next_u64() != copy.next_u64() { return 10; }

    // Different seeds produce different sequences.
    Random s7b = Random.with_seed(7ul);
    Random s8 = Random.with_seed(8ul);
    if s7b.next_u64() == s8.next_u64() { return 11; }

    // next_f64: exact first value for seed 1, then [0, 1) range.
    Random f = Random.with_seed(1ul);
    if abs(f.next_f64() - 0.8116121588818848) > 1e-16 { return 12; }
    Random r = Random.with_seed(12345ul);
    for i in 0..200 {
        double v = r.next_f64();
        if v < 0.0 or v >= 1.0 { return 13; }
        ulong b = r.next_below(6ul);
        if b >= 6ul { return 14; }
    }

    // next_below: bound 1 is always 0; bound 0 throws.
    Random b1 = Random.with_seed(99ul);
    for i in 0..10 {
        if b1.next_below(1ul) != 0ul { return 15; }
    }
    int rejected = 0;
    try { auto x = r.next_below(0ul); } catch (InvalidOperationException e) { rejected += 1; }
    if rejected != 1 { return 16; }

    // next_bool produces both values; next_below(6) hits every bucket.
    Random bools = Random.with_seed(2026ul);
    int trues = 0;
    for i in 0..64 {
        if bools.next_bool() { trues += 1; }
    }
    if trues == 0 or trues == 64 { return 17; }

    Random buckets = Random.with_seed(4242ul);
    int[6] seen = [0, 0, 0, 0, 0, 0];
    for i in 0..600 {
        ulong v = buckets.next_below(6ul);
        if v < 6ul { seen[v as isize] += 1; }
    }
    for i in 0..6 {
        if seen[i] == 0 { return 18; }
    }

    // OS entropy: two draws differ, and from_entropy seeds from it.
    ulong seed_a = random_seed();
    ulong seed_b = random_seed();
    if seed_a == seed_b { return 19; }
    Random e1 = Random.from_entropy();
    Random e2 = Random.from_entropy();
    if e1.next_u64() == e2.next_u64() { return 20; }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"std random core ok"); }
    return 0;
}
