unit if_expr_is_scope;
variant Pick { A int; B; }
int main() {
    Pick p = Pick.A(1);
    int x = if p is A(v) { v } else { v };
    return x;
}
