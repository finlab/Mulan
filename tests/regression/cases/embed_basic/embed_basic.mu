unit embed_basic;

use cstd.stdio;

const byte[4] BLOB = embed("blob.bin");
const auto BLOB_AUTO = embed("blob.bin");
const auto SCALAR = 2;
const int[4] TABLE = [10, 20, 30, 40];
const auto NESTED = [[1, 2], [3, 4]];
const ushort[2] WIDE = [1, 0x1234];
const int[4] RANGE = [0..=3];
unsafe int[2] MUT = [5, 6];
unsafe byte[4] MUT_BLOB = embed("blob.bin");

int main() {
    if BLOB.length() != 4 or BLOB_AUTO.length() != 4 { return 1; }
    if BLOB[0] != 0 or BLOB[1] != 1 or BLOB[2] != 0x7F or BLOB[3] != 0xFF { return 2; }
    if BLOB_AUTO[3] != 0xFF { return 3; }
    if SCALAR != 2 { return 4; }
    if TABLE[3] != 40 or NESTED[1][0] != 3 or WIDE[1] != 0x1234 { return 5; }
    if RANGE[3] != 3 { return 10; }
    const auto local = embed("blob.bin");
    if local.length() != 4 or local[2] != 0x7F { return 6; }
    // SAFETY: the test owns the writable static array.
    unsafe {
        if MUT[0] != 5 { return 7; }
        MUT[1] = 9;
        if MUT[1] != 9 { return 8; }
        MUT[0] += 2;
        if MUT[0] != 7 { return 9; }
        if MUT_BLOB[2] != 0x7F { return 11; }
        MUT_BLOB[2] = 0x11;
        if MUT_BLOB[2] != 0x11 { return 12; }
    }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"embed ok"); }
    return 0;
}
