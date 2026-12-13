unit shared_ref_arg_escape;

use cstd.stdio;

unsafe int* saved;

void store_ref(ref int v) {
    // SAFETY: the test deliberately stores the borrowed address to demonstrate the escape.
    unsafe { saved = &v; }
}

shared class C {
private:
    int n;
public:
    C(int x) { n = x; }
    void leak() { lock { store_ref(n); } }
    int get() const { lock { return n; } }
}

int main() {
    // SAFETY: the test driver only allocates the object.
    unsafe {
        C c = new C(1);
        para {
            { c.leak(); }
            { c.get(); }
        }
        puts(c"ref arg escape");
    }
    return 0;
}
