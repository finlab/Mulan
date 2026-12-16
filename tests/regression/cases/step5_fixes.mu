unit step5_fixes;
use std.option;
use std.result;
use cstd.stdio;

class C { }

struct Box<T> {
    T v;
    Box(ref int x) { v = x; }
}

type BoxAlias<T> = Box<T>;

struct Sum {
    int total;
    implicit Sum(const ref Elements<int> xs) {
        int t = 0;
        for x in xs { t = t + x; }
        total = t;
    }
}

struct Dmi {
    const int a = calc();
    int v;
    int calc() { return v + 1; }
    int make() {
        Dmi t = {};
        return t.a;
    }
}

struct Pair { int x; int y; }

int over(int[2] a) { return 2; }
int over(int[3] a) { return 3; }
int pair_over(int[2] a) { return 1; }
int pair_over(Pair p) { return 2; }
int f_u(uint x) { return 1; }
int f_i(int x) { return 2; }

interface I { ref int get_ref(); }
class Impl : I {
public:
    int v;
    Impl(int x) { v = x; }
    ref int get_ref() { return v; }
}

int main() {
    Option<int>[2] oa = [];
    Result<int, int>[] ra = [];
    Weak<C>[2] wa = [];

    double sub = 5e-324;
    if sub <= 0.0 { return 1; }

    uint u = 1u << 31;
    if u != 2147483648u { return 2; }
    if f_u(1u << 30) != 1 { return 3; }

    int[2] imin = [-2147483648..-2147483646];
    if imin[0] != -2147483648 { return 4; }

    auto arr = [1, 3000000000];
    if arr[1] / 1000000000 != 3 { return 5; }

    int a = 5;
    Box<int> b = Box<int>(a);
    BoxAlias<int> b2 = BoxAlias<int>(a);
    if b.v != 5 or b2.v != 5 { return 6; }

    int[3] src = [1, 2, 3];
    Sum s = src;
    if s.total != 6 { return 7; }

    if over([1, 2]) != 2 { return 8; }
    if pair_over([5, 6]) != 1 { return 9; }

    Dmi obj = Dmi();
    obj.v = 10;
    if obj.make() != 1 { return 10; }

    // SAFETY: the interface refers to the live object and writes its field.
    unsafe {
        Impl im = new Impl(3);
        dynamic I d = im;
        d.get_ref() = 9;
        if im.v != 9 { return 11; }
    }

    // SAFETY: test writes fixed text through C stdio.
    unsafe { puts(c"step5 ok"); }
    return 0;
}
