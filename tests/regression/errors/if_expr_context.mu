unit if_expr_context;
int g(int x) { return x; }
int main() {
    bool c = true;
    int a = g(if c { 1 } else { 2 });
    int b = (if c { 1 } else { 2 }) + 1;
    int d = 1 + if c { 1 } else { 2 };
    return a + b + d;
}
