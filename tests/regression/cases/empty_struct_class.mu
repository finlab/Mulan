unit empty_struct_class;

use cstd.stdio;

struct Empty { }

class Only {
    Empty e;
}

void say(const char* s) {
    // SAFETY: test output only; s is a static cstring literal.
    unsafe { puts(s); }
}

int main() {
    Only c = new Only();
    if sizeof(c.e) == 0 { say(c"zst class field ok"); }
    return 0;
}
