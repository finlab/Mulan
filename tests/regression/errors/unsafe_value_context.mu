unit unsafe_value_context;

int take(int x) { return x; }

int main() {
    int x = 1;
    return take(unsafe { x });
}
