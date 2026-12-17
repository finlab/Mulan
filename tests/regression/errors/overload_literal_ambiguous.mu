unit overload_literal_ambiguous;
int f(long x) { return 1; }
int f(uint x) { return 2; }
int main() { return f(3); }
