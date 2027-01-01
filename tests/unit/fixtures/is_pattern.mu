variant V { A int; B; }

sealed interface Shape {
    int area() const;
}

class Circle : Shape {
    int r;

    Circle(int radius) { r = radius; }
    int area() const { return r; }
}

int main() {
    V v = V.A(5);
    if v is A { } else { return 1; }
    if v is B { return 2; }
    if v is A(x) {
        if x != 5 { return 3; }
    } else {
        return 4;
    }

    V w = V.B;
    if w is A(y) { return 5; }
    if w is B { } else { return 6; }

    Shape s = new Circle(7);
    if s is Circle c {
        if c.area() != 7 { return 7; }
    } else {
        return 8;
    }

    Shape missing = null;
    if missing is Circle d { return 9; }
    return 0;
}