unit step4_fixes;
use cstd.stdio;

int guarded(int x) {
    int r = 0;
    match x {
        _ if x == 7: { r = 2; }
        _: { r = 3; }
    }
    return r;
}

int main() {
    int a = guarded(7);
    int b = guarded(5);
    // SAFETY: the literal has a terminator; indexing and pointer arithmetic stay inside.
    unsafe {
        char ch = c"AB"[0];
        const char* p = c"AB" + 1;
        if ch != ('A' as char) or p[0] != ('B' as char) { return 1; }
    }
    // SAFETY: writes fixed output through C stdio.
    unsafe { printf(c"%d %d\n", a, b); }
    return 0;
}
