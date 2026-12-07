unit move_param_iface;

class R { int v; R(int x) { v = x; } }

interface I {
    R take(move R a);
}

class C : I {
    R take(move R a) { return move a; }
}

int main() {
    C c = new C();
    I i = c;
    return 0;
}
