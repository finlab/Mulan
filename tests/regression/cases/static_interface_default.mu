unit static_interface_default;

interface I {
    static int make() { return 5; }
}

struct Plain : I { byte _; }

struct Override : I {
    byte _;
    static int make() { return 6; }
}

struct Box<T> : I {
    T value;
    Box(T v) { value = v; }
}

interface Base {
    static int code() { return 1; }
}

interface Child : Base {
    static int code() { return 2; }
}

struct Derived : Child { byte _; }

int main() {
    return (Plain.make() - 5) + (Override.make() - 6) +
           (Box<int>.make() - 5) + (I.make() - 5) + (Derived.code() - 2);
}
