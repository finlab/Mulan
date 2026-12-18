unit return_move_hook;

use cstd.stdio;

unsafe int moves = 0;
unsafe int good_dtors = 0;
unsafe int bad_dtors = 0;

nocopy struct B {
    char[] data;
    int state;

    B() {
        data = new char[1];
        data[0] = 'x';
        state = 1;
    }

    B(move B o) {
        data = move o.data;
        state = 1;
        o.state = 2;
        // SAFETY: probe owns the counter.
        unsafe { moves = moves + 1; }
    }

    void operator=(move B o) {
        data = move o.data;
        state = 1;
        o.state = 2;
    }

    ~B() {
        // SAFETY: probe owns the counters and stdout.
        unsafe {
            if state == 0 {
                bad_dtors = bad_dtors + 1;
                puts(c"dtor on zeroed object");
            } else {
                good_dtors = good_dtors + 1;
                if state == 1 { data[0] = 'd'; }
            }
        }
        data = null;
    }
}

B make() {
    B b = B();
    return move b;
}

int main() {
    {
        B a = make();
        // SAFETY: probe reads its own values and fields.
        unsafe {
            if a.data.length() != 1 { return 1; }
        }
    }
    // SAFETY: probe reads its counters and stdout.
    unsafe {
        printf(c"moves=%d good=%d bad=%d\n", moves, good_dtors, bad_dtors);
    }
    return 0;
}
