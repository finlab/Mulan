unit para_const_move_capture;

// S16.1.R06.4: a move-only capture needs a movable (non-const) source.
nocopy struct S {
    int x;
    S(int v) { x = v; }
    S(move S o) { x = o.x; }
    void operator=(move S o) { x = o.x; }
    ~S() { }
}

int main() {
    const S s = S(1);
    para { { int y = s.x; } }
    return 0;
}
