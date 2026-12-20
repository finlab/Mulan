public unit;

// A cross-unit IFormattable implementer: the prelude interface is visible without an
// explicit std.fmt import.
public struct Point : IFormattable {
    int x;
    int y;

    public Point(int x_value, int y_value) {
        this.x = x_value;
        this.y = y_value;
    }

    public String to_string() const {
        return f"({this.x},{this.y})";
    }
}
