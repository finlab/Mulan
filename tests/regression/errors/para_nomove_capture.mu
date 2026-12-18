unit para_nomove_capture;

// S16.1.R06.4: capture requires copyable or movable.
nocopy nomove struct S {
    int x;
}

int main() {
    S s = {};
    para { { int y = s.x; } }
    return 0;
}
