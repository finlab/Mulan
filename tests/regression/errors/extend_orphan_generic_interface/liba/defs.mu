public unit;

public interface GI<T> {
    T get() const;
}

public struct S {
    public int v;
    public int get() const { return v; }
}
