unit variant_nocopy_payload;

nocopy struct Owned {
    int v;
    Owned(int x) { v = x; }
    Owned(move Owned other) { v = other.v; other.v = -1; }
    ~Owned() { }
    void operator=(move Owned other) { v = other.v; other.v = -1; }
}

int main() {
    Owned owned = Owned(3);
    Option<Owned> value = Some(owned);
    if value.is_some() { return 0; }
    return 1;
}
