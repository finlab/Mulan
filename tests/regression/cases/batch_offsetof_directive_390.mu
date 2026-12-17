unit batch_offsetof_directive_390;
struct S { int a; long b; }
#if offsetof(S, b) == 8 {
int main() { return 0; }
}
#else {
int main() { return 1; }
}
