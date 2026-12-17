// empty_brace.mu — empty braces `{}` zero-init: array / struct / slice / string
unit empty_brace;

use cstd.stdio;

struct Point { int x, y; }
struct Box { int[3] v; Point p; String name; }

unsafe Point gpoint;   // unit-level aggregate zero value
unsafe int[3] garr;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Point p = {};
        if p.x != 0 or p.y != 0 { puts(c"bad point"); return 1; }

        int[3] a = [];
        if a[0] != 0 or a[1] != 0 or a[2] != 0 { puts(c"bad array"); return 2; }

        int[2][2] m = [];
        if m[0][1] != 0 or m[1][1] != 0 { puts(c"bad multidim"); return 3; }

        int[] d = [];
        if d.length() != 0 { puts(c"bad dynarray"); return 4; }

        String s = String();
        if s.length() != 0 or not (s == "") { puts(c"bad string"); return 5; }

        // nested empty braces: fields that are arrays / structs / strings
        Box b = Box(v = [], p = {}, name = String());
        if b.v[2] != 0 or b.p.y != 0 or b.name.length() != 0 { puts(c"bad nested"); return 6; }

        Box c = {};
        if c.v[0] != 0 or c.p.x != 0 or c.name.length() != 0 { puts(c"bad struct"); return 7; }

        if gpoint.x != 0 or garr[2] != 0 { puts(c"bad globals"); return 8; }

        puts(c"empty brace ok");
    }
    return 0;
}
