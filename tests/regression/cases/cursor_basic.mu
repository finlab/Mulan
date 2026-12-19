unit cursor_basic;

use cstd.stdio;

struct Counter {
    int i;
    Option<int> next() {
        if i >= 3 { return None; }
        i = i + 1;
        return Some(i * 10);
    }
}

struct Source {
    byte _;
    Counter iterator() {
        Counter c = { 0 };
        return c;
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Source s = {};
        int sum = 0;
        for v in s {
            sum = sum + v;
        }
        printf(c"%d\n", sum);
    }
    return 0;
}
