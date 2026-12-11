unit generic_ctor_missing;
struct Pair<T> { T x; int y; }
int main() { Pair<int> p = Pair<int>(x = 1); return p.y; }
