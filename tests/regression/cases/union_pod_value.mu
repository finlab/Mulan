unit union_pod_value;

use cstd.stdio;

union P {
    int i;
    float f;
}

int take(P p) { return p.i; }

int main() {
    P a = { 5 };
    P b = a;
    P c = {};
    c = b;
    // SAFETY: the test driver only reads its own union value and writes stdout.
    unsafe {
        if take(c) != 5 { puts(c"pod union value"); return 2; }
        puts(c"union pod value ok");
    }
    return 0;
}
