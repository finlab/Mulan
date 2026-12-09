unit interface_overload_ambiguous;

// A mutable lvalue matches both the by-value and the `const ref` interface signature; the
// dynamic call is ambiguous instead of silently preferring one (S06.3.R01).

interface Probe {
    int probe(int x);
    int probe(const ref int x);
}

class Item : Probe {
    Item() { }
    int probe(int x) { return x; }
    int probe(const ref int x) { return x; }
}

int main() {
    Item item = new Item();
    dynamic Probe p = item;
    int value = 4;
    return p.probe(value);
}
