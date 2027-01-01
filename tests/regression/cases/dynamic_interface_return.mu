// dynamic_interface_return.mu — a top-level free function may return `I`
unit dynamic_interface_return;

use cstd.stdio;
use std.string;

interface IShow {
    String show() const;
}

class A : IShow {
    String show() const { return "a"; }
}

IShow make() { return new A(); }

int main() {
    IShow d = make();
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%s\n", d.show().cstr()); }
    return 0;
}
