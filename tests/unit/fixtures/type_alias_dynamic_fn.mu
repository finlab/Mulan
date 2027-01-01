interface IShow {
    int get() const;
}

interface Box<T> {
    T value() const;
}

class Num : IShow, Box<int> {
    int v;

    Num(int x) { v = x; }

    int get() const { return v; }
    int value() const { return v * 2; }
}

class Other : IShow {
    Other() {}

    int get() const { return 7; }
}

type Showable = IShow;
type IShowAlias = IShow;
type IntBox = Box<int>;
type DynamicBox = IntBox;

type Fn = (int) => int;
type Dlg = delegate (int) => int;
type Action = () => void;

int triple(int x) {
    return x * 3;
}

unsafe int counter;

void bump() {
    // SAFETY: this fixture is single-threaded and has no aliases of counter
    unsafe {
        counter = counter + 1;
    }
}

int read_showable(Showable s) {
    return s.get();
}

int read_iface(IShowAlias s) {
    return s.get();
}

int main() {
    Showable s = new Num(5);
    if (read_showable(s) != 5) { return 1; }
    if (read_iface(new Other()) != 7) { return 2; }
    IShowAlias raw = new Other();
    if (raw.get() != 7) { return 3; }

    IShow plain = new Num(4);
    Showable upcast = plain;
    if (upcast.get() != 4) { return 4; }

    IntBox b = new Num(6);
    if (b.value() != 12) { return 5; }
    DynamicBox db = new Num(3);
    if (db.value() != 6) { return 6; }

    Fn f = triple;
    if (f(4) != 12) { return 7; }
    Dlg d = triple;
    if (d(5) != 15) { return 8; }
    Action a = bump;
    a();
    // SAFETY: single-threaded, counter is not aliased
    unsafe {
        if (counter != 1) { return 9; }
    }
    return 0;
}
