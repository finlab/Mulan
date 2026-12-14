unit match_const;

// `match` on integers, `char` and enums: constant patterns, ranges, guards, and the expression form.
use cstd.stdio;

enum Color { Red, Green, Blue }

int classify(int n) {
    return match n {
        0: 100;
        1: 101;
        2: 101;
        3..5: 102;      // half-open: [3, 5)
        5..=7: 103;     // inclusive: [5, 8)
        8 if n < 9: 104;
        else: 105;
    };
}

// An exhaustive enum match needs no `else`, even in the expression form.
int color_code(Color c) {
    return match c {
        Color.Red: 1;
        Color.Green: 2;
        Color.Blue: 3;
    };
}

int char_class(char ch) {
    return match ch {
        'a'..'z': 1;
        '0'..'9': 2;
        else: 0;
    };
}

const bool ENABLED = true;

// A bool match has two values, so an exhaustive one needs no `else`.
int flag_value(bool b) {
    return match b {
        true: 1;
        false: 0;
    };
}

int configured(bool b) {
    return match b {
        ENABLED: 10;
        else: 20;
    };
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if classify(0) != 100 { puts(c"literal"); return 1; }
        if classify(1) != 101 { puts(c"one"); return 2; }
        if classify(2) != 101 { puts(c"two"); return 3; }
        if classify(4) != 102 { puts(c"half-open range"); return 4; }
        if classify(7) != 103 { puts(c"inclusive range"); return 5; }
        if classify(8) != 104 { puts(c"guard"); return 6; }
        if classify(9) != 105 { puts(c"else"); return 7; }

        if color_code(Color.Green) != 2 { puts(c"enum"); return 8; }
        if char_class('q') != 1 or char_class('7') != 2 or char_class('!') != 0 {
            puts(c"char ranges");
            return 9;
        }

        if flag_value(true) != 1 or flag_value(false) != 0 { puts(c"bool"); return 13; }
        if configured(true) != 10 or configured(false) != 20 { puts(c"const bool pattern"); return 14; }

        // statement form
        int total = 0;
        match 3 {
            1: { total = 10; }
            2: { total = 10; }
            3: { total = 30; }
            else: { total = 0; }
        }
        if total != 30 { puts(c"statement form"); return 10; }

        // a failed guard falls through to the next arm that matches
        int x = 5;
        int r = match x {
            5 if false: 1;
            5: 2;
            else: 3;
        };
        if r != 2 { puts(c"guard fallthrough"); return 11; }

        // a guard arm before a range arm that covers the same value: the guard is
        // evaluated first, so it wins when it succeeds (S05.2.R04.7 only rejects a
        // guarded arm overlapping an earlier unguarded arm).
        int s = 12;
        int t = match s {
            12 if s == 12: 2;
            10..13: 1;
            else: 3;
        };
        if t != 2 { puts(c"range precedence"); return 12; }

        puts(c"match const ok");
    }
    return 0;
}
