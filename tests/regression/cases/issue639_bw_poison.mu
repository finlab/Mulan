unit issue639_bw_poison;

use cstd.stdio;
use std.io;

class W : IWriter {
public:
    bool fail_next;
    int writes;

    public W() {
        fail_next = true;
        writes = 0;
    }

    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        writes += 1;
        if fail_next {
            fail_next = false;
            return Err(IoError(kind = IoErrorKind.Other, raw_code = 0));
        }
        return Ok(count);
    }
}

int b2i(bool b) { if b { return 1; } return 0; }

int main() {
    W w = new W();
    BufferedWriter<W> bw = new BufferedWriter<W>(w, 4);
    byte[] big = new byte[8];
    // Large write with empty buffer: pass-through to inner.
    Result<isize, IoError> r1 = bw.write(big, 0, 8);
    // SAFETY: stdout.
    unsafe { printf(c"r1_is_err=%d writes=%d\n", b2i(r1.is_err()), w.writes); }
    // Subsequent flush: spec says poisoned wrapper returns the same IoError.
    Result<Void, IoError> r2 = bw.flush();
    // SAFETY: stdout.
    unsafe { printf(c"r2_is_err=%d writes=%d\n", b2i(r2.is_err()), w.writes); }
    // Subsequent write: spec says returns same IoError without touching inner.
    byte[] small = new byte[2];
    Result<isize, IoError> r3 = bw.write(small, 0, 2);
    // SAFETY: stdout.
    unsafe { printf(c"r3_is_err=%d writes=%d\n", b2i(r3.is_err()), w.writes); }
    return 0;
}

