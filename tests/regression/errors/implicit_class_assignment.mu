unit implicit_class_assignment;

struct S { int v; }

class C {
public:
    int v;
    C() { v = 0; }
    implicit C(S s) { v = s.v; }
}

int main() {
    S s = {1};
    C c = new C();
    c = s;
    return 0;
}
