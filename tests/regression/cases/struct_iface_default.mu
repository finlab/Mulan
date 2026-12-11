unit struct_iface_default;

use cstd.stdio;

interface Animal {
    void speak();
    void greet() {
        this.speak();
        this.speak();
    }
    void announce() {
        this.greet();
        // SAFETY: the test driver only writes to stdout through C stdio.
        unsafe { puts(c"announced"); }
    }
}

interface Sized {
    int size();
    int half() { return this.size() / 2; }
}

struct Cat : Animal, Sized {
    int lives;

    // SAFETY: the test driver only writes to stdout through C stdio.
    void speak() { unsafe { puts(c"meow"); } }
    int size() { return 10; }
}

struct Robot : Animal {
    byte _;
    // SAFETY: the test driver only writes to stdout through C stdio.
    void greet() { unsafe { puts(c"custom greet"); } }
    // SAFETY: the test driver only writes to stdout through C stdio.
    void speak() { unsafe { puts(c"beep"); } }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Cat c = {9};
        c.greet();
        c.announce();
        if c.half() == 5 { puts(c"half ok"); }

        Robot r = {};
        r.greet();
        r.announce();
    }
    return 0;
}