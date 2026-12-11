struct Adder {
    byte _;
    int add_one<T>(T v) const {
        return (v as int) + 1;
    }
}

int main() {
    Adder a = {};
    return a.add_one(4) - 5 + a.add_one(9L) - 10;
}
