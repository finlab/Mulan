use dep;

class Square : Shape {
    int s;

    Square(int x) { s = x; }
    int area() const { return s * s; }
}

int apply(Shape x) {
    return x.area();
}

int main() {
    Square q = new Square(3);
    return apply(q) - 9;
}

