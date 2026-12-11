// union_zero_value.mu — a union is a value type: U() / U<T>() is the zero value
unit union_zero_value;

union U {
    int i;
    float f;
}

union Slot<T> {
    T value;
    byte[8] raw;
}

struct Box<T> {
    T value;
}

int main() {
    U a = U();
    if a.i != 0 { return 1; }

    U b = {};
    if b.i != 0 { return 2; }

    Slot<int> s = Slot<int>();
    if s.value != 0 { return 3; }

    Slot<float> t = Slot<float>();
    if t.value != 0.0 { return 4; }

    Box<int> x = Box<int>();
    if x.value != 0 { return 5; }
    return 0;
}
