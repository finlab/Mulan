unit array_copy_nocopy;

nocopy struct R { int v; }

int main() {
    R[2] a = [];
    R[2] b = a;
    return b[0].v;
}
