class Vec {
    int v;

    Vec(int x) { v = x; }
    int length() const { return 3; }
    ref int operator[](isize i) { return v; }
    int get() const { return v; }
    void bump() { v = v + 1; }
}

int first(Vec v) {
    for const ref y in v {
        return y + 100;
    }
    return -1;
}

void raise_inside(Vec v) {
    for const ref y in v {
        int[] tiny = [1];
        int bad = tiny[5];
    }
}

int main() {
    Vec v = new Vec(0);

    // const and borrow-only methods coexist with the loop guard; the ref binding writes.
    for ref x in v {
        if v.get() < 0 { return 1; }
        x = x + 1;
        if v.length() != 3 { return 2; }
    }
    v.bump();
    if v.get() != 4 { return 3; }

    // A structural mutation inside a live borrow raises BorrowConflictException.
    int caught = 0;
    for const ref y in v {
        try {
            v.bump();
        } catch (BorrowConflictException e) {
            caught = caught + 1;
        }
        break;
    }
    if caught != 1 { return 4; }
    // break left the loop: the guard is released and mutation works again.
    v.bump();
    if v.get() != 5 { return 5; }

    // Returning out of the loop releases the guard too.
    if first(v) != 105 { return 6; }
    v.bump();
    if v.get() != 6 { return 7; }

    // Unwinding out of the loop releases the guard.
    int uncaught = 0;
    try {
        raise_inside(v);
    } catch (IndexException e) {
        uncaught = 1;
    }
    if uncaught != 1 { return 8; }
    v.bump();
    if v.get() != 7 { return 9; }
    return 0;
}