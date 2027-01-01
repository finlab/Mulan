unit struct_to_interface_value;

interface I { int get() const; }

struct S : I {
    public int v;
    int get() const { return v; }
}

int main() {
    S s = S(v = 3);
    I value = s;
    return value.get();
}
