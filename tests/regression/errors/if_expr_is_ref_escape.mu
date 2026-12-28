unit if_expr_is_ref_escape;

variant V { A int; B; }

delegate (int) => int make(V v) {
    return if v is A(x) {
        lambda [ref x](int y) => x + y
    } else {
        lambda (int y) => y
    };
}

int main() { return 0; }
