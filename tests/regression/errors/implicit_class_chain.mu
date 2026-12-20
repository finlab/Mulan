unit implicit_class_chain;

struct S { int v; }

class T {
public:
    int v;
    T() { v = 0; }
    implicit T(S s) { v = s.v; }
}

class U {
public:
    int v;
    U() { v = 0; }
    implicit U(T t) { v = t.v; }
}

int main() {
    S s = {1};
    U u = s;
    return 0;
}
