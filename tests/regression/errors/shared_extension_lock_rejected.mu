unit shared_extension_lock_rejected;

shared class C {
private:
    int n;
}

extend C {
    void f() { lock { } }
}

int main() {
    // SAFETY: the test driver only allocates the object.
    unsafe {
        C c = new C();
        c.f();
    }
    return 0;
}
