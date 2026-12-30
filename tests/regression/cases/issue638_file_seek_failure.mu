unit issue638_file_seek_failure;

use cstd.stdio;
use std.io;
use std.fs;
use std.string;

void p(String s) {
    // SAFETY: prints a valid NUL-terminated string.
    unsafe { printf(c"%s\n", s.cstr()); }
}

int main() {
    String path = "issue638_file_seek_failure.tmp";
    // SAFETY: best-effort remove of the temp file.
    unsafe { remove(c"issue638_file_seek_failure.tmp"); }
    // write 100 bytes '0'..'9' repeating
    {
        Result<File, IoError> r = File.open(path, { writable = true, create = true, truncate = true });
        match r {
            Ok(f): {
                byte[] data = new byte[100];
                int i = 0;
                while i < 100 { data[i] = (48 + (i % 10)) as byte; i += 1; }
                match f.write_all(data, 0, 100) { Ok(_): { } Err(_): { p("write_fail"); } }
                match f.close() { Ok(_): { } Err(_): { p("close_fail"); } }
            }
            Err(_): { p("open_fail"); return 1; }
        }
    }

    // Bug 1: failed seek(End, negative) moves OS pointer to EOF and corrupts position.
    {
        Result<File, IoError> r = File.open(path, { readable = true, buffer_size = 0 });
        match r {
            Ok(f): {
                match f.seek(5, SeekWhence.Start) { Ok(_): { } Err(_): { p("s1_fail"); } }
                match f.seek(-200, SeekWhence.End) {
                    Ok(_): { p("bug1_seek_unexpectedly_ok"); }
                    Err(_): { p("bug1_seek_err"); }
                }
                match f.tell() {
                    Ok(t): { p(f"bug1_tell={t}"); }
                    Err(_): { p("bug1_tell_err"); }
                }
                byte[] one = new byte[1];
                match f.read(one, 0, 1) {
                    Ok(Some(n)): { p(f"bug1_next_byte={one[0] as int}"); }
                    Ok(None): { p("bug1_next_byte=EOF"); }
                    Err(_): { p("bug1_read_err"); }
                }
                f.close();
            }
            Err(_): { p("open_fail_1"); }
        }
    }

    // Bug 3: seek overflow throws ArithmeticException instead of Err(InvalidInput).
    {
        Result<File, IoError> r = File.open(path, { readable = true });
        match r {
            Ok(f): {
                match f.seek(5, SeekWhence.Start) { Ok(_): { } Err(_): { p("s3_fail"); } }
                // SAFETY: deliberate overflow probe.
                unsafe {
                    try {
                        Result<isize, IoError> sr = f.seek(9223372036854775807, SeekWhence.Current);
                        match sr {
                            Ok(_): { p("bug3_ok"); }
                            Err(_): { p("bug3_err"); }
                        }
                    } catch (ArithmeticException e) {
                        p("bug3_threw_ArithmeticException");
                    } catch (Exception e) {
                        p("bug3_threw_other");
                    }
                }
                f.close();
            }
            Err(_): { p("open_fail_3"); }
        }
    }

    // SAFETY: cleanup temp file.
    unsafe { remove(c"issue638_file_seek_failure.tmp"); }
    return 0;
}

