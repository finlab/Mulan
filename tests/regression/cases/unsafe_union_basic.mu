unit unsafe_union_basic;

use cstd.stdio;

unsafe union U {
    char[] owner;
    char* ptr;
    int[2] pair;
}

int main() {
    U u = {};
    // SAFETY: each access selects and uses the active unsafe-union member.
    unsafe {
        u.pair[0] = 7;
        u.pair[1] = 9;
        if u.pair[0] != 7 or u.pair[1] != 9 { return 1; }
    }
    U v = {};
    char[] text = new char[2];
    text[0] = 'h';
    text[1] = 'i';
    // SAFETY: select the owner member on a zeroed union and release it explicitly.
    unsafe {
        v.owner = text;
        if v.owner.length() != 2 or v.owner[0] != 104 or v.owner[1] != 105 { return 2; }
        v.owner = null;
        puts(c"unsafe union ok");
    }
    return 0;
}
