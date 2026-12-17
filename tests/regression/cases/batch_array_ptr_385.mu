unit batch_array_ptr_385;
int main() {
    int[] d = new int[2];
    int* q = d.ptr();
    if q == null { return 1; }
    int[] empty = [];
    int* ep = empty.ptr();
    return 0;
}
