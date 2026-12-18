unit para_for_outer_move_capture;

// S16.1.R06.4: a `para for` outer capture would need one owned value per element, so a
// move-only outer local cannot be captured by value.
nocopy struct S {
    int x;
    S(int v) { x = v; }
    S(move S o) { x = o.x; }
    void operator=(move S o) { x = o.x; }
    ~S() { }
}

int main() {
    S s = S(1);
    para for i in 0..2 { int y = s.x + i; }
    return 0;
}
