unit sum_generic;

use cstd.stdio;

unsafe int live;

class Box {
    public int id;
    Box(int x) {
        id = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~Box() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

int unwrap_or(Option<int> o, int fallback) {
    return match o {
        Some(v): v;
        None: fallback;
    };
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Option<int> a = Option<int>.Some(3);
        Option<int> b = Option<int>.None;
        if unwrap_or(a, -1) != 3 { printf(c"some\n"); return 1; }
        if unwrap_or(b, -1) != -1 { printf(c"none\n"); return 2; }

        Option<const char*> s = Option<const char*>.Some(c"hi");
        int n = 0;
        match s {
            Some(p): { n = 1; }
            None: { n = 0; }
        }
        if n != 1 { printf(c"pointer payload\n"); return 3; }

        Result<int, const char*> r = Result<int, const char*>.Ok(5);
        int v = 0;
        match r {
            Ok(x): { v = x; }
            Err(e): { v = -1; }
        }
        if v != 5 { printf(c"result\n"); return 4; }

        {
            Option<Box> ob = Option<Box>.Some(new Box(9));
            int id = 0;
            match ob {
                Some(x): { id = x.id; }
                None: { id = -1; }
            }
            if id != 9 { printf(c"rc payload\n"); return 5; }
        }
        if live != 0 { printf(c"rc release\n"); return 6; }

        if sizeof(Option<int>) as int != 8 { printf(c"sizeof int\n"); return 7; }
        if sizeof(Option<const char*>) as int != 8 { printf(c"sizeof ptr\n"); return 8; }

        puts(c"sum generic ok");
    }
    return 0;
}
