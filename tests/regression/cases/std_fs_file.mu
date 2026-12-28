unit std_fs_file;

use cstd.stdio;
use std.io;
use std.fs;

// std.fs.File: one-stop buffered handle, FileOpenOptions, seek/tell, unbuffered mode and
// interface use (generic constraint, dynamic IReader). Uses a temp file in the working
// directory and removes it afterwards.

private Result<int, IoError> first_byte<R>(R reader) where R: IReader {
    byte[] one = new byte[1];
    match reader.read(one, 0, 1) {
        Ok(Some(n)): { if n == 1 { return Ok(one[0] as int); } return Ok(-1); }
        Ok(None): { return Ok(-1); }
        Err(e): { return Err(move e); }
    }
    return Ok(-1);
}

int main() {
    int failures = 0;
    String path = "mulan_std_fs_file_test.tmp";
    // SAFETY: remove() takes a NUL-terminated C path; failure (missing file) is ignored.
    unsafe { remove(c"mulan_std_fs_file_test.tmp"); }

    // 1. write a known byte sequence with buffering
    {
        Result<File, IoError> r = File.open(path, { writable = true, create = true, truncate = true });
        match r {
            Ok(f): {
                match f.write_string("hello\nworld\r\n!") { Ok(_): { } Err(_): { failures += 1; } }
                match f.write_all([59, 10], 0, 2) { Ok(_): { } Err(_): { failures += 2; } }
                match f.close() { Ok(_): { } Err(_): { failures += 4; } }
            }
            Err(_): { failures += 8; }
        }
    }

    // 2. read lines back
    {
        Result<File, IoError> r = File.open(path, { readable = true });
        match r {
            Ok(f): {
                match f.read_line() {
                    Ok(Some(a)): { if a != "hello" { failures += 10; } }
                    _: { failures += 10; }
                }
                match f.read_line() {
                    Ok(Some(b)): { if b != "world" { failures += 20; } }
                    _: { failures += 20; }
                }
                match f.read_line() {
                    Ok(Some(c)): { if c != "!;" { failures += 30; } }
                    _: { failures += 30; }
                }
                match f.tell() {
                    Ok(p): { if p != 16 { failures += 40; } }
                    Err(_): { failures += 40; }
                }
                match f.read_line() {
                    Ok(None): { }
                    _: { failures += 60; }
                }
                match f.close() { Ok(_): { } Err(_): { failures += 70; } }
                match f.close() { Ok(_): { } Err(_): { failures += 80; } }
            }
            Err(_): { failures += 90; }
        }
    }

    // 3. read_all + seek/tell + read_exact + File.lines() cursor
    {
        Result<File, IoError> r = File.open(path, { readable = true });
        match r {
            Ok(f): {
                match f.read_all() {
                    Ok(bytes): { if bytes.length() != 16 { failures += 100; } }
                    Err(_): { failures += 100; }
                }
                match f.read_all() {
                    Ok(bytes): { if bytes.length() != 0 { failures += 200; } }
                    Err(_): { failures += 200; }
                }
                match f.seek(0, SeekWhence.Start) {
                    Ok(p): { if p != 0 { failures += 300; } }
                    Err(_): { failures += 300; }
                }
                byte[] five = new byte[5];
                match f.read_exact(five, 0, 5) {
                    Ok(_): { if five[0] != 104 or five[4] != 111 { failures += 400; } }
                    Err(_): { failures += 400; }
                }
                match f.seek(0, SeekWhence.Start) {
                    Ok(p): {
                        isize lines = 0;
                        for item in f.lines() {
                            match item {
                                Ok(line): { lines += 1; }
                                Err(_): { failures += 500; }
                            }
                        }
                        if lines != 3 { failures += 500; }
                    }
                    Err(_): { failures += 500; }
                }
                match f.close() { Ok(_): { } Err(_): { failures += 600; } }
            }
            Err(_): { failures += 700; }
        }
    }

    // 4. unbuffered open (buffer_size = 0): read_line still works (byte at a time)
    {
        Result<File, IoError> r = File.open(path, { readable = true, buffer_size = 0 });
        match r {
            Ok(f): {
                match f.read_line() {
                    Ok(Some(a)): { if a != "hello" { failures += 1000; } }
                    _: { failures += 1000; }
                }
                match f.read_line() {
                    Ok(Some(b)): { if b != "world" { failures += 2000; } }
                    _: { failures += 2000; }
                }
                match f.close() { Ok(_): { } Err(_): { failures += 3000; } }
            }
            Err(_): { failures += 4000; }
        }
    }

    // 5. append mode
    {
        Result<File, IoError> r = File.open(path, { writable = true, append = true });
        match r {
            Ok(f): {
                match f.write_string("tail") { Ok(_): { } Err(_): { failures += 5000; } }
                match f.tell() {
                    Ok(p): { if p != 20 { failures += 5001; } }
                    Err(_): { failures += 5002; }
                }
                match f.flush() { Ok(_): { } Err(_): { failures += 5003; } }
                match f.tell() {
                    Ok(p): { if p != 20 { failures += 5004; } }
                    Err(_): { failures += 5005; }
                }
                match f.close() { Ok(_): { } Err(_): { failures += 6000; } }
            }
            Err(_): { failures += 7000; }
        }
        Result<File, IoError> r2 = File.open(path, { readable = true });
        match r2 {
            Ok(f): {
                match f.read_all() {
                    Ok(bytes): { if bytes.length() != 20 { failures += 8000; } }
                    Err(_): { failures += 8000; }
                }
                match f.close() { Ok(_): { } Err(_): { failures += 9000; } }
            }
            Err(_): { failures += 10000; }
        }
    }

    // 6. missing file -> NotFound
    {
        Result<File, IoError> r = File.open("mulan_std_fs_file_missing.tmp", { readable = true });
        match r {
            Ok(f): { failures += 11000; }
            Err(e): { if e.kind != IoErrorKind.NotFound { failures += 12000; } }
        }
    }

    // 7. invalid options -> InvalidOperationException
    {
        bool threw = false;
        try {
            Result<File, IoError> r = File.open(path, {});
            failures += 13000;
        } catch (InvalidOperationException e) {
            threw = true;
        } catch (Exception e) {
            failures += 14000;
        }
        if not threw { failures += 15000; }
    }

    // 8. buffered write + tell (includes pending write buffer), flush, seek, read back
    {
        String path2 = "mulan_std_fs_file_test2.tmp";
        // SAFETY: remove() takes a NUL-terminated C path; failure is ignored.
        unsafe { remove(c"mulan_std_fs_file_test2.tmp"); }
        Result<File, IoError> r = File.open(path2, { readable = true, writable = true, create = true, truncate = true });
        match r {
            Ok(f): {
                match f.write_string("abc") { Ok(_): { } Err(_): { failures += 16000; } }
                match f.tell() {
                    Ok(p): { if p != 3 { failures += 17000; } }
                    Err(_): { failures += 17000; }
                }
                match f.flush() { Ok(_): { } Err(_): { failures += 18000; } }
                byte[] three = new byte[3];
                match f.seek(0, SeekWhence.Start) {
                    Ok(p): {
                        match f.read_exact(three, 0, 3) {
                            Ok(_): { if three[0] != 97 or three[2] != 99 { failures += 19000; } }
                            Err(_): { failures += 19000; }
                        }
                    }
                    Err(_): { failures += 19000; }
                }
                match f.close() { Ok(_): { } Err(_): { failures += 20000; } }
                // SAFETY: remove() takes a NUL-terminated C path; failure is ignored.
                unsafe { remove(c"mulan_std_fs_file_test2.tmp"); }
            }
            Err(_): { failures += 21000; }
        }
    }

    // 9. interface reception: generic constraint and dynamic IReader
    {
        Result<File, IoError> r = File.open(path, { readable = true });
        match r {
            Ok(f): {
                match first_byte(f) {
                    Ok(v): { if v != 104 { failures += 22000; } }
                    Err(_): { failures += 22000; }
                }
                dynamic IReader dr = f;
                byte[] one = new byte[1];
                match dr.read(one, 0, 1) {
                    Ok(Some(n)): { if n != 1 or one[0] != 101 { failures += 23000; } }
                    _: { failures += 23000; }
                }
                match f.close() { Ok(_): { } Err(_): { failures += 24000; } }
            }
            Err(_): { failures += 25000; }
        }
    }

    // 10. embedded NUL in path must be rejected (no truncation to a prefix file)
    {
        Result<File, IoError> r = File.open("mulan_std_fs_file_test.tmp\u{0000}junk", { readable = true });
        match r {
            Ok(f): { failures += 26000; }
            Err(e): { if e.kind != IoErrorKind.InvalidInput { failures += 27000; } }
        }
    }

    // SAFETY: remove() takes a NUL-terminated C path; failure is ignored.
    unsafe { remove(c"mulan_std_fs_file_test.tmp"); }

    if failures != 0 {
        // SAFETY: the regression driver writes stdout through C stdio.
        unsafe { printf(c"std_fs_file failures=%d\n", failures); }
        return 1;
    }
    // SAFETY: the regression driver writes stdout through C stdio.
    unsafe { puts(c"std_fs_file ok"); }
    return 0;
}
