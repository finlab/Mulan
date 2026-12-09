unit overload_default_ambiguous;

// Two candidates are equally viable once the trailing default fills in; the call is
// ambiguous instead of preferring the shorter parameter list (S06.3.R01.5).

int pick(int a) { return a; }
int pick(int a, int b = 0) { return a + b; }

int main() {
    return pick(4);
}
