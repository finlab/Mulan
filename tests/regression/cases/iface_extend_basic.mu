// iface_extend_basic — non-generic/inherited interface extensions, const receivers,
// concrete class receivers, member shadowing, and Self in signatures.
unit iface_extend_basic;

use cstd.stdio;

interface IShow {
    int value() const;
}

interface IBase {
    int base_value() const;
}

interface IDerived : IBase {
    int derived_value() const;
}

struct Item : IShow {
    public int v;
    public int value() const { return v; }
}

class Widget : IShow {
    public int v;
    public Widget(int x) { v = x; }
    public int value() const { return v; }
}

struct SubItem : IDerived {
    public int v;
    public int base_value() const { return v + 100; }
    public int derived_value() const { return v * 2; }
}

struct Shadow : IShow {
    public int v;
    public int value() const { return v; }
    public int extra() const { return 7; }
}

extend IShow {
    int doubled() const {
        return this.value() * 2;
    }

    int extra() const {
        return this.value() + 1;
    }

    Self with_value(int x) const {
        Item item = {x};
        return item;
    }
}

extend IBase {
    int base_doubled() const {
        return this.base_value() * 2;
    }
}

int main() {
    Item item = {7};
    if item.doubled() != 14 { return 1; }
    Widget widget = new Widget(5);
    if widget.doubled() != 10 { return 2; }
    SubItem sub = {3};
    if sub.base_doubled() != 206 { return 3; }
    Shadow shadow = {9};
    if shadow.doubled() != 18 or shadow.extra() != 7 { return 4; }
    Item replaced = item.with_value(42);
    if replaced.value() != 42 { return 5; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"iface extend basic ok"); }
    return 0;
}
