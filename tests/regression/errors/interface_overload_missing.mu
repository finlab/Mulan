unit interface_overload_missing;

// Conformance is per signature: implementing only one overload leaves the other unmet.

interface Probe {
    int probe(int x);
    int probe(bool flag);
}

class Item : Probe {
    Item() { }
    int probe(int x) { return x; }
}

int main() {
    Item item = new Item();
    return 0;
}
