unit value_to_string_enum;

use cstd.stdio;
use std.fmt;

enum Color {
    Red,
    Green = 3,
    Blue,
    Alias = 3,
}

enum Traffic {
    Go,
    Stop,
}

extend Traffic {
    String to_string() const {
        return match this {
            Traffic.Go: "green";
            Traffic.Stop: "red";
        };
    }
}

int main() {
    Color red = Color.Red;
    Color green = Color.Green;
    Color blue = Color.Blue;
    Color alias = Color.Alias;
    if red.to_string() != "Red" { return 1; }
    if green.to_string() != "Green" { return 2; }
    if blue.to_string() != "Blue" { return 3; }
    if alias.to_string() != "Green" { return 4; }
    if std.fmt.to_string(green) != "Green" { return 5; }
    if f"{blue}" != "Blue" { return 6; }

    Option<Color> parsed = Color.parse("Blue");
    if parsed.is_none() or parsed.unwrap() != Color.Blue { return 7; }
    if Color.parse("Alias").unwrap() != Color.Green { return 8; }
    if Color.parse("blue").is_some() { return 9; }
    if Color.parse("3").is_some() { return 10; }
    if Color.parse(" Blue").is_some() { return 11; }
    if Color.parse("").is_some() { return 12; }

    Traffic stop = Traffic.Stop;
    if stop.to_string() != "red" { return 13; }
    if std.fmt.to_string(stop) != "red" { return 14; }
    if f"{stop}" != "red" { return 15; }
    Option<Traffic> go = Traffic.parse("Go");
    if go.is_none() or go.unwrap() != Traffic.Go { return 16; }
    if f"{go.unwrap()}" != "green" { return 17; }

    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"value to_string enum ok"); }
    return 0;
}
