// The constraint names a type this unit declares. A caller that does not import `IOrder` must
// still be able to instantiate the template: the bound is resolved in this unit.
public unit;

public interface IOrder {
    static bool operator<(Self a, Self b);
}

public struct Val : IOrder {
    int n;

    Val(int v) { n = v; }

    static bool operator<(const ref Val a, const ref Val b) {
        return a.n < b.n;
    }
}


public T smallest<T>(T[] s) where T: IOrder {
    T best = s[0];
    for i in 1..s.length() {
        if s[i] < best { best = s[i]; }
    }
    return best;
}