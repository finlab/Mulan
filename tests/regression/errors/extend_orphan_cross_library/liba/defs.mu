public unit;

public interface IShow {
    int show() const;
}

public struct S {
    public int v;
    public int show() const { return v; }
}
