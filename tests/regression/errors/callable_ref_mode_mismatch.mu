unit callable_ref_mode_mismatch;

type ByValue = (int) => int;
int read(const ref int x) { return x; }

int main() {
    ByValue f = read;
    return 0;
}
