unit guard_lambda_capture;

use std.sync;

// S16.1.R07: guards cannot be captured into a lambda environment.
int main() {
    Mutex<int> m = Mutex<int>(1);
    MutexGuard<int> g = m.lock();
    auto f = lambda [g] () => g.value();
    return f();
}
