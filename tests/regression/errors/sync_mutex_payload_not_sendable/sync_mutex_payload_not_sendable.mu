unit sync_mutex_payload_not_sendable;

use std.sync;
use std.rc;

int main() {
    Mutex<Rc<int>> m = Mutex<Rc<int>>(Rc<int>(1));
    return 0;
}
