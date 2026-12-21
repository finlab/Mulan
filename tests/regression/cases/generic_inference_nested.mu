unit generic_inference_nested;

use cstd.stdio;
use std.option;

interface IShow {
    int show();
}

struct S : IShow {
    int v;
    S(int x) { v = x; }
    int show() { return v; }
}

T make_default<T>() where T: has_default(T) {
    return T();
}

T pass_show<T>(T x) where T: IShow {
    return x;
}

U choose<U>(U a, U b) {
    return b;
}

T same<T>(T x) {
    return x;
}

U pick<U>(Option<U> a, U b) {
    return b;
}

T identity<T>(T x) {
    return x;
}

int main() {
    long r = choose(make_default(), 1);
    S s = choose(pass_show(S(5)), S(7));
    long q = pick(None, same(1));
    delegate (int) => Option<int> f = identity(lambda (int x) => None);
    Option<int> none = f(0);
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%ld %d %ld %d\n", r, s.show(), q, none.is_some());
        if r != 1 or s.show() != 7 or q != 1 { return 1; }
        if none.is_some() { return 2; }
    }
    return 0;
}
