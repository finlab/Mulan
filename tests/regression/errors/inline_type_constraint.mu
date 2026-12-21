unit inline_type_constraint;

struct Box<T: copyable(T)> {
    T value;
}

int main() { return 0; }
