unit callable_ref_rvalue;

type Reader = (const ref int) => int;

int main() {
    Reader f = lambda (const ref int x) => x;
    if f(3) != 3 { return 1; }
    return 0;
}
