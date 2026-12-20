public unit;

public interface IShow {
    int show() const;
}

public struct S : IShow {
    public int v;
    public int show() const { return v; }
}
