interface I {
    ref int get();
}

class C : I {
    int v;

    C(int x) { v = x; }
    ref int get() { return v; }
}

int main() {
    C c = new C(5);
    I i = c;
    // SAFETY: i refers to the live C object
    unsafe {
        if i.get() != 5 { return 1; }
    }
    return 0;
}