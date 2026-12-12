// int + uint has no common type: both directions are unsafe (R2).
unit int_uint_arith;

int main() {
    int a = 1;
    uint b = 2u;
    int c = a + b;
    return c;
}
