unit conformance_interface_value;

use cstd.stdio;
use std.fmt;
use std.string;

interface IShow : IFormattable {
    int v() const;
}

class C : IShow {
public:
    int v() const { return 1; }
    public String to_string() const { return "c"; }
}

// An interface value conforms to its superinterfaces, and a dynamic interface value
// carries the same conformance chain; f-string dispatches to_string through the itable.
int f<T>(T x) where T: IFormattable { return 1; }

int main() {
    IShow s = new C();
    dynamic IShow d = new C();
    int a = f(s);
    int b = f(d);
    String s1 = f"{s}";
    String s2 = f"{d}";
    String t1 = to_string(s);
    String t2 = to_string(d);
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"a=%d b=%d s1=%s s2=%s t1=%s t2=%s\n", a, b, s1.cstr(), s2.cstr(), t1.cstr(),
               t2.cstr());
    }
    return 0;
}
