unit interface_overload_return_only;

// Return types do not participate in the overload signature: two declarations that differ
// only in the return type are duplicates (S06.3.R01).

interface Probe {
    int probe(int x);
    bool probe(int x);
}

int main() {
    return 0;
}
