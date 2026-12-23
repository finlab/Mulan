// dynamic_interface_return.mu — a top-level free function may return `dynamic I`
unit dynamic_interface_return;

use cstd.stdio;
use std.string;

interface IShow {
    String show() const;
}

class A : IShow {
    String show() const { return "a"; }
}

dynamic IShow make() { return new A(); }

int main() {
    dynamic IShow d = make();
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%s\n", d.show().cstr()); }
    return 0;
}
