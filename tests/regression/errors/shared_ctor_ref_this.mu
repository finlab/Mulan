unit shared_ctor_ref_this;

void publish(ref C c) {
}

shared class C {
private:
    int n;
public:
    C() { n = 0; publish(this); }
    int get() const { lock { return n; } }
}

int main() {
    // SAFETY: the test driver only allocates the object.
    unsafe {
        C c = new C();
        para {
            { c.get(); }
        }
    }
    return 0;
}
