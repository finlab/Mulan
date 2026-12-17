unit extend_static_default;

use cstd.stdio;

interface Factory {
    static int make() { return 5; }
}

struct Plain {
    byte _;
}

extend Plain with Factory;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if Plain.make() != 5 { puts(c"extend static default"); return 1; }
        puts(c"extend static default ok");
    }
    return 0;
}
