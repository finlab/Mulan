unit new_array_negative_length;

int main() {
    isize negative = -1L as isize;
    int caught = 0;
    try {
        int[] values = new int[negative];
        if (values.length() == (-1L as isize)) { return 1; }
    } catch (ArithmeticException e) {
        caught = caught + 1;
    }
    if (caught != 1) { return 2; }
    return 0;
}
