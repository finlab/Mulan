int main() {
    int[] a = new int[3];
    a[0] = 5;
    a[1] = 7;
    int sum = a[0] + a[1];
    try {
        int out = a[3];
        return 1;
    } catch (IndexException e) {
        return sum - 12;
    }
}
