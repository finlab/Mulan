unit issue261_addr_of_live;

// Taking the address of an element or field that was not moved stays legal.
struct S { int v; }

int main() {
    int[2] a = {1, 2};
    int* p = &a[0];
    S s = {3};
    int* q = &s.v;
    // SAFETY: the test owns both objects and every index is in bounds.
    unsafe {
        if p[0] != 1 { return 1; }
        if q[0] != 3 { return 2; }
    }
    return 0;
}
