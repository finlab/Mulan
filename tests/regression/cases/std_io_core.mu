unit std_io_core;

use cstd.stdio;
use std.io;

// std.io core contracts: memory streams, buffered wrappers, LinesCursor, IoError.

int main() {
    int failures = 0;

    // SliceReader + read_all
    byte[] src = [104, 101, 108, 108, 111, 10, 119, 111, 114, 108, 100, 13, 10, 33];
    SliceReader r1 = new SliceReader(src);
    match r1.read_all() {
        Ok(all): {
            if all.length() != 14 { failures += 1; }
            if all[0] != 104 or all[13] != 33 { failures += 1; }
        }
        Err(_): { failures += 10; }
    }
    match r1.read_all() {
        Ok(empty): { if empty.length() != 0 { failures += 1; } }
        Err(_): { failures += 10; }
    }

    // BufferedReader + read_line
    SliceReader r2 = new SliceReader(src);
    BufferedReader<SliceReader> br = new BufferedReader<SliceReader>(r2);
    match br.read_line() {
        Ok(Some(l1)): { if l1 != "hello" { failures += 100; } }
        _: { failures += 1000; }
    }
    match br.read_line() {
        Ok(Some(l2)): { if l2 != "world" { failures += 200; } }
        _: { failures += 2000; }
    }
    match br.read_line() {
        Ok(Some(l3)): { if l3 != "!" { failures += 400; } }
        _: { failures += 4000; }
    }
    match br.read_line() {
        Ok(None): { }
        _: { failures += 8000; }
    }

    // LinesCursor: EOF ends iteration, lines are delivered as Ok
    SliceReader r3 = new SliceReader(src);
    BufferedReader<SliceReader> br3 = new BufferedReader<SliceReader>(r3);
    isize line_count = 0;
    String joined = "";
    for item in br3.lines() {
        match item {
            Ok(line): { line_count += 1; joined = joined + line; }
            Err(_): { failures += 10000; }
        }
    }
    if line_count != 3 { failures += 100; }
    if joined != "helloworld!" { failures += 200; }

    // read_exact short read -> UnexpectedEof
    SliceReader r4 = new SliceReader(src);
    byte[] buf = new byte[20];
    match r4.read_exact(buf, 0, 20) {
        Ok(_): { failures += 1; }
        Err(e): { if e.kind != IoErrorKind.UnexpectedEof { failures += 10; } }
    }

    // SliceReader seek/tell; windowed SliceReader
    SliceReader r5 = new SliceReader(src);
    match r5.seek(6, SeekWhence.Start) {
        Ok(p): { if p != 6 { failures += 1; } }
        Err(_): { failures += 10; }
    }
    match r5.tell() {
        Ok(p): { if p != 6 { failures += 2; } }
        Err(_): { failures += 20; }
    }
    byte[] two = new byte[2];
    match r5.read(two, 0, 2) {
        Ok(Some(n)): { if n != 2 or two[0] != 119 or two[1] != 111 { failures += 3; } }
        _: { failures += 30; }
    }
    SliceReader r6 = new SliceReader(src, 6, 5);
    match r6.read_all() {
        Ok(w): { if w.length() != 5 or w[0] != 119 { failures += 4; } }
        Err(_): { failures += 40; }
    }

    // GrowableWriter + write_string / write_all
    GrowableWriter gw = new GrowableWriter();
    match gw.write_string("abc") {
        Ok(_): { }
        Err(_): { failures += 1; }
    }
    byte[] more = [100, 101];
    match gw.write_all(more, 0, 2) {
        Ok(_): { }
        Err(_): { failures += 2; }
    }
    byte[] written = gw.into_bytes();
    if written.length() != 5 or written[0] != 97 or written[4] != 101 { failures += 4; }

    // BufferedWriter over GrowableWriter
    GrowableWriter gw2 = new GrowableWriter();
    BufferedWriter<GrowableWriter> bw = new BufferedWriter<GrowableWriter>(gw2, 4);
    byte[] part1 = [1, 2, 3];
    byte[] part2 = [4, 5, 6, 7, 8];
    match bw.write_all(part1, 0, 3) { Ok(_): { } Err(_): { failures += 1; } }
    if gw2.length() != 0 { failures += 100; }
    match bw.write_all(part2, 0, 5) { Ok(_): { } Err(_): { failures += 10; } }
    if gw2.length() != 8 { failures += 200; }
    match bw.flush() { Ok(_): { } Err(_): { failures += 1000; } }
    if gw2.length() != 8 { failures += 10000; }

    // SliceWriter full -> write Ok(0), write_all -> WriteZero
    byte[] cap = new byte[2];
    SliceWriter sw = new SliceWriter(cap);
    byte[] three = [7, 8, 9];
    match sw.write(three, 0, 3) {
        Ok(n): { if n != 2 { failures += 1; } }
        Err(_): { failures += 10; }
    }
    match sw.write(three, 0, 1) {
        Ok(n): { if n != 0 { failures += 2; } }
        Err(_): { failures += 20; }
    }
    match sw.write_all(three, 0, 1) {
        Ok(_): { failures += 4; }
        Err(e): { if e.kind != IoErrorKind.WriteZero { failures += 40; } }
    }

    // Invalid UTF-8 in read_line -> InvalidData
    byte[] badbytes = [200, 200, 10];
    SliceReader r7 = new SliceReader(badbytes);
    BufferedReader<SliceReader> br7 = new BufferedReader<SliceReader>(r7);
    match br7.read_line() {
        Ok(_): { failures += 1; }
        Err(e): { if e.kind != IoErrorKind.InvalidData { failures += 10; } }
    }

    // IoError text
    IoError nf = IoError(kind = IoErrorKind.NotFound, raw_code = 2);
    if nf.to_string() != "not found (os error 2)" { failures += 1; }
    IoError plain = IoError(kind = IoErrorKind.Unsupported, raw_code = 0);
    if plain.to_string() != "unsupported operation" { failures += 1; }

    if failures != 0 {
        // SAFETY: the regression driver writes stdout through C stdio.
        unsafe { printf(c"std_io_core failures=%d\n", failures); }
        return 1;
    }
    // SAFETY: the regression driver writes stdout through C stdio.
    unsafe { puts(c"std_io_core ok"); }
    return 0;
}
