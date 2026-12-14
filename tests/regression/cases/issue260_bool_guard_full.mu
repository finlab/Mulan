unit issue260_bool_guard_full;

// `true if cond` does not cover true; the later unguarded `true` arm does.
int f(bool b, bool cond) {
    return match b {
        true if cond: 1;
        false: 0;
        true: 2;
    };
}

int main() {
    if f(true, true) != 1 { return 1; }
    if f(true, false) != 2 { return 2; }
    if f(false, true) != 0 { return 3; }
    return 0;
}
