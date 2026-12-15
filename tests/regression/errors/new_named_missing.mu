unit new_named_missing;
class C { int x; int y; C(int a, int b) { x = a; y = b; } }
int main() { C c = new C(a = 1); return 0; }
