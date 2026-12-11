// generic_struct_aggregate.mu — generic struct value construction (positional/named/zero)
unit generic_struct_aggregate;

struct Box<T> {
    T value;
}

struct Pair<T> {
    T x;
    int y;
}

struct Wrapped<T> {
    T v;
    Wrapped(T a) { v = a; }
}

int main() {
    Box<int> a = Box<int>(7);
    if a.value != 7 { return 1; }

    Box<int> b = Box<int>(value = 8);
    if b.value != 8 { return 2; }

    Box<int> c = Box<int>();
    if c.value != 0 { return 3; }

    Pair<int> p = Pair<int>(y = 3, x = 4);
    if p.x != 4 or p.y != 3 { return 4; }

    Wrapped<int> w = Wrapped<int>(a = 5);
    if w.v != 5 { return 5; }

    Wrapped<int> w2 = Wrapped<int>(6);
    if w2.v != 6 { return 6; }

    return 0;
}
