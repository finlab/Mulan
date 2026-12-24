unit atomic_primitive_safe;

use std.atomic;

int main() {
    int raw = 0;
    int value = atomic_load<int>(&raw, MemoryOrder.Relaxed);
    return value;
}
