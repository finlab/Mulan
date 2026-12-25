unit std_fmt;

use cstd.stdio;
use std.string;
use std.fmt;

enum Color { Red, Green, Blue }

struct Point : IFormattable {
    int x;
    int y;

    public String to_string() const {
        return f"({this.x},{this.y})";
    }
}

Point make_point(int x) {
    Point p = {x, x + 1};
    return p;
}

struct Legacy {
    int v;

    public String to_string() const {
        return f"L{this.v}";
    }
}

extend Legacy with IFormattable;

class Label : IFormattable {
    String text;

    Label(String value) {
        this.text = value;
    }

    public String to_string() const {
        return f"<{this.text}>";
    }
}

String render<T>(T value) where T: IFormattable {
    return value.to_string();
}

String render_ref<T>(const ref T value) where T: IFormattable {
    return value.to_string();
}

String render_fmt<T>(T value) where T: IFormattable {
    return f"[{value}]";
}

int main() {
    Point p = {3, 4};
    Legacy l = {5};
    Label lab = new Label("hi");
    Color c = Color.Blue;
    String s = "abc";
    int iv = 7;
    bool bv = true;
    double dv = 1.5;

    if f"{p}" != "(3,4)" { return 1; }
    if f"{p:>10}" != "     (3,4)" { return 2; }
    if f"{make_point(2)}" != "(2,3)" { return 3; }
    if f"{l}" != "L5" or l.to_string() != "L5" { return 4; }
    if f"{lab}" != "<hi>" { return 5; }
    if f"{c}" != "Blue" or f"{Color.Red}" != "Red" { return 6; }
    if s.to_string() != "abc" { return 7; }

    if std.fmt.to_string(42) != "42" { return 10; }
    if std.fmt.to_string(-7) != "-7" { return 11; }
    if std.fmt.to_string(255 as byte) != "255" { return 12; }
    if std.fmt.to_string(65 as char) != "65" { return 13; }
    if std.fmt.to_string(true) != "true" or std.fmt.to_string(false) != "false" {
        return 14;
    }
    if std.fmt.to_string(1.5) != "1.5" { return 15; }
    if std.fmt.to_string(c) != "Blue" or std.fmt.to_string(Color.Red) != "Red" { return 16; }
    if std.fmt.to_string(s) != "abc" { return 17; }
    if std.fmt.to_string(p) != "(3,4)" { return 18; }
    if std.fmt.to_string(lab) != "<hi>" { return 19; }

    if render(9) != "9" or render(true) != "true" or render(c) != "Blue" or
       render(s) != "abc" or render(p) != "(3,4)" {
        return 20;
    }
    if render_ref(iv) != "7" or render_ref(p) != "(3,4)" { return 21; }
    if render_fmt(iv) != "[7]" or render_fmt(p) != "[(3,4)]" { return 22; }
    if std.fmt.to_string(dv) != f"{dv}" { return 23; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"std fmt ok"); }
    return 0;
}
