unit para_for_expr_ref;

// 00 decision 34 / 16 S16.2.R02.1: 0.1 does not provide `para for ref`.
int main() {
    int[2] a = [1, 2];
    int[] b = para for ref x in a { x };
    return 0;
}
