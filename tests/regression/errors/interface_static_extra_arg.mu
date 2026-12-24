unit interface_static_extra_arg;

interface I {
    static int f(int x) { return x; }
}

int main() {
    return I.f(1, 2);
}
