// A `const T[N]` array has read-only elements (S11.1.R02): writing a scalar element is an error.
unit const_arr_scalar_write;

int main() {
    const int[3] ia = [1, 2, 3];
    ia[0] = 9;
    return 0;
}
