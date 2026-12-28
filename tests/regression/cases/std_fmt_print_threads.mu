unit std_fmt_print_threads;

use std.fmt;
use std.thread;

// Concurrent println calls from OS threads stay whole-line serialized (thread-safe print
// path): every thread writes the same 200-byte line 10 times.
private const String __LINE = "01234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789";

private Thread<int> __spawn_printer() {
    return spawn(lambda () => {
        isize i = 0;
        while i < 10 {
            match println(__LINE) { Ok(_): { } Err(_): { return 1; } }
            i += 1;
        }
        return 0;
    });
}

int main() {
    Thread<int> a = __spawn_printer();
    Thread<int> b = __spawn_printer();
    Thread<int> c = __spawn_printer();
    Thread<int> d = __spawn_printer();
    Result<int, JoinError> ra = a.join();
    Result<int, JoinError> rb = b.join();
    Result<int, JoinError> rc = c.join();
    Result<int, JoinError> rd = d.join();
    if ra.is_err() or rb.is_err() or rc.is_err() or rd.is_err() { return 9; }
    return (move ra).unwrap() + (move rb).unwrap() + (move rc).unwrap() + (move rd).unwrap();
}
