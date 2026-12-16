unit const_iface_as_strip;
interface I { int f() const; }
class K : I { public int v; K(int x) { v = x; } int f() const { return v; } }
int main() {
    const dynamic I ci = new K(3);
    dynamic I back = ci as dynamic I;
    return 0;
}
