unit const_strip;

int main() {
    int x = 1;
    const int* p = &x;
    int[] a = new int[3];
    a[0] = 1;
    a[1] = 2;
    a[2] = 3;
    const int[] v = a;
    // SAFETY: the underlying pointer and array are mutable; the test only reads through the stripped views.
    unsafe {
        int* q = p as int*;
        if *q != 1 { return 1; }
        void* vp = p as void*;
        int* r = vp as int*;
        if *r != 1 { return 2; }
        int[] w = v as int[];
        if w.length() != 3 { return 3; }
        if w[1] != 2 { return 4; }
    }
    return 0;
}
