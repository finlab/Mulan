int main() {
    int stage = 0;
    double d = 3.9;
    int a = d as int;
    if a != 3 { return 1; }

    double zero = 0.0;
    double nan_value = zero / zero;
    try {
        int b = nan_value as int;
        stage = b;
    } catch (ArithmeticException e) {
        stage = 1;
    }
    if stage != 1 { return 2; }

    double huge = 1.0e300;
    try {
        int c = huge as int;
        stage = c;
    } catch (ArithmeticException e) {
        stage = 2;
    }
    if stage != 2 { return 3; }

    double too_low = -2147483649.0;
    try {
        int low = too_low as int;
        stage = low;
    } catch (ArithmeticException e) {
        stage = 3;
    }
    if stage != 3 { return 4; }

    uint three = 3.0 as uint;
    if three != 3u { return 5; }

    double negative = -1.0;
    try {
        uint bad = negative as uint;
        stage = bad as int;
    } catch (ArithmeticException e) {
        stage = 4;
    }
    if stage != 4 { return 6; }

    double max_value = 2147483647.0;
    if (max_value as int) != 2147483647 { return 7; }

    float large_float = 1.0e30f;
    try {
        int big = large_float as int;
        stage = big;
    } catch (ArithmeticException e) {
        stage = 5;
    }
    if stage != 5 { return 8; }
    return 0;
}
