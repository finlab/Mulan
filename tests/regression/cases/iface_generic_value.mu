unit iface_generic_value;

interface IMarker {
    int id();
}

interface Getter<T: IMarker, N: isize> {
    T get();
    isize capacity() { return N; }
}

struct Good : IMarker {
    int id() { return 3; }
}

class C : Getter<Good, 4> {
    Good g;
    C() { g = Good(); }
    Good get() { return g; }
}

struct Holder<T: IMarker> : Getter<T, 2> {
    T val;
    T get() { return val; }
}

int main() {
    C c = new C();
    Good a = c.get();
    Holder<Good> h = {Good()};
    Good b = h.get();
    return a.id() + b.id() + (c.capacity() as int) + (h.capacity() as int) - 12;
}
