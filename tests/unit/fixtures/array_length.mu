int sum(const ref int[3] a) {
    return (a.length() as int) - 3;
}

int main() {
    int[4] a = [1, 2, 3, 4];
    int[3] b = [5, 6, 7];
    return (a.length() as int) - 4 + sum(b);
}
