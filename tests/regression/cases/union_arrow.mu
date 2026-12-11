// union_arrow.mu — '->' on union pointers, function-pointer members, promoted calls
unit union_arrow;

type Op = (int) => int;

int inc(int x) { return x + 1; }

union U {
    int i;
    float f;
    Op op;
}

struct S {
    union {
        Op op;
        int i;
    };
}

int main() {
    U u = {};
    u.i = 3;
    U* p = &u;
    // SAFETY: p points at the live local u; the function pointer is set below.
    unsafe {
        if p->i != 3 { return 1; }
        p->i = 4;
        if u.i != 4 { return 2; }
        p->f = 1.5;
        if p->f != 1.5 { return 3; }
        p->op = inc;
        if p->op(1) != 2 { return 4; }
        if u.op(1) != 2 { return 5; }
    }

    S s = {{ inc }};
    // SAFETY: s.op was initialized to a valid function pointer above.
    unsafe {
        if s.op(1) != 2 { return 6; }
        S* sp = &s;
        if sp->op(1) != 2 { return 7; }
    }
    return 0;
}
