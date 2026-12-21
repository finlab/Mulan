// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// Static interface members are inherited as requirements; generic code using the
// derived constraint can call static members declared on a parent interface.

interface Base {
    static Self create();
}

interface Derived : Base {
    static Self from_name(int value);
}

struct S : Derived {
    int value;

    S(int v) { value = v; }

    static S create() { return S(0); }
    static S from_name(int value) { return S(value); }
}

T make<T>() where T: Derived {
    return T.create();
}

int main() {
    S a = make<S>();
    S b = S.from_name(7);
    if a.value != 0 { return 1; }
    if b.value != 7 { return 2; }
    return 0;
}
