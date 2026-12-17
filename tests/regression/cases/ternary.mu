unit ternary;

use cstd.stdio;
use std.string;

unsafe int live;
unsafe int calls;
unsafe int side;

class C {
    int v;
    C(int n) {
        v = n;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~C() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

struct P { int x; int y; }

enum Color { Red, Green, Blue }

int tag(int n) {
    // SAFETY: the test driver owns this counter.
    unsafe { calls += 1; }
    return n;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        bool pick = true;
        int a = 1;

        int x = 10 if a > 0 else 20;
        if x != 10 { puts(c"then fail"); return 1; }
        x = 10 if a < 0 else 20;
        if x != 20 { puts(c"else fail"); return 2; }

        int v = tag(10) if a > 0 else tag(20);
        if v != 10 or calls != 1 { puts(c"short-circuit fail"); return 3; }

        int z = 0;
        int r = 1 if z == 0 else (2 if z == 1 else 3);
        if r != 1 { puts(c"nested then fail"); return 4; }
        r = 1 if z == 5 else (2 if z == 1 else 3);
        if r != 3 { puts(c"nested else fail"); return 5; }

        double d = 1.0 if a > 0 else 2.5;
        if d != 1.0 { puts(c"literal adapt fail"); return 6; }
        float f = 1.5;
        double d2 = f if a > 0 else 2.0;
        if d2 != 1.5 { puts(c"widen fail"); return 7; }

        P p1 = {1, 2};
        P p2 = {3, 4};
        P p3 = p1 if pick else p2;
        if p3.x != 1 or p3.y != 2 { puts(c"struct fail"); return 8; }

        int* np = null if pick else &a;
        if np != null { puts(c"null fail"); return 9; }

        Color col = Color.Red if pick else Color.Blue;
        if col != Color.Red { puts(c"enum fail"); return 10; }

        {
            C c1 = new C(1);
            C c2 = new C(2);
            if live != 2 { puts(c"live a fail"); return 12; }
            C c3 = c1 if pick else c2;
            if live != 2 { puts(c"live b fail"); return 13; }
            if c3.v != 1 { puts(c"ref fail"); return 14; }

            pick = false;
            C c4 = new C(7) if pick else new C(8);
            if live != 3 { puts(c"live c fail"); return 15; }
            if c4.v != 8 { puts(c"new fail"); return 16; }
            pick = true;
        }
        if live != 0 { puts(c"rc cleanup fail"); return 17; }

        String s1 = "abc";
        String s2 = "de";
        String s3 = s1 if pick else s2;
        if s3.length() != 3 { puts(c"string fail"); return 18; }
        String s4 = s1.concat(s2) if pick else s2;
        if s4.length() != 5 { puts(c"string owned fail"); return 19; }

        puts(c"ternary ok");
    }
    return 0;
}
