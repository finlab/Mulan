// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.hash — non-cryptographic keyed hash protocol (IHash) and SipHash-1-3 Hasher.
//
// See spec/lib_spec/hash-api.md. The hash protocol is streaming: a key writes its
// self-delimiting fields into a keyed Hasher; `finish()` produces the 64-bit digest.
// SipHash-1-3 with a SplitMix64-expanded seed is the 0.1 default algorithm. Hash values
// are not stable across compiler versions and are not cryptographic.

public interface IHash {
    void hash(ref Hasher state) const;
}

private const ulong SPLITMIX_GAMMA = 0x9E3779B97F4A7C15ul;
private const ulong SPLITMIX_MUL1 = 0xBF58476D1CE4E5B9ul;
private const ulong SPLITMIX_MUL2 = 0x94D049BB133111EBul;

private const ulong SIP_V0 = 0x736F6D6570736575ul;
private const ulong SIP_V1 = 0x646F72616E646F6Dul;
private const ulong SIP_V2 = 0x6C7967656E657261ul;
private const ulong SIP_V3 = 0x7465646279746573ul;

// SplitMix64 step used to expand one 64-bit seed into a 128-bit SipHash key.
private ulong __splitmix_next(ref ulong state) {
    state = state + SPLITMIX_GAMMA;
    ulong z = state;
    z = (z ^ (z >> 30ul)) * SPLITMIX_MUL1;
    z = (z ^ (z >> 27ul)) * SPLITMIX_MUL2;
    return z ^ (z >> 31ul);
}

// Compiler-contract helpers for intrinsic builtin hashing. They are referenced by
// compiler-generated calls from generic bodies instantiated with scalar/enum keys;
// ordinary code should use Hasher.write_* directly.
internal void __hash_byte(ref Hasher state, byte value) { state.write_byte(value); }
internal void __hash_char(ref Hasher state, char value) { state.write_char(value); }
internal void __hash_short(ref Hasher state, short value) { state.write_short(value); }
internal void __hash_ushort(ref Hasher state, ushort value) { state.write_ushort(value); }
internal void __hash_int(ref Hasher state, int value) { state.write_int(value); }
internal void __hash_uint(ref Hasher state, uint value) { state.write_uint(value); }
internal void __hash_long(ref Hasher state, long value) { state.write_long(value); }
internal void __hash_ulong(ref Hasher state, ulong value) { state.write_ulong(value); }
internal void __hash_isize(ref Hasher state, isize value) { state.write_isize(value); }
internal void __hash_usize(ref Hasher state, usize value) { state.write_usize(value); }
internal void __hash_bool(ref Hasher state, bool value) { state.write_bool(value); }

public struct Hasher {
private:
    ulong v0;
    ulong v1;
    ulong v2;
    ulong v3;
    ulong total_len;
    ulong buffered_bits;
    int buffered_bytes;

    private Hasher() {
        v0 = 0ul;
        v1 = 0ul;
        v2 = 0ul;
        v3 = 0ul;
        total_len = 0ul;
        buffered_bits = 0ul;
        buffered_bytes = 0;
    }

    private ulong __rotl(ulong x, ulong k) {
        return (x << k) | (x >> (64ul - k));
    }

    private void __sipround() {
        v0 = v0 + v1;
        v1 = __rotl(v1, 13ul);
        v1 = v1 ^ v0;
        v0 = __rotl(v0, 32ul);
        v2 = v2 + v3;
        v3 = __rotl(v3, 16ul);
        v3 = v3 ^ v2;
        v0 = v0 + v3;
        v3 = __rotl(v3, 21ul);
        v3 = v3 ^ v0;
        v2 = v2 + v1;
        v1 = __rotl(v1, 17ul);
        v1 = v1 ^ v2;
        v2 = __rotl(v2, 32ul);
    }

    private void __compress(ulong block) {
        v3 = v3 ^ block;
        __sipround();
        v0 = v0 ^ block;
    }

    // Writes the low `count` bytes of `bits` in little-endian order.
    private void __write_le(ulong bits, int count) {
        int i = 0;
        while i < count {
            write_byte((bits & 0xFFul) as byte);
            bits = bits >> 8ul;
            i += 1;
        }
    }

    private ulong __finalize() {
        const ulong final_block = ((total_len & 0xFFul) << 56ul) | buffered_bits;
        __compress(final_block);
        v2 = v2 ^ 0xFFul;
        __sipround();
        __sipround();
        __sipround();
        return v0 ^ v1 ^ v2 ^ v3;
    }

public:
    // Fixed-seed hasher: the same seed and byte sequence produce the same digest on every
    // platform for this implementation version (SipHash needs a 128-bit key; SplitMix64
    // expands the 64-bit seed).
    public static Hasher with_seed(ulong seed) {
        ulong state = seed;
        const ulong k0 = __splitmix_next(state);
        const ulong k1 = __splitmix_next(state);
        Hasher h = Hasher();
        h.v0 = k0 ^ SIP_V0;
        h.v1 = k1 ^ SIP_V1;
        h.v2 = k0 ^ SIP_V2;
        h.v3 = k1 ^ SIP_V3;
        return h;
    }

    public void write_byte(byte value) {
        const ulong shift = (buffered_bytes as ulong) * 8ul;
        buffered_bits = buffered_bits | ((value as ulong) << shift);
        buffered_bytes += 1;
        total_len += 1ul;
        if buffered_bytes == 8 {
            const ulong block = buffered_bits;
            buffered_bits = 0ul;
            buffered_bytes = 0;
            __compress(block);
        }
    }

    public void write_bool(bool value) {
        if value {
            write_byte(1 as byte);
        } else {
            write_byte(0 as byte);
        }
    }

    public void write_char(char value) {
        __write_le((value as long) as ulong, 1);
    }

    public void write_short(short value) {
        __write_le((value as long) as ulong, 2);
    }

    public void write_ushort(ushort value) {
        __write_le(value as ulong, 2);
    }

    public void write_int(int value) {
        __write_le((value as long) as ulong, 4);
    }

    public void write_uint(uint value) {
        __write_le(value as ulong, 4);
    }

    public void write_long(long value) {
        __write_le(value as ulong, 8);
    }

    public void write_ulong(ulong value) {
        __write_le(value, 8);
    }

    // Pointer-width integers use a canonical 64-bit width so fixed-seed digests are
    // independent of the target pointer width.
    public void write_isize(isize value) {
        __write_le((value as long) as ulong, 8);
    }

    public void write_usize(usize value) {
        __write_le(value as ulong, 8);
    }

    // Length-prefixed byte string (64-bit unsigned element count, then the bytes).
    public void write_bytes(const byte[] data) {
        if data == null {
            write_ulong(0ul);
            return;
        }
        const isize count = data.length();
        write_ulong(count as ulong);
        isize i = 0;
        while i < count {
            write_byte(data[i]);
            i += 1;
        }
    }

    // Returns the digest of the bytes written so far without mutating this hasher.
    public ulong finish() const {
        Hasher copy = Hasher();
        copy.v0 = v0;
        copy.v1 = v1;
        copy.v2 = v2;
        copy.v3 = v3;
        copy.total_len = total_len;
        copy.buffered_bits = buffered_bits;
        copy.buffered_bytes = buffered_bytes;
        return copy.__finalize();
    }
}
