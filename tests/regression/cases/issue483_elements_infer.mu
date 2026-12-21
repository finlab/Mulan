unit issue483_elements_infer;

use cstd.stdio;

int sum_elems<T>(Elements<T> e) {
    T total = T();
    for x in e { total += x; }
    return total as int;
}

int main() {
    int[3] a = [];
    a[0] = 1;
    a[1] = 2;
    a[2] = 3;
    int[] d = [4, 5];
    // SAFETY: the test prints through C stdio.
    unsafe { printf(c"s=%d d=%d\n", sum_elems(a), sum_elems(d)); }
    if sum_elems(a) != 6 or sum_elems(d) != 9 { return 1; }
    return 0;
}
