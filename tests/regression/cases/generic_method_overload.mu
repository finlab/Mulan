unit generic_method_overload;

// Same-name generic methods overload by parameter shape and mode; instance, static, and
// unqualified `this` calls use the same silent candidate filter as generic functions
// (S06.3.R01).

struct Pair<T> {
    T a;
    T b;
}

struct Trio<T> {
    T a;
    T b;
    T c;
}

struct Holder {
    int v;

    Holder(int x) { v = x; }

    U take<U>(Pair<U> p) { return p.a; }
    U take<U>(Trio<U> t) { return t.c; }

    static U make<U>(Pair<U> p) { return p.a; }
    static U make<U>(Trio<U> t) { return t.c; }

    U pick<U>(ref U x) { return x + 1; }
    U pick<U>(const ref U x) { return x + 2; }

    int via_pair(Pair<int> p) { return take(p); }
    bool via_trio(Trio<bool> t) { return take(t); }
}

int main() {
    Holder h = Holder(0);
    Pair<int> pair = { 1, 2 };
    Trio<bool> trio = { true, false, true };
    if (h.take(pair) != 1) { return 1; }
    if (h.take(trio) != true) { return 2; }
    if (Holder.make(pair) != 1) { return 3; }
    if (Holder.make(trio) != true) { return 4; }
    int value = 5;
    if (h.pick(value) != 6) { return 5; }
    const int cvalue = 5;
    if (h.pick(cvalue) != 7) { return 6; }
    if (h.via_pair(pair) != 1) { return 7; }
    if (h.via_trio(trio) != true) { return 8; }
    return 0;
}
