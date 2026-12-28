struct S {
    int v;
}

int v_of(S s) {
    return s.v;
}

int pick(S a, int c) {
    return if c > 0 { v_of(move a) } else { a.v };
}

int main() {
    S s = S(1);
    if pick(s, 1) != 1 { return 1; }
    if pick(S(2), 0) != 2 { return 2; }
    return 0;
}
