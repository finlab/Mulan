unit if_expr_missing_else;
int main() {
    int x = if true { 1 };
    return x;
}
