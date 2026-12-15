unit issue276_lambda_noexcept_mismatch;

// A throwing lambda cannot satisfy a noexcept delegate contract.
type D = delegate (int) => int noexcept;

int main() {
    D d = lambda (int x) => x + 1;
    return d(1);
}
