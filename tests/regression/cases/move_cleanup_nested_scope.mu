unit move_cleanup_nested_scope;

use cstd.stdio;
use cstd.stdlib;

unsafe int alive;

nocopy struct R {
    int* p;

    R(int n) {
        // SAFETY: the test driver owns its buffers.
        unsafe {
            p = malloc(1 as usize) as int*;
            p[0] = n;
            alive += 1;
        }
    }

    R(move R other) {
        p = other.p;
        // The hook leaves the source destructible: it must not keep the buffer.
        other.p = null;
    }

    void operator=(move R o) {
        if p != null {
            // SAFETY: the destination's old buffer is owned by this value.
            unsafe {
                free(p as void*);
                alive -= 1;
            }
        }
        p = o.p;
        o.p = null;
    }

    ~R() {
        if p != null {
            // SAFETY: the buffer is still owned by this shell.
            unsafe {
                free(p as void*);
                alive -= 1;
            }
        }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            R x = R(1);
            {
                R temp = move x;
                x = move temp;
            }
            if alive != 1 { puts(c"inner block released x"); return 1; }
            if x.p == null { puts(c"x lost its value"); return 2; }
            if x.p[0] != 1 { puts(c"x holds the wrong value"); return 3; }
        }
        if alive != 0 { puts(c"outer block did not release x"); return 4; }
        puts(c"move_cleanup_nested_scope ok");
    }
    return 0;
}