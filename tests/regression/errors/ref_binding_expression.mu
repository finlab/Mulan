unit ref_binding_expression;

// `ref x` is only a match-pattern / capture-list binding, not an ordinary expression.
int main() {
    int x = 1;
    int y = ref x;
    return y;
}
