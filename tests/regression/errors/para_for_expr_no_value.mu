unit para_for_expr_no_value;

int main() {
    int[] r = para for x in 0..2 {
        const int t = 1;
    };
    return 0;
}
