unit para_move_double_capture;

// S16.1.R06.4: a move-only local can move into one task only.
nocopy struct S {
    int x;
    S(int v) { x = v; }
    S(move S o) { x = o.x; }
    void operator=(move S o) { x = o.x; }
    ~S() { }
}

int main() {
    S s = S(1);
    para {
        { int a = s.x; }
        { int b = s.x; }
    }
    return 0;
}
