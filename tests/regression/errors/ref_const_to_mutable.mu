// A `const ref` result cannot bind a mutable `ref` parameter.
unit ref_const_to_mutable;

struct Vec {
    usize n;
    int* data;
}

const ref int peek(const ref Vec v, isize i) {
    // SAFETY: the index is in bounds; the const-ref binding is the tested rule.
    unsafe { return v.data[i]; }
}

void bump(ref int x) { x += 1; }

int main() {
    int[2] a = {1, 2};
    Vec v = {2, &a[0]};
    bump(peek(v, 0));
    return 0;
}
