unit issue432_implicit_const_ref;

use cstd.stdio;

struct S { int v; }

struct T {
    int v;
    T() { v = 0; }
    implicit T(S s) { v = s.v + 1; }
}

class Box {
public:
    int v;
    Box() { v = 0; }
    implicit Box(S s) { v = s.v + 2; }
}

int take_struct(const ref T t) { return t.v; }

int take_class(const ref Box b) { return b.v; }

int overloaded(const ref T t) { return t.v; }

int overloaded(long x) { return x as int; }

int main() {
    S s = {5};
    // SAFETY: the test prints through C stdio.
    unsafe {
        if take_struct(s) != 6 { return 1; }
        if take_class(s) != 7 { return 2; }
        if overloaded(s) != 6 { return 3; }
        if overloaded(9 as long) != 9 { return 4; }
        puts(c"implicit const ref ok");
    }
    return 0;
}
