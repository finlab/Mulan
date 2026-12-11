unit generic_ctor_mixed;
struct Pair<T> { T x; int y; }
int main() { Pair<int> p = Pair<int>(x = 1, 2); return p.y; }
