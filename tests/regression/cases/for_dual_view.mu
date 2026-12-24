// for_dual_view — for-in selects the dual-view operator[] overload by receiver constness:
// a mutable container uses the mutable view, a const view uses the const view. Mutable
// bindings (`for ref` / `for move`) require a mutable ref-returning operator[].
unit for_dual_view;

use cstd.stdio;

class Box {
private:
    int[3] data;
    int n;

public:
    Box() {
        data[0] = 1;
        data[1] = 2;
        data[2] = 3;
        n = 3;
    }

    isize length() const { return n; }

    ref int operator[](isize i) {
        if i < 0 or i >= n { throw IndexException(); }
        return data[i];
    }

    const ref int operator[](isize i) const {
        if i < 0 or i >= n { throw IndexException(); }
        return data[i];
    }
}

int sum_const(const ref Box b) {
    int total = 0;
    for x in b { total += x; }
    int borrowed = 0;
    for const ref x in b { borrowed += x; }
    return total + borrowed;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Box b = new Box();
        int sum = 0;
        for x in b { sum += x; }
        int borrowed = 0;
        for const ref x in b { borrowed += x; }
        if sum != 6 or borrowed != 6 or sum_const(b) != 12 {
            puts(c"read iteration failed");
            return 1;
        }

        for ref x in b { x += 10; }
        int bumped = 0;
        for x in b { bumped += x; }
        if bumped != 36 { puts(c"mutable iteration failed"); return 2; }

        int moved = 0;
        for move x in b { moved += x; }
        int remaining = 0;
        for x in b { remaining += x; }
        if moved != 36 or remaining != 0 {
            puts(c"move iteration failed");
            return 3;
        }

        puts(c"for dual view ok");
    }
    return 0;
}
