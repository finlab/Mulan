// Two variants storing each other by value have no finite layout.
unit sum_cycle;

variant A {
    Wrap B;
    None;
}
variant B {
    Wrap A;
    None;
}

int main() { return 0; }
