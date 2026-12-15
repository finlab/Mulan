int main() {
    int[4] a = [1, 2, 3, 4];
    int s = 0;
    for (int i = 0; i < 4; i = i + 1) {
        s = s + a[i];
    }
    a[1] = 7;
    return s - 10 + a[1] - 7;
}
