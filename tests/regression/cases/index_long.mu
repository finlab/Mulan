// index_long — on a 64-bit target an equal-width signed integer (long) indexes directly
// (S02.2.R04.2, S02.3.R07), including a suffixed literal.
unit index_long;

int main() {
    int[2] a = [1, 2];
    long i = 0;
    if a[i] != 1 { return 1; }
    if a[1l] != 2 { return 2; }
    a[i] = 7;
    return a[0] - 7;
}
