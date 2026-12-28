unit if_expr_is_payload_escape;

variant V {
    A delegate (int) => int;
    B;
}

delegate (int) => int make() {
    int x = 5;
    V v = V.A(lambda [ref x](int y) => x + y);
    return if v is A(g) { g } else { lambda (int y) => y };
}

int main() { return 0; }
