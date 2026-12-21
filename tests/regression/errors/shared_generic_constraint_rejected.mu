unit shared_generic_constraint_rejected;

shared class Bad {
private:
    int n;
public:
    void inc() { n += 1; }
}

struct Holder<T> where T: sendable(T) {
    T value;
    Holder(T v) { value = v; }
}

int main() {
    Bad b = new Bad();
    Holder<Bad> h = Holder<Bad>(b);
    return 0;
}
