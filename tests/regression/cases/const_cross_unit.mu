unit const_cross_unit;

use cstd.stdio;

int main() {
    // SAFETY: constant comparisons only.
    unsafe {
        if EOF == -1 { } else { return 1; }
        if EOF != -1 { return 2; }
        if not (EOF == -1) { return 3; }
        if EOF < 0 { } else { return 4; }
        if EOF != (-1 as int) { return 5; }
    }
    return 0;
}