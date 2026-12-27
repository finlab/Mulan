unit runtime_deadlock_detected;

use std.channel;

// Runtime robustness: when every task is blocked and no timer, I/O waiter or blocking
// job can wake one, the monitor watchdog reports a deadlock on stderr and aborts
// (expected exit: abort).
int main() {
    Channel<int> ch = new Channel<int>(1);
    if ch.receive().is_err() { return 1; }
    return 0;
}
