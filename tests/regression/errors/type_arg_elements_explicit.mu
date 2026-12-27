unit type_arg_elements_explicit;

void make<T>() { }

int main() {
    make<Elements<int>>();
    return 0;
}
