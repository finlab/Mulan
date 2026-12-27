unit type_arg_elements_option_ctor;

int main() {
    int[2] a = [1, 2];
    Elements<int> view = a;
    auto option = Option<Elements<int>>.Some(view);
    return 0;
}
