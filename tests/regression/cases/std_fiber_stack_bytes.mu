unit std_fiber_stack_bytes;

use std.fiber;

// std.fiber.spawn's optional stack_bytes argument: omitted/0 = runtime default stack, an
// in-range explicit size is accepted, and out-of-range sizes throw InvalidOperationException
// before anything is created (sync-api §7).
int main() {
    Fiber<int> a = spawn<int>(lambda () => 42);
    Result<int, JoinError> ra = a.join();
    if ra.is_err() { return 1; }
    if (move ra).unwrap() != 42 { return 2; }

    Fiber<int> b = spawn<int>(lambda () => 7, 65536);
    Result<int, JoinError> rb = b.join();
    if rb.is_err() { return 3; }
    if (move rb).unwrap() != 7 { return 4; }

    bool threw_low = false;
    try {
        Fiber<int> c = spawn<int>(lambda () => 1, 100);
        if c.join().is_err() { return 5; }
    } catch (InvalidOperationException e) {
        threw_low = true;
    }
    if not threw_low { return 6; }

    bool threw_high = false;
    try {
        Fiber<int> d = spawn<int>(lambda () => 1, 1073741825);
        if d.join().is_err() { return 7; }
    } catch (InvalidOperationException e) {
        threw_high = true;
    }
    if not threw_high { return 8; }
    return 0;
}
