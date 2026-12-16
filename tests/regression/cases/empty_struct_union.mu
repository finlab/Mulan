unit empty_struct_union;

use cstd.stdio;

struct Empty { }

union U {
    Empty e;
    int i;
}

union Only {
    Empty e;
}

void say(const char* s) {
    // SAFETY: test output only; s is a static cstring literal.
    unsafe { puts(s); }
}

int main() {
    U u = {};
    if sizeof(U) == 4 and u.i == 0 { say(c"union zst member ok"); }
    if sizeof(Only) == 0 and alignof(Only) == 1 { say(c"all-zst union ok"); }
    return 0;
}
