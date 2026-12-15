unit para_for_expr_void;

// S16.2.R02.4: expression-form `para for` body must produce a non-void value.
int main() {
    int[2] a = [1, 2];
    int[] b = para for x in a {
        if x > 0 { }
    };
    return 0;
}
