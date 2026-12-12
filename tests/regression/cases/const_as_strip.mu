unit const_as_strip;

use cstd.stdio;

class C {
public:
    int v;
    C(int x) { v = x; }
}

int main() {
    // SAFETY: the underlying object is mutable; the test only reads through the stripped handle.
    unsafe {
        C c = new C(5);
        const C view = c;
        C raw = view as C;
        if raw.v != 5 { puts(c"const strip value"); return 1; }
        const C again = raw as const C;
        if again.v != 5 { puts(c"const add value"); return 2; }
        puts(c"const as strip ok");
    }
    return 0;
}
