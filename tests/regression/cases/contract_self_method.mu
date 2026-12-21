unit contract_self_method;

use cstd.stdio;

interface IMixed {
    int count(Self c);
    static Self operator+(Self a, Self b);
}

struct Acc : IMixed {
    int n;
    int count(Acc c) { return n + c.n; }
    static Acc operator+(Acc a, Acc b) { return Acc(a.n + b.n); }
}

int getcount<T>(T x) where T: IMixed {
    return x.count(x);
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Acc a = { 5 };
        Acc b = a + a;
        int c = getcount<Acc>(b);
        if b.n != 10 or c != 20 {
            printf(c"bad: n=%d count=%d\n", b.n, c);
            return 1;
        }
        printf(c"self method ok\n");
    }
    return 0;
}
