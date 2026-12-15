unit ref_return;

use cstd.stdio;

// `ref T` return type, borrowed indexing, borrowed receiver, for ref.
struct Vec {
    isize n;
    int* data;

    isize length() { return n; }
    ref int at(isize i) {
        // SAFETY: the caller keeps the backing array alive.
        unsafe { return data[i]; }
    }
    ref int operator[](isize i) {
        // SAFETY: the caller keeps the backing array alive.
        unsafe { return data[i]; }
    }
}

// Borrowed receiver + borrowed return: writes through to the caller's storage.
struct Small {
    int[4] v;

    isize length() { return 4; }
    ref int at(isize i) { return v[i]; }
    ref int operator[](isize i) { return v[i]; }
}

const ref int peek(const ref Vec v, isize i) {
    // SAFETY: the caller keeps the backing array alive.
    unsafe { return v.data[i]; }
}

void bump(ref int x) { x += 1; }

struct P { int x, y; }

struct PVec {
    isize n;
    P* data;

    isize length() { return n; }
    ref P operator[](isize i) {
        // SAFETY: the caller keeps the backing array alive.
        unsafe { return data[i]; }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[4] a = [1, 2, 3, 4];
        Vec v = {4, &a[0]};

        v[1] = 20;
        if a[1] == 20 { puts(c"ref index write ok"); }

        v[1] += 5;
        if a[1] == 25 { puts(c"ref index compound ok"); }

        bump(v.at(2));
        if a[2] == 4 { puts(c"pass element to ref param ok"); }

        int copy = v[0];
        if copy == 1 { puts(c"ref index read ok"); }

        v.at(3) = 40;
        if a[3] == 40 { puts(c"method ref return ok"); }

        if peek(v, 0) == 1 { puts(c"const ref read ok"); }

        for ref e in v {
            e += 1;
        }
        if a[0] == 2 and a[3] == 41 { puts(c"for ref over user type ok"); }

        Small s = {};
        s[2] = 7;
        if s.at(2) == 7 { puts(c"inline storage ref receiver ok"); }

        P[2] arr = [{1, 2}, {3, 4}];
        PVec pv = {2, &arr[0]};
        pv[1].x = 30;
        pv[0] = P(10, 20);
        int sum = 0;
        for e in pv {
            sum += e.x;
        }
        if arr[1].x == 30 and arr[0].x == 10 and sum == 40 {
            puts(c"struct element borrow ok");
        }
    }
    return 0;
}
