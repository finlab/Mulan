unit issue645_bw_flush_inner;

use cstd.stdio;
use std.io;
use std.fs;
use std.string;

void p(String s) {
    // SAFETY: prints a valid NUL-terminated string.
    unsafe { printf(c"%s\n", s.cstr()); }
}

int main() {
    String path = "issue645_bw_flush_inner.tmp";
    // SAFETY: best-effort remove of the temp file.
    unsafe { remove(c"issue645_bw_flush_inner.tmp"); }
    Result<File, IoError> r = File.open(path, { writable = true, create = true, truncate = true });
    match r {
        Ok(f): {
            BufferedWriter<File> bw = BufferedWriter<File>.with_capacity(move f, 64);
            byte[] data = new byte[3];
            data[0] = 97 as byte;
            data[1] = 98 as byte;
            data[2] = 99 as byte;
            match bw.write(data, 0, 3) { Ok(_): { } Err(_): { p("write_fail"); } }
            match bw.flush() { Ok(_): { p("bw_flush_ok"); } Err(_): { p("bw_flush_err"); } }
            // Second handle: is anything visible after bw.flush()?
            Result<File, IoError> r2 = File.open(path, { readable = true });
            match r2 {
                Ok(f2): {
                    match f2.read_all() {
                        Ok(bytes): { p(f"visible_after_bw_flush={bytes.length()}"); }
                        Err(_): { p("read_fail"); }
                    }
                    f2.close();
                }
                Err(_): { p("open2_fail"); }
            }
        }
        Err(_): { p("open_fail"); }
    }
    // SAFETY: cleanup temp file.
    unsafe { remove(c"issue645_bw_flush_inner.tmp"); }
    return 0;
}
