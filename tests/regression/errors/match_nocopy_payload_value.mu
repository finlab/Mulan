unit match_nocopy_payload_value;

nocopy struct O {
    int v;
    O(int x) { v = x; }
    O(move O other) { v = other.v; other.v = -1; }
    ~O() { }
    void operator=(move O other) { v = other.v; other.v = -1; }
}

int main() {
    Option<O> o = Some(O(3));
    int got = 0;
    match o {
        Some(v): { got = v.v; }
        None: { }
    }
    return got;
}
