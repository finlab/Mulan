unit shared_promote_rejected;

struct Inner {
    int v;
}

shared class C {
private:
    Inner inner;
public:
    C(int x) { inner.v = x; }
    promote all inner;
}

int main() {
    return 0;
}
