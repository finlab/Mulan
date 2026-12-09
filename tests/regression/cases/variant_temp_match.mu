unit variant_temp_match;

use cstd.stdio;

unsafe int drops;

struct Res {
    int v;
    Res() { v = 0; }
    Res(int x) { v = x; }
    Res(const ref Res o) { v = o.v; }
    Res(move Res o) { v = o.v; o.v = -1; }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; o.v = -1; }
    ~Res() {
        // SAFETY: the test driver owns the counter.
        unsafe { drops += 1; }
    }
}

variant Slot { Full Res; Empty; }

Slot make_slot(int x) {
    Slot local = Full(Res(x));
    return local;
}

int main() {
    // SAFETY: the test driver owns the counter and reads its own values.
    unsafe {
        int result = 0;
        match make_slot(7) {
            Full(r): { result = r.v; }
            Empty: { return 1; }
        }
        if result != 7 { puts(c"match temp value"); return 2; }
        if make_slot(3) is Full(r) {
            if r.v != 3 { puts(c"is temp value"); return 3; }
        } else {
            return 4;
        }
        puts(c"variant temp match ok");
    }
    return 0;
}
