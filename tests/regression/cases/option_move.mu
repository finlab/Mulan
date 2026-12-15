unit option_move;

use cstd.stdio;

nocopy struct V {
    int[] a;
    int n;
    V() { }
}

V makev(int n) {
    V v = V();
    v.n = n;
    v.a = new int[n];
    return move v;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Option<V> none = None;
        int none_some = 0;
        match none {
            Some(_): { none_some = 1; }
            None: { }
        }
        if none_some != 0 { puts(c"none"); return 1; }

        V v = makev(3);
        Option<V> o = Some(move v);
        int o_none = 0;
        match o {
            Some(_): { }
            None: { o_none = 1; }
        }
        if o_none != 0 { puts(c"some"); return 2; }
        match move o {
            Some(x): { if x.n != 3 { puts(c"payload"); return 3; } }
            None: { puts(c"wrong alt"); return 4; }
        }

        Option<V> p = Some(makev(4));
        Option<V> q = move p;
        match move q {
            Some(x): { if x.n != 4 { puts(c"moved whole"); return 5; } }
            None: { puts(c"moved none"); return 6; }
        }

        Option<V> r = Some(makev(5));
        match r {
            Some(ref x): { if x.n != 5 { puts(c"ref binding"); return 7; } }
            None: { puts(c"ref none"); return 8; }
        }

        Option<int> zi = None;
        int zi_some = 0;
        match zi {
            Some(_): { zi_some = 1; }
            None: { }
        }
        if zi_some != 0 { puts(c"zero value"); return 9; }

        puts(c"option move ok");
    }
    return 0;
}