// forin_temp — a temporary container is evaluated once and iterated.
unit forin_temp;

struct Vec {
    int[4] data;
    isize n;

    isize length() { return n; }
    int operator[](isize i) { return data[i]; }
}

Vec make() {
    Vec v = {};
    v.data[0] = 1;
    v.data[1] = 2;
    v.data[2] = 3;
    v.n = 3;
    return v;
}

int main() {
    int total = 0;
    for x in make() {
        total += x;
    }
    return total - 6;
}
