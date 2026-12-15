int main() {
    int[4] a = [10, 20, 30, 40];
    int* p = &a[1];
    // SAFETY: p points into a; +1 and -1 stay in bounds
    unsafe {
        int* q = p + 1;
        int* r = q - 1;
        return *r - 20 + *q - 30;
    }
}
