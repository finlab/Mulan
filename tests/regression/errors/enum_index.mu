unit enum_index;

enum Color { Red, Green }

int main() {
    int[4] a = [1, 2, 3, 4];
    int v = a[Color.Green];
    return v;
}
