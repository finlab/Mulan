unit para_captured_method_write;

// S16.1.R06.2: a `para` section cannot call a non-const method on a captured value; the
// receiver would borrow (and mutate) the caller's frame.
struct S {
    int v;
    void poke() { v = 1; }
    int read() const { return v; }
}

int main() {
    S s = {};
    para { { s.poke(); } { if s.read() != 0 { } } }
    return 0;
}
