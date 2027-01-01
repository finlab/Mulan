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

int main() {
    Shape s = new Circle(1);
    match s {
        Circle c: { return c.area(); }
        null: { return -1; }
    }
    return 0;
}