// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// One interface symbol with multiple static operator signatures.

interface Addable<T> {
    static Self operator+(Self left, T right);
    static Self operator+(Self left, Self right);
}

struct S : Addable<int> {
    int value;

    S(int v) { value = v; }

    static S operator+(const ref S left, int right) { return S(left.value + right); }
    static S operator+(const ref S left, const ref S right) {
        return S(left.value + right.value);
    }
}

T add_value<T>(T value, int amount) where T: Addable<int> {
    return value + amount;
}

T add_self<T>(T left, T right) where T: Addable<int> {
    return left + right;
}

int main() {
    S a = S(1);
    S b = S(2);
    S c = add_value<S>(a, 3);
    S d = add_self<S>(a, b);
    if c.value != 4 { return 1; }
    if d.value != 3 { return 2; }
    return 0;
}
