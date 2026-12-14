struct Arr {
    int[3] data;

    int length() const { return 3; }
    ref int operator[](isize i) { return data[i]; }
}

int main() {
    Arr a = {{1, 2, 3}};
    int sum = 0;
    for x in a { sum = sum + x; }
    if sum != 6 { return 1; }

    int refsum = 0;
    // SAFETY: Arr owns its inline storage; the loop cannot reallocate it.
    unsafe {
        for ref x in a { refsum = refsum + x; }
    }
    if refsum != 6 { return 2; }
    return 0;
}