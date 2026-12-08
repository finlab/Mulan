unit rc_managed_struct_fields;

use cstd.stdio;

// A managed struct (class handle field, no lifecycle hooks) used as a call
// temporary, as a nested field of a manual-lifecycle struct, and as the source
// of a move inside a manual move hook. Every path must release the handle
// exactly once.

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

struct Payload {
    Res r;
}

struct Inner {
    Res r;
}

nocopy nomove struct Outer {
    Inner inner;
    int tag;
    ~Outer() { }
}

// A manual move hook transferring a managed struct field must move the value,
// not share it: the caller leaves the source as a zeroed shell.
nocopy struct Holder {
    Inner inner;

    Holder() { }

    Holder(move Holder o) {
        inner = move o.inner;
    }

    void operator=(move Holder o) {
        inner = move o.inner;
    }

    ~Holder() { }
}

Payload make_payload() {
    Payload p = {};
    p.r = new Res();
    return move p;
}

int inspect(Payload p) {
    if p.r != null { return 1; }
    return 0;
}

Holder make_holder() {
    Holder h = Holder();
    h.inner.r = new Res();
    return move h;
}

int main() {
    int i = 0;
    while i < 4 {
        if inspect(make_payload()) != 1 { return 1; }
        // SAFETY: the statement temporary was released before this read.
        unsafe {
            if live != 0 { return 2; }
        }
        i = i + 1;
    }

    {
        Outer o = {};
        o.inner.r = new Res();
        // SAFETY: the outer value is alive here.
        unsafe {
            if live != 1 { return 3; }
        }
    }
    // SAFETY: dropping Outer released the nested managed field.
    unsafe {
        if live != 0 { return 4; }
    }

    {
        Holder a = make_holder();
        Holder b = move a;
        // SAFETY: the moved value is alive in b.
        unsafe {
            if live != 1 { return 5; }
        }
    }
    // SAFETY: the transfer in the move hook leaked nothing and double-released nothing.
    unsafe {
        if live != 0 { return 6; }
    }

    {
        Holder h = Holder();
        h = make_holder();
        // SAFETY: the value moved in through the move assignment is alive in h.
        unsafe {
            if live != 1 { return 7; }
        }
    }
    // SAFETY: the move assignment transferred the field without sharing it.
    unsafe {
        if live != 0 { return 8; }
        puts(c"rc managed struct fields ok");
    }
    return 0;
}
