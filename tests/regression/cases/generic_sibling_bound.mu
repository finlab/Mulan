unit generic_sibling_bound;

use cstd.stdio;

interface IIter<U> {
    U next();
}

struct It : IIter<int> {
    int v;
    It() { v = 7; }
    int next() { return v; }
}

U first<T, U>(T it) where T: IIter<U> {
    return it.next();
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        It i = It();
        int x = first(i);
        if x != 7 { printf(c"x=%d\n", x); return 1; }
        printf(c"generic sibling bound ok\n");
    }
    return 0;
}