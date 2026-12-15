unit sizeof_generic;

use cstd.stdio;

type Cb = (int) => int;
type Dg = delegate (int) => int;

struct Box<T> {
    T item;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // A local generic instantiation and an anonymous delegate type.
        if sizeof(Box<int>) as int != 4 { puts(c"sizeof box"); return 3; }
        if sizeof(Dg) as int != 16 { puts(c"sizeof delegate"); return 4; }
        if sizeof(Cb) as int != 8 { puts(c"sizeof fn"); return 5; }

        // Expressions stay expressions: an element, an array, and a `<` comparison.
        int[3] arr = [ 1, 2, 3 ];
        int x = 3;
        int y = 4;
        if sizeof(arr[0]) as int != 4 { puts(c"sizeof elem"); return 6; }
        if sizeof(arr) as int != 12 { puts(c"sizeof array"); return 7; }
        if sizeof(x < y) as int != 1 { puts(c"sizeof comparison"); return 8; }

        puts(c"sizeof generic ok");
    }
    return 0;
}