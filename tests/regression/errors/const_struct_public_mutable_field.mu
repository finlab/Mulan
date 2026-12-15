unit const_struct_public_mutable_field;

const struct P {
    int x;

    P(int v) { x = v; }
}

int main() {
    P p = P(1);
    return p.x - 1;
}
