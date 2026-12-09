unit move_ref_removed;

struct S { int v; }

void f(move ref S b) { }

int main() {
    S a = S(1);
    f(move a);
    return 0;
}
