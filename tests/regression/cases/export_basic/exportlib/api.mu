public unit;

public export int twice(int x) noexcept { return x * 2; }

public class Shape {
public:
    int side;
    Shape(int n) { side = n; }
    int area() { return side * side; }
}
