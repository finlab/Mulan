// type_param_shadow_visible_type — a type parameter may not shadow a visible user type
// name (10 S10.3.R01.4).
unit type_param_shadow_visible_type;

struct Foo {
    public int v;
}

int f<Foo>(int x) where Foo: is_value(Foo) { return 1; }

int main() {
    return f(3);
}
