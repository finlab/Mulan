// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.comptime;

// std.random — OS entropy and the minimal explicit-state PRNG (xoshiro256++).
// See spec/lib_spec/random-api.md.
//
// The generator is a plain value struct with no global state: copying it duplicates the
// state, methods advance `this`. Entropy comes only from the OS CSPRNG (never time,
// addresses, or rand()); `Random` itself is not a CSPRNG.

public const class RandomException : Exception {
public:
    public RandomException() {
    }
}

private const ulong SPLITMIX_GAMMA = 0x9E3779B97F4A7C15ul;
private const ulong SPLITMIX_MUL1 = 0xBF58476D1CE4E5B9ul;
private const ulong SPLITMIX_MUL2 = 0x94D049BB133111EBul;
private const double INV_2_53 = 1.1102230246251565e-16;  // 2^-53

#if target_os == TargetOS.Windows {
    private const uint BCRYPT_USE_SYSTEM_PREFERRED_RNG = 2;
    private extern int BCryptGenRandom(void* algorithm, byte* buffer, uint count, uint flags);

    void __fill_entropy(byte* buffer, isize count) {
        if count <= 0 { return; }
        int status = 0;
        // SAFETY: buffer points to `count` writable bytes; null selects the system RNG.
        unsafe { status = BCryptGenRandom(null, buffer, count as uint, BCRYPT_USE_SYSTEM_PREFERRED_RNG); }
        if status < 0 { throw new RandomException(); }
    }
}
#elif target_os == TargetOS.Linux {
    private extern long getrandom(void* buffer, usize count, uint flags);

    void __fill_entropy(byte* buffer, isize count) {
        if count <= 0 { return; }
        isize filled = 0;
        while filled < count {
            long got = 0;
            // SAFETY: buffer + filled points to the remaining writable bytes.
            unsafe { got = getrandom((buffer + filled) as void*, (count - filled) as usize, 0); }
            if got <= 0 { throw new RandomException(); }
            filled += got as isize;
        }
    }
}
#elif target_os == TargetOS.MacOS {
    private extern int getentropy(void* buffer, usize count);

    void __fill_entropy(byte* buffer, isize count) {
        if count <= 0 { return; }
        isize filled = 0;
        while filled < count {
            isize chunk = count - filled;
            if chunk > 256 { chunk = 256; }
            int rc = 0;
            // SAFETY: buffer + filled points to `chunk` writable bytes; getentropy accepts <= 256.
            unsafe { rc = getentropy((buffer + filled) as void*, chunk as usize); }
            if rc != 0 { throw new RandomException(); }
            filled += chunk;
        }
    }
}
#else {
    #error "std.random: no OS entropy backend for this target"
}

public ulong random_seed() {
    ulong value = 0;
    // SAFETY: the entropy helper writes eight bytes into this valid local slot.
    unsafe { __fill_entropy((&value) as byte*, 8); }
    return value;
}

// SplitMix64 step: expands one seed into well-mixed xoshiro state words.
private ulong __splitmix_next(ref ulong state) {
    state = state + SPLITMIX_GAMMA;
    ulong z = state;
    z = (z ^ (z >> 30)) * SPLITMIX_MUL1;
    z = (z ^ (z >> 27)) * SPLITMIX_MUL2;
    return z ^ (z >> 31);
}

public struct Random {
private:
    ulong s0;
    ulong s1;
    ulong s2;
    ulong s3;

    private Random() { }

    private ulong __rotl(ulong x, ulong k) {
        return (x << k) | (x >> (64ul - k));
    }

public:
    // Fixed-seed generator: the same seed produces the same sequence on every platform.
    public static Random with_seed(ulong seed) {
        ulong state = seed;
        Random r = Random();
        r.s0 = __splitmix_next(state);
        r.s1 = __splitmix_next(state);
        r.s2 = __splitmix_next(state);
        r.s3 = __splitmix_next(state);
        return r;
    }

    // Seeds the state from OS entropy (four random_seed() words).
    public static Random from_entropy() {
        Random r = Random();
        r.s0 = random_seed();
        r.s1 = random_seed();
        r.s2 = random_seed();
        r.s3 = random_seed();
        return r;
    }

    // xoshiro256++ next value.
    public ulong next_u64() {
        const ulong result = __rotl(s0 + s3, 23) + s0;
        const ulong t = s1 << 17;
        s2 ^= s0;
        s3 ^= s1;
        s1 ^= s2;
        s0 ^= s3;
        s2 ^= t;
        s3 = __rotl(s3, 45);
        return result;
    }

    // Uniform value in [0, bound); rejects the modulo-bias prefix instead of % alone.
    public ulong next_below(ulong bound) {
        if bound == 0ul { throw InvalidOperationException(); }
        const ulong threshold = (0ul - bound) % bound;
        while true {
            const ulong value = next_u64();
            if value >= threshold { return value % bound; }
        }
        return 0ul;
    }

    public bool next_bool() {
        return (next_u64() & 1ul) != 0ul;
    }

    // Uniform double in [0, 1) with 53 bits of precision.
    public double next_f64() {
        const double scaled = (next_u64() >> 11) as double;
        return scaled * INV_2_53;
    }
}
