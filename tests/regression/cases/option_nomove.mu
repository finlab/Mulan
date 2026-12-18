unit option_nomove;

use cstd.stdio;

nomove struct P { int x; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        P p = {};
        p.x = 7;
        Option<P> a = Some(p);
        Option<P> b = a;
        match b {
            Some(x): { if x.x != 7 { puts(c"payload"); return 1; } }
            None: { puts(c"none"); return 2; }
        }
        puts(c"option nomove ok");
    }
    return 0;
}