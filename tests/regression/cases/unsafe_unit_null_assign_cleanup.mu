unit unsafe_unit_null_assign_cleanup;

use cstd.stdio;

class Foo {
public:
    public int x;
    public Foo(int v) { x = v; }
    public ~Foo() {
        // SAFETY: stdout only.
        unsafe { puts(c"dtor"); }
    }
}

struct Holder {
public:
    public Foo h;
}

unsafe Foo g_foo = null;
unsafe int[] g_arr = null;
unsafe Holder g_holder = {};

int main() {
    // SAFETY: test globals are written then read back before exit.
    unsafe {
        g_foo = new Foo(3);
        g_arr = new int[16];
        g_arr[15] = 9;
        g_holder.h = new Foo(4);
    }
    int x = 0;
    isize n = 0;
    int v = 0;
    // SAFETY: test globals are live values assigned above.
    unsafe {
        x = g_foo.x + g_holder.h.x;
        n = g_arr.length();
        v = g_arr[15];
    }
    // SAFETY: stdout only.
    unsafe { printf(c"x=%d n=%ld v=%d\n", x, n, v); fflush(null); }
    if x != 7 or n != 16 or v != 9 { return 1; }
    return 0;
}
