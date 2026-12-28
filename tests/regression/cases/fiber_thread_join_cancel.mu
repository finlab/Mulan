unit fiber_thread_join_cancel;

use cstd.stdio;
use std.thread;
use std.fiber;
use std.time;

struct Holder {
public:
    Thread<int> handle;
}

unsafe Holder g_holder = {};

int main() {
    Thread<int> t = std.thread.spawn<int>(lambda () => {
        sleep(Duration.from_milliseconds(300));
        return 7;
    });
    // SAFETY: publish the handle before the waiter fiber reads it.
    unsafe { g_holder.handle = t; }

    Fiber<int> waiter = std.fiber.spawn<int>(lambda () => {
        int outcome = 0;
        try {
            // SAFETY: g_holder holds a live thread handle owned by main.
            Result<int, JoinError> r = unsafe { g_holder.handle.join() };
            if r.is_ok() { outcome = 2; } else { outcome = 3; }
        } catch (InvalidOperationException e) {
            outcome = 1;
        }
        return outcome;
    });
    sleep(Duration.from_milliseconds(20));
    SteadyTime start = SteadyTime.now();
    waiter.cancel();
    Result<int, JoinError> w = waiter.join();
    const long elapsed = (SteadyTime.now() - start).as_milliseconds();
    if w.is_err() {
        // SAFETY: stdout only.
        unsafe { puts(c"waiter join error"); }
        return 1;
    }
    const int outcome = (move w).unwrap();
    if outcome != 1 {
        // SAFETY: stdout only.
        unsafe { printf(c"cancel outcome=%d\n", outcome); }
        return 2;
    }
    if elapsed >= 150L {
        // SAFETY: stdout only.
        unsafe { printf(c"cancel took %d ms\n", elapsed as int); }
        return 3;
    }
    // SAFETY: stdout only.
    unsafe { puts(c"cancel ok"); }

    // The cancelled join left the handle owned by the Thread; retrying succeeds.
    // SAFETY: the holder retains the live handle after the cancelled join.
    Result<int, JoinError> retry = unsafe { g_holder.handle.join() };
    if retry.is_err() {
        // SAFETY: stdout only.
        unsafe { puts(c"retry error"); }
        return 4;
    }
    if (move retry).unwrap() != 7 {
        // SAFETY: stdout only.
        unsafe { puts(c"retry wrong value"); }
        return 5;
    }
    // SAFETY: stdout only.
    unsafe { puts(c"retry ok"); }

    // A non-cancelled join still waits through the runtime and returns the value.
    Thread<int> plain = std.thread.spawn<int>(lambda () => {
        sleep(Duration.from_milliseconds(20));
        return 5;
    });
    Result<int, JoinError> pr = plain.join();
    if pr.is_err() {
        // SAFETY: stdout only.
        unsafe { puts(c"plain join error"); }
        return 6;
    }
    if (move pr).unwrap() != 5 {
        // SAFETY: stdout only.
        unsafe { puts(c"plain wrong value"); }
        return 7;
    }
    // SAFETY: stdout only.
    unsafe { puts(c"plain ok"); }
    return 0;
}
