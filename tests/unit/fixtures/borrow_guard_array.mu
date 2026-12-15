int main() {
    int[] xs = [1, 2, 3];
    for ref x in xs {
        x = x * 2;
    }
    if xs[0] != 2 { return 1; }
    if xs[1] != 4 { return 2; }
    if xs[2] != 6 { return 3; }

    int sum = 0;
    for const ref y in xs {
        sum = sum + y;
    }
    if sum != 12 { return 4; }

    // Early exit still releases the guard.
    for ref x in xs {
        break;
    }
    xs[0] = 9;
    if xs[0] != 9 { return 5; }
    return 0;
}