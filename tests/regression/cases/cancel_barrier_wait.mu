unit cancel_barrier_wait;

use cstd.stdio;
use std.sync;
use std.rc;
use std.fiber;
use std.time;

int main() {
    Arc<Barrier> barrier = Arc<Barrier>(Barrier(3));
    // SAFETY: the test runs on the task runtime and only writes to stdout.
    unsafe {
        // 1. A cancelled waiter withdraws its arrival; with only two survivors the barrier
        // must stay closed until a third waiter arrives.
        Fiber<int> fa = spawn<int>(lambda [barrier] () => {
            int cancelled = 0;
            try {
                barrier.value().wait();
            } catch (InvalidOperationException e) {
                cancelled = 1;
            }
            return cancelled;
        });
        sleep(Duration.from_milliseconds(30));
        fa.cancel();
        Result<int, JoinError> ra = fa.join();
        if ra.is_err() { puts(c"join error 1"); return 1; }
        if (move ra).unwrap() != 1 { puts(c"waiter not cancelled"); return 2; }

        Fiber<int> fb = spawn<int>(lambda [barrier] () => {
            barrier.value().wait();
            return 1;
        });
        Fiber<int> fc = spawn<int>(lambda [barrier] () => {
            barrier.value().wait();
            return 2;
        });
        sleep(Duration.from_milliseconds(60));
        if fb.is_finished() or fc.is_finished() {
            puts(c"premature barrier release");
            return 3;
        }
        Fiber<int> fd = spawn<int>(lambda [barrier] () => {
            barrier.value().wait();
            return 3;
        });
        Result<int, JoinError> rb = fb.join();
        Result<int, JoinError> rc = fc.join();
        Result<int, JoinError> rd = fd.join();
        if rb.is_err() or rc.is_err() or rd.is_err() {
            puts(c"survivors join failed");
            return 4;
        }
        if (move rb).unwrap() + (move rc).unwrap() + (move rd).unwrap() != 6 {
            puts(c"wrong survivor results");
            return 5;
        }

        // 2. The next generation starts with a clean arrived count and still needs all
        // three parties.
        Fiber<int> f1 = spawn<int>(lambda [barrier] () => {
            barrier.value().wait();
            return 10;
        });
        Fiber<int> f2 = spawn<int>(lambda [barrier] () => {
            barrier.value().wait();
            return 20;
        });
        sleep(Duration.from_milliseconds(30));
        if f1.is_finished() or f2.is_finished() {
            puts(c"next generation premature release");
            return 6;
        }
        Fiber<int> f3 = spawn<int>(lambda [barrier] () => {
            barrier.value().wait();
            return 30;
        });
        Result<int, JoinError> r1 = f1.join();
        Result<int, JoinError> r2 = f2.join();
        Result<int, JoinError> r3 = f3.join();
        if r1.is_err() or r2.is_err() or r3.is_err() {
            puts(c"next generation join failed");
            return 7;
        }
        if (move r1).unwrap() + (move r2).unwrap() + (move r3).unwrap() != 60 {
            puts(c"wrong next generation results");
            return 8;
        }
        puts(c"barrier cancel ok");
    }
    return 0;
}
