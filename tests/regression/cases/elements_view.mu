unit elements_view;

use cstd.stdio;

struct Sum {
    int total;
    implicit Sum(Elements<int> xs) {
        int t = 0;
        for x in xs { t = t + x; }
        total = t;
    }
}

int sum(Elements<int> xs) {
    int t = 0;
    for x in xs { t = t + x; }
    return t;
}

int main() {
    int[3] a = [1, 2, 3];
    int[] d = [4, 5, 6];
    Elements<int> ea = a;
    Elements<int> ed = d;
    Elements<int> lit = [7, 8];
    int total = sum(a) + sum(d) + sum(ea) + sum(ed) + sum(lit) + sum([9, 10]);
    Sum s = [1, 2, 3];
    int len = ea.length() as int;
    int item = lit[1];
    int cref = 0;
    for const ref x in lit { cref = cref + x; }
    int indexed = 0;
    for i, x in ea { indexed = indexed + (i as int) + x; }
    int caught = 0;
    try {
        int bad = ea[5];
    } catch (IndexException e) {
        caught = 1;
    }
    int nullcaught = 0;
    int[] nil = null;
    try {
        Elements<int> bad = nil;
    } catch (NullReferenceException e) {
        nullcaught = 1;
    }
    // SAFETY: writes to stdout through C stdio.
    unsafe {
        printf(c"%d %d %d %d %d %d %d %d %d\n", total, s.total, len, item, cref,
               indexed, caught, nullcaught, ea[2]);
    }
    return 0;
}
