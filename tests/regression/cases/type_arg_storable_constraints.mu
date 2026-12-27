unit type_arg_storable_constraints;

// Every generic type argument is implicitly storable (`is_value | is_reference`), so
// constraints no longer need to spell the disjunction; the explicit form remains valid.
void accept<T>(T value) where T: is_value(T) | is_reference(T) { }

// An unconstrained type parameter already accepts every storable type.
void accept_any<T>(T value) { }

class C {
    public C() {}
}

int main() {
    accept(1);
    accept_any(1);
    C c = new C();
    accept(c);
    accept_any(c);
    int[] d = [1, 2];
    accept(d);
    accept_any(d);
    int[2] a = [3, 4];
    accept(a);
    accept_any(a);
    return 0;
}
