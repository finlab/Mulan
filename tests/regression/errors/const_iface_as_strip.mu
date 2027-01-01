unit const_iface_as_strip;
interface I { int f() const; }
class K : I { public int v; K(int x) { v = x; } int f() const { return v; } }
int main() {
    const I ci = new K(3);
    I back = ci as I;
    return 0;
}
