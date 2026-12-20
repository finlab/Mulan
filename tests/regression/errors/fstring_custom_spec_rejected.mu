unit fstring_custom_spec_rejected;

use std.string;

struct Point : IFormattable {
    int x;

    public String to_string() const {
        return f"{this.x}";
    }
}

int main() {
    Point p = {1};
    String s = f"{p:08x}";
    return 0;
}
