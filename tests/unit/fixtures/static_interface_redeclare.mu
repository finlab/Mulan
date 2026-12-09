// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// A child interface may add a static overload; the implementation provides both
// signatures (overloading replaces the old "no redeclaration" restriction).

interface Base {
    static Self create();
}

interface Derived : Base {
    static Self create(int value);
}

struct S : Derived {
    int value;

    S(int v) { value = v; }

    static S create() { return {0}; }
    static S create(int value) { return {value}; }
}

int main() { return 0; }
