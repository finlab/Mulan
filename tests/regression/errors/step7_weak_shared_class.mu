unit step7_weak_shared_class;

shared class C {
public:
    C() { }
}

int main() {
    C a = new C();
    Weak<C> w = a;
    return 0;
}
