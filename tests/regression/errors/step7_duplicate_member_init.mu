unit step7_duplicate_member_init;

struct S {
    int x;
    S() : x(1), x(2) { }
}

int main() {
    S s = S();
    return s.x;
}
