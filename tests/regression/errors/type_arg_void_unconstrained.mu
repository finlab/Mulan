unit type_arg_void_unconstrained;

// `void` has no value and is not a storable type; it cannot be a generic type argument
// even when the parameter declares no `where` constraint (10 S10.3.R01).
void make<T>() { }

int main() {
    make<void>();
    return 0;
}
