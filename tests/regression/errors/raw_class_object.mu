unit raw_class_object;

use std.mem;

class C {
public:
    int x;
}

int main() {
    // SAFETY: raw class objects are intentionally rejected.
    unsafe {
        C* p = null as C*;
        construct_at<C>(p);
        destroy_at<C>(p);
    }
    return 0;
}
