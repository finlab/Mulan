unit issue276_lambda_noexcept;

type D = delegate (int) => int noexcept;
type F = (int) => int noexcept;

int main() {
    D d = lambda (int x) noexcept => x + 1;
    if d(1) != 2 { return 1; }
    F f = lambda (int x) noexcept => x + 2;
    if f(1) != 3 { return 2; }
    return 0;
}
