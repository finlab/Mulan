unit union_read_method;
struct P { bool b; int get() const { return 1; } }
union U { P p; int i; }
int main() { U u = {}; return u.p.get(); }
