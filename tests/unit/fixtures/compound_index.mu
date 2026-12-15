int main() {
    int[3] a = [1, 2, 3];
    a[1] += 4;
    a[0] *= 2;
    return a[0] + a[1] + a[2] - 11;
}
