unit para_for_expr_ref;

// S16.2.R02.4: the ref form of `para for` is statement-only.
int main() {
    int[2] a = [1, 2];
    int[] b = para for ref x in a { x };
    return 0;
}
