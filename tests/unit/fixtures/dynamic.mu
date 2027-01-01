interface Shape {
    int area() const;
    void scale(int f);
}

class Rect : Shape {
    int w, h;

    Rect(int a, int b) { w = a; h = b; }
    int area() const { return w * h; }
    void scale(int f) { w = w * f; h = h * f; }
}

class Square : Shape {
    int s;

    Square(int a) { s = a; }
    int area() const { return s * s; }
    void scale(int f) { s = s * f; }
}

int apply(Shape shape) {
    shape.scale(2);
    return shape.area();
}

int main() {
    Rect r = new Rect(2, 3);
    Square q = new Square(2);
    return apply(r) - 24 + apply(q) - 16;
}
