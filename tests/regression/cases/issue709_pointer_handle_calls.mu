unit issue709_pointer_handle_calls;
use cstd.stdio;
interface I { int m() const; }
class C : I { public int m() const { return 2; } }
interface IG<T> { T g() const; }
class CG : IG<int> { public int g() const { return 3; } }
int main() {
    C c = new C();
    C* cp = &c;
    I i = c;
    I* ip = &i;
    IG<int> ig = new CG();
    IG<int>* gp = &ig;
    // SAFETY: probe.
    unsafe {
        if cp->m() != 2 { return 1; }
        if ip->m() != 2 { return 2; }
        if gp->g() != 3 { return 3; }
        I** pp = &ip;
        if (*pp)->m() != 2 { return 4; }
        puts(c"issue709 ok");
    }
    return 0;
}
