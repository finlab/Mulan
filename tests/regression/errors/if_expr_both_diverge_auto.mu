unit if_expr_both_diverge_auto;
int f(bool c) {
    auto x = if c { return 1; } else { return 2; };
    return x;
}
int main() { return f(true) - 1; }
