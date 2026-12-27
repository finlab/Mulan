unit large_fixed_array_struct;

use cstd.stdio;

struct BigFrame {
    public byte[65535] bytes;
    public long tail;
}

struct BiggerFrame {
    public byte[70000] bytes;
    public long tail;
}

int main() {
    BigFrame a = {};
    BiggerFrame b = {};
    a.tail = 11;
    b.tail = 22;
    // SAFETY: indexes are inside the fixed arrays and stdout is the only output.
    unsafe {
        if a.bytes[0] != 0 or a.bytes[65534] != 0 { return 1; }
        if b.bytes[0] != 0 or b.bytes[69999] != 0 { return 2; }
        if a.tail != 11 or b.tail != 22 { return 3; }
        printf(c"tail=%ld,%ld\n", a.tail, b.tail);
    }
    // SAFETY: stdout only.
    unsafe { puts(c"large fixed array ok"); }
    return 0;
}
