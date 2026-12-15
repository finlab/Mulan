// ref_param.mu — `ref` parameters: mutable borrow and read-only borrow (`const ref T p`)
unit ref_param;

use cstd.stdio;

struct Point {
    int x, y;
}

void bump(ref Point p) {
    p.x += 1;
    p.y += 1;
}

void peek(const ref Point p) {
    int v = p.x;
    v += p.y;
    if v == 5 {
        // SAFETY: the test driver only writes to stdout through C stdio.
        unsafe { puts(c"const ref read ok"); }
    }
}

int total(const ref Point p) {
    return p.x + p.y;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Point a = {1, 2};
        bump(a);
        if a.x == 2 and a.y == 3 {
            puts(c"ref write ok");
        }
        peek(a);
        if total(a) == 5 {
            puts(c"const ref call ok");
        }
        bump(a);
        if total(a) == 7 {
            puts(c"ref again ok");
        }

        Point[2] arr = [{10, 20}, {30, 40}];
        bump(arr[1]);
        if arr[1].x == 31 and arr[1].y == 41 {
            puts(c"array elem ref ok");
        }

        Point b = {5, 6};
        int s = total(b);
        if s == 11 {
            puts(c"value call ok");
        }
    }
    return 0;
}
