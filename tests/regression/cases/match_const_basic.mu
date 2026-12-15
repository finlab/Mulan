// match_const_basic.mu — match: multiple values, half-open ranges, exhaustive enums, else, nesting and break binding
unit match_const_basic;

use cstd.stdio;

enum Color { Red, Green, Blue }

void pi(int v) {
    // SAFETY: writes to stdout only; no pointer or memory access.
    unsafe {
        if v == 0 {
            putchar('0');
            putchar('\n');
            return;
        }
        if v < 0 {
            putchar('-');
            v = -v;
        }
        int[20] d = [];
        int i = 0;
        while v > 0 {
            d[i] = v % 10;
            v /= 10;
            i += 1;
        }
        while i > 0 {
            i -= 1;
            putchar('0' + d[i]);
        }
        putchar('\n');
    }
}

int classify(int code) {
    match code {
        0: { return 0; }
        1: { return 1; }
        2: { return 1; }
        3..10: { return 2; }
        else: { return -1; }
    }
}

// Exhaustive enum: without an else every member must be covered (a missing one is a compile error)
int paint(Color c) {
    match c {
        Color.Red:   { return 11; }
        Color.Green: { return 22; }
        Color.Blue:  { return 33; }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        for i in 0..12 {
            pi(classify(i));
        }
        pi(paint(Color.Red));
        pi(paint(Color.Green));
        pi(paint(Color.Blue));

        // nesting: break/continue inside a match belong to the enclosing loop
        int n = 0;
        for i in 0..5 {
            match i {
                0: { continue; }
                1: { n += 100; }
                2..4: { n += 10; }
                else: { n += 1; }
            }
            n += 1;
        }
        pi(n);

        // char range (half-open: 'a'..'{' includes 'z')
        char ch = 'q';
        match ch {
            'a'..'{': { pi(1); }
            else: { pi(2); }
        }

        // empty match body / integer match with else: a non-match is skipped
        int k = 7;
        match k { else: { } }
        match k {
            3: { pi(9); }
            else: { }
        }
    }
    return 0;
}
