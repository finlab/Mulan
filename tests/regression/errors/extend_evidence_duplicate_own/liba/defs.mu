public unit;

public interface IShow {
    int show() const;
}

public struct S2 : IShow {
    public int v;
    public int show() const { return v; }
}

public extend S2 with IShow;
