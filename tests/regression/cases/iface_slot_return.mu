unit iface_slot_return;

// Two interfaces with the same method name and parameters but different return types are different
// itable slots: the slot key and the slot -> implementation match include the return type.
use cstd.stdio;

interface A {
    bool next();
}

interface B {
    int next();
}

class CA : A {
    CA() { }
    bool next() { return false; }
}

class CB : B {
    CB() { }
    int next() { return 7; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        CA a = new CA();
        CB b = new CB();
        int n = b.next();
        bool f = a.next();
        int f_value = if f { 1 } else { 0 };
        printf(c"%d %d\n", n, f_value);
        return if n == 7 and not f { 0 } else { 1 };
    }
}
