unit delegate_this;

use cstd.stdio;

type Get = delegate () => int;
type Bump = delegate () => void;

class Counter {
    int n;
    Counter(int start) { n = start; }
    Get getter() { return lambda [this] () => n; }
    Bump bumper() { return lambda [this] () => { n = n + 1; }; }
}

struct Pair {
    int a;
    int b;
    Get sum() { return lambda [this] () => a + b; }
}

struct Accum {
    int total;
    Bump add(int by) { return lambda [ref this, by] () => { total = total + by; }; }
    Get read() { return lambda [ref this] () => total; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // Class: the handle is captured, so the lambda sees the live object.
        Counter c = new Counter(10);
        Get g = c.getter();
        Bump b = c.bumper();
        b();
        b();
        if g() != 12 { puts(c"class this"); return 1; }
        c = null;
        if g() != 12 { puts(c"class keepalive"); return 2; }

        // Struct: a copy is captured, so later changes to the original are not visible.
        Pair p = { 3, 4 };
        Get s = p.sum();
        p.a = 100;
        if s() != 7 { puts(c"struct copy"); return 3; }

        // Struct with `[ref this]`: writes reach the original object.
        Accum acc = { 0 };
        Bump add = acc.add(5);
        add();
        add();
        Get read = acc.read();
        if read() != 10 { puts(c"ref this"); return 4; }

        puts(c"delegate this ok");
    }
    return 0;
}