unit step7_literal_string_temp;
use cstd.stdio;

int main() {
    int i = 0;
    int total = 0;
    while i < 1000 {
        total += "hello".length() as int;
        i += 1;
    }
    if total != 5000 { return 1; }
    // SAFETY: writes to stdout through C stdio.
    unsafe { printf(c"done\n"); }
    return 0;
}
