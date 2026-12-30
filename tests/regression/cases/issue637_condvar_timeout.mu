unit issue637_condvar_timeout;

use cstd.stdio;
use std.fiber;
use std.sync;
use std.rc;
use std.time;

int main() {
    Arc<Mutex<int>> m = Arc<Mutex<int>>(Mutex<int>(0));
    Arc<Condvar> cv = Arc<Condvar>(Condvar());
    Fiber<int> w1 = spawn<int>(lambda [m, cv] () => {
        MutexGuard<int> g = m.value().lock();
        if cv.value().wait_timeout(g, Duration.from_milliseconds(200)) {
            return 1;
        }
        return 0;
    });
    Fiber<int> w2 = spawn<int>(lambda [m, cv] () => {
        MutexGuard<int> g = m.value().lock();
        if cv.value().wait_timeout(g, Duration.from_milliseconds(800)) {
            return 1;
        }
        return 0;
    });
    sleep(Duration.from_milliseconds(50));
    {
        MutexGuard<int> g = m.value().lock();
        cv.value().notify_one();
    }
    int s1 = -1;
    int s2 = -1;
    match w1.join() {
        Ok(v): { s1 = v; }
        Err(_): { }
    }
    match w2.join() {
        Ok(v): { s2 = v; }
        Err(_): { }
    }
    // notify_one wakes exactly one waiter; the other must time out with false.
    // SAFETY: stdout only.
    unsafe { printf(c"notified=%d\n", s1 + s2); }
    return 0;
}
