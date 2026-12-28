unit if_expr_ref_escape;

delegate (int) => int make(int value) {
    return if true {
        lambda [ref value](int y) => value + y
    } else {
        lambda (int y) => y
    };
}

int main() { return 0; }
