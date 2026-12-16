unit if_float_const;

use cstd.stdio;

const double VALUE = 1.5;
#if VALUE > 1.0 {
const int R = 1;
}
#else {
const int R = 0;
}
const float SMALL = 0.1f;
#if SMALL == 0.1 {
const int S = 1;
}
#else {
const int S = 0;
}
#if 0.1f == 0.1 {
const int T = 1;
}
#else {
const int T = 0;
}
int main() {
    // SAFETY: stdout only.
    unsafe { printf(c"R=%d S=%d T=%d\n", R, S, T); }
    return 0;
}
