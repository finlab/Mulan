T max<T>(T a, T b) {
    return if a > b { a } else { b };
}

int main() {
    int x = max(3, 7);
    long y = max(10L, 4L);
    return x - 7 + (y as int) - 10;
}
