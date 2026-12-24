unit issue437_find_guard;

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

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Vector<Res> v = Vector<Res>();
            v.push_back(Res(1));
            v.push_back(Res(2));
            v.push_back(Res(3));
            bool threw = false;
            int calls = 0;
            try {
                Option<Res> found = v.find(lambda [ref v, ref calls] (const ref Res r) => {
                    calls += 1;
                    if calls == 1 { v.clear(); }
                    return true;
                });
                if found.is_some() { return 8; }
            } catch (BorrowConflictException e) {
                threw = true;
            }
            if not threw { return 1; }
            if v.length() != 3 { return 2; }
            if live != 3 { return 3; }
            if calls != 1 { return 4; }
            Option<Res> hit = v.find(lambda (const ref Res r) => r.v == 2);
            if not hit.is_some() { return 5; }
            if (move hit).unwrap().v != 2 { return 6; }
        }
        if live != 0 { return 7; }
        puts(c"find guard ok");
    }
    return 0;
}
