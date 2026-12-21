// type_param_shadow_enclosing — a method type parameter may not reuse the enclosing
// type's type parameter name (10 S10.3.R05.5).
unit type_param_shadow_enclosing;

struct Box<T> {
    T value;
    T identity<T>(T x) { return x; }
}

int main() {
    Box<int> b = {1};
    return b.identity(5);
}
