unit value_to_string_variant;

use cstd.stdio;
use std.fmt;

struct Labeled : IFormattable {
    int value;
    public String to_string() const {
        return f"N{this.value}";
    }
}

struct Plain {
    int value;
}

variant Value {
    None;
    Number int;
    Pair int, String;
    Labeled Labeled;
}

variant Box<T> {
    None;
    Some T;
}

extend Box<T> {
    String to_string() const {
        return match this {
            None: "empty";
            Some(_): "has";
        };
    }
}

int main() {
    Value none = Value.None;
    Value number = Value.Number(3);
    Value pair = Value.Pair(2, "hi");
    Value labeled = Value.Labeled(Labeled(5));
    if none.to_string() != "Value.None" { return 1; }
    if number.to_string() != "Value.Number(3)" { return 2; }
    if std.fmt.to_string(pair) != "Value.Pair(2, hi)" { return 3; }
    if f"{labeled}" != "Value.Labeled(N5)" { return 4; }

    Option<int> some = Option<int>.Some(7);
    if f"{some}" != "Option<int>.Some(7)" { return 5; }
    Option<int> empty = Option<int>.None;
    if f"{empty}" != "Option<int>.None" { return 6; }

    Box<Plain> plain = Box<Plain>.Some(Plain(1));
    if plain.to_string() != "has" { return 7; }
    if std.fmt.to_string(plain) != "has" { return 8; }
    if f"{plain}" != "has" { return 9; }
    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"value to_string variant ok"); }
    return 0;
}
