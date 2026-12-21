// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// Static interface members: factory + operator conformance, generic constraints,
// class/struct implementations, and extend with pre-existing static members.

interface Factory<T> {
    static Self create(T value);
}

interface Addable<T> {
    static Self operator+(Self left, T right);
}

struct S : Factory<int>, Addable<int> {
    int value;

    S(int v) { value = v; }

    static S create(int value) { return S(value); }

    static S operator+(const ref S left, int right) { return S(left.value + right); }
}

class C : Factory<int> {
    int value;

    C(int v) { value = v; }

    static C create(int value) { return new C(value); }

    int get() const { return value; }
}

struct E {
    int value;

    E(int v) { value = v; }

    static E create(int value) { return E(value); }
}

extend E with Factory<int>;

T make<T>(int value) where T: Factory<int> {
    return T.create(value);
}

T add_one<T>(T value) where T: Addable<int> {
    return value + 1;
}

int main() {
    S s = make<S>(3);
    if s.value != 3 { return 1; }

    S r = add_one<S>(s);
    if r.value != 4 { return 2; }

    C c = make<C>(5);
    if c.get() != 5 { return 3; }

    E e = make<E>(7);
    if e.value != 7 { return 4; }

    return 0;
}
