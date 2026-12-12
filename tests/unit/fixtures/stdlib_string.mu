use std.string;

int main() {
    String text = "hello world";
    if not starts_with(text, "hello") { return 1; }
    if starts_with(text, "world") { return 2; }
    if not ends_with(text, "world") { return 3; }
    if ends_with(text, "hello") { return 4; }
    if index_of(text, "world") != 6 { return 5; }
    if index_of(text, "xyz") != -1 { return 6; }
    if not contains(text, "lo wo") { return 7; }
    if contains(text, "bye") { return 8; }
    String doubled = repeat("ab", 3);
    if doubled != "ababab" { return 9; }
    if repeat("x", 0) != "" { return 10; }
    return 0;
}