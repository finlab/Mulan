// union_hook_ref.mu — a union with a hook-bearing member stays usable by reference
unit union_hook_ref;

nocopy nomove struct H {
    int* p;
    H() { p = null; }
    ~H() { }
}

union U {
    H h;
    int i;
}

int read(ref U u) { return u.i; }

int main() {
    U u = {};
    u.i = 7;
    if read(u) != 7 {
        return 1;
    }
    return 0;
}
