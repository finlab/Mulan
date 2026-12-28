unit eh_arg_leak;

use cstd.stdio;
use std.string;

const class E : Exception { E() { } }

// SAFETY: test counter.
unsafe int live = 0;

nomove struct S {
    int id;
    S(int x) { id = x; // SAFETY: test counter.
    unsafe { live += 1; } }
    S(const ref S o) { id = o.id; }
    void operator=(const ref S o) { id = o.id; }
    ~S() { // SAFETY: test counter.
    unsafe { live -= 1; } }
}

void throw_e() { // SAFETY: deliberate throw.
    unsafe { throw new E(); } }
void take_two(S a, S b, int k) { if k == 0 { throw_e(); } }
S make_throw_s(int k) { if k == 0 { throw_e(); } return S(9); }

String make_throw_str(int k) {
    // SAFETY: deliberate throw.
    unsafe { throw new E(); }
    return f"unused";
}

void take_str2(String a, String b) { }

int main() {
    // SAFETY: deliberate throw inside argument evaluation; stdout only.
    unsafe {
        live = 0;
        try { take_two(S(3), make_throw_s(0), 0); } catch (E e) { }
        printf(c"struct arg live=%d\n", live);
        live = 0;
        try { take_two(S(4), S(5), 0); } catch (E e) { }
        printf(c"two params live=%d\n", live);
        int i = 0;
        while i < 20 {
            try { take_str2(f"first-{i}-padpadpadpadpadpadpadpad", make_throw_str(0)); }
            catch (E e) { }
            i += 1;
        }
        i = 0;
        while i < 20 {
            String s = f"first-{i}-padpadpadpadpadpadpadpad";
            try { take_str2(s, make_throw_str(0)); }
            catch (E e) { }
            i += 1;
        }
        puts(c"str args ok");
        fflush(null);
    }
    return 0;
}
