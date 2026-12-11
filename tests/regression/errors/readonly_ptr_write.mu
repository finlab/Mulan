// Writing through a `const` pointer is a const assignment.
unit readonly_ptr_write;

int main() {
    int x = 1;
    const int* rp = &x;
    // SAFETY: the pointer indexes an in-bounds local; the write is the tested rule.
    unsafe { rp[0] = 2; }
    return 0;
}
