unit const_string;
use std.string;

bool check<T>() where T: is_const(T) { return true; }

int main() {
    if not check<String>() { return 8; }
    const String s = "abc";
    String copy = s;
    if copy.length() != 3 { return 1; }
    if s.length() != 3 { return 2; }
    if s[1] != (98 as byte) { return 3; }
    // SAFETY: index 2 is within the string, so the unchecked read cannot fail.
    unsafe {
        if s.at(2) != (99 as byte) { return 4; }
        if s.cstr()[0] != (97 as char) { return 5; }
    }
    if s != "abc" { return 6; }
    String joined = s + "d";
    if joined != "abcd" { return 7; }
    return 0;
}