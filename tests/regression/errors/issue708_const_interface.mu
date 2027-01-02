unit issue708_const_interface;
interface I { void set(int x); int get() const; }
class C : I { public int v; C() { v = 0; } public void set(int x) { v = x; } public int get() const { return v; } }
int main() {
    const I a = new C();
    I b = a;
    b.set(9);
    return 0;
}
