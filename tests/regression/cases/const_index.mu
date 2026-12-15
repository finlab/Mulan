unit const_index;

int main() {
    int[3] a = [10, 20, 30];
    const isize i = 1;
    String s = "abc";
    const isize j = 2;
    return (a[i] - 20) + (s[j] as int) - 99;
}
