unit para_section_loop;

use cstd.stdio;

// A `para` section's own loops may break/continue, and a lambda body inside a section
// owns its `return` (S16.2.R01.3).
type Fn = delegate () => int;

int main() {
    int base = 4;
    para {
        {
            // Reading an enclosing local by value is a normal capture.
            int scaled = base * 2;
            if scaled != 8 { }
            int i = 0;
            while i < 10 {
                i += 1;
                if i == 3 { continue; }
                if i == 5 { break; }
            }
        }
        {
            int local = 4;
            Fn f = lambda [local] () => { return local * 2; };
            if f() != 8 { }
        }
    }
    // SAFETY: the test driver only writes to stdout.
    unsafe { puts(c"para section loop ok"); }
    return 0;
}
