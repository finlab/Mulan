unit interface_overload_conversion;

interface I { int f(); }
class C : I {
public:
    int v;
    C(int x) { v = x; }
    public int f() { return v; }
}

void take(I x) { }
void take(bool flag) { }

void take_one(I x) { }

struct A<T> {
    public T value;
    A(T x) { value = x; }
    A(int x) { }
}

int main() {
    take(new C(1));
    take_one(new C(2));
    I i = new C(9);
    Box<I> a = Box<I>(move i);
    Box<I> b = Box<I>(new C(8));
    A<I> c = A<I>(new C(7));
    if c.value.f() != 7 { return 1; }
    return 0;
}
