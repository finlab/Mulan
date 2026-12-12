unit array_copy;

use cstd.stdio;

unsafe int live;
unsafe int copies;

// A hook-bearing element: copy/move constructors and the destructor all keep `live`
// balanced, so the test catches a raw byte copy that skips the hooks.
struct E {
    int v;
    E() {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        v = 0;
    }
    E(int x) {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        v = x;
    }
    E(const ref E o) {
        // SAFETY: the test owns this counter.
        unsafe { copies += 1; live += 1; }
        v = o.v;
    }
    E(move E o) {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        v = o.v;
        o.v = -1;
    }
    void operator=(const ref E o) { v = o.v; }
    void operator=(move E o) { v = o.v; o.v = -1; }
    ~E() {
        // SAFETY: the test owns this counter.
        unsafe { live -= 1; }
    }
}

class C {
public:
    int v;
    C(int x) {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        v = x;
    }
    ~C() {
        // SAFETY: the test owns this counter.
        unsafe { live -= 1; }
    }
}

int sum_c(C[2] arr) {
    return arr[0].v + arr[1].v;
}

struct Holder {
    int[3] v;
}

int sum4(int[4] row) {
    return row[0] + row[1] + row[2] + row[3];
}

int[4] make4(int base) {
    int[4] row = {};
    for i in 0..4 {
        row[i] = base + i;
    }
    return row;
}

E[2] make_hook() {
    E[2] a = {};
    a[0] = E(6);
    a[1] = E(7);
    return a;
}

int sum_hook(E[2] arr) {
    return arr[0].v + arr[1].v;
}

// The block scope drops the arrays before returning; a mismatched hook count leaves
// `live` different from its value on entry.
int hook_cycle() {
    // SAFETY: the test owns these counters.
    unsafe {
        int before = live;
        {
            E[2] a = {};
            a[0] = E(1);
            a[1] = E(2);
            int base = copies;
            E[2] b = a;
            if copies != base + 2 { return 1; }
            if b[0].v != 1 or b[1].v != 2 { return 2; }
            E[2] c = {};
            c = a;
            if c[0].v != 1 or c[1].v != 2 { return 3; }
            E[2] d = move b;
            if d[0].v != 1 or d[1].v != 2 { return 4; }
            E[2] e = make_hook();
            if e[0].v != 6 or e[1].v != 7 { return 6; }
            E[2] p = {};
            p[0] = E(8);
            p[1] = E(9);
            int live_before_pass = live;
            if sum_hook(p) != 17 { return 7; }
            if live != live_before_pass { return 8; }
        }
        if live != before { return 5; }
    }
    return 0;
}

// Whole-array copy retains every handle; clearing the copy releases exactly its two
// references, and the block-end drop releases the original two.
int class_cycle() {
    // SAFETY: the test owns these counters.
    unsafe {
        int before = live;
        {
            C[2] a = {};
            a[0] = new C(11);
            a[1] = new C(12);
            C[2] b = a;
            if b[0].v != 11 or b[1].v != 12 { return 1; }
            if sum_c(a) != 23 { return 3; }
            b[0] = null;
            b[1] = null;
        }
        if live != before { return 2; }
    }
    return 0;
}

int main() {
    // SAFETY: the test uses its own counters and stdout.
    unsafe {
        int[2][3] a = {{1, 2, 3}, {4, 5, 6}};
        int[2][3] b = a;
        if b[1][2] != 6 { puts(c"copy init"); return 1; }

        int[2][3] c = {};
        c = a;
        if c[0][1] != 2 { puts(c"copy assign"); return 2; }

        int[3] row = a[1];
        if row[0] != 4 or row[2] != 6 { puts(c"row copy"); return 3; }

        if sum4(make4(10)) != 46 { puts(c"param/return"); return 4; }

        // A value binding copies the row; writing it must not touch the grid.
        int total = 0;
        for r in a {
            r[0] = 99;
            total += r[1];
        }
        if total != 7 or a[0][0] != 1 or a[1][0] != 4 { puts(c"for row copy"); return 5; }

        // Dynamic rows of static arrays copy the row element.
        int[][3] dyn = new int[2][3];
        dyn[0][0] = 11;
        for r in dyn {
            r[1] = 22;
        }
        if dyn[0][1] != 0 { puts(c"dyn row copy"); return 6; }

        // Struct fields of static-array type copy and assign as values.
        Holder h = {};
        h.v[0] = 7;
        int[3] hv = h.v;
        if hv[0] != 7 { puts(c"field copy"); return 7; }
        int[3] hv2 = {9, 8, 7};
        h.v = hv2;
        if h.v[2] != 7 { puts(c"field assign"); return 8; }

        int code = hook_cycle();
        if code != 0 { printf(c"hook cycle %d\n", code); return 9; }
        int ccode = class_cycle();
        if ccode != 0 { printf(c"class cycle %d\n", ccode); return 10; }

        puts(c"array copy ok");
    }
    return 0;
}
