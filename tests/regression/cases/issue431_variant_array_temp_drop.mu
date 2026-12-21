unit issue431_variant_array_temp_drop;

use cstd.stdio;
use std.vector;

unsafe int live;

struct Res {
    int v;
    Res(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Res(const ref Res o) {
        v = o.v;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Res(move Res o) {
        v = o.v;
        o.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; o.v = -1; }
    ~Res() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

Option<Res> make_opt() { return Some(Res(1)); }

Res[2] make_arr() {
    Res[2] a = [Res(2), Res(3)];
    return move a;
}

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        make_opt();
        if live != 0 { return 1; }
        make_arr();
        if live != 0 { return 2; }
        {
            Vector<Res> v = Vector<Res>();
            v.push_back(Res(4));
            v.pop_back();
            if live != 0 { return 3; }
            if v.length() != 0 { return 4; }
        }
        if live != 0 { return 5; }
        puts(c"variant array temp drop ok");
    }
    return 0;
}
