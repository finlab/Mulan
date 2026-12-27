unit type_arg_elements_return_option;

Option<T> wrap<T>(T value) { return Option<T>.Some(value); }

int main() {
    int[2] a = [1, 2];
    Elements<int> view = a;
    auto result = wrap(view);
    return 0;
}
