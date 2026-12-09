unit para_addr_outer;

// S16.1.R06.2: taking the address of an enclosing local from a `para` section borrows the
// caller's frame.
int main() {
    int x = 0;
    para { { int* p = &x; } }
    return 0;
}
