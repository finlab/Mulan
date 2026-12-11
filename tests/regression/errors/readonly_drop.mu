// A `const int*` cannot be passed to an `int*` parameter: the pointee is readonly.
unit readonly_drop;

int f(int* p) {
    // SAFETY: the const-pointer rule is checked at the call site, before this read runs.
    unsafe { return *p; }
}

int main() {
    int x = 1;
    const int* rp = &x;
    return f(rp);
}
