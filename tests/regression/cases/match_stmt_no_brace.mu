unit match_stmt_no_brace;
int f(int x) {
    match x {
        1: return 1;
        else: return 0;
    }
}
int main() { if f(1) != 1 { return 1; } return 0; }

