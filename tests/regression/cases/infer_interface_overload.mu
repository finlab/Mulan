// infer_interface_overload — interface method overloads and builtin dynamic-array
// accessors keep their inferred result types inside overload arguments.
unit infer_interface_overload;

use cstd.stdio;
use std.math;

interface Pick {
    int pick(long x);
    double pick(bool flag);
}

class Item : Pick {
    int pick(long x) { return 1; }
    double pick(bool flag) { return 2.0; }
}

double via(Pick p) { return max(0.0, p.pick(true)); }

int measure(isize n) { return 1; }
int measure(String s) { return 2; }

int main() {
    Item it = new Item();
    if via(it) != 2.0 { return 1; }

    int[] data = [1, 2];
    if measure(data.length()) != 1 { return 2; }
    if data.length() != 2 { return 3; }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"infer interface overload ok"); }
    return 0;
}
