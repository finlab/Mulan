unit raw_elements_alloc;

use std.mem;

int main() {
    // SAFETY: Elements is a non-storable view; raw allocation must reject it.
    unsafe {
        Elements<int>* p = alloc_object<Elements<int>>();
        if p != null { free_object<Elements<int>>(p); }
    }
    return 0;
}
