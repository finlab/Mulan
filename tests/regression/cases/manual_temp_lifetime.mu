unit manual_temp_lifetime;

use cstd.stdio;

// A returned manual-lifecycle value is an expression temporary: its destructor and its
// unconsumed fields run at the end of the full statement. By-value parameters are owned
// by the callee, so a temporary argument hands its value over and the callee's drop is
// the only release.

unsafe int live;

class Res {
    Res() {
        // SAFETY: the test driver owns this counter.
        unsafe { live = live + 1; }
    }
    ~Res() {
        // SAFETY: the test driver owns this counter.
        unsafe { live = live - 1; }
    }
}

struct Inner {
    Res r;
}

nocopy struct Pair2 {
    Inner a;
    Inner b;

    Pair2() { }

    Pair2(move Pair2 o) {
        a = move o.a;
        b = move o.b;
    }

    void operator=(move Pair2 o) {
        a = move o.a;
        b = move o.b;
    }

    ~Pair2() { }

    Inner take_a() move {
        return move this.a;
    }
}

Pair2 make_pair() {
    Pair2 p = Pair2();
    p.a.r = new Res();
    p.b.r = new Res();
    return move p;
}

Pair2 pass_pair(Pair2 p) {
    return move p;
}

int peek(Pair2 p) {
    if p.a.r != null { return 1; }
    return 0;
}

int main() {
    // A temporary passed by value transfers into the callee; the callee's parameter
    // drop releases both fields.
    if peek(make_pair()) != 1 { return 1; }
    // SAFETY: the statement temporary was released by the callee.
    unsafe {
        if live != 0 { return 2; }
    }

    // A by-value parameter that moves the value out hands it to the result.
    {
        Pair2 p = pass_pair(make_pair());
        // SAFETY: both fields are alive in the returned value.
        unsafe {
            if live != 2 { return 3; }
        }
    }
    // SAFETY: the result released both fields exactly once.
    unsafe {
        if live != 0 { return 4; }
    }

    // A moved local argument leaves the callee owning the value it drops on return.
    {
        Pair2 x = make_pair();
        if peek(move x) != 1 { return 5; }
    }
    // SAFETY: the callee's parameter drop released the moved value.
    unsafe {
        if live != 0 { return 6; }
    }

    // A move-receiver temporary keeps the unconsumed field until the statement ends.
    {
        Inner got = make_pair().take_a();
        // SAFETY: the moved field is alive in got; the receiver's other field is still live.
        unsafe {
            if live != 1 { return 7; }
        }
    }
    // SAFETY: the receiver temporary dropped its unconsumed field.
    unsafe {
        if live != 0 { return 8; }
    }

    // A move receiver over a local moves it into a temporary; the unconsumed field
    // drops with that temporary at the end of the statement.
    {
        Pair2 p = make_pair();
        Inner got = (move p).take_a();
        // SAFETY: the moved field is alive in got; the receiver's other field is gone.
        unsafe {
            if live != 1 { return 9; }
        }
    }
    // SAFETY: the receiver temporary and the moved field were released exactly once.
    unsafe {
        if live != 0 { return 10; }
    }

    // A discarded manual temporary still runs its destructor and field drops.
    make_pair();
    // SAFETY: the discarded temporary released both fields.
    unsafe {
        if live != 0 { return 11; }
        puts(c"manual temp lifetime ok");
    }
    return 0;
}
