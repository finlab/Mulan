unit generic_type_param_duplicate;

struct S<T, T> {
    public T v;
}

int main() {
    S<int, long> s = {};
    return 0;
}
