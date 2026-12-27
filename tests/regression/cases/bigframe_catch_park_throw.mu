unit bigframe_catch_park_throw;

use cstd.stdio;
use std.fiber;

const class Boom : Exception {
public:
    public Boom() {
    }
}

struct BigFrame {
    public byte[32768] bytes;
    public long tail;
}

int main() {
    BigFrame pad = {};
    pad.tail = 1;
    if pad.tail != 1 { return 10; }
    // 1. Catch an exception thrown from an inlined library path, then release the error.
    {
        FiberGroup group = new FiberGroup();
        group.spawn(lambda () => {
            throw new Boom();
        });
        Result<Void, FiberGroupError> res = group.join();
        if res.is_ok() { return 1; }
        FiberGroupError error = (move res).unwrap_error();
        int threw = 0;
        try {
            String name = error.exception_type_name(5);
            if name.length() != 0 { return 11; }
        } catch (IndexException out_of_range) {
            threw = 1;
        }
        if threw != 1 {
            // SAFETY: stdout only.
            unsafe { puts(c"first catch missed"); }
            return 2;
        }
    }
    // 2. park in join, then a second join throws and must be caught.
    {
        FiberGroup group = new FiberGroup();
        group.spawn(lambda () => {
        });
        Result<Void, FiberGroupError> first = group.join();
        if first.is_err() { return 3; }
        int threw = 0;
        try {
            Result<Void, FiberGroupError> second = group.join();
            if second.is_ok() { return 4; }
        } catch (InvalidOperationException twice) {
            threw = 1;
        }
        if threw != 1 {
            // SAFETY: stdout only.
            unsafe { puts(c"second catch missed"); }
            return 5;
        }
    }
    // SAFETY: stdout only.
    unsafe { printf(c"bigframe catch park throw ok\n"); fflush(null); }
    return 0;
}
