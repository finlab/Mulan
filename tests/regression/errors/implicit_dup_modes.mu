unit implicit_dup_modes;
struct S { int x; }
struct T {
    int x;
    implicit T(S s) { x = s.x; }
    implicit T(const ref S s) { x = s.x; }
}
int main() { S s = {1}; T t = s; return 0; }
