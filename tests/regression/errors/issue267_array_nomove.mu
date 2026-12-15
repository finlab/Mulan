unit issue267_array_nomove;

nocopy nomove struct S { int v; }

int main() {
    S[2] a = [];
    S[2] b = move a;
    return b[0].v;
}
