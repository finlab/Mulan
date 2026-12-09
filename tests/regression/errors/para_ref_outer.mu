unit para_ref_outer;

// S16.1.R06.2: passing an enclosing local by mutable `ref` would let the callee borrow the
// caller's frame from a `para` section.
void bump(ref int x) { x = x + 1; }

int main() {
    int n = 0;
    para { { bump(n); } }
    return n;
}
