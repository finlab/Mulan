unit derived_copy_array_member;

struct Res {
    int v;
    Res() { v = 0; }
    Res(const ref Res o) { v = o.v; }
    Res(move Res o) { v = o.v; }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; }
    ~Res() {}
}

struct Holder { Res[2] rs; }

int main() {
    Holder a = {};
    Holder b = a;
    return 0;
}
