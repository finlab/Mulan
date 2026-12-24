unit rc_capture_not_sendable;

use std.rc;

int main() {
    Rc<int> r = Rc<int>(1);
    int[1] x = para {
        { r.value() }
    };
    return x[0];
}
