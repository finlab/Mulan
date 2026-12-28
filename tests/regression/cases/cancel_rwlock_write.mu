unit cancel_rwlock_write;

use cstd.stdio;
use std.sync;
use std.rc;
use std.fiber;
use std.time;

int main() {
    Arc<RwLock<int>> lock = Arc<RwLock<int>>(RwLock<int>(0));
    // SAFETY: the test runs on the task runtime and only writes to stdout.
    unsafe {
        // A writer cancelled while waiting for readers to drain (writer bit installed)
        // must clear the writer bit and its waiting marker.
        {
            int outcome = 0;
            bool readable_with_reader = false;
            bool writer_blocked_with_reader = false;
            {
                RwLockReadGuard<int> reader = lock.value().read();
                Fiber<int> writer = spawn<int>(lambda [lock] () => {
                    int cancelled = 0;
                    try {
                        RwLockWriteGuard<int> guard = lock.value().write();
                        guard.value() = 1;
                    } catch (InvalidOperationException e) {
                        cancelled = 1;
                    }
                    return cancelled;
                });
                sleep(Duration.from_milliseconds(30));
                writer.cancel();
                Result<int, JoinError> res = writer.join();
                if res.is_err() { puts(c"join error 1"); return 1; }
                outcome = (move res).unwrap();
                // Rollback must drop the writer bit and the waiting marker while the
                // original reader hold is still live.
                readable_with_reader = lock.value().try_read().is_some();
                writer_blocked_with_reader = lock.value().try_write().is_none();
            }
            if outcome != 1 { puts(c"writer not cancelled 1"); return 2; }
            if not readable_with_reader { puts(c"writer bit leaked"); return 3; }
            if not writer_blocked_with_reader { puts(c"reader hold leaked"); return 4; }
            if lock.value().try_read().is_none() { puts(c"read blocked 1"); return 5; }
            if lock.value().try_write().is_none() { puts(c"write blocked 1"); return 6; }
            {
                RwLockWriteGuard<int> guard = lock.value().write();
                guard.value() = 7;
            }
            {
                RwLockReadGuard<int> guard = lock.value().read();
                if guard.value() != 7 { puts(c"wrong value 1"); return 7; }
            }
            puts(c"cancel draining writer ok");
        }
        // A writer cancelled while another writer holds the lock must roll back only its
        // own waiting marker, never the holder's writer bit.
        {
            int outcome = 0;
            bool reader_blocked = false;
            bool writer_blocked = false;
            {
                RwLockWriteGuard<int> holder = lock.value().write();
                Fiber<int> writer = spawn<int>(lambda [lock] () => {
                    int cancelled = 0;
                    try {
                        RwLockWriteGuard<int> guard = lock.value().write();
                        guard.value() = 1;
                    } catch (InvalidOperationException e) {
                        cancelled = 1;
                    }
                    return cancelled;
                });
                sleep(Duration.from_milliseconds(30));
                writer.cancel();
                Result<int, JoinError> res = writer.join();
                if res.is_err() { puts(c"join error 2"); return 8; }
                outcome = (move res).unwrap();
                reader_blocked = lock.value().try_read().is_none();
                writer_blocked = lock.value().try_write().is_none();
            }
            if outcome != 1 { puts(c"writer not cancelled 2"); return 9; }
            if not reader_blocked { puts(c"holder writer bit cleared"); return 10; }
            if not writer_blocked { puts(c"holder writer bit cleared twice"); return 11; }
            if lock.value().try_read().is_none() { puts(c"read blocked 2"); return 12; }
            if lock.value().try_write().is_none() { puts(c"write blocked 2"); return 13; }
            puts(c"cancel blocked writer ok");
        }
        // The lock keeps working through blocking read/write after the cancellations.
        {
            RwLockWriteGuard<int> guard = lock.value().write();
            guard.value() = 11;
        }
        {
            RwLockReadGuard<int> guard = lock.value().read();
            if guard.value() != 11 { puts(c"wrong value 2"); return 14; }
        }
        puts(c"rwlock usable ok");
    }
    return 0;
}
