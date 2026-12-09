unit copy_dtor_field_aggregate;

// S07.4.R01.1: a no-hook struct whose field tree owns a user destructor is an exclusive
// resource; a byte copy would double-own it, so derived copy is rejected (declare a copy
// hook or keep the value in place / move it).
nomove struct Res {
    int v;
    Res(int x) { v = x; }
    Res(const ref Res o) { v = o.v; }
    void operator=(const ref Res o) { v = o.v; }
    ~Res() {}
}

struct Holder {
    Res r;
}

int main() {
    Holder a = {};
    Holder b = a;
    return 0;
}
