unit atomic_operand_float;

use std.atomic;

int main() {
    Atomic<float> a = Atomic<float>(1.0);
    return 0;
}
