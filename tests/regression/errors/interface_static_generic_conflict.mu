unit interface_static_generic_conflict;

interface FactoryA {
    static T make<T>(T value) { return value; }
}

interface FactoryB {
    static T make<T>(T value) { return value; }
}

struct S : FactoryA, FactoryB { byte _; }

int main() { return S.make(1); }
