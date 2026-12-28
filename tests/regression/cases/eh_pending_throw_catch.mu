unit eh_pending_throw_catch;

use cstd.stdio;

const class BaseErr : Exception {
    private const int c;
    BaseErr(int value) : c(value) { }
    public int code() const { return c; }
}

int rethrow_probe() {
    int got = 0;
    try {
        try {
            // SAFETY: the test deliberately throws.
            unsafe { throw new BaseErr(3); }
        } catch (BaseErr e) {
            if e.code() != 3 { got += 1000; }
            throw;
        }
    } catch (BaseErr e) {
        got += e.code();
    }
    return got;
}

int throw_value_probe() {
    int got = 0;
    try {
        try {
            // SAFETY: the test deliberately throws.
            unsafe { throw new BaseErr(3); }
        } catch (BaseErr e) {
            throw e;
        }
    } catch (BaseErr e) {
        got = e.code();
    }
    try {
        try {
            // SAFETY: the test deliberately throws.
            unsafe { throw new BaseErr(4); }
        } catch (BaseErr e) {
            BaseErr copy = e;
            throw copy;
        }
    } catch (BaseErr e) {
        got = got * 10 + e.code();
    }
    return got;
}

int main() {
    if rethrow_probe() != 3 { return 1; }
    if throw_value_probe() != 34 { return 2; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"pending eh throw ok"); }
    return 0;
}
