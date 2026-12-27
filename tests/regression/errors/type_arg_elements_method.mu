unit type_arg_elements_method;

struct Holder {
    public U id<U>(U value) { return value; }
}

int main() {
    Holder h = Holder();
    int[2] a = [1, 2];
    Elements<int> view = a;
    h.id(view);
    return 0;
}
