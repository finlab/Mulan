unit interface_static_generic_default;

interface DefaultFactory {
    static T make<T>(T value) { return value; }
}

struct Plain : DefaultFactory { byte _; }

struct Override : DefaultFactory {
    byte _;
    static T make<T>(T value) { return value; }
}

interface GenericFactory<T> {
    static U make<U>(T first, U second) { return second; }
}

struct GenericImpl : GenericFactory<int> { byte _; }

int main() {
    int a = Plain.make(3);
    int b = DefaultFactory.make(4);
    long c = Plain.make<long>(5);
    int d = GenericImpl.make(1, 6);
    int e = GenericFactory<int>.make(1, 7);
    Override over = {};
    return (a - 3) + (b - 4) + ((c as int) - 5) + (d - 6) + (e - 7);
}
