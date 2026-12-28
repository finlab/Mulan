struct Vec {
    int x;
    int y;

    static Vec operator+(const ref Vec left, const ref Vec right) {
        return Vec(left.x + right.x, left.y + right.y);
    }

    static Vec operator*(const ref Vec left, const ref Vec right) {
        return Vec(left.x * right.x, left.y * right.y);
    }

    static Vec operator*(const ref Vec left, isize k) {
        return Vec(left.x * (k as int), left.y * (k as int));
    }

    static bool operator==(const ref Vec left, const ref Vec right) {
        return left.x == right.x and left.y == right.y;
    }

    Vec operator-() const {
        return Vec(-x, -y);
    }

    void operator+=(const ref Vec other) {
        x = x + other.x;
        y = y + other.y;
    }
}

struct Ord {
    int v;

    static bool operator==(const ref Ord left, const ref Ord right) {
        return left.v == right.v;
    }

    static bool operator<(const ref Ord left, const ref Ord right) {
        return left.v < right.v;
    }
}

struct Sum {
    int v;

    static Sum operator+(const ref Sum left, const ref Sum right) {
        return Sum(left.v + right.v);
    }
}

struct Buf {
    int a;
    int b;

    int operator[](isize i) const {
        return if i == 0 { a } else { b };
    }
}

int main() {
    Vec a = Vec(1, 2);
    Vec b = Vec(3, 4);
    Vec c = a + b;
    if c != Vec(4, 6) { return 1; }
    if not (c == Vec(4, 6)) { return 2; }
    if not (c * 2 == Vec(8, 12)) { return 3; }
    if not (a * b == Vec(3, 8)) { return 4; }
    a += b;
    if a != c { return 5; }
    if -a != Vec(-4, -6) { return 6; }

    Ord lo = Ord(1);
    Ord hi = Ord(2);
    if not (lo < hi) { return 7; }
    if not (hi > lo) { return 8; }
    if not (lo <= lo) { return 9; }
    if lo >= hi { return 10; }
    if lo == hi { return 11; }
    if not (lo != hi) { return 12; }

    Sum p = Sum(1);
    Sum q = Sum(2);
    p += q;
    if p.v != 3 { return 13; }

    Buf buf = Buf(7, 9);
    if buf[0] != 7 { return 14; }
    if buf[1] != 9 { return 15; }
    return 0;
}