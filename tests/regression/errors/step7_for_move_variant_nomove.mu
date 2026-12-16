unit step7_for_move_variant_nomove;

nocopy nomove struct N { int v; }
variant V { None; Some N; }

int main() {
    V[1] arr = [];
    for move x in arr { }
    return 0;
}
