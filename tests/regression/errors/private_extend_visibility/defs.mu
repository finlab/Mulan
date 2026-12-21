public unit;

public interface I { int value() const; }
public struct S : I { public int v; public int value() const { return v; } }
