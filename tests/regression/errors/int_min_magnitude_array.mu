// A `2^63` magnitude is not a valid array length.
unit int_min_magnitude_array;

int main() {
    long[9223372036854775808] g;
    return 0;
}
