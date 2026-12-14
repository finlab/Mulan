unit issue262_addr_of_ref_return;

struct Holder {
    int v;
    ref int pick() { return v; }
}

int main() {
    Holder h = {7};
    int* p = &h.pick();
    // SAFETY: `pick` returns a reference into the live `h`.
    unsafe {
        if p[0] != 7 { return 1; }
    }
    return 0;
}
