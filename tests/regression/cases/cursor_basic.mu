unit cursor_basic;

use cstd.stdio;

struct Counter {
    int i;
    bool next() {
        i = i + 1;
        return i <= 3;
    }
    int current() { return i * 10; }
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