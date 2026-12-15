unit local_ref_move;

struct S {
    int x;
}

int main() {
    S s = {1};
    ref int r = s.x;
    S t = move s;
    return r + t.x;
}
