unit issue260_enum_guard_full;

// A guarded arm does not cover its alternative, but a later unguarded arm can.
enum E { A, B }

int f(E e, bool cond) {
    return match e {
        E.A if cond: 1;
        E.B: 2;
        E.A: 3;
    };
}

int main() {
    if f(E.A, true) != 1 { return 1; }
    if f(E.A, false) != 3 { return 2; }
    if f(E.B, true) != 2 { return 3; }
    return 0;
}
