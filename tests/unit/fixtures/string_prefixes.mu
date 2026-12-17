use std.string;

extern int strlen(const char* s);

int main() {
    byte[] bytes = b"hi";
    if bytes.length() as int != 2 { return 1; }
    if bytes[0] as int != 104 { return 2; }

    String raw = r"a\nb";
    if raw.length() as int != 4 { return 3; }

    String escaped = "\x41";
    if escaped != "A" { return 7; }
    String apostrophe = "\'";
    if apostrophe != "'" { return 9; }
    String unicode = "\u{1F600}";
    if unicode.length() as int != 4 { return 8; }

    String normal = "a\nb";
    if normal.length() as int != 3 { return 4; }

    // SAFETY: strlen only reads the NUL-terminated C string
    unsafe {
        if strlen(c"hi") != 2 { return 5; }
        if strlen(normal.cstr()) != 3 { return 6; }
    }
    return 0;
}