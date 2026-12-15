int main() {
    int[5] a = [1, 2, 3, 4, 5];
    int s = 0;
    for v in a {
        s = s + v;
    }
    int s2 = 0;
    for i, v in a {
        if (i >= 3) { continue; }
        s2 = s2 + v;
    }
    int s3 = 0;
    for v in a step 2 {
        s3 = s3 + v;
    }
    return s + s2 + s3 - 30;
}
