unit empty_struct_array;

use cstd.stdio;

struct Empty { }

void say(const char* s) {
    // SAFETY: test output only; s is a static cstring literal.
    unsafe { puts(s); }
}

int main() {
    Empty[4] a = [];
    Empty[] d = new Empty[3];
    if sizeof(a) == 0 { say(c"static zst array ok"); }
    if d.length() == 3 { say(c"dynamic zst array ok"); }
    int n = 0;
    for x in a { n += 1; }
    if n == 4 { say(c"zst array iteration ok"); }
    return 0;
}
