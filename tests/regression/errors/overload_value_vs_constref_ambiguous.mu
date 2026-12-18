int f(int x) { return x; }
int f(const ref int x) { return x + 1; }
int main() { const int v = 1; return f(v) - 1; }
