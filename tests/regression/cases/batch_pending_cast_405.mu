unit batch_pending_cast_405;
interface I { int f(); }
class A : I { public int f() { return 1; } }
class B : I { public int f() { return 2; } }
int main() {
    dynamic I i = new A();
    int n = 0;
    while n < 3 {
        try { B b = i as B; } catch (TypeCastException e) { }
        n += 1;
    }
    return 0;
}
