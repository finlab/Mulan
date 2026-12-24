unit guard_field_store;

use std.sync;

// S16.1.R07: guards cannot be stored in struct/class fields.
struct Holder {
    MutexGuard<int> g;
}

int main() { return 0; }
