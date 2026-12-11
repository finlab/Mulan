unit member_unsafe_body;

struct Reader {
    byte _;
    /// # Safety: p must point at a live int.
    unsafe int read(int* p) const { return *p; }
}

int main() { return 0; }
