unit atomic_predicate_float;

use std.atomic;

int classify<T>(T value) where T: atomic_scalar(T) {
    return 1;
}

int main() {
    return classify(1.5);
}
