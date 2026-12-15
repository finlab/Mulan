unit delegate_basic;

use cstd.stdio;

type Op = delegate (int, int) => int;

int add(int a, int b) { return a + b; }
int mul(int a, int b) { return a * b; }

struct Calc {
    Op op;
}

int apply(Op f, int a, int b) {
    return f(a, b);
}

Op pick(bool use_mul) {
    if use_mul { return mul; }
    return add;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // A free function converts to a delegate through a thunk that drops the environment.
        Op add_op = add;
        if add_op(2, 3) != 5 { puts(c"fn->delegate"); return 1; }

        // A non-capturing lambda converts the same way.
        Op scale = lambda (int a, int b) => a * b + 1;
        if scale(2, 3) != 7 { puts(c"lambda->delegate"); return 2; }

        // A delegate is a value: field, argument, return value.
        Calc c = { mul };
        if c.op(4, 5) != 20 { puts(c"field"); return 3; }
        if apply(add_op, 7, 8) != 15 { puts(c"argument"); return 4; }
        if pick(true)(3, 3) != 9 { puts(c"return"); return 5; }

        // Layout: two words regardless of the signature.
        Op one = add_op;
        if sizeof(one) as int != 16 { puts(c"sizeof"); return 6; }

        // null is the empty delegate.
        Op empty = null;
        if sizeof(empty) as int != 16 { puts(c"null sizeof"); return 7; }

        puts(c"delegate ok");
    }
    return 0;
}