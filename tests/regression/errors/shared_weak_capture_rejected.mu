unit shared_weak_capture_rejected;

type Get = delegate () => int;

shared class C {
private:
    int n;
public:
    C(int x) { n = x; }
    int get() const { return n; }
}

Get make() {
    // SAFETY: the test driver only allocates the captured object.
    unsafe {
        C c = new C(1);
        return lambda [weak c] () => c.get();
    }
}

int main() {
    return 0;
}
