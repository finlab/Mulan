unit lambda_missing_return;

// A lambda with an inferred non-void return type must return on every path (S06.1.R03.1).
int main() {
    auto f = lambda (int x) => {
        if x > 0 {
            return 1;
        }
    };
    return f(1);
}
