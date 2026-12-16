public unit;

// An exported function and the unit's internal functions call each other freely: the C ABI
// belongs to the symbol, not to the caller.
public struct Pair {
    public long a;
    public long b;
}

long helper(Pair p) { return p.a * 10 + p.b; }

public export long take(Pair p) noexcept { return helper(p) + 1; }

public export Pair make(long a, long b) noexcept {
    Pair r = {a, b};
    return r;
}

public long via_export(Pair p) { return take(p) * 2; }

public Pair via_make(long a, long b) {
    Pair r = make(a, b);
    r.b = r.b + 1;
    return r;
}
