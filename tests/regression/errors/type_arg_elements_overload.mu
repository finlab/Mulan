unit type_arg_elements_overload;

void take<T>(T value) { }
void take<T>(T value, int extra) { }

int main() {
    int[2] a = [1, 2];
    Elements<int> view = a;
    take(view);
    return 0;
}
