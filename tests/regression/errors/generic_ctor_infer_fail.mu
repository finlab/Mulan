// generic_ctor_infer_fail — a bare generic construction whose type parameter has no
// evidence reports an inference failure instead of "unknown function".
unit generic_ctor_infer_fail;

struct Box<T> {
    T value;
}

int main() {
    auto b = Box(null);
    return 0;
}
