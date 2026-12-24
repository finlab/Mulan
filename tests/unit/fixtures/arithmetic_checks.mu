int main() {
    int stage = 0;
    int zero = 0;
    try {
        int x = 10 / zero;
        stage = x;
    } catch (ArithmeticException e) {
        stage = 1;
    }
    if stage != 1 { return 1; }

    int big = 2147483647;
    int one = 1;
    try {
        int y = big + one;
        stage = y;
    } catch (ArithmeticException e) {
        stage = 2;
    }
    if stage != 2 { return 2; }

    int eight = 8;
    try {
        int z = big * 2;
        stage = z;
    } catch (ArithmeticException e) {
        stage = 3;
    }
    if stage != 3 { return 3; }

    int negative = -1;
    try {
        int s = one << negative;
        stage = s;
    } catch (ArithmeticException e) {
        stage = 4;
    }
    if stage != 4 { return 4; }

    int width = 32;
    try {
        int s2 = one << width;
        stage = s2;
    } catch (ArithmeticException e) {
        stage = 5;
    }
    if stage != 5 { return 5; }

    int minv = (0 - 2147483647) - 1;
    int neg_one = -1;
    try {
        int q = minv / neg_one;
        stage = q;
    } catch (ArithmeticException e) {
        stage = 6;
    }
    if stage != 6 { return 7; }
    try {
        int n = -minv;
        stage = n;
    } catch (ArithmeticException e) {
        stage = 7;
    }
    if stage != 7 { return 8; }

    uint wrapped = 4294967295u + 1u;
    if wrapped != 0u { return 6; }
    return 0;
}
