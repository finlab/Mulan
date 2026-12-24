unit oom_preallocated;

use cstd.stdio;

class Box {
    int v;
    Box() { v = 7; }
}

int main() {
    isize huge = 0x7000000000000000 as isize;
    int caught = 0;
    int i = 0;
    while i < 12 {
        try {
            char[] big = new char[huge];
        } catch (OutOfMemoryException e) {
            if e == null { return 4; }
            caught += 1;
        }
        i += 1;
    }
    if caught != 12 { return 1; }

    int nested = 0;
    try {
        try {
            char[] bad = new char[huge];
        } catch (OutOfMemoryException e) {
            nested += 1;
            throw;
        }
    } catch (Exception whole) {
        nested += 10;
    }
    if nested != 11 { return 2; }

    Box box = new Box();
    if box.v != 7 { return 3; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"oom preallocated ok"); }
    return 0;
}
