unit issue714_interface_resolution;
interface A { int m() { return 1; } }
interface B { int m() { return 2; } }
interface D : A, B {
    int m() { return 3; }
}
class C : D { }
int main() {
    C c = new C();
    if c.m() != 3 { return 1; }
    D d = c;
    if d.m() != 3 { return 2; }
    return 0;
}
