unit std_io_edge_cases;

use cstd.stdio;
use std.io;

// std.io edge contracts: partial flush failure must not resend delivered bytes, seek overflow
// returns InvalidInput, into_inner drops read-ahead, GrowableWriter is reusable.

class Flaky : IWriter {
private:
    int calls;
public:
    isize accepted;
    public Flaky() { this.calls = 0; this.accepted = 0; }
    public Result<isize, IoError> write(const byte[] buffer, isize offset, isize count) {
        this.calls += 1;
        if this.calls == 1 {
            isize n = count;
            if n > 4 { n = 4; }
            this.accepted += n;
            return Ok(n);
        }
        if this.calls == 2 {
            return Err(IoError(kind = IoErrorKind.Other, raw_code = 0));
        }
        this.accepted += count;
        return Ok(count);
    }
}

int main() {
    int failures = 0;

    // BufferedWriter partial flush failure: delivered 4 bytes stay delivered; retry sends
    // only the remaining 4.
    Flaky flaky = new Flaky();
    BufferedWriter<Flaky> bw = new BufferedWriter<Flaky>(flaky, 16);
    byte[] data = [1, 2, 3, 4, 5, 6, 7, 8];
    match bw.write_all(data, 0, 8) {
        Ok(_): { }
        Err(_): { failures += 1; }
    }
    match bw.flush() {
        Ok(_): { failures += 10; }
        Err(_): { }
    }
    if flaky.accepted != 4 { failures += 100; }
    match bw.flush() {
        Ok(_): { }
        Err(_): { failures += 1000; }
    }
    if flaky.accepted != 8 { failures += 10000; }

    // Seek arithmetic overflow returns InvalidInput instead of throwing ArithmeticException.
    {
        byte[] bytes = [1, 2, 3];
        SliceReader sr = new SliceReader(bytes);
        match sr.seek(1, SeekWhence.Start) {
            Ok(p): { if p != 1 { failures += 100000; } }
            Err(_): { failures += 200000; }
        }
        match sr.seek(9223372036854775807, SeekWhence.Current) {
            Ok(_): { failures += 400000; }
            Err(e): {
                if e.kind != IoErrorKind.InvalidInput { failures += 800000; }
            }
        }
        byte[] bytes2 = [1, 2, 3];
        SliceWriter sw = new SliceWriter(bytes2);
        match sw.seek(-(9223372036854775807 as isize) - 1, SeekWhence.Current) {
            Ok(_): { failures += 1; }
            Err(e): {
                if e.kind != IoErrorKind.InvalidInput { failures += 2; }
            }
        }
    }

    // Overlapping SliceReader/SliceWriter copies behave like memmove.
    {
        byte[] d = [1, 2, 3, 4];
        SliceReader sr = new SliceReader(d);
        byte[] dst = d;
        match sr.read(dst, 1, 3) {
            Ok(Some(n)): {
                if n != 3 or d[0] != 1 or d[1] != 1 or d[2] != 2 or d[3] != 3 {
                    failures += 1;
                }
            }
            _: { failures += 2; }
        }
        byte[] d2 = [1, 2, 3, 4];
        SliceWriter sw = new SliceWriter(d2);
        match sw.seek(1, SeekWhence.Start) {
            Ok(_): { }
            Err(_): { failures += 4; }
        }
        match sw.write(d2, 0, 3) {
            Ok(n): {
                if n != 3 or d2[0] != 1 or d2[1] != 1 or d2[2] != 2 or d2[3] != 3 {
                    failures += 8;
                }
            }
            Err(_): { failures += 16; }
        }
    }

    // BufferedReader.into_inner drops read-ahead bytes.
    {
        byte[] src = [10, 11, 12];
        SliceReader sr = new SliceReader(src);
        BufferedReader<SliceReader> br = new BufferedReader<SliceReader>(sr);
        byte[] one = new byte[1];
        match br.read(one, 0, 1) {
            Ok(Some(n)): { if n != 1 or one[0] != 10 { failures += 1; } }
            _: { failures += 2; }
        }
        SliceReader inner = br.into_inner();
        match inner.read(one, 0, 1) {
            Ok(None): { }
            _: { failures += 4; }
        }
    }

    // GrowableWriter can be reused after into_bytes().
    {
        GrowableWriter gw = new GrowableWriter();
        match gw.write_string("ab") {
            Ok(_): { }
            Err(_): { failures += 1; }
        }
        byte[] first = gw.into_bytes();
        if first.length() != 2 or gw.length() != 0 { failures += 2; }
        match gw.write_string("cde") {
            Ok(_): { }
            Err(_): { failures += 4; }
        }
        byte[] second = gw.into_bytes();
        if second.length() != 3 { failures += 8; }
    }

    if failures != 0 {
        // SAFETY: the regression driver writes stdout through C stdio.
        unsafe { printf(c"std_io_edge_cases failures=%d\n", failures); }
        return 1;
    }
    // SAFETY: the regression driver writes stdout through C stdio.
    unsafe { puts(c"std_io_edge_cases ok"); }
    return 0;
}
