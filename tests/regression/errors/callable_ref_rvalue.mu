unit callable_ref_rvalue;

type Reader = (const ref int) => int;

int main() {
    Reader f = lambda (const ref int x) => x;
    return f(3);
}
