unit generic_method_extra_arg;

struct S {
    int pad;
    T id<T>(T v) { return v; }
}

int main() {
    S s = {};
    return s.id<int>(1, 2);
}
