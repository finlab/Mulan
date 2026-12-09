unit derived_variant_hook_assign;

// Assigning into a variant whose payloads declare lifecycle hooks needs the old active
// payload destroyed before the new one is constructed; that derived assignment is not
// implemented yet (07 S07.4.R07).

struct Res {
    int v;
    Res() { v = 0; }
    Res(int x) { v = x; }
    Res(const ref Res o) { v = o.v; }
    Res(move Res o) { v = o.v; }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; }
    ~Res() {}
}

variant Slot { Full Res; Empty; }

int main() {
    Slot a = Full(Res(1));
    Slot b = Full(Res(2));
    b = a;
    return 0;
}
