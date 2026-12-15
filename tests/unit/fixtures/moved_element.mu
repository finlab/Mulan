int main() {
    int[2] a = [1, 2];
    int x = move a[0];
    if a[1] != 2 { return 1; }
    a[0] = 3;
    if a[0] != 3 { return 2; }
    return x - 1;
}