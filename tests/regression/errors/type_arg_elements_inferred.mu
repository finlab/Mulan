unit type_arg_elements_inferred;

// Every type argument must be storable; `Elements<T>` is a borrowed view and is
// rejected even when the parameter declares no `where` constraint (10 S10.3.R01).
void take<T>(T value) { }

int main() {
    int[2] a = [1, 2];
    Elements<int> view = a;
    take(view);
    return 0;
}
