// An `int` length expression wraps: `MAX + 1` is negative and cannot be an array length.
unit array_len_int_overflow;

const int MAX = 2147483647;

int main() {
    int[MAX + 1] values;
    return 0;
}
