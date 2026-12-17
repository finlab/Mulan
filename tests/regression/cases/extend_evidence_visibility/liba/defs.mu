public unit;

public interface IShow {
    int show() const;
}

public struct S {
    public int v;
    public int show() const { return v; }
}

public class C {
    public int v;
    public C(int x) { v = x; }
    public int show() const { return v; }
}
