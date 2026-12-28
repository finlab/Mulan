unit interface_overload;

// Interface instance members overload by signature (S09.3.R02.11): every signature has its
// own itable slot, and `dynamic I` calls select the signature from the argument type and
// value category.

interface Pick {
    int pick(long x);
    int pick(const ref int x);
    int pick(bool flag);
    int tag() const;
}

class Item : Pick {
    int base;

    Item(int b) { base = b; }
    int pick(long x) { return base + (x as int); }
    int pick(const ref int x) { return base - x; }
    int pick(bool flag) { if (flag) { return base; } return 0; }
    int tag() const { return base; }
}

int via_long(dynamic Pick p) {
    return p.pick(2 as long);
}

int via_literal(dynamic Pick p) {
    // An unsuffixed `int` literal is exact for `const ref int`, so the reference
    // signature wins over the widening `long` overload.
    return p.pick(2);
}

int via_const(dynamic Pick p) {
    const int k = 3;
    return p.pick(k);
}

int main() {
    Item item = new Item(10);
    dynamic Pick p = item;
    if (via_long(p) != 12) { return 1; }
    if (via_literal(p) != 8) { return 2; }
    if (via_const(p) != 7) { return 3; }
    if (p.pick(true) != 10) { return 4; }
    if (p.tag() != 10) { return 5; }
    return 0;
}
