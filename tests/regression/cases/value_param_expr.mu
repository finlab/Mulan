unit value_param_expr;

use cstd.stdio;

int sum<N: isize>(const ref int[N] values) {
    int total = 0;
    for i in 0..N {
        total += values[i];
    }
    return total;
}

struct Buf {
    int[4] data;

    int width<N: isize>() const { return N as int; }
}

int main() {
    int[3] a = [1, 2, 3];
    Buf b = {[1, 2, 3, 4]};
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d %d\n", sum(a), b.width<4>()); }
    return 0;
}
