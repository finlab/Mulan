unit main;

use cstd.stdio;
use defs;
use a;

int main() {
    S s = {3};
    // SAFETY: the test prints through C stdio.
    unsafe { printf(c"h=%d\n", s.hidden()); }
    return 0;
}
