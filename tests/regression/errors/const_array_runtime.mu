// A runtime value is not a compile-time constant: the array length must fold (02 S02.5.R07).
unit const_array_runtime;

int main() {
    int k = 4;
    int[k] a = [];
    return 0;
}
