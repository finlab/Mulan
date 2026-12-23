unit shift_overflow_message;

// A valid shift count whose signed result overflows is reported as a shift overflow, not
// as an invalid shift count.
int main() {
    int x = 1073741824;
    return x << 1;
}
