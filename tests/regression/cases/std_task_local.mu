unit std_task_local;

use cstd.stdio;
use std.fiber;
use std.thread;

const class LocalBoom : Exception {
    public LocalBoom() {
    }
}

unsafe uint mark_a;
unsafe uint mark_b;
unsafe uint mark_c;

int main() {
    // SAFETY: test-driver markers live in unit globals; the slot only stores their addresses.
    unsafe {
        byte* a = (&mark_a) as byte*;
        byte* b = (&mark_b) as byte*;
        byte* c = (&mark_c) as byte*;

        // Main root task: own slot, initially null.
        if task_local() != null { puts(c"main slot not null"); return 1; }
        set_task_local(a);
        if task_local() != a { puts(c"main slot readback failed"); return 1; }

        // Spawned fiber: starts null (no inheritance), survives yields, and its write
        // does not affect the creator.
        {
            Fiber<int> f = std.fiber.spawn<int>(lambda [b] () => {
                if task_local() != null { return 10; }
                set_task_local(b);
                if task_local() != b { return 11; }
                yield();
                yield();
                if task_local() != b { return 12; }
                return 0;
            });
            Result<int, JoinError> r = f.join();
            if r.is_err() { return 1; }
            if (move r).unwrap() != 0 { puts(c"fiber slot isolation failed"); return 1; }
            if task_local() != a { puts(c"parent slot changed by child"); return 1; }
            puts(c"fiber slot ok");
        }

        // Blocking offload job: own root task slot, starts null.
        {
            Fiber<int> f = std.fiber.blocking<int>(lambda [c] () => {
                if task_local() != null { return 20; }
                set_task_local(c);
                if task_local() != c { return 21; }
                return 0;
            });
            Result<int, JoinError> r = f.join();
            if r.is_err() { return 1; }
            if (move r).unwrap() != 0 { puts(c"blocking slot isolation failed"); return 1; }
            if task_local() != a { puts(c"parent slot changed by blocking job"); return 1; }
            puts(c"blocking slot ok");
        }

        // std.thread root task: own slot, starts null.
        {
            Thread<int> t = std.thread.spawn<int>(lambda [b] () => {
                if task_local() != null { return 30; }
                set_task_local(b);
                if task_local() != b { return 31; }
                return 0;
            });
            Result<int, JoinError> r = t.join();
            if r.is_err() { return 1; }
            if (move r).unwrap() != 0 { puts(c"thread slot isolation failed"); return 1; }
            if task_local() != a { puts(c"parent slot changed by thread"); return 1; }
            puts(c"thread slot ok");
        }

        // TaskLocalScope: nested scopes restore the previous value in order.
        {
            TaskLocalScope outer = TaskLocalScope(b);
            if task_local() != b { puts(c"scope install failed"); return 1; }
            {
                TaskLocalScope inner = TaskLocalScope(c);
                if task_local() != c { puts(c"nested scope failed"); return 1; }
            }
            if task_local() != b { puts(c"scope restore failed"); return 1; }
        }
        if task_local() != a { puts(c"outer restore failed"); return 1; }
        puts(c"scope ok");

        // TaskLocalScope restores the previous value while unwinding an exception.
        {
            bool threw = false;
            try {
                TaskLocalScope sc = TaskLocalScope(b);
                throw new LocalBoom();
            } catch (LocalBoom e) {
                threw = true;
            }
            if not threw { puts(c"scope exception not thrown"); return 1; }
            if task_local() != a { puts(c"scope exception restore failed"); return 1; }
            puts(c"scope exception ok");
        }

        set_task_local(null);
        if task_local() != null { puts(c"clear failed"); return 1; }
    }
    return 0;
}
