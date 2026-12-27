unit std_thread_id_immediate;

use cstd.stdio;
use std.thread;
use std.time;

int main() {
    // SAFETY: test driver only writes stdout and owns its thread handles.
    unsafe {
        int zero_ids = 0;
        Thread<int>[] threads = new Thread<int>[50];
        int i = 0;
        while i < 50 {
            int item = i;
            Thread<int> t = std.thread.spawn<int>(lambda [item] () => {
                sleep(Duration.from_milliseconds(20));
                return item;
            });
            if t.id().value() == 0ul { zero_ids += 1; }
            threads[i] = t;
            i += 1;
        }
        int joined = 0;
        i = 0;
        while i < 50 {
            Result<int, JoinError> r = threads[i].join();
            if r.is_err() { return 2; }
            if (move r).unwrap() == i { joined += 1; }
            i += 1;
        }
        if zero_ids != 0 {
            printf(c"zero ids=%d\n", zero_ids);
            return 1;
        }
        if joined != 50 { return 3; }
    }
    // SAFETY: stdout only.
    unsafe { puts(c"thread id ok"); }
    return 0;
}
