// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// A static operator declared on a parent interface is inherited by a child
// interface and remains usable in generic constraints.

interface Base<T> {
    static Self operator+(Self left, T right);
}

interface Derived<T> : Base<T> {
    static Self zero();
}

struct S : Derived<int> {
    int value;

    S(int v) { value = v; }

    static S operator+(const ref S left, int right) { return S(left.value + right); }
    static S zero() { return S(0); }
}

T add_one<T>(T value) where T: Derived<int> {
    return value + 1;
}

int main() {
    S a = S.zero();
    S b = add_one<S>(a);
    if b.value != 1 { return 1; }
    return 0;
}
