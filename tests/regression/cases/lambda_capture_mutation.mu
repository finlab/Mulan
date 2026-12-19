unit lambda_capture_mutation;

use cstd.stdio;

type Next = delegate () => int;

struct Acc {
    int total;

    Next adder(int by) {
        return lambda [this, by] () => {
            total += by;
            return total;
        };
    }
}

int main() {
    int value = 5;
    auto next = lambda [value] () => {
        value += 1;
        return value;
    };
    if next() != 6 or next() != 7 { return 1; }
    if value != 5 { return 2; }

    Acc acc = { 10 };
    Next add = acc.adder(3);
    if add() != 13 or add() != 16 { return 3; }
    if acc.total != 10 { return 4; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"lambda capture mutation ok"); }
    return 0;
}
