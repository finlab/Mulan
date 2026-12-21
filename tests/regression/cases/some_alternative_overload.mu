unit some_alternative_overload;

use cstd.stdio;

// A bare variant alternative is viable only where the parameter is a variant that
// declares that alternative; it must not keep non-variant overloads alive.
int two(Option<int> x) { return 2; }
int two(int y) { return 3; }

int none_two(Option<int> x) { return 4; }
int none_two(int y) { return 5; }

int okf(Result<int, String> r) { return 1; }
int okf(int x) { return 2; }

class M {
public:
    int pick(Option<int> x) { return 8; }
    int pick(int y) { return 9; }
}

class H {
public:
    int v;
    H(Option<int> x) { v = 7; }
    H(int y) { v = 9; }
}

int main() {
    int a = two(Some(1));
    int b = none_two(None);
    M m = new M();
    int c = m.pick(Some(1));
    H h = new H(Some(1));
    int d = okf(Ok(1));
    int e = okf(Err("x"));
    int f = okf(4);
    int g = two(1);
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"a=%d b=%d c=%d h=%d d=%d e=%d f=%d g=%d\n", a, b, c, h.v, d, e, f, g);
    }
    return 0;
}
