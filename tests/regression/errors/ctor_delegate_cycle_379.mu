unit ctor_delegate_cycle_379;
class C {
    public int a;
    C() : C(1) { }
    C(int x) : C() { a = x; }
}
int main() { C c = new C(); return 0; }
