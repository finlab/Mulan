unit type_arg_elements_alias;

type Pointer<T> = T*;

int main() {
    Pointer<Elements<int>> p = null;
    return 0;
}
