unit generic_ctor_unknown;
struct Pair<T> { T x; int y; }
int main() { Pair<int> p = Pair<int>(z = 1); return p.y; }
