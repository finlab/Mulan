unit new_array_alloc_overflow;

int main() {
    isize huge = 0x7FFFFFFFFFFFFFFF as isize;
    int caught = 0;
    try {
        int[] values = new int[huge];
    } catch (ArithmeticException e) {
        caught = caught + 1;
    }
    if (caught != 1) { return 1; }
    return 0;
}
