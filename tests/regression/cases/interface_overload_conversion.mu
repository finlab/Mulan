unit interface_overload_conversion;

interface I { int f(); }
class C : I {
public:
    int v;
    C(int x) { v = x; }
    public int f() { return v; }
}

void take(dynamic I x) { }
void take(bool flag) { }

void take_one(dynamic I x) { }

struct A<T> {
    public T value;
    A(T x) { value = x; }
    A(int x) { }
}

int main() {
    take(new C(1));
    take_one(new C(2));
    dynamic I i = new C(9);
    Box<dynamic I> a = Box<dynamic I>(move i);
    Box<dynamic I> b = Box<dynamic I>(new C(8));
    A<dynamic I> c = A<dynamic I>(new C(7));
    if c.value.f() != 7 { return 1; }
    return 0;
}
