public unit;

public struct Trio<T> {
    T a;
    T b;
    T c;
}

public T first<T>(Trio<T> t) { return t.c; }
