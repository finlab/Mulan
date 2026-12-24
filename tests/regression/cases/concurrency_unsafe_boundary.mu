unit concurrency_unsafe_boundary;

use std.task;
use std.thread;
use std.atomic;

unsafe long raw_counter;
extern int abs(int value);

void bump_raw(int times) {
    int i = 0;
    while i < times {
        // SAFETY: raw_counter is shared only through atomic operations here.
        unsafe { atomic_fetch_add<long>(&raw_counter, 1L, MemoryOrder.Relaxed); }
        i += 1;
    }
}

long read_raw() {
    // SAFETY: acquire load observes all completed atomic increments.
    unsafe { return atomic_load<long>(&raw_counter, MemoryOrder.Acquire); }
}

int c_abs(int value) {
    // SAFETY: libc abs has no pointer or lifetime requirements.
    unsafe { return abs(value); }
}

int main() {
    // Author-synchronized unsafe state across tasks in a TaskGroup.
    TaskGroup group = new TaskGroup();
    group.spawn(lambda () => { bump_raw(500); });
    group.spawn(lambda () => { bump_raw(700); });
    if group.join().is_err() { return 1; }
    if read_raw() != 1200L { return 2; }

    // The same unsafe state crosses OS-thread roots through the explicit atomic protocol.
    JoinHandle<int> first = spawn(lambda () => {
        bump_raw(300);
        return 0;
    });
    JoinHandle<int> second = spawn(lambda () => {
        bump_raw(200);
        return 0;
    });
    if first.join().is_err() { return 3; }
    if second.join().is_err() { return 4; }
    if read_raw() != 1700L { return 5; }

    // C ABI functions are reachable only through an unsafe wrapper.
    if c_abs(-7) != 7 { return 6; }
    return 0;
}
