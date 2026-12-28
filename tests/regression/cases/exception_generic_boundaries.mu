unit exception_generic_boundaries;

use cstd.stdio;
use std.fiber;
use std.thread;

const class GErr<T> : Exception {
public:
    public GErr() { }
}

int main() {
    // SAFETY: stdout only; every task started here is joined before it is dropped.
    unsafe {
        {
            auto f = std.fiber.spawn<int>(lambda () => {
                throw new GErr<int>();
                return 0;
            });
            Result<int, JoinError> r = f.join();
            if r.is_ok() { puts(c"fiber accepted exception"); return 1; }
            JoinError error = (move r).unwrap_error();
            if not error.has_exception() { puts(c"fiber lost exception"); return 2; }
            puts(c"fiber ok");
        }
        {
            auto f = blocking<int>(lambda () => {
                throw new GErr<int>();
                return 0;
            });
            Result<int, JoinError> r = f.join();
            if r.is_ok() { puts(c"blocking accepted exception"); return 3; }
            JoinError error = (move r).unwrap_error();
            if not error.has_exception() { puts(c"blocking lost exception"); return 4; }
            puts(c"blocking ok");
        }
        {
            Thread<int> t = std.thread.spawn<int>(lambda () => {
                throw new GErr<int>();
                return 0;
            });
            Result<int, JoinError> r = t.join();
            if r.is_ok() { puts(c"thread accepted exception"); return 5; }
            JoinError error = (move r).unwrap_error();
            if not error.has_exception() { puts(c"thread lost exception"); return 6; }
            puts(c"thread ok");
        }
        {
            FiberGroup group = new FiberGroup();
            group.spawn(lambda () => {
                throw new GErr<int>();
            });
            Result<Void, FiberGroupError> r = group.join();
            if r.is_ok() { puts(c"group accepted exception"); return 7; }
            FiberGroupError error = r.unwrap_error();
            if error.is_empty() { puts(c"group lost exception"); return 8; }
            puts(c"group ok");
        }
    }
    return 0;
}
