unit interface_overload_const_only;

// `const` does not participate in the overload signature: 0.1 has no const-only overload
// (S09.4.R04), so these two declarations are duplicates.

interface Probe {
    int probe() const;
    int probe();
}

int main() {
    return 0;
}
