unit elements_generic_field;
struct Box<T> { T v; }
int main() { int[2] a = [1, 2]; Elements<int> e = a; Box<Elements<int>> b = {v = e}; return 0; }
