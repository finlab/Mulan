unit use_list;

// One `use` imports several units: `use a, b.c, d;` with an accepted trailing comma.
// The statement is atomic: a missing unit imports nothing (reported by the loader).

use cstd.stdio, std.string,;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        String s = "ok";
        if not s.starts_with("o") { puts(c"string unit missing"); return 1; }
        printf(c"%s %ld\n", s.cstr(), s.length());
    }
    return 0;
}
