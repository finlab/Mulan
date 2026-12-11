// union_init.mu — positional and named union initializers (03 S03.4.R02.3)
unit union_init;

use cstd.stdio;

union Value {
    int i;
    float f;
}

int main() {
    // SAFETY: the test driver only reads its own union values and writes stdout.
    unsafe {
        Value a = { 7 };
        if a.i != 7 { puts(c"positional first member"); return 1; }

        Value b = { f = 1.5 };
        if b.f != 1.5 { puts(c"named non-first member"); return 2; }

        Value c = { i = 9 };
        if c.i != 9 { puts(c"named first member"); return 3; }

        Value d = {};
        if d.i != 0 { puts(c"empty initializer"); return 4; }

        puts(c"union init ok");
    }
    return 0;
}
