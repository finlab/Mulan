unit for_ref_const_only_op;

class Box {
    int v;
public:
    Box() { v = 1; }
    isize length() const { return 1; }
    const ref int operator[](isize i) const { return v; }
}

int main() {
    Box b = new Box();
    for ref x in b { }
    return 0;
}
