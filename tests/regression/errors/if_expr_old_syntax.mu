unit if_expr_old_syntax;
int f(bool c) { return 1 if c else 2; }
int main() { return f(true) - 1; }
