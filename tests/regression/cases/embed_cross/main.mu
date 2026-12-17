unit main;

use cstd.stdio;
use data;

int main() {
    if BLOB.length() != 4 or BLOB[2] != 0x7F { return 1; }
    if TABLE[2] != 9 { return 2; }
    // SAFETY: the test owns the writable static array.
    unsafe {
        if MUT[0] != 1 { return 3; }
        MUT[1] = 11;
        if MUT[1] != 11 { return 4; }
    }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"embed cross ok"); }
    return 0;
}
