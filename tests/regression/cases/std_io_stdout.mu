unit std_io_stdout;

use std.io;

// Stdout buffering and the process-exit flush: "tail" has no trailing newline and is never
// flushed explicitly, so it only appears because the unit-cleanup hook flushes stdout.
int main() {
    Stdout o = stdout_stream();
    match o.write_string("stdout line\n") { Ok(_): { } Err(_): { return 1; } }
    match o.write_string("tail") { Ok(_): { } Err(_): { return 2; } }
    // Touch the other standard-stream handles without writing to stderr.
    Stdin input = stdin_stream();
    Stderr errors = stderr_stream();
    if input.is_terminal() and errors.is_terminal() { /* no-op: terminal detection is env-dependent */ }
    return 0;
}
