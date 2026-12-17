public unit;

const class Boom : Exception {
    Boom() { }
}

int explode() {
    // SAFETY: the test deliberately throws during unit initialization.
    unsafe { throw new Boom(); }
    return 0;
}

public unsafe int unit_b = explode();
