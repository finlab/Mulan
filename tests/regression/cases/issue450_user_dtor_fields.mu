unit issue450_user_dtor_fields;

use cstd.stdio;
use std.vector;

unsafe int live;

class Handle {
public:
    Handle() {
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    ~Handle() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

nocopy struct O {
    Handle handle;
    O(int x) {
        if x == 0 { handle = null; }
        else { handle = new Handle(); }
    }
    O(move O other) { handle = move other.handle; }
    ~O() { }
    void operator=(move O other) { handle = move other.handle; }
}

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Vector<O> v = Vector<O>();
            v.push_back(O(1));
            v.push_back(O(2));
            if live != 2 { return 1; }
            v.clear();
            if live != 0 { return 2; }
        }
        {
            Option<O> option = Some(O(3));
            if live != 1 { return 3; }
        }
        if live != 0 { return 4; }
        puts(c"user dtor fields ok");
    }
    return 0;
}
