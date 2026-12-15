int main() {
    int[3] a = [1, 2, 3];
    for ref x in a {
        x = x * 2;
    }
    int s = 0;
    for const ref y in a {
        s = s + y;
    }
    return s - 12;
}
