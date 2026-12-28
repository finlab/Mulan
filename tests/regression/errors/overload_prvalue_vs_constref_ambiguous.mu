unit overload_prvalue_vs_constref_ambiguous;

int f(int x) { return x; }
int f(const ref int x) { return x + 1; }

int main() { return f(1); }
