unit issue267_array_move;

struct S { int v; }

int main() {
    S[2] a = {S(1), S(2)};
    S[2] b = move a;
    if b[0].v != 1 { return 1; }
    if b[1].v != 2 { return 2; }
    return 0;
}
