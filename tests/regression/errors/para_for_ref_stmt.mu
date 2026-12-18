unit para_for_ref_stmt;

// 00 decision 34 / 16 S16.2.R02.1: 0.1 does not provide `para for ref` (statement form).
int main() {
    int[2] a = [1, 2];
    para for ref x in a {
        int y = x;
    }
    return 0;
}
