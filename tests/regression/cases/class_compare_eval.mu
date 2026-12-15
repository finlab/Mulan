unit class_compare_eval;

use cstd.stdio;

unsafe int calls;
unsafe int live;

class C {
    int v;
    C(int x) {
        v = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~C() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
    int get() { return v; }
}

int tick() {
    // SAFETY: the test driver owns this counter.
    unsafe { calls += 1; }
    return 5;
}

C make(int x) {
    // SAFETY: the test driver owns this counter.
    unsafe { calls += 1; }
    return new C(x);
}

C echo(C x) {
    // SAFETY: the test driver owns this counter.
    unsafe { calls += 1; }
    return x;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int n = 0;
        if tick() > 4 { n = 1; }
        if calls != 1 { puts(c"int compare evaluated twice"); return 1; }

        C a = new C(1);
        if echo(a) != a { puts(c"ref compare wrong"); return 1; }
        if calls != 2 { puts(c"ref compare evaluated twice"); return 1; }
        if live != 1 { puts(c"ref compare temp leaked"); return 1; }

        if make(2) == make(2) { puts(c"identity compare should differ"); return 1; }
        if calls != 4 { puts(c"double make calls wrong"); return 1; }
        if live != 1 { puts(c"double make leaked"); return 1; }

        int p = 0;
        int[2] arr = [1, 2];
        if arr[tick() - 5] == 1 { p = 1; }
        if calls != 5 { puts(c"index eval wrong"); return 1; }
        if p != 1 { puts(c"index value wrong"); return 1; }

        a = null;
        if live != 0 { puts(c"compare cleanup fail"); return 1; }
        puts(c"compare eval ok");
    }
    return 0;
}