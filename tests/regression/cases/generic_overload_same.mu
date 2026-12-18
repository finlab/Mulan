unit generic_overload_same;

// Same-name generic functions in one unit overload by parameter shape and mode; the call
// chooses the single candidate the arguments can instantiate (S06.3.R01).

struct Pair<T> {
    T a;
    T b;
}

struct Trio<T> {
    T a;
    T b;
    T c;
}

T first<T>(Pair<T> p) { return p.a; }
T first<T>(Trio<T> t) { return t.c; }

T pick<T>(ref T x) { return x + 1; }
T pick<T>(const ref T x) { return x + 2; }

int main() {
    Pair<int> pair = { 1, 2 };
    Trio<bool> trio = { true, false, true };
    if (first(pair) != 1) { return 1; }
    if (first(trio) != true) { return 2; }
    int value = 5;
    if (pick(value) != 6) { return 3; }
    const int cvalue = 5;
    if (pick(cvalue) != 7) { return 4; }
    return 0;
}
