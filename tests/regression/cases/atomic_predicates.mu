unit atomic_predicates;

use std.atomic;

#if atomic_scalar(int) and atomic_integer(long) and not atomic_integer(bool) and not atomic_scalar(float) {
const int GATE = 1;
}

int classify<T>(T value) where T: atomic_scalar(T) {
    return 1;
}

int classify_integer<T>(T value) where T: atomic_integer(T) {
    return 2;
}

int main() {
    if GATE != 1 { return 1; }
    if classify(1) != 1 { return 2; }
    if classify(true) != 1 { return 3; }
    int* pointer = null;
    if classify(pointer) != 1 { return 4; }
    if classify_integer(1) != 2 { return 5; }
    if classify_integer(1ul) != 2 { return 6; }
    MemoryOrder order = MemoryOrder.SeqCst;
    if order != MemoryOrder.SeqCst { return 7; }
    return 0;
}
