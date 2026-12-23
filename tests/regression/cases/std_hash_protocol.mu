// std_hash_protocol — IEqual/IHash protocol, SipHash-1-3 vectors, builtin/String intrinsics.
unit std_hash_protocol;

use cstd.stdio;
use std.hash;
use std.interfaces;
use std.string;

struct Point : IEqual, IHash {
    int x;
    int y;

    public Point(int x_value, int y_value) {
        x = x_value;
        y = y_value;
    }

    public bool equals(const ref Point other) const {
        return x == other.x and y == other.y;
    }

    public void hash(ref Hasher state) const {
        state.write_int(x);
        state.write_int(y);
    }
}

enum Color { Red, Green, Blue }

bool same<T>(const ref T a, const ref T b) where T: IEqual {
    return a.equals(b);
}

ulong digest<T>(const ref T value, ulong seed) where T: IHash {
    Hasher h = Hasher.with_seed(seed);
    value.hash(h);
    return h.finish();
}

int main() {
    // SipHash-1-3 + SplitMix64 seed expansion reference vectors.
    Hasher a = Hasher.with_seed(0ul);
    if a.finish() != 0x4126a35f4783e576ul { return 1; }
    Hasher b = Hasher.with_seed(0ul);
    b.write_byte(0x61 as byte);
    if b.finish() != 0x47bb627b6ecfc12cul { return 2; }
    Hasher c = Hasher.with_seed(0ul);
    c.write_byte(0x61 as byte);
    c.write_byte(0x62 as byte);
    c.write_byte(0x63 as byte);
    if c.finish() != 0x5ae8852bbc9f2667ul { return 3; }
    Hasher d = Hasher.with_seed(42ul);
    d.write_ulong(0x0123456789abcdeful);
    if d.finish() != 0xedcf03aad8225be3ul { return 4; }
    Hasher e = Hasher.with_seed(7ul);
    byte[] bytes = [1, 2, 3];
    e.write_bytes(bytes);
    if e.finish() != 0x3a97f58b1fbe3197ul { return 5; }
    Hasher f = Hasher.with_seed(123ul);
    f.write_long(-1);
    if f.finish() != 0x0e0a5eab1528241dul { return 6; }

    // finish() is non-consuming and deterministic; writing can continue.
    if e.finish() != 0x3a97f58b1fbe3197ul { return 7; }
    Hasher g = Hasher.with_seed(7ul);
    g.write_bytes(bytes);
    g.finish();
    g.write_byte(0 as byte);
    Hasher h = Hasher.with_seed(7ul);
    h.write_bytes(bytes);
    h.write_byte(0 as byte);
    if g.finish() != h.finish() { return 8; }

    // Integer writers are fixed-width little-endian; equivalent byte streams match.
    Hasher i1 = Hasher.with_seed(5ul);
    i1.write_int(-1);
    Hasher i2 = Hasher.with_seed(5ul);
    i2.write_byte(0xFF as byte);
    i2.write_byte(0xFF as byte);
    i2.write_byte(0xFF as byte);
    i2.write_byte(0xFF as byte);
    if i1.finish() != i2.finish() { return 9; }

    // Every integer writer writes its canonical width/endianness.
    Hasher w1 = Hasher.with_seed(11ul);
    w1.write_char(-1 as char);
    Hasher w2 = Hasher.with_seed(11ul);
    w2.write_byte(0xFF as byte);
    if w1.finish() != w2.finish() { return 25; }
    w1 = Hasher.with_seed(11ul);
    w1.write_short(-2);
    w2 = Hasher.with_seed(11ul);
    w2.write_byte(0xFE as byte);
    w2.write_byte(0xFF as byte);
    if w1.finish() != w2.finish() { return 26; }
    w1 = Hasher.with_seed(11ul);
    w1.write_ushort(0x8001 as ushort);
    w2 = Hasher.with_seed(11ul);
    w2.write_byte(0x01 as byte);
    w2.write_byte(0x80 as byte);
    if w1.finish() != w2.finish() { return 27; }
    w1 = Hasher.with_seed(11ul);
    w1.write_uint(0x80000001u);
    w2 = Hasher.with_seed(11ul);
    w2.write_byte(0x01 as byte);
    w2.write_byte(0x00 as byte);
    w2.write_byte(0x00 as byte);
    w2.write_byte(0x80 as byte);
    if w1.finish() != w2.finish() { return 28; }
    w1 = Hasher.with_seed(11ul);
    w1.write_long(0x0102030405060708l);
    w2 = Hasher.with_seed(11ul);
    w2.write_byte(0x08 as byte);
    w2.write_byte(0x07 as byte);
    w2.write_byte(0x06 as byte);
    w2.write_byte(0x05 as byte);
    w2.write_byte(0x04 as byte);
    w2.write_byte(0x03 as byte);
    w2.write_byte(0x02 as byte);
    w2.write_byte(0x01 as byte);
    if w1.finish() != w2.finish() { return 29; }
    w1 = Hasher.with_seed(11ul);
    w1.write_isize(-2);
    w2 = Hasher.with_seed(11ul);
    w2.write_byte(0xFE as byte);
    for k in 0..7 { w2.write_byte(0xFF as byte); }
    if w1.finish() != w2.finish() { return 30; }
    w1 = Hasher.with_seed(11ul);
    w1.write_usize(258 as usize);
    w2 = Hasher.with_seed(11ul);
    w2.write_byte(0x02 as byte);
    w2.write_byte(0x01 as byte);
    for k in 0..6 { w2.write_byte(0x00 as byte); }
    if w1.finish() != w2.finish() { return 31; }
    w1 = Hasher.with_seed(11ul);
    w1.write_bytes([0xAA as byte, 0xBB as byte]);
    w2 = Hasher.with_seed(11ul);
    w2.write_ulong(2ul);
    w2.write_byte(0xAA as byte);
    w2.write_byte(0xBB as byte);
    if w1.finish() != w2.finish() { return 32; }

    // Hasher is copyable as a value; copies continue independently.
    Hasher copy_source = Hasher.with_seed(12ul);
    copy_source.write_int(7);
    Hasher copy_one = copy_source;
    Hasher copy_two = copy_source;
    copy_one.write_int(1);
    copy_two.write_int(2);
    if copy_source.finish() == copy_one.finish() { return 33; }
    if copy_one.finish() == copy_two.finish() { return 34; }

    // bool and pointer-width canonical widths.
    Hasher b1 = Hasher.with_seed(6ul);
    b1.write_bool(true);
    Hasher b2 = Hasher.with_seed(6ul);
    b2.write_byte(1 as byte);
    if b1.finish() != b2.finish() { return 10; }
    Hasher p1 = Hasher.with_seed(8ul);
    p1.write_isize(12);
    Hasher p2 = Hasher.with_seed(8ul);
    p2.write_long(12);
    if p1.finish() != p2.finish() { return 11; }

    // Generic IEqual/IHash on scalar, String, struct, and enum receivers.
    int x = 5;
    int y = 5;
    int z = 6;
    if not same(x, y) or same(x, z) { return 12; }
    if digest(x, 1ul) != digest(y, 1ul) { return 13; }
    if digest(x, 1ul) != digest(x, 1ul) { return 14; }

    String s1 = "alpha";
    String s2 = s1.substr(0, 5);
    String s3 = "beta";
    if not same(s1, s2) or same(s1, s3) { return 15; }
    if digest(s1, 2ul) != digest(s2, 2ul) { return 16; }

    // Long heap backed strings hash by content, not representation.
    String long1 = "0123456789abcdef0123456789abcdef";
    String long2 = long1.substr(0, 32);
    if not same(long1, long2) { return 17; }
    if digest(long1, 3ul) != digest(long2, 3ul) { return 18; }

    Point pt1 = Point(1, 2);
    Point pt2 = Point(1, 2);
    Point pt3 = Point(2, 1);
    if not same(pt1, pt2) or same(pt1, pt3) { return 19; }
    if digest(pt1, 4ul) != digest(pt2, 4ul) { return 20; }
    if digest(pt1, 4ul) == digest(pt3, 4ul) { return 21; }

    Color c1 = Color.Red;
    Color c2 = Color.Red;
    Color c3 = Color.Blue;
    if not same(c1, c2) or same(c1, c3) { return 22; }
    if digest(c1, 5ul) != digest(c2, 5ul) { return 23; }
    if digest(c1, 5ul) == digest(c3, 5ul) { return 24; }

    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"std hash protocol ok"); }
    return 0;
}
