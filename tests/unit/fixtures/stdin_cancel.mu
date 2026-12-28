unit stdin_cancel;

use cstd.stdio;
use std.io;
use std.fiber;
use std.time;

// Issue #615: cancelling a fiber blocked in Stdin.read_line must not lose input that
// arrives after the cancellation; the next reader adopts the in-flight read job.
int main() {
    Fiber<isize> f = spawn<isize>(lambda () => {
        Stdin s = std.io.stdin();
        match s.read_line() {
            Ok(Some(line)): { return line.length(); }
            Ok(None): { return -1; }
            Err(e): { return -2; }
        }
        return 0;
    });
    sleep(Duration.from_milliseconds(200));
    f.cancel();
    Result<isize, JoinError> res = f.join();
    int jr = 0;
    isize fv = 0;
    match res {
        Ok(v): { jr = 1; fv = v; }
        Err(e): { jr = 2; }
    }
    // SAFETY: test output.
    unsafe { printf(c"joined=%d fv=%lld\n", jr, fv); fflush(null); }
    Stdin s2 = std.io.stdin();
    match s2.read_line() {
        Ok(Some(line)): {
            // SAFETY: test output.
            unsafe { printf(c"main got len=%lld\n", line.length()); fflush(null); }
        }
        Ok(None): {
            // SAFETY: test output.
            unsafe { puts(c"main got none"); fflush(null); }
        }
        Err(e): {
            // SAFETY: test output.
            unsafe { puts(c"main got err"); fflush(null); }
        }
    }
    return 0;
}
