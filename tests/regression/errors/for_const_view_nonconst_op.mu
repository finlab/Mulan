unit for_const_view_nonconst_op;

class Box {
    int v;
public:
    Box() { v = 1; }
    isize length() const { return 1; }
    ref int operator[](isize i) { return v; }
}

int sum_const(const ref Box b) {
    int total = 0;
    for x in b { total += x; }
    return total;
}

int main() { return 0; }
