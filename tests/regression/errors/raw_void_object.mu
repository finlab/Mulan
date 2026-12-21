unit raw_void_object;

use std.mem;

int main() {
    // SAFETY: void is not a storable raw-object type.
    unsafe {
        void* p = null;
        construct_at<void>(p);
    }
    return 0;
}
