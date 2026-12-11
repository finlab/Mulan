// A non-packed union may hold an over-aligned POD member: the union adopts the alignment.
unit union_over_align;

use cstd.stdio;

align(16) struct Aligned {
    int x;
    int y;
}

union U {
    Aligned a;
    int i;
    byte b;
}

struct Holder {
    byte lead;
    U u;
}

int main() {
    // SAFETY: the test driver only writes its own values and stdout.
    unsafe {
        U u = {{1, 2}};
        if u.a.x != 1 or u.a.y != 2 { puts(c"member value"); return 1; }
        if sizeof(U) as int != 16 or alignof(U) as int != 16 {
            puts(c"union alignment");
            return 2;
        }
        if alignof(U) as int != alignof(Aligned) as int { puts(c"adopted align"); return 3; }

        Holder h = {};
        h.lead = 7;
        h.u.i = 9;
        if h.u.i != 9 { puts(c"nested union"); return 4; }
        if offsetof(Holder, u) as int != 16 { puts(c"nested offset"); return 5; }
        if sizeof(Holder) as int != 32 { puts(c"holder layout"); return 6; }

        puts(c"union over-align ok");
    }
    return 0;
}
