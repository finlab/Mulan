unit const_bound_decl;

const int SIZE = 4;

struct S { int[SIZE] a; }
unsafe int[SIZE] g;

int[SIZE] f() { int[SIZE] x = []; return x; }
int take(int[SIZE] a) { return a[0]; }

int main() {
    int[SIZE] a = [];
    S s = S();
    // SAFETY: test reads the globals; zero-initialized.
    unsafe {
        if s.a[0] != 0 or g[0] != 0 { return 1; }
    }
    return take(a);
}
