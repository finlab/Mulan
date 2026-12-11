// `for ref` needs a mutable element; a `const ref` operator[] is a readonly view.
unit ref_loop_const;

struct Vec {
    isize n;
    int* data;

    isize length() { return n; }
    const ref int operator[](isize i) {
        // SAFETY: the index is in bounds; the readonly element is the tested rule.
        unsafe { return data[i]; }
    }
}

int main() {
    int[2] a = {1, 2};
    Vec v = {2, &a[0]};
    for ref x in v {
        x = 0;
    }
    return 0;
}
