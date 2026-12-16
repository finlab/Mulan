unit if_enum_xunit;

use cstd.stdio;
use dep;

#if dep.Color.Red == dep.Color.Red {
const int R = 1;
}
#else {
const int R = 0;
}
#if dep.Red != dep.Color.Green {
const int G = 1;
}
#else {
const int G = 0;
}
int main() {
    // SAFETY: stdout only.
    unsafe { printf(c"R=%d G=%d\n", R, G); }
    return 0;
}
