unit std_thread_stack_size;

use cstd.stdio;
use std.thread;

extern void GetCurrentThreadStackLimits(ulong* low, ulong* high);

ulong current_stack_size() {
    ulong low = 0;
    ulong high = 0;
    // SAFETY: GetCurrentThreadStackLimits writes two pointer-sized values.
    unsafe { GetCurrentThreadStackLimits(&low, &high); }
    if high < low { return 0ul; }
    return high - low;
}

int main() {
    ThreadOptions opts = ThreadOptions();
    opts.name = "small";
    opts.stack_size = 64 * 1024;
    Thread<ulong> t = std.thread.spawn<ulong>(opts, lambda () => current_stack_size());
    Result<ulong, JoinError> r = t.join();
    if r.is_err() { return 1; }
    const ulong small = (move r).unwrap();
    Thread<ulong> d = std.thread.spawn<ulong>(lambda () => current_stack_size());
    Result<ulong, JoinError> dr = d.join();
    if dr.is_err() { return 2; }
    const ulong normal = (move dr).unwrap();
    if small == 0ul or small >= normal {
        // SAFETY: stdout only.
        unsafe { puts(c"stack_size not applied"); }
        return 3;
    }
    if small > 256ul * 1024ul { return 4; }
    // SAFETY: stdout only.
    unsafe { puts(c"thread stack size ok"); }
    return 0;
}
