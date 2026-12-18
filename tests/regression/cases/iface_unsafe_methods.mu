unit iface_unsafe_methods;

interface I {
    /// # Safety: caller must keep the object live.
    unsafe int f();
    /// # Safety: caller must satisfy the contract.
    static unsafe int g() { return 2; }
}

interface IMaker {
    int id();
    Self fresh() { return Self(); }
}

class C : I {
    int v;
    C(int x) { v = x; }
    /// # Safety: caller must keep the object live.
    unsafe int f() { return v; }
}

struct S : IMaker {
    int x;
    int id() { return x; }
}

extend S {
    /// # Safety: caller must provide a live receiver.
    unsafe int bump() { return this.x + 1; }
}

int main() {
    C c = new C(3);
    dynamic I d = c;
    S s = {4};
    int r = 0;
    // SAFETY: the object and receiver stay live for the duration of the calls.
    unsafe {
        r = d.f() + I.g() + s.bump();
    }
    S t = s.fresh();
    if t.x != 0 {
        return 9;
    }
    return r - 10;
}
