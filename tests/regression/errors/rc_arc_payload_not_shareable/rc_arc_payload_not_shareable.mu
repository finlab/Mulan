unit rc_arc_payload_not_shareable;

use std.rc;

int main() {
    Arc<Rc<int>> a = Arc<Rc<int>>(Rc<int>(1));
    return 0;
}
