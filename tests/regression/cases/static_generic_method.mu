unit static_generic_method;

struct Box {
    byte _;
    static T make<T>(T value) { return value; }
    static T zero<T>() where T: has_default(T) { return T(); }
}

struct Pair<T> {
    T first;
    Pair(T a) { first = a; }
    static Pair<T> of(T value) { return Pair<T>(value); }
    static Pair<U> map<U>(T value, (T) => U f) { return Pair<U>(f(value)); }
}

int main() {
    int x = Box.make(3);
    long y = Box.make<long>(4);
    int z = Box.zero<int>();
    Pair<int> p = Pair<int>.of(5);
    Pair<long> q = Pair<int>.map(6, lambda (int v) => v as long);
    return (x - 3) + ((y as int) - 4) + z + (p.first - 5) + ((q.first as int) - 6);
}
