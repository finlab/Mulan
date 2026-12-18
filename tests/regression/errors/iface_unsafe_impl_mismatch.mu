unit iface_unsafe_impl_mismatch;

interface I {
    /// # Safety: caller must keep the object live.
    unsafe int f();
}

struct S : I {
    int f() { return 1; }
}

int main() {
    return 0;
}
