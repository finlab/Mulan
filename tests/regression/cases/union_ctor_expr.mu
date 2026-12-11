// union_ctor_expr.mu — union value-type construction: U(), U(expr), U(name = expr)
unit union_ctor_expr;

union U {
    int i;
    float f;
}

union Slot<T> {
    T value;
    byte[8] raw;
}

int main() {
    U a = U(7);
    if a.i != 7 { return 1; }

    U b = U(f = 1.5);
    if b.f != 1.5 { return 2; }

    U c = U(i = 9);
    if c.i != 9 { return 3; }

    U d = U();
    if d.i != 0 { return 4; }

    Slot<int> s = Slot<int>(5);
    if s.value != 5 { return 5; }

    Slot<int> t = Slot<int>(value = 6);
    if t.value != 6 { return 6; }

    Slot<float> u = Slot<float>(1.5);
    if u.value != 1.5 { return 7; }

    return 0;
}
