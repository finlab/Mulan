unit step6_fixes;
use std.option;
use std.result;
use cstd.stdio;

variant Inner { X int; Y; }
variant Outer { A Inner; B; }

unsafe int seen;

int nested_else(Outer o) {
    // SAFETY: test-only global, single-threaded.
    unsafe { seen = 0; }
    match o {
        Outer.A(Inner.X(x)): {
            // SAFETY: test-only global, single-threaded.
            unsafe { seen = 1 + x; }
        }
        else: {
            // SAFETY: test-only global, single-threaded.
            unsafe { seen = 99; }
        }
    }
    // SAFETY: test-only global, single-threaded.
    unsafe { return seen; }
}

variant UserV { First int; Second; }

type F = delegate () => Option<int>;
type U = delegate () => UserV;

class Buf {
    int[] data;
public:
    Buf(int n) {
        data = new int[n];
        for i in 0..n { data[i] = i + 1; }
    }
    isize length() const { return data.length(); }
    int operator[](isize i) { return data[i]; }
}

interface I { }
class C : I {
public:
    int v;
    C(int x) { v = x; }
}

variant VI { A I; B; }
variant VC { A C; B; }

struct P { int v; }

enum Color { Red = 1, Green = 2 }

int main() {
    if nested_else(Outer.A(Inner.X(1))) != 2 { return 1; }
    if nested_else(Outer.A(Inner.Y)) != 99 { return 2; }

    VI vi = VI();
    VC vc = VC();

    int[2] arr = [3, 4];
    for move p in arr { }
    P[] ps = new P[2];
    ps[0].v = 3;
    ps[1].v = 4;
    int sum = 0;
    for move p in ps { sum += p.v; }
    if sum != 7 { return 3; }
    if ps[0].v != 0 or ps[1].v != 0 { return 4; }

    Color[2] cols = [Color.Red..=Color.Green];
    if cols[0] as int != 1 or cols[1] as int != 2 { return 5; }

    Buf b = new Buf(3);
    int steps = 0;
    int total = 0;
    for x in b {
        steps += 1;
        total += x;
        if steps == 1 { b = new Buf(1); }
    }
    if steps != 3 or total != 6 { return 6; }

    F fa = lambda () => Some(1);
    F fb = lambda () => { return Some(1); };
    F fc = lambda () => Option<int>.Some(1);
    if fa().unwrap() != 1 or fb().unwrap() != 1 or fc().unwrap() != 1 { return 7; }

    U fu = lambda () => First(2);
    if match fu() { First(v): v; Second: 0; } != 2 { return 8; }

    // SAFETY: test writes fixed text through C stdio.
    unsafe { puts(c"step6 ok"); }
    return 0;
}
