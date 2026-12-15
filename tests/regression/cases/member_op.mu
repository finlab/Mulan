unit member_op;

use cstd.stdio;

void print_int(int v) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if v == 0 { putchar(48); return; }
        if v < 0 { putchar(45); v = -v; }
        int[20] digits = [];
        int i = 0;
        while v > 0 { digits[i] = v % 10; v /= 10; i += 1; }
        while i > 0 { i -= 1; putchar(48 + digits[i]); }
    }
}

struct Vec2 {
    int x;
    int y;

    int operator[](isize i) {
        if i == 0 { return x; }
        return y;
    }

    static Vec2 operator+(Vec2 a, Vec2 b) {
        Vec2 r = {a.x + b.x, a.y + b.y};
        return r;
    }

    static bool operator==(Vec2 a, Vec2 b) { return a.x == b.x and a.y == b.y; }

    int operator-() const { return -(x + y); }
}

// Index-form for-in through a member operator[].
struct Bag {
    int[4] data;
    isize n;

    isize length() { return n; }
    int operator[](isize i) { return data[i]; }
}

// Write form: `operator[]` returns `ref int`, so `acc[i] = v` writes through.
struct Acc {
    int[2] data;
    ref int operator[](isize i) { return data[i]; }
}

Vec2 make(int x, int y) { Vec2 v = {x, y}; return v; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Vec2 a = {1, 2};
        Vec2 b = {3, 4};
        print_int(a[0]); putchar(32); print_int(a[1]); putchar(10);

        Vec2 c = a + b;
        print_int(c.x); putchar(32); print_int(c.y); putchar(10);

        if (a == a) { putchar(69); }
        if a != b { putchar(78); }
        putchar(10);

        print_int(-a); putchar(10);
        print_int(make(7, 8)[1]); putchar(10);

        Bag g = {};
        g.data[0] = 5; g.data[1] = 6; g.data[2] = 7; g.n = 3;
        int sum = 0;
        for v in g { sum += v; }
        print_int(sum); putchar(10);
        for i, v in g { sum += v; }
        print_int(sum); putchar(10);

        Acc acc = {};
        acc[0] = 5;
        acc[1] = 7;
        print_int(acc[0] + acc[1]); putchar(10);
    }
    return 0;
}
