unit overload_literal;

int f(int x) { return 1; }
int f(long x) { return 2; }
int g(short x) { return 1; }
int g(int x) { return 2; }
int h(int x) { return 1; }
int h(uint x) { return 2; }

int main() {
    if f(3) != 1 { return 1; }
    if g(3) != 2 { return 2; }
    if h(3) != 1 { return 3; }
    return 0;
}
