unit overload_generic_mix;

// A name may carry both non-generic overloads and a generic function. A non-generic
// candidate wins whenever it can bind the arguments; otherwise the generic candidate is
// inferred (S06.3.R01).

int pick(int x) { return 100 + x; }
int pick(bool flag) { return 200; }
T pick<T>(T v) { return v; }

int only(int x) { return x; }
T only<T>(T v) { return v; }

struct Holder {
    int v;

    Holder(int x) { v = x; }
    int take(int x) { return v + x; }
    T take<T>(T x) { return x; }
    static int make(int x) { return x + 1; }
    static T make<T>(T x) { return x; }

    int self_value(int x) { return take(x); }
    int* self_generic(int* p) { return take(p); }
}

int main() {
    // Non-generic exact match wins even though `pick<T>(T)` also matches.
    if (pick(1) != 101) { return 1; }
    if (pick(true) != 200) { return 2; }
    // No non-generic candidate accepts a pointer; the generic one does.
    int x = 5;
    int* p = pick(&x);
    if (p != &x) { return 3; }
    // The same fallback applies when the name has a single non-generic candidate.
    int* q = only(&x);
    if (q != &x) { return 4; }
    // Instance and static methods fall back the same way.
    Holder h = Holder(7);
    if (h.take(1) != 8) { return 5; }
    int* m = h.take(&x);
    if (m != &x) { return 6; }
    if (Holder.make(1) != 2) { return 7; }
    int* s = Holder.make(&x);
    if (s != &x) { return 8; }
    // Unqualified `this` calls use the same fallback.
    if (h.self_value(1) != 8) { return 9; }
    int* t = h.self_generic(&x);
    if (t != &x) { return 10; }
    return 0;
}
