unit string_qualified_index;

use cstd.stdio;
use std.string;
use std.string.ascii as ascii;

struct Wrapper {
    String text;

    byte first_byte() const { return text[0]; }
    byte byte_at(isize index) const { return this.text[index]; }
}

int main() {
    String s = "Ab";
    if not ascii.is_ascii(s[0]) { return 1; }
    if ascii.is_digit(s[0]) { return 2; }

    byte[] bytes = [65 as byte, 66 as byte];
    if not ascii.is_ascii(bytes[0]) { return 3; }
    if ascii.to_lower(bytes[0]) != 97 { return 4; }

    Wrapper wrapper = { "AZ" };
    if wrapper.first_byte() != 65 or wrapper.byte_at(1) != 90 { return 5; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string qualified index ok"); }
    return 0;
}
