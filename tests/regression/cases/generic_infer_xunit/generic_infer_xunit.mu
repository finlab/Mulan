unit generic_infer_xunit;

use genx.infer;
use std.option;
use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Box<int> a = make();
        if a.v != 0 { puts(c"target across unit"); return 1; }

        Pair<int, String> p = make_pair<int>();
        if p.a != 0 { puts(c"partial target across unit"); return 2; }

        int x = first_like(Some(5), 0);
        if x != 5 { puts(c"deferred arg across unit"); return 3; }

        Option<int> o = id(Some(7));
        int none = match o {
            Some(_): 0;
            None: 1;
        };
        if none != 0 { puts(c"target arg across unit"); return 4; }
        if o.unwrap_or(-1) != 7 { puts(c"target arg value"); return 5; }

        puts(c"generic infer xunit ok");
    }
    return 0;
}