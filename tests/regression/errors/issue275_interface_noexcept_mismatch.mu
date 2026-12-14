unit issue275_interface_noexcept_mismatch;

// The implementation must match the interface's noexcept contract.
interface I {
    int f() noexcept;
}

class C : I {
public:
    int v;
    int f() { return v; }
}

int main() {
    return 0;
}
