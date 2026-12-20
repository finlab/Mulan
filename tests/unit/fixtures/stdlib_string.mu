use std.string;

int main() {
    String text = "hello world";
    if not text.starts_with("hello") { return 1; }
    if text.starts_with("world") { return 2; }
    if not text.ends_with("world") { return 3; }
    if text.ends_with("hello") { return 4; }
    Option<isize> found = text.index_of("world");
    match found {
        Some(position): { if position != 6 { return 5; } }
        None: { return 5; }
    }
    if text.index_of("xyz").is_some() { return 6; }
    if not text.contains("lo wo") { return 7; }
    if text.contains("bye") { return 8; }
    String doubled = "ab".repeat(3);
    if doubled != "ababab" { return 9; }
    if "x".repeat(0) != "" { return 10; }
    return 0;
}