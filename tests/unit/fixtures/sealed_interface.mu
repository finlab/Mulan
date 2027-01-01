sealed interface Shape {
    int area() const;
}

class Circle : Shape {
    int r;

    Circle(int radius) { r = radius; }
    int area() const { return r * r; }
}

class Square : Shape {
    int side;

    Square(int s) { side = s; }
    int area() const { return side * side; }
}

int describe(Shape s) {
    match s {
        Circle c: { return c.area(); }
        Square q: { return q.area(); }
        null: { return -1; }
    }
    return -2;
}

int main() {
    Shape circle = new Circle(3);
    Shape square = new Square(4);
    if describe(circle) != 9 { return 1; }
    if describe(square) != 16 { return 2; }
    Shape missing = null;
    if describe(missing) != -1 { return 3; }
    return 0;
}