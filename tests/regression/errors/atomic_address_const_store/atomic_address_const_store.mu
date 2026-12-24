unit atomic_address_const_store;

use std.atomic;

int main() {
    const int raw = 0;
    const int* address = &raw;
    // SAFETY: exercises the const-address rejection of atomic mutation.
    unsafe { atomic_store<int>(address, 1, MemoryOrder.Release); }
    return 0;
}
