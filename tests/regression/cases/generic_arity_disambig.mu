// generic_arity_disambig — an explicit type-argument list disambiguates same-name templates by arity
// before the ambiguity check.
unit generic_arity_disambig;

use cstd.stdio;

int pick<T>(T value) { return 1; }
int pick<T, U>(T value) { return 2; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if pick<int, int>(7) != 2 { puts(c"arity"); return 1; }
        puts(c"generic arity disambig ok");
    }
    return 0;
}
