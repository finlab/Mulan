struct Point {
    int x, y;
}

class Counter {
    int value;

    Counter(int v) { this.value = v; }

    int get() const { return this.value; }
}

variant Shape {
    Circle int;
    Rect int, int;
}

extend Point {
    int sum() const {
        return this.x + this.y;
    }

    void shift(int dx) {
        this.x += dx;
    }
}

extend Counter {
    int doubled() const {
        return this.get() * 2;
    }

    void bump() {
        this.value += 1;
    }
}

extend Shape {
    int area() const {
        match this {
            Circle(r): { return r * r; }
            Rect(w, h): { return w * h; }
        }
        return -1;
    }
}

int main() {
    Point p = {1, 2};
    p.shift(3);
    if (p.sum() != 6) { return 1; }

    Counter c = new Counter(20);
    c.bump();
    if (c.doubled() != 42) { return 2; }

    Shape circle = Shape.Circle(3);
    Shape rect = Shape.Rect(2, 5);
    if (circle.area() != 9) { return 3; }
    if (rect.area() != 10) { return 4; }

    Option<int> some = Some(5);
    Option<int> none = None;
    if (not some.is_some()) { return 5; }
    if (none.is_some()) { return 6; }
    if (some.unwrap_or(0) != 5) { return 7; }
    if (none.unwrap_or(7) != 7) { return 8; }
    if (some.unwrap() != 5) { return 9; }

    Result<int, int> ok = Ok(3);
    Result<int, int> err = Err(4);
    if (not ok.is_ok()) { return 10; }
    if (err.is_ok()) { return 11; }
    if (ok.unwrap_or(0) != 3) { return 12; }
    if (err.unwrap_or(1) != 1) { return 13; }

    int caught = 0;
    try {
        int value = none.unwrap();
        caught = value;
    } catch (InvalidOperationException e) {
        caught = 7;
    }
    if (caught != 7) { return 14; }
    return 0;
}
