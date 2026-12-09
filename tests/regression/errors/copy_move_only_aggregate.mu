unit copy_move_only_aggregate;

// S07.4.R01.1: copyability derives from the fields. A struct holding a nocopy field is
// move-only, so copying it is an error.
nocopy struct Res {
    int v;
    Res(int x) { v = x; }
}

struct Holder {
    Res r;
}

int main() {
    Holder a = {};
    Holder b = a;
    return b.r.v;
}
