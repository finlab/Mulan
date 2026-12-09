public unit;

public struct Pair<T> {
    T a;
    T b;
}

public T first<T>(Pair<T> p) { return p.a; }
