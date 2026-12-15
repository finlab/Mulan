struct S {
    int v;
}

class C {
    int* flag;

    C(int* f) { flag = f; }
    ~C() {
        // SAFETY: flag points at a live caller local
        unsafe { *flag = *flag + 1; }
    }
}

int class_helper(int* flag) {
    C a = new C(flag);
    C b = new C(flag);
    C[] xs = [a, b];
    return 0;
}

int main() {
    int[] a = [1, 2, 3];
    if a.length() != 3 { return 1; }
    if a[0] + a[1] + a[2] != 6 { return 2; }

    S[] s = [S(4), S(5)];
    if s.length() != 2 { return 3; }
    if s[0].v + s[1].v != 9 { return 4; }

    int flag = 0;
    class_helper(&flag);
    if flag != 2 { return 5; }
    return 0;
}