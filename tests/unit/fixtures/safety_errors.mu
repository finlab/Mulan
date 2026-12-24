int main() {
    int[2] a = [1, 2];
    try {
        int x = a[5];
        return x;
    } catch (IndexException e) {
        return 0;
    }
}
