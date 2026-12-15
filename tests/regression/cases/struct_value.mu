unit struct_value;

use cstd.stdio;

struct Point {
    int x, y;
}

void print_int(int v) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if v == 0 {
            putchar(48);
            return;
        }
        if v < 0 {
            putchar(45);
            v = -v;
        }
        int[20] digits = [];
        int i = 0;
        while v > 0 {
            digits[i] = v % 10;
            v /= 10;
            i += 1;
        }
        while i > 0 {
            i -= 1;
            putchar(48 + digits[i]);
        }
    }
}

// Value parameter: modifications inside the function hit a copy.
void nudge(Point p) {
    p.x += 100;
}

Point make_point(int x, int y) {
    Point p = Point();
    p.x = x;
    p.y = y;
    return p;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Point p = {3, 4};
        Point q = p;
        q.x = 10;
        print_int(p.x); putchar(32);
        print_int(q.x); putchar(10);

        Point r = Point(x = 1, y = 2);
        Point s = Point(y = 9, x = 8);
        print_int(r.y); putchar(32);
        print_int(s.x); putchar(10);

        Point z = {};
        print_int(z.x); putchar(32);
        print_int(z.y); putchar(10);

        Point c = Point(5, 6);
        Point zero = Point();
        print_int(c.y); putchar(32);
        print_int(zero.x); putchar(10);

        Point made = make_point(7, 8);
        print_int(made.x); putchar(32);
        print_int(made.y); putchar(10);

        nudge(p);
        print_int(p.x); putchar(10);

        Point m = {1, 1};
        Point n = {2, 2};
        m = n;
        n.y = 99;
        print_int(m.y); putchar(10);

        if p.x == 3 and q.x == 10 and r.x == 1 and s.y == 9 and made.y == 8 {
            puts(c"struct value ok");
        }
    }
    return 0;
}
