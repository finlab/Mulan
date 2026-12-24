unit atomic_order_wrong_type;

use std.atomic;

int main() {
    Atomic<int> a = Atomic<int>(0);
    return a.load(1);
}
