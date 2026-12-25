unit value_to_string_pointer;

use cstd.stdio;
use std.fmt;

int main() {
    int value = 42;
    int* raw = &value;
    void* address = raw as void*;
    String shown = address.to_string();
    if shown == "null" { return 1; }
    if f"{address}" != shown { return 2; }
    if std.fmt.to_string(address) != shown { return 3; }

    void* nothing = null as void*;
    const void* cnothing = null as const void*;
    if f"{nothing}" != "null" { return 4; }
    if f"{cnothing}" != "null" { return 5; }
    const char* text = c"hello";
    if text.to_string() != "hello" { return 6; }
    if std.fmt.to_string(text) != "hello" { return 7; }
    char* no = null as char*;
    const char* cno = null as const char*;
    if f"{no}" != "null" { return 8; }
    if f"{cno}" != "null" { return 9; }

    byte[4] data = [0xFF as byte, 0x61 as byte, 0x00 as byte, 0x00 as byte];
    const char* bad = null;
    // SAFETY: the pointer only reads the initialized byte array for this call.
    unsafe {
        byte* bytes = &data[0];
        bad = bytes as const char*;
    }
    String lossy = f"{bad}";
    if lossy.length() != 4 { return 10; }
    if lossy[0] != 0xEF as byte { return 11; }
    if lossy[1] != 0xBF as byte { return 12; }
    if lossy[2] != 0xBD as byte { return 13; }
    if lossy[3] != 0x61 as byte { return 14; }

    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"value to_string pointer ok"); }
    return 0;
}
