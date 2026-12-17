unit derive_le_requires_eq;

struct OnlyLess {
    int v;

    static bool operator<(OnlyLess a, OnlyLess b) { return a.v < b.v; }
}

int main() {
    OnlyLess a = {1};
    OnlyLess b = {2};
    if a <= b { return 1; }
    if a >= b { return 2; }
    return 0;
}
