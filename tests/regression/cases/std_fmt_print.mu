unit std_fmt_print;

use std.io;
use std.fmt;

// std.fmt print/println: String and generic IFormattable overloads, empty println,
// ignored Result values, and writes sharing the buffered stdout() object's buffer.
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
    Stdout out = stdout();
    match out.write_string("A") { Ok(_): { } Err(_): { return 2; } }
    print("B");
    println("C");
    match out.write_string("D") { Ok(_): { } Err(_): { return 3; } }
    println();
    return 0;
}
