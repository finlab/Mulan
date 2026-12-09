unit derived_copy_variant_payload;

struct Res {
    int v;
    Res() { v = 0; }
    Res(const ref Res o) { v = o.v; }
    Res(move Res o) { v = o.v; }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; }
    ~Res() {}
}

variant Slot { Full Res; Empty; }

int main() {
    Slot a = Empty();
    Slot b = a;
    return 0;
}
