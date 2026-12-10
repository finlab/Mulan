unit union_hook_by_value;

struct Res {
    int v;
    Res() { v = 0; }
    Res(const ref Res o) { v = o.v; }
    Res(move Res o) { v = o.v; }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; }
    ~Res() {}
}

union U {
    Res r;
    int i;
}

int take(U u) { return 0; }

int main() {
    U a = {};
    U b = a;
    b = a;
    return take(a);
}
