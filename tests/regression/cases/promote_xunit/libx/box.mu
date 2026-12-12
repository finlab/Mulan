public unit;

public struct Inner {
    int v;
    int get() const { return v; }
    void set(int x) { v = x; }
}

public struct W {
    Inner inner;
    promote inner;
}

public struct Box<T> {
    T value;
    promote value;
}