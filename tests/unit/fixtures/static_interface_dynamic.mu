// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

interface I {
    static int make();
    int get() const;
}

class C : I {
    int value;

    C(int v) { value = v; }

    static int make() { return 1; }

    int get() const { return value; }
}

int main() {
    I d = new C(2);
    return d.make();
}
