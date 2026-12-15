// bool_ops.mu — precedence of not/and/or against comparisons
// not binds looser than == but tighter than and; and binds tighter than or;
// bitwise binds tighter than comparison.
unit bool_ops;

use cstd.stdio;

void print_int(int v) {
    // SAFETY: writes to stdout only; no pointer or memory access.
    unsafe {
        if v == 0 {
            putchar('0');
            return;
        }
        if v < 0 {
            putchar('-');
            v = -v;
        }
        int[20] digits = [];
        int i = 0;
        while v > 0 {
            digits[i] = v % 10;
            v /= 10;
            i += 1;
        }
        while i > 0 {
            i -= 1;
            putchar('0' + digits[i]);
        }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // ---------- not a == b: not applies to the whole comparison ----------
        int x = 5, y = 5;
        if not x == y {
            puts(c"WRONG: not x == y as ((not x) == y)");
        } else {
            puts(c"not x == y means not (x == y)");
        }
        int a2 = 3, b2 = 7;
        if not a2 == b2 {
            puts(c"not 3 == 7 is true");
        }

        // ---------- not a and b: means (not a) and b, not not (a and b) ----------
        bool a = true;
        bool b = false;
        if not a and b {
            puts(c"not a and b is true");
        } else {
            puts(c"not a and b is false");
        }
        if not (a and b) {
            puts(c"not (a and b) is true");
        } else {
            puts(c"not (a and b) is false");
        }

        // ---------- and binds tighter than or: p or (q and r) ----------
        bool p = true;
        bool q = false;
        bool r = false;
        if p or q and r {
            puts(c"p or q and r is true");
        } else {
            puts(c"WRONG: (p or q) and r");
        }

        // ---------- == compares two comparisons; comparisons are not chainable ----------
        if (1 < 2) == (2 < 3) {
            puts(c"1 < 2 == 2 < 3 is true");
        } else {
            puts(c"1 < 2 == 2 < 3 is false");
        }

        // ---------- not applies to the whole result of != ----------
        if not 1 == 2 {
            puts(c"not 1 == 2 is true");
        }

        // ---------- double negation returns the original value ----------
        if not not p {
            puts(c"not not p is true");
        }
        if not not q {
            puts(c"not not q is true");
        } else {
            puts(c"not not q is false");
        }

        // ---------- truth table of bool combinations ----------
        for i in 0..4 {
            bool s = i >= 2;         // false false true true
            bool t = i % 2 == 0;     // true  false true false
            print_int(i); putchar(' ');
            if s and t { putchar('A'); }
            if s and not t { putchar('B'); }
            if not s and t { putchar('C'); }
            if not s and not t { putchar('D'); }
            putchar('\n');
        }
    }

    return 0;
}
