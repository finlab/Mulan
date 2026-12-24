unit channel_payload_not_sendable;
use std.channel;
use std.rc;
int main() {
    Channel<Rc<int>> ch = new Channel<Rc<int>>(1);
    return 0;
}
