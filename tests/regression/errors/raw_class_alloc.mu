unit raw_class_alloc;

use std.mem;

class C {
public:
    int x;
}

int main() {
    // SAFETY: raw class storage is intentionally rejected.
    unsafe {
        C* p = alloc_object<C>();
        if p != null { free_object<C>(p); }
    }
    return 0;
}
