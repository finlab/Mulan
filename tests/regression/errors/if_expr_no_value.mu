unit if_expr_no_value;
int main() {
    int y = 0;
    int x = if true { y = 1; } else { 2 };
    return x;
}
