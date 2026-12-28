unit std_fmt_print;

use std.fmt;

// std.fmt print/println: String and generic IFormattable overloads, empty println, and
// ignored Result values used as statements.
int main() {
    print("A");
    print(42);
    println("B");
    println();
    println(true);
    print("x = ");
    println(3.5);
    println(7L);
    print("");
    match print("tail") { Ok(_): { } Err(_): { return 1; } }
    println("!");
    return 0;
}
