// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// A child interface may not add a static overload: 0.1 overloads only instance interface
// members, and static defaults resolve by name (S09.3.R02.11).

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
