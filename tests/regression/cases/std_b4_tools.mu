unit std_b4_tools;

use cstd.stdio;
use std.fiber;
use std.sync;
use std.channel;
use std.time;

extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);

const class B4Boom : Exception {
    public B4Boom() {
    }
}

unsafe uint race_word;
unsafe uint timeout_word;

int main() {
    // SAFETY: the test driver only writes stdout; sync primitives keep their contracts.
    unsafe {
        // join_all returns the results in fiber order.
        {
            Fiber<int> a = spawn<int>(lambda () => 1);
            Fiber<int> b = spawn<int>(lambda () => 2);
            Fiber<int>[] fs = [a, b];
            Result<int[], JoinError> r = join_all<int>(fs);
            if r.is_err() { puts(c"join_all failed"); return 1; }
            int[] values = (move r).unwrap();
            if values.length() != 2 { puts(c"join_all wrong count"); return 1; }
            if values[0] != 1 or values[1] != 2 { puts(c"join_all wrong values"); return 1; }
            puts(c"join_all ok");
        }
        // join_all joins every fiber and reports the first boundary exception.
        {
            int boom = 1;
            Fiber<int> a = spawn<int>(lambda [boom] () => {
                if boom == 1 { throw new B4Boom(); }
                return 0;
            });
            Fiber<int> b = spawn<int>(lambda () => 3);
            Fiber<int>[] fs = [a, b];
            Result<int[], JoinError> r = join_all<int>(fs);
            if r.is_ok() { puts(c"join_all missed error"); return 1; }
            JoinError err = (move r).unwrap_error();
            if not err.has_exception() { return 1; }
            if err.exception_type_name() != "B4Boom" { puts(c"join_all wrong error type"); return 1; }
            puts(c"join_all error ok");
        }
        // race returns the first finished fiber and cancels + detaches the loser.
        {
            Fiber<int> slow = spawn<int>(lambda () => {
                int status = 0;
                // SAFETY: test-driver word; the runtime wait hook takes this word address.
                status = muc_rt_wait32((&race_word) as void*, 0u, -1L);
                return status + 100;
            });
            Fiber<int> fast = spawn<int>(lambda () => 7);
            Fiber<int>[] fs = [slow, fast];
            Result<int, JoinError> r = race<int>(fs);
            if r.is_err() { puts(c"race failed"); return 1; }
            if (move r).unwrap() != 7 { puts(c"race wrong winner"); return 1; }
            puts(c"race ok");
        }
        // timeout returns the value when the fiber finishes in time.
        {
            Fiber<int> fast = spawn<int>(lambda () => 9);
            Result<Option<int>, JoinError> r = timeout<int>(fast, Duration.from_seconds(5));
            if r.is_err() { puts(c"timeout failed"); return 1; }
            Option<int> o = (move r).unwrap();
            if not o.is_some() { puts(c"timeout missed result"); return 1; }
            if (move o).unwrap() != 9 { puts(c"timeout wrong value"); return 1; }
            puts(c"timeout ok");
        }
        // timeout leaves the fiber untouched when the deadline passes first.
        {
            Fiber<int> slow = spawn<int>(lambda () => {
                int status = 0;
                // SAFETY: test-driver word; the runtime wait hook takes this word address.
                status = muc_rt_wait32((&timeout_word) as void*, 0u, -1L);
                return status;
            });
            Result<Option<int>, JoinError> r = timeout<int>(slow, Duration.from_milliseconds(20));
            if r.is_err() { puts(c"timeout slow failed"); return 1; }
            Option<int> o = (move r).unwrap();
            if o.is_some() { puts(c"timeout did not time out"); return 1; }
            slow.cancel();
            Result<int, JoinError> j = slow.join();
            if j.is_err() { puts(c"timeout slow join failed"); return 1; }
            if (move j).unwrap() != 3 { puts(c"timeout slow cancel status wrong"); return 1; }
            puts(c"timeout expired ok");
        }
        // parallel_map maps over items on fibers and returns results in order.
        {
            int[] items = [1, 2, 3, 4];
            Result<int[], JoinError> r =
                parallel_map<int, int>(items, lambda (int x) => x * 10);
            if r.is_err() { puts(c"parallel_map failed"); return 1; }
            int[] out = (move r).unwrap();
            if out.length() != 4 { puts(c"parallel_map wrong count"); return 1; }
            isize i = 0;
            while i < 4 {
                if out[i] != (i + 1) * 10 { puts(c"parallel_map wrong order"); return 1; }
                i += 1;
            }
            puts(c"parallel_map ok");
        }
        // Condvar::wait_timeout times out and reacquires the mutex.
        {
            Mutex<int> m = Mutex<int>(5);
            Condvar cv = Condvar();
            MutexGuard<int> g = m.lock();
            const bool signaled = cv.wait_timeout<int>(g, Duration.from_milliseconds(20));
            if signaled { puts(c"condvar spurious signal"); return 1; }
            if g.value() != 5 { puts(c"condvar guard lost"); return 1; }
            g.value() = 6;
            puts(c"condvar timeout ok");
        }
        // Channel::receive_timeout: immediate value and empty timeout.
        {
            Channel<int> ch = new Channel<int>(1);
            if ch.send(7).is_err() { return 1; }
            Result<int, TryReceiveError> got = ch.receive_timeout(Duration.from_milliseconds(20));
            if got.is_err() { puts(c"receive_timeout lost value"); return 1; }
            if (move got).unwrap() != 7 { puts(c"receive_timeout wrong value"); return 1; }
            Channel<int> empty = new Channel<int>(1);
            Result<int, TryReceiveError> timed = empty.receive_timeout(Duration.from_milliseconds(10));
            if timed.is_ok() { puts(c"receive_timeout did not time out"); return 1; }
            puts(c"receive_timeout ok");
        }
        // select wakes on a send from another fiber and receives from the ready channel.
        {
            Channel<int> a = new Channel<int>(1);
            Channel<int> b = new Channel<int>(1);
            Fiber<int> sender = spawn<int>(lambda [a] () => {
                if a.send(11).is_err() { return 1; }
                return 0;
            });
            Channel<int>[] chs = [a, b];
            SelectOutcome<int> out = select<int>(chs);
            match out {
                SelectOutcome<int>.Received(sel): {
                    if sel.index != 0 { puts(c"select wrong index"); return 1; }
                    if sel.value != 11 { puts(c"select wrong value"); return 1; }
                }
                SelectOutcome<int>.Closed(_): { puts(c"select closed"); return 1; }
                SelectOutcome<int>.TimedOut: { puts(c"select timed out"); return 1; }
            }
            if sender.join().is_err() { return 1; }
            puts(c"select ok");
        }
        // select reports a closed-and-drained channel.
        {
            Channel<int> a = new Channel<int>(1);
            a.close();
            Channel<int>[] chs = [a];
            SelectOutcome<int> out = select<int>(chs);
            match out {
                SelectOutcome<int>.Closed(idx): {
                    if idx != 0 { puts(c"select closed wrong index"); return 1; }
                }
                else: { puts(c"select closed missing"); return 1; }
            }
            puts(c"select closed ok");
        }
        // select_timeout returns TimedOut when no channel becomes ready.
        {
            Channel<int> a = new Channel<int>(1);
            Channel<int>[] chs = [a];
            SelectOutcome<int> out = select_timeout<int>(chs, Duration.from_milliseconds(15));
            match out {
                SelectOutcome<int>.TimedOut: { }
                else: { puts(c"select_timeout did not time out"); return 1; }
            }
            puts(c"select time out ok");
        }
    }
    return 0;
}
