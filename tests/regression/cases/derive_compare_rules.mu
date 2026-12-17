unit derive_compare_rules;

use cstd.stdio;

// Partial order: subset of (a, b); incomparable pairs must not satisfy <= or >=.
struct Partial {
    int a;
    int b;

    static bool operator==(Partial x, Partial y) {
        return x.a == y.a and x.b == y.b;
    }

    static bool operator<(Partial x, Partial y) {
        return x.a <= y.a and x.b <= y.b and (x.a < y.a or x.b < y.b);
    }
}

// IEEE NaN-like values: neither equal nor ordered.
struct Unordered {
    int v;

    static bool operator==(Unordered x, Unordered y) { return false; }
    static bool operator<(Unordered x, Unordered y) { return false; }
}

struct Log {
    int events;
    int order;
}

struct Probe {
    int v;

    static bool operator==(Probe x, Probe y) { return x.v == y.v; }
    static bool operator<(Probe x, Probe y) { return x.v < y.v; }
}

Probe make(ref Log log, int v) {
    log.events += 1;
    log.order = log.order * 10 + v;
    return Probe(v);
}

isize next_index(ref Log log, isize v) {
    log.events += 1;
    log.order = log.order * 10 + (v as int);
    return v;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Partial x = {1, 5};
        Partial y = {2, 1};
        if x <= y { puts(c"partial <= incomparable"); return 1; }
        if x >= y { puts(c"partial >= incomparable"); return 2; }
        if x > y or y > x { puts(c"partial > incomparable"); return 3; }
        if x == y { puts(c"partial =="); return 4; }
        if not (x != y) { puts(c"partial !="); return 5; }

        Partial low = {1, 1};
        Partial high = {1, 2};
        if not (low < high) or not (low <= high) { puts(c"partial <"); return 6; }
        if not (high > low) or not (high >= low) { puts(c"partial >"); return 7; }
        if low >= high or high <= low { puts(c"partial reverse"); return 8; }
        if low == high or not (low != high) { puts(c"partial unequal"); return 9; }

        Partial same = {1, 2};
        if not (high <= same) or not (high >= same) { puts(c"partial equal <="); return 10; }
        if high < same or high > same or high != same { puts(c"partial equal ops"); return 11; }

        Unordered u1 = {1};
        Unordered u2 = {1};
        if u1 <= u2 or u1 >= u2 or u1 > u2 { puts(c"unordered ordering"); return 12; }
        if not (u1 != u2) { puts(c"unordered !="); return 13; }
        if u1 < u2 { puts(c"unordered <"); return 14; }

        Log log = {0, 0};
        if not (make(log, 1) <= make(log, 2)) { puts(c"probe less"); return 15; }
        if log.events != 2 or log.order != 12 { puts(c"probe eval once"); return 16; }

        log = {0, 0};
        if not (make(log, 2) <= make(log, 2)) { puts(c"probe equal"); return 17; }
        if log.events != 2 or log.order != 22 { puts(c"probe equal eval once"); return 18; }

        Probe[2] arr = [Probe(3), Probe(4)];
        log = {0, 0};
        if not (arr[next_index(log, 0)] <= arr[next_index(log, 1)]) {
            puts(c"index less");
            return 19;
        }
        if log.events != 2 or log.order != 1 { puts(c"index eval once"); return 20; }

        log = {0, 0};
        if not (arr[next_index(log, 1)] <= arr[next_index(log, 1)]) {
            puts(c"index equal");
            return 21;
        }
        if log.events != 2 or log.order != 11 { puts(c"index equal eval once"); return 22; }

        puts(c"derive compare rules ok");
    }
    return 0;
}
