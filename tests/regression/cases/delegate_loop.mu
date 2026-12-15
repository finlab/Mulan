unit delegate_loop;

use cstd.stdio;

type Get = delegate () => int;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // One environment per iteration: every lambda keeps its own value.
        Get[3] fs = [];
        for i in 0..3 {
            fs[i] = lambda [i] () => i as int;
        }
        if fs[0]() != 0 or fs[1]() != 1 or fs[2]() != 2 {
            puts(c"per iteration");
            return 1;
        }

        // The same loop with `[ref i]` shares one variable.
        Get[3] refs = [];
        int shared_value = 0;
        for j in 0..3 {
            shared_value = j as int;
            refs[j] = lambda [ref shared_value] () => shared_value;
        }
        if refs[0]() != 2 or refs[2]() != 2 {
            puts(c"shared ref");
            return 2;
        }

        // Null comparison.
        Get empty = null;
        if not (empty == null) { puts(c"null eq"); return 3; }
        Get notnull = lambda [shared_value] () => shared_value;
        if notnull == null { puts(c"non-null"); return 4; }
        if not (notnull != null) { puts(c"non-null ne"); return 5; }

        puts(c"delegate loop ok");
    }
    return 0;
}