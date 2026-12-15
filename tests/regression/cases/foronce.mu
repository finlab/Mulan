unit foronce;

use cstd.stdio;

unsafe int calls;

int idx() {
    // SAFETY: the test driver owns this counter.
    unsafe { calls += 1; }
    return 0;
}

struct Row { int[3] v; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio and its own counter.
    unsafe {
        Row[2] rows = [];
        rows[0].v[0] = 9;
        int t = 0;
        Row r = rows[idx()];
        for i in 0..r.v.length() {
            t += r.v[i];
        }
        if calls == 1 and t == 9 { puts(c"seq evaluated once ok"); }

        for i in 0..rows[0].v.length() {
            int v = rows[0].v[i];
            v += 100;
        }
        if rows[0].v[0] == 9 { puts(c"by value ok"); }
    }
    return 0;
}
