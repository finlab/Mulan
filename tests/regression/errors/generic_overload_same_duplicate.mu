unit generic_overload_same_duplicate;

// Type-parameter names do not distinguish generic signatures: `f<T>(T)` and `f<U>(U)` are
// the same declaration twice (S06.3.R01).

T id<T>(T x) { return x; }
U id<U>(U x) { return x; }

int main() {
    return id(1);
}
