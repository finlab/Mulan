unit delegate_inline;

use cstd.stdio;

unsafe int live;

class Box {
    int id;
    Box(int x) {
        id = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live = live + 1; }
    }
    ~Box() {
        // SAFETY: the test driver owns this counter.
        unsafe { live = live - 1; }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int x = 7;
        if (lambda [x] (int a) => a + x)(3) != 10 { puts(c"scalar"); return 1; }

        String s = "hello";
        if (lambda [s] () => s.length() as int)() != 5 { puts(c"string"); return 2; }

        // The environment's own reference to the object is released after the call.
        Box b = new Box(1);
        if (lambda [b] () => b.id)() != 1 { puts(c"class"); return 3; }
        b = null;

        int y = 2;
        if (lambda [x, y] (int a) => a * x + y)(4) != 30 { puts(c"two captures"); return 4; }

        // Nested: the inner lambda is immediately invoked inside the outer body.
        if (lambda [x, y] () => (lambda [y] (int a) => a + y)(x))() != 9 { puts(c"nested"); return 5; }

        if live != 0 { puts(c"class release"); return 6; }
        puts(c"delegate inline ok");
    }
    return 0;
}