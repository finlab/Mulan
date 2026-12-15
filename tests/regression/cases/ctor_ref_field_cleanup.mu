unit ctor_ref_field_cleanup;

use cstd.stdio;

// A constructor that assigns a field through a helper taking `ref` must still drop that
// field when it throws afterwards: a managed struct field is released unconditionally by
// the constructor cleanup, and a field with a user destructor is marked constructed when
// its address is handed to a call.

unsafe int live;

const class Boom : Exception {
    Boom() { }
}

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

nocopy struct DField {
    Res r;

    DField() { }
    DField(move DField o) { r = move o.r; }
    void operator=(move DField o) { r = move o.r; }
    ~DField() { }
}

nocopy nomove struct ManagedHolder {
    Inner inner;
    int tag;

    ManagedHolder() {
        fill_inner(this.inner);
        // SAFETY: the test deliberately throws after the helper assigned the field.
        unsafe { throw new Boom(); }
    }

    ~ManagedHolder() { }
}

nocopy nomove struct DtorHolder {
    DField field;
    int tag;

    DtorHolder() {
        fill_field(this.field);
        // SAFETY: the test deliberately throws after the helper assigned the field.
        unsafe { throw new Boom(); }
    }

    ~DtorHolder() { }
}

void fill_inner(ref Inner f) {
    f.r = new Res();
}

void fill_field(ref DField f) {
    f.r = new Res();
}

int main() {
    try {
        ManagedHolder a = ManagedHolder();
    } catch (Exception e) {
    } catch (Error e) {
    }
    // SAFETY: the constructor throw released the helper-assigned managed field.
    unsafe {
        if live != 0 { return 1; }
    }

    try {
        DtorHolder b = DtorHolder();
    } catch (Exception e) {
    } catch (Error e) {
    }
    // SAFETY: the constructor throw ran the destructor of the helper-assigned field.
    unsafe {
        if live != 0 { return 2; }
        puts(c"ctor ref field cleanup ok");
    }
    return 0;
}
