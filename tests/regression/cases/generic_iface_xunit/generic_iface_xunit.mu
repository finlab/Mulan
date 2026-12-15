unit generic_iface_xunit;

use genx.iface;
use cstd.stdio;

// A client struct implementing the library's generic interface.
struct Client<T> : IVal<T> {
    T v;
    Client() { }
    T get() { return v; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Wrap<int> w = Wrap<int>();
        w.v = 4;
        if w.get() != 4 or w.twice() != 2 {
            puts(c"library struct");
            return 1;
        }

        Client<int> c = Client<int>();
        c.v = 5;
        if c.get() != 5 or c.twice() != 2 {
            puts(c"client struct");
            return 2;
        }

        puts(c"generic iface xunit ok");
    }
    return 0;
}