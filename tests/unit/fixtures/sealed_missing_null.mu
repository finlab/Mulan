sealed interface Shape {
    int area() const;
}

class Circle : Shape {
    int r;
    Circle(int radius) { r = radius; }
    int area() const { return r * r; }
}

int main() {
    Shape s = new Circle(1);
    match s {
        Circle c: { return c.area(); }
    }
    return 0;
}